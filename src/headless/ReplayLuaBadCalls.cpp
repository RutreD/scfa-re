// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/ReplayLuaBadCalls.h"

#include <Windows.h>
#if SCFA_PLATFORM_POSIX
#include <csignal>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "platform/posix/Backtrace.h"
#include "platform/posix/FatalSignals.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <map>
#include <memory>
#include <print>
#include <sstream>
#include <string>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimEditorHook.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SSyncFilter.h"
#include "platform/NumberText.h"
#include "scfa/core/utils/BackgroundLogFile.h"

// Added in our engine implementation: see ReplayLuaBadCalls.h.

namespace scfa::headless
{
  namespace
  {
    /**
     * The first calls of every function: nil, nil and so on, 0 to 15 of them, which say how many it takes.
     */
    constexpr int kProbeCalls = 16;

    enum class EPhase : std::int32_t
    {
      Setup,
      Call,
      Tick,
    };

    /**
     * What a copy of the process tells the one that watches it, and what stays of every function's calls.
     */
    struct SProgress
    {
      std::atomic<std::uint32_t> sequence;
      std::atomic<std::int32_t> call;
      std::atomic<EPhase> phase;
      char text[720];
    };

    struct SFunctionTally
    {
      std::atomic<std::uint32_t>
        refusedCounts; // bit n: with n arguments the function says that it takes another number
      std::atomic<std::uint32_t> calls;
      std::atomic<std::uint32_t> returned; // calls that raised no error
      char firstError[200];
    };

    struct SPlan
    {
      std::string script;
      std::string out;
      std::string only; // "<function>:<first call>-<last call>"
      int beat = 300;
      int jobs = 4;
      int group = 48;
      int ticks = 4;
      int seconds = 10; // one call or tick longer than this counts as one that never ends
      int megabytes = 3000;
      int seed = 0;  // another one gives the mixed calls other values
      int most = 25; // findings of one function before the rest of its calls is left out
      std::string functions;
    };

    SPlan gPlan;
    SProgress* gProgress = nullptr;
    SFunctionTally* gTallies = nullptr;
    int gFunction = 0;
    std::uint32_t gRandom = 1;

    [[nodiscard]] std::uint32_t NextRandom() noexcept
    {
      gRandom ^= gRandom << 13;
      gRandom ^= gRandom >> 17;
      gRandom ^= gRandom << 5;
      return gRandom;
    }

    // ---- what the script calls -------------------------------------------------------------------------------------

    /**
     * `seed(name, call)`: the same call gets the same random numbers in every run.
     */
    int LuaSeed(
      lua_State* const lua
    )
    {
      std::uint32_t hash = 2166136261u + static_cast<std::uint32_t>(gPlan.seed);
      for (const char* at = lua_tostring(lua, 1); at != nullptr && *at != '\0'; ++at) {
        hash = (hash ^ static_cast<unsigned char>(*at)) * 16777619u;
      }
      gRandom = (hash ^ (static_cast<std::uint32_t>(lua_tonumber(lua, 2)) * 2654435761u)) | 1u;
      (void)NextRandom();
      return 0;
    }

    /**
     * `rand(n)`: 1 to n.
     */
    int LuaRand(
      lua_State* const lua
    )
    {
      const auto range = static_cast<std::uint32_t>(lua_tonumber(lua, 1));
      lua_pushnumber(lua, static_cast<lua_Number>((NextRandom() >> 8) % std::max(range, 1u) + 1u));
      return 1;
    }

    /**
     * `mark(call, text)`: the call that comes next.
     */
    int LuaMark(
      lua_State* const lua
    )
    {
      gProgress->call = static_cast<std::int32_t>(lua_tonumber(lua, 1));
      if (const char* const text = lua_tostring(lua, 2); text != nullptr) {
        std::snprintf(gProgress->text, sizeof(gProgress->text), "%s", text);
      }
      gProgress->phase = EPhase::Call;
      gProgress->sequence.fetch_add(1u);
      return 0;
    }

    /**
     * `done(ok, message, refused count or -1, with good values)`: how it went.
     */
    int LuaDone(
      lua_State* const lua
    )
    {
      SFunctionTally& tally = gTallies[gFunction];
      tally.calls.fetch_add(1u);
      if (lua_toboolean(lua, 1) != 0) {
        tally.returned.fetch_add(1u);
      } else if (const char* const text = lua_tostring(lua, 2); text != nullptr) {
        // Of the calls with good values: why the function never did its work.
        if (lua_toboolean(lua, 4) != 0 && tally.firstError[0] == '\0') {
          std::snprintf(tally.firstError, sizeof(tally.firstError), "%s", text);
        }
      }
      if (const int refused = static_cast<int>(lua_tonumber(lua, 3)); refused >= 0 && refused < 32) {
        tally.refusedCounts.fetch_or(1u << refused);
      }
      return 0;
    }

    /**
     * `call(function, arguments, count)`: with `count` arguments, nil ones included.
     */
    int LuaCall(
      lua_State* const lua
    )
    {
      const int count = static_cast<int>(lua_tonumber(lua, 3));
      const int top = lua_gettop(lua);
      if (lua_checkstack(lua, count + 8) == 0) {
        return luaL_error(lua, "no stack left");
      }
      lua_pushvalue(lua, 1);
      for (int at = 1; at <= count; ++at) {
        lua_rawgeti(lua, 2, at);
      }
      lua_call(lua, count, LUA_MULTRET);
      return std::min(lua_gettop(lua) - top, 1);
    }

    [[nodiscard]] bool PushScriptFunction(
      lua_State* const lua,
      const char* const name
    )
    {
      lua_pushstring(lua, "__scfa_bad_calls");
      lua_rawget(lua, LUA_GLOBALSINDEX);
      if (lua_type(lua, -1) != LUA_TTABLE) {
        lua_pop(lua, 1);
        return false;
      }
      lua_pushstring(lua, name);
      lua_rawget(lua, -2);
      lua_remove(lua, -2);
      return true;
    }

    /**
     * Runs the script's function `name` with numbers; its first result as a number, or -1 with the error printed.
     */
    [[nodiscard]] int CallScript(
      lua_State* const lua,
      const char* const name,
      const std::initializer_list<int> arguments
    )
    {
      const int top = lua_gettop(lua);
      if (!PushScriptFunction(lua, name)) {
        return -1;
      }
      for (const int argument : arguments) {
        lua_pushnumber(lua, static_cast<lua_Number>(argument));
      }
      int result = 0;
      if (LuaCallProtected(lua, static_cast<int>(arguments.size()), 1) != 0) {
        const char* const text = lua_tostring(lua, -1);
        std::println("BADCALLS the script's {} failed: {}", name, text != nullptr ? text : "?");
        result = -1;
      } else {
        result = static_cast<int>(lua_tonumber(lua, -1));
      }
      lua_settop(lua, top);
      return result;
    }

    [[nodiscard]] std::string FunctionName(
      lua_State* const lua,
      const int function
    )
    {
      const int top = lua_gettop(lua);
      std::string name = "?";
      if (PushScriptFunction(lua, "Name")) {
        lua_pushnumber(lua, static_cast<lua_Number>(function + 1));
        if (LuaCallProtected(lua, 1, 1) == 0 && lua_tostring(lua, -1) != nullptr) {
          name = lua_tostring(lua, -1);
        }
      }
      lua_settop(lua, top);
      return name;
    }

    /**
     * The calls `from` to `to` of a function, and then the beats in which what they left behind is used.
     */
    void RunCalls(
      moho::Sim& sim,
      const int function,
      const int from,
      const int to,
      const int ticks
    )
    {
      lua_State* const lua = sim.GetLuaState()->m_state;
      gFunction = function;
      (void)CallScript(
        lua, "Run", {function + 1, from, to, static_cast<int>(gTallies[function].refusedCounts.load() & 0xFFFFu)}
      );
      for (int tick = 0; tick < ticks; ++tick) {
        gProgress->phase = EPhase::Tick;
        gProgress->sequence.fetch_add(1u);
        sim.AdvanceBeat(1);
        moho::SSyncData* packet = nullptr;
        moho::SSyncFilter filter;
        sim.Sync(filter, packet);
        delete packet;
      }
    }

    // ---- the plan --------------------------------------------------------------------------------------------------

    [[nodiscard]] std::expected<SPlan, std::string> ReadPlan(
      const std::string& path
    )
    {
      std::ifstream file(path);
      if (!file) {
        return std::unexpected("cannot read " + path);
      }
      SPlan plan;
      std::string line;
      while (std::getline(file, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
          line.pop_back();
        }
        const std::size_t space = line.find(' ');
        const std::string key = line.substr(0, space);
        const std::string value = space != std::string::npos ? line.substr(space + 1) : "";
        const std::map<std::string, int*> numbers{
          {"beat", &plan.beat},
          {"jobs", &plan.jobs},
          {"group", &plan.group},
          {"ticks", &plan.ticks},
          {"seconds", &plan.seconds},
          {"megabytes", &plan.megabytes},
          {"most", &plan.most},
          {"seed", &plan.seed},
        };
        if (key == "function") {
          plan.functions += value + "\n";
        } else if (key == "script") {
          plan.script = value;
        } else if (key == "out") {
          plan.out = value;
        } else if (key == "only") {
          plan.only = value;
        } else if (const auto number = numbers.find(key); number != numbers.end()) {
          if (std::from_chars(value.data(), value.data() + value.size(), *number->second).ec != std::errc{}) {
            return std::unexpected("not a number: " + line);
          }
        } else if (!line.empty() && line.front() != '#') {
          return std::unexpected("unknown line: " + line);
        }
      }
      if (plan.script.empty() || plan.out.empty() || plan.group < 1 || plan.jobs < 1) {
        return std::unexpected(path + " needs script and out, and group and jobs of 1 or more");
      }
      return plan;
    }

    /**
     * The script and its functions in the sim's Lua state; the number of functions it found, or -1.
     */
    [[nodiscard]] int LoadScript(
      moho::Sim& sim
    )
    {
      std::ifstream file(gPlan.script, std::ios::binary);
      std::stringstream text;
      text << file.rdbuf();
      if (!file || text.str().empty()) {
        std::println("BADCALLS cannot read {}", gPlan.script);
        return -1;
      }
      LuaPlus::LuaState* const state = sim.GetLuaState();
      lua_State* const lua = state->m_state;
      lua_register(lua, "__scfa_bad_seed", &LuaSeed);
      lua_register(lua, "__scfa_bad_rand", &LuaRand);
      lua_register(lua, "__scfa_bad_mark", &LuaMark);
      lua_register(lua, "__scfa_bad_done", &LuaDone);
      lua_register(lua, "__scfa_bad_call", &LuaCall);
      lua_pushstring(lua, "__scfa_bad_functions");
      lua_pushstring(lua, gPlan.functions.c_str());
      lua_rawset(lua, LUA_GLOBALSINDEX);
      if (!moho::SCR_LuaDoString(text.str().c_str(), state)) {
        std::println("BADCALLS the script failed (see the log)");
        return -1;
      }
      return CallScript(lua, "Count", {});
    }

    [[noreturn]] void EndRun(
      const int exitCode
    )
    {
      std::fflush(nullptr);
      std::_Exit(exitCode);
    }

    /**
     * Calls in this process, for a crash to be looked at: "Unit.SetSpeedMult:17-17", or a function's name alone.
     */
    void RunOnly(
      moho::Sim& sim,
      const int functions
    )
    {
      lua_State* const lua = sim.GetLuaState()->m_state;
      const std::size_t colon = gPlan.only.find(':');
      const std::string wanted = gPlan.only.substr(0, colon);
      int from = 0;
      int to = -1;
      if (colon != std::string::npos) {
        const char* const first = gPlan.only.c_str() + colon + 1;
        char* end = nullptr;
        from = platform::ReadInt(first, &end);
        if (end != first && *end == '-') {
          to = platform::ReadInt(end + 1);
        }
      }
      for (int function = 0; function < functions; ++function) {
        if (FunctionName(lua, function) != wanted) {
          continue;
        }
        if (to < 0 || from >= kProbeCalls) {
          RunCalls(sim, function, 0, kProbeCalls - 1, 0); // how many arguments it takes decides what each number means
        }
        if (to < 0) {
          to = CallScript(
                 lua, "Calls", {function + 1, static_cast<int>(gTallies[function].refusedCounts.load() & 0xFFFFu)}
               ) -
            1;
        }
        RunCalls(sim, function, from, to, gPlan.ticks);
        std::println(
          "BADCALLS {} calls {}-{}: {} made, {} without an error, last: {}",
          wanted,
          from,
          to,
          gTallies[function].calls.load(),
          gTallies[function].returned.load(),
          gProgress->text
        );
        EndRun(0);
      }
      std::println("BADCALLS no function {}", wanted);
      EndRun(1);
    }

#if SCFA_PLATFORM_POSIX
    constexpr int kExitCrash = 96;
    constexpr int kExitThrew = 97;
    constexpr int kExitStuck = 98;

    /**
     * A group of calls for one copy of the process.
     */
    struct SJob
    {
      int function = 0;
      int from = 0;
      int to = 0;
      int ticks = 0;
      int finding = -1;     // a call run again by itself: whether it needs the calls before it
      bool crashed = false; // half of a group whose beats crashed
    };

    struct SFinding
    {
      std::string kind; // call, tick
      int function = 0;
      int from = 0;
      int to = 0;
      std::string how;
      std::string alone = "-";
      std::string text;
    };

    struct SRunning
    {
      pid_t process = 0;
      SJob job;
      std::uint32_t sequence = 0;
      double since = 0.0;
      std::string ended; // why the watcher ended it
      int asked = 0;
    };

    [[nodiscard]] double Seconds() noexcept
    {
      timespec now{};
      (void)::clock_gettime(CLOCK_MONOTONIC, &now);
      return static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) * 1e-9;
    }

    void OnSignal(
      const int signalNumber,
      siginfo_t* const info,
      void*
    )
    {
      char line[96];
      const int length = std::snprintf(
        line, sizeof(line), "BADCALLS signal %d at %p\n", signalNumber, info != nullptr ? info->si_addr : nullptr
      );
      (void)!::write(1, line, static_cast<std::size_t>(length));
      void* frames[64];
      platform::posix::BacktraceSymbolsFd(frames, platform::posix::Backtrace(frames, 64), 1);
      ::_exit(signalNumber == SIGUSR2 ? kExitStuck : kExitCrash);
    }

    [[nodiscard]] std::string OutputPath(
      const std::string& name
    )
    {
      return gPlan.out + "/" + name + ".txt";
    }

    [[noreturn]] void RunCopy(
      moho::Sim& sim,
      const SJob& job,
      const std::size_t slot
    )
    {
      // Another stack for the handler: a call that never stops calling itself ends when this one is used up.
      static char handlerStack[256 * 1024];
      stack_t stack{};
      stack.ss_sp = handlerStack;
      stack.ss_size = sizeof(handlerStack);
      (void)::sigaltstack(&stack, nullptr);
      const int refused = platform::posix::TakeSignals(&OnSignal, SA_ONSTACK);
      const int refusedToEnd =
        platform::posix::TakeSignals(&OnSignal, SA_ONSTACK, std::array{SIGUSR2}); // the watcher's
      const int output = ::open(OutputPath("job_" + std::to_string(slot)).c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
      if (output >= 0) {
        (void)::dup2(output, 1);
        (void)::dup2(output, 2);
      }
      if (refused != 0 || refusedToEnd != 0) {
        std::println("BADCALLS the system refused a handler for signal {}", refused != 0 ? refused : refusedToEnd);
      }
      gProgress += slot;
      int exitCode = 0;
      try {
        RunCalls(sim, job.function, job.from, job.to, job.ticks);
      } catch (const std::exception& error) {
        std::println("BADCALLS an exception left the beat: {}", error.what());
        exitCode = kExitThrew;
      } catch (...) {
        std::println("BADCALLS an exception left the beat");
        exitCode = kExitThrew;
      }
      std::fflush(stdout);
      ::_exit(exitCode);
    }

    [[nodiscard]] int ResidentMegabytes(
      const pid_t process
    )
    {
      std::ifstream file("/proc/" + std::to_string(process) + "/statm");
      long total = 0;
      long resident = 0;
      file >> total >> resident;
      return static_cast<int>(resident * (::sysconf(_SC_PAGESIZE) / 1024) / 1024);
    }

    class CSweep
    {
    public:
      CSweep(
        moho::Sim& sim,
        const int functions
      )
        : mSim(sim)
        , mLua(sim.GetLuaState()->m_state)
        , mFunctions(functions)
        , mPending(static_cast<std::size_t>(functions), 0)
        , mCounts(static_cast<std::size_t>(functions), 0)
        , mFound(static_cast<std::size_t>(functions), 0)
        , mRunning(static_cast<std::size_t>(gPlan.jobs))
      {}

      void Run()
      {
        const double start = Seconds();
        scfa::StopBackgroundLog(); // a copy has no writer thread, and would wait for its lock
        for (int function = 0; function < mFunctions; ++function) {
          Add({.function = function, .from = 0, .to = kProbeCalls - 1, .ticks = gPlan.ticks});
        }
        while (!mJobs.empty() || Busy()) {
          StartJobs();
          Watch();
          if (Seconds() - mReported > 10.0) {
            mReported = Seconds();
            std::println(
              "BADCALLS {:.0f} s: {} jobs left, {} findings", mReported - start, mJobs.size(), mFindings.size()
            );
            std::fflush(stdout);
          }
          ::usleep(2000);
        }
        Write();
        std::println(
          "BADCALLS functions={} calls={} findings={} copies={} seconds={:.0f}",
          mFunctions,
          mCalls,
          mFindings.size(),
          mCopies,
          Seconds() - start
        );
      }

    private:
      [[nodiscard]] bool Busy() const
      {
        return std::ranges::any_of(mRunning, [](const SRunning& running) {
          return running.process != 0;
        });
      }

      void Add(
        const SJob& job
      )
      {
        if (job.from <= job.to) {
          ++mPending[static_cast<std::size_t>(job.function)];
          mJobs.push_back(job);
        }
      }

      void StartJobs()
      {
        for (std::size_t slot = 0; slot < mRunning.size() && !mJobs.empty(); ++slot) {
          if (mRunning[slot].process != 0) {
            continue;
          }
          const SJob job = mJobs.front();
          mJobs.pop_front();
          SProgress& progress = gProgress[slot];
          progress.call = -1;
          progress.phase = EPhase::Setup;
          progress.text[0] = '\0';
          std::fflush(nullptr);
          const pid_t process = ::fork();
          if (process == 0) {
            RunCopy(mSim, job, slot);
          }
          if (process < 0) {
            if (mRefused++ % 1000u == 0u) {
              std::println("BADCALLS fork refused: {}", std::strerror(errno));
              std::fflush(stdout);
            }
            mJobs.push_front(job);
            ::usleep(50000);
            return;
          }
          ++mCopies;
          mRunning[slot] = {process, job, progress.sequence.load(), Seconds(), "", 0};
        }
      }

      void Watch()
      {
        for (std::size_t slot = 0; slot < mRunning.size(); ++slot) {
          SRunning& running = mRunning[slot];
          if (running.process == 0) {
            continue;
          }
          int status = 0;
          if (::waitpid(running.process, &status, WNOHANG) == running.process) {
            const SRunning ended = running;
            running.process = 0;
            Finish(slot, ended, status);
            continue;
          }
          const double now = Seconds();
          if (gProgress[slot].sequence != running.sequence) {
            running.sequence = gProgress[slot].sequence;
            running.since = now;
          }
          if (running.asked == 0) {
            // Setup, before the first call, starts from pages this copy has yet to take over: more time.
            const double limit = gPlan.seconds * (gProgress[slot].phase == EPhase::Setup ? 6.0 : 1.0);
            if (now - running.since > limit) {
              running.ended = "stuck";
            } else if (++mPolls % 16 == 0 && ResidentMegabytes(running.process) > gPlan.megabytes) {
              running.ended = "memory";
            }
            if (!running.ended.empty()) {
              running.asked = 1;
              running.since = now;
              (void)::kill(running.process, SIGUSR2);
            }
          } else if (running.asked == 1 && now - running.since > 5.0) {
            running.asked = 2;
            (void)::kill(running.process, SIGKILL);
          }
        }
      }

      /**
       * What became of a copy. Every call of its job is still run once more or answered for.
       */
      void Finish(
        const std::size_t slot,
        const SRunning& ended,
        const int status
      )
      {
        const SJob& job = ended.job;
        const bool good = WIFEXITED(status) && WEXITSTATUS(status) == 0;
        const std::size_t index = static_cast<std::size_t>(job.function);
        --mPending[index];
        if (job.finding >= 0) {
          mFindings[static_cast<std::size_t>(job.finding)].alone = good ? "no" : "yes";
        } else if (!good) {
          const SProgress& progress = gProgress[slot];
          const int call = progress.call;
          std::string how = ended.ended;
          if (how.empty()) {
            how = WIFSIGNALED(status) ? "signal " + std::to_string(WTERMSIG(status))
                                      : "exit " + std::to_string(WEXITSTATUS(status));
          }
          if (progress.phase == EPhase::Tick) {
            if (job.from == job.to) {
              Found("tick", slot, job, job.from, job.to, how);
            } else if (mFound[index] < gPlan.most) {
              const int middle = job.from + (job.to - job.from) / 2;
              Add({job.function, job.from, middle, job.ticks, -1, true});
              Add({job.function, middle + 1, job.to, job.ticks, -1, true});
              if (!job.crashed) {
                (void)std::rename(
                  OutputPath("job_" + std::to_string(slot)).c_str(),
                  OutputPath("group_" + std::to_string(mGroups.size())).c_str()
                );
                mGroups.push_back({job, how});
              }
            }
          } else if (progress.phase == EPhase::Setup || call < job.from) {
            Found("setup", slot, job, job.from, job.to, how);
          } else {
            const int finding = Found("call", slot, job, call, call, how);
            if (call > job.from) {
              SJob alone{job.function, call, call, 0, finding, false};
              Add(alone);
              if (job.ticks > 0) {
                Add({job.function, job.from, call - 1, job.ticks, -1, job.crashed});
              }
            } else {
              mFindings[static_cast<std::size_t>(finding)].alone = "yes";
            }
            if (mFound[index] < gPlan.most) {
              Add({job.function, call + 1, job.to, job.ticks, -1, job.crashed});
            }
          }
        }
        if (mPending[index] == 0 && mCounts[index] == 0) {
          PlanCalls(job.function);
        }
      }

      /**
       * After the first calls: how many arguments the function takes is known, and so are its other calls.
       */
      void PlanCalls(
        const int function
      )
      {
        const std::size_t index = static_cast<std::size_t>(function);
        mCounts[index] = std::max(
          CallScript(mLua, "Calls", {function + 1, static_cast<int>(gTallies[index].refusedCounts.load() & 0xFFFFu)}), 1
        );
        mCalls += mCounts[index];
        for (int from = kProbeCalls; from < mCounts[index]; from += gPlan.group) {
          Add(
            {.function = function,
             .from = from,
             .to = std::min(from + gPlan.group, mCounts[index]) - 1,
             .ticks = gPlan.ticks}
          );
        }
      }

      int Found(
        const char* const kind,
        const std::size_t slot,
        const SJob& job,
        const int from,
        const int to,
        const std::string& how
      )
      {
        ++mFound[static_cast<std::size_t>(job.function)];
        const int id = static_cast<int>(mFindings.size());
        (void)std::rename(
          OutputPath("job_" + std::to_string(slot)).c_str(), OutputPath("found_" + std::to_string(id)).c_str()
        );
        mFindings.push_back({kind, job.function, from, to, how, "-", gProgress[slot].text});
        return id;
      }

      void Write()
      {
        // A group whose beats crashed and none of whose calls does it alone: the calls together.
        for (std::size_t group = 0; group < mGroups.size(); ++group) {
          const auto& [job, how] = mGroups[group];
          const std::string output = OutputPath("group_" + std::to_string(group));
          const bool named = std::ranges::any_of(mFindings, [&job](const SFinding& finding) {
            return finding.function == job.function && finding.from >= job.from && finding.to <= job.to;
          });
          if (named) {
            (void)std::remove(output.c_str());
          } else {
            (void)std::rename(output.c_str(), OutputPath("found_" + std::to_string(mFindings.size())).c_str());
            mFindings.push_back({"tick", job.function, job.from, job.to, how, "together", "(several calls)"});
          }
        }
        if (std::FILE* const file = std::fopen((gPlan.out + "/findings.tsv").c_str(), "wb"); file != nullptr) {
          std::println(file, "id\tkind\tfunction\tfrom\tto\thow\talone\targuments");
          for (std::size_t id = 0; id < mFindings.size(); ++id) {
            const SFinding& finding = mFindings[id];
            std::println(
              file,
              "{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}",
              id,
              finding.kind,
              FunctionName(mLua, finding.function),
              finding.from,
              finding.to,
              finding.how,
              finding.alone,
              finding.text
            );
          }
          std::fclose(file);
        }
        if (std::FILE* const file = std::fopen((gPlan.out + "/functions.tsv").c_str(), "wb"); file != nullptr) {
          std::println(file, "function\tplanned\tcalls\treturned\trefused counts\tfindings\tfirst error");
          for (int function = 0; function < mFunctions; ++function) {
            const std::size_t index = static_cast<std::size_t>(function);
            const SFunctionTally& tally = gTallies[index];
            std::string error = tally.firstError;
            std::ranges::replace_if(error, [](const char c) {
              return c == '\n' || c == '\t' || c == '\r';
            }, ' ');
            std::println(
              file,
              "{}\t{}\t{}\t{}\t{:x}\t{}\t{}",
              FunctionName(mLua, function),
              mCounts[index],
              tally.calls.load(),
              tally.returned.load(),
              tally.refusedCounts.load(),
              mFound[index],
              error
            );
          }
          std::fclose(file);
        }
      }

      struct SGroup
      {
        SJob job;
        std::string how;
      };

      moho::Sim& mSim;
      lua_State* mLua;
      int mFunctions;
      std::vector<int> mPending;
      std::vector<int> mCounts;
      std::vector<int> mFound;
      std::vector<SRunning> mRunning;
      std::deque<SJob> mJobs;
      std::vector<SFinding> mFindings;
      std::vector<SGroup> mGroups;
      std::int64_t mCalls = 0;
      int mCopies = 0;
      std::uint32_t mPolls = 0;
      std::uint32_t mRefused = 0;
      double mReported = 0.0;
    };

    /**
     * Memory that the copies share with this process.
     */
    [[nodiscard]] void* SharedMemory(
      const std::size_t bytes
    )
    {
      void* const memory = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
      return memory != MAP_FAILED ? memory : nullptr;
    }
#else
    [[nodiscard]] void* SharedMemory(
      const std::size_t bytes
    )
    {
      return std::calloc(1u, bytes);
    }
#endif

    void OnBeat(
      moho::Sim& sim
    )
    {
      // Between the two, the sim ticks what the script made: enemies are seen, orders start.
      constexpr int kBeatsToSettle = 20;
      static int functions = 0;
      const auto beat = static_cast<int>(sim.mCurBeat);
      if (beat < gPlan.beat || sim.GetLuaState() == nullptr) {
        return;
      }
      if (functions == 0) {
        functions = LoadScript(sim);
        if (functions <= 0) {
          EndRun(1);
        }
      }
      if (beat < gPlan.beat + kBeatsToSettle) {
        return;
      }
      moho::gSimBeforeBeat.store(nullptr, std::memory_order_release); // the calls tick the sim themselves
      gProgress = static_cast<SProgress*>(SharedMemory(sizeof(SProgress) * static_cast<std::size_t>(gPlan.jobs)));
      gTallies =
        static_cast<SFunctionTally*>(SharedMemory(sizeof(SFunctionTally) * static_cast<std::size_t>(functions)));
      if (gProgress == nullptr || gTallies == nullptr) {
        std::println("BADCALLS no memory");
        EndRun(1);
      }
      std::println("BADCALLS {} functions at beat {}", functions, sim.mCurBeat);
      std::fflush(stdout);
      if (!gPlan.only.empty()) {
        RunOnly(sim, functions);
      }
#if SCFA_PLATFORM_POSIX
      CSweep(sim, functions).Run();
      EndRun(0);
#else
      std::println("BADCALLS this system has no fork(): the plan needs an `only` line");
      EndRun(1);
#endif
    }
  } // namespace

  std::expected<void, std::string> LUABAD_Start(
    const std::string& planPath
  )
  {
    auto plan = ReadPlan(planPath);
    if (!plan) {
      return std::unexpected(plan.error());
    }
    gPlan = *std::move(plan);
    moho::gSimBeforeBeat.store(&OnBeat, std::memory_order_release);
    return {};
  }
} // namespace scfa::headless
