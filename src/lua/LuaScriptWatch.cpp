// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaScriptWatch.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "lua/LuaPrimitives.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/console/CConCommand.h"
#include "platform/ThreadUsage.h"
#include "scfa/core/utils/Logging.h"

// Added in our engine implementation: see LuaScriptWatch.h.

extern "C" [[noreturn]] void luaG_runerror(lua_State* L, const char* format, ...);

namespace moho
{
  /**
   * Added in our engine implementation: the seconds one call into an interface script may keep the interface's thread
   * busy before it is ended with an error; 0 lets it run for good.
   */
  float ui_ScriptSeconds = 5.0f;

  TConVar<float> gTConVar_ui_ScriptSeconds(
    "ui_ScriptSeconds",
    "The seconds an interface script may run without coming back before it is ended with an error that names its place "
    "(0 = never). Scripts of the simulation are never ended.",
    &ui_ScriptSeconds
  );
} // namespace moho

namespace lua::script_watch
{
  namespace detail
  {
    constinit thread_local SThread* tThread = nullptr;
  } // namespace detail

  namespace
  {
    // Only scripts of the interface end by it (`Watch`).
    // GUARDED(platform):
    // https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-of-the-engine
    using Clock = std::chrono::steady_clock;

    constexpr auto kLook = std::chrono::milliseconds(50);
    /**
     * A look that comes late (the PC slept, a debugger held the game) counts as no more than this.
     */
    constexpr double kMostPerLook = 0.2;
    /**
     * Time inside an engine function (reading files, building a texture) counts this much: it is work with an end.
     */
    constexpr double kEngineShare = 0.1;
    /**
     * Building the interface compiles and runs every script once, on a slow PC for longer than any later call.
     */
    constexpr auto kStartTime = std::chrono::seconds(60);
    constexpr double kStartFactor = 6.0;
    /**
     * A script that is ended in every frame would hold each frame for the whole limit: every end within this time
     * halves the next one's limit, down to the least.
     */
    constexpr auto kStrikeTime = std::chrono::seconds(60);
    constexpr double kLeastSeconds = 1.0;
    constexpr std::uint32_t kMostStrikes = 8;

    struct STable
    {
      std::array<void*, kJumpTableSize> live{}; // read by the interpreter, written by both threads
      void* const* plain = nullptr;
      void* stop = nullptr;
    };

    struct SWatched : detail::SThread
    {
      std::mutex mutex; // the tables, and which way they point
      std::array<STable, 4> tables;
      std::size_t tableCount = 0;
      std::atomic<std::uint64_t> stopCall{0}; // the call that has to end
      std::uint64_t said = 0;                 // the last call that was ended; the thread's own
      std::atomic<std::uint32_t> stops{0};
      std::atomic<std::uint32_t> strikes{0};
      std::atomic<Clock::rep> lastStop{0};
      std::atomic<Clock::rep> watchedSince{0};
      bool loads = false; // builds a game's interface, which is allowed its longer time from start to end
    };

    [[clang::no_destroy]] SWatched sInterface; // its watcher looks until the program is gone
    SWatched sLoading;                         // of the one LoadingScope there is at a time
    std::atomic<bool> sInterfaceIsWatched{false};
    std::atomic<bool> sLoadingIsWatched{false};

    /**
     * This thread's, which has to be watched.
     */
    [[nodiscard]] SWatched& ThisThread() noexcept
    {
      return static_cast<SWatched&>(*detail::tThread);
    }

    /**
     * Under its mutex.
     */
    void PointTables(
      SWatched& thread,
      const bool toStop
    ) noexcept
    {
      for (std::size_t index = 0; index < thread.tableCount; ++index) {
        STable& table = thread.tables[index];
        for (int code = 0; code < kJumpTableSize; ++code) {
          std::atomic_ref<void*>(table.live[code])
            .store(toStop ? table.stop : table.plain[code], std::memory_order_relaxed);
        }
      }
    }

    void WantStop(
      SWatched& thread,
      const std::uint64_t call
    )
    {
      const std::lock_guard lock(thread.mutex);
      thread.stopCall.store(call, std::memory_order_relaxed);
      thread.stopWanted.store(true, std::memory_order_release);
      PointTables(thread, true);
    }

    [[nodiscard]] double Limit(
      SWatched& thread
    )
    {
      const double seconds = moho::ui_ScriptSeconds;
      const auto now = Clock::now().time_since_epoch().count();
      if (
        thread.loads || now - thread.watchedSince.load(std::memory_order_relaxed) < Clock::duration(kStartTime).count()
      ) {
        return seconds * kStartFactor;
      }
      if (now - thread.lastStop.load(std::memory_order_relaxed) > Clock::duration(kStrikeTime).count()) {
        thread.strikes.store(0, std::memory_order_relaxed);
      }
      const double halved = seconds / static_cast<double>(1u << thread.strikes.load(std::memory_order_relaxed));
      return std::max(halved, std::min(seconds, kLeastSeconds));
    }

    /**
     * Where the script is and who called it, one line each.
     */
    [[nodiscard]] std::string Places(
      lua_State* const state
    )
    {
      constexpr int kMostPlaces = 12;
      std::string text;
      lua_Debug at{};
      for (int level = 0; level < kMostPlaces && lua_getstack(state, level, &at) != 0; ++level) {
        if (lua_getinfo(state, "Snl", &at) == 0 || at.currentline < 0) {
          continue; // an engine function
        }
        text += "\n    ";
        text += at.short_src;
        text += "(" + std::to_string(at.currentline) + ")";
        if (at.name != nullptr) {
          text += ": in function ";
          text += at.name;
        }
      }
      return text;
    }
  } // namespace

  /**
   * The thread that looks: it only adds up time and points the jump tables, and never touches a Lua state.
   */
  class Watcher
  {
  public:
    /**
     * Looks at the thread that makes it, whose record is `thread`.
     */
    explicit Watcher(
      SWatched& thread
    )
      : mWatched(thread)
      , mClock(platform::ThreadClock::OfThisThread())
      , mThread([this] {
        Run();
      })
    {}

    ~Watcher()
    {
      {
        const std::lock_guard lock(mStopMutex);
        mStop = true;
      }
      mWake.notify_all();
      mThread.join();
    }

    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;

  private:
    void Run()
    {
      std::uint64_t call = 0;
      double busy = 0.0;
      double cpuBefore = mClock.Seconds();
      std::unique_lock lock(mStopMutex);
      while (!mWake.wait_for(lock, kLook, [this] {
        return mStop;
      })) {
        const double cpu = mClock.Seconds();
        const double spent = std::clamp(cpu - cpuBefore, 0.0, kMostPerLook);
        cpuBefore = cpu;
        const std::uint64_t callNow = mWatched.call.load(std::memory_order_relaxed);
        if (mWatched.depth.load(std::memory_order_relaxed) == 0 || callNow != call) {
          call = callNow;
          busy = 0.0;
          continue;
        }
        busy += mWatched.inEngineFunction.load(std::memory_order_relaxed) ? spent * kEngineShare : spent;
        if (moho::ui_ScriptSeconds > 0.0f && busy > Limit(mWatched)) {
          WantStop(mWatched, call); // again at each look, as long as this call goes on
        }
      }
    }

    SWatched& mWatched;
    platform::ThreadClock mClock;
    std::mutex mStopMutex;
    std::condition_variable mWake;
    bool mStop = false;
    std::thread mThread; // last: it uses the rest
  };

  void WatchThisThread()
  {
    [[clang::no_destroy]] static const std::unique_ptr<Watcher> sWatcher = [] {
      detail::tThread = &sInterface;
      sInterfaceIsWatched.store(true);
      return std::make_unique<Watcher>(sInterface);
    }();
  }

  LoadingScope::LoadingScope(
    lua_State* const state
  )
  {
    if (detail::tThread != nullptr || !sInterfaceIsWatched.load() || sLoadingIsWatched.exchange(true)) {
      return;
    }
    sLoading.loads = true;
    detail::tThread = &sLoading;
    mWatcher = std::make_unique<Watcher>(sLoading);
    Watch(state);
  }

  LoadingScope::~LoadingScope()
  {
    if (mWatcher) {
      mWatcher.reset();
      detail::tThread = nullptr;
      sLoadingIsWatched.store(false);
    }
  }

  void Watch(
    lua_State* const state
  )
  {
    if (state == nullptr || detail::tThread == nullptr) {
      return;
    }
    ThisThread().watchedSince.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    state->l_G->hookmask |= kWatchedBit;
  }

  bool Watching(
    const lua_State* const state
  ) noexcept
  {
    return (state->l_G->hookmask & kWatchedBit) != 0 && detail::tThread != nullptr && moho::ui_ScriptSeconds > 0.0f;
  }

  void* const* JumpTable(
    void* const* const plain,
    void* const stop
  )
  {
    // Only the watched thread adds a table, and it is the one that asks, so it looks without the lock.
    SWatched& thread = ThisThread();
    for (std::size_t index = 0; index < thread.tableCount; ++index) {
      if (thread.tables[index].plain == plain) {
        return thread.tables[index].live.data();
      }
    }
    const std::lock_guard lock(thread.mutex);
    if (thread.tableCount == thread.tables.size()) {
      return plain; // not watched, which no form of the interpreter comes to
    }
    STable& table = thread.tables[thread.tableCount];
    std::copy_n(plain, kJumpTableSize, table.live.begin());
    table.plain = plain;
    table.stop = stop;
    ++thread.tableCount;
    return table.live.data();
  }

  void Stop(
    lua_State* const state
  )
  {
    SWatched& thread = ThisThread();
    const std::uint64_t call = thread.call.load(std::memory_order_relaxed);
    bool ends = false;
    {
      const std::lock_guard lock(thread.mutex);
      ends =
        thread.stopWanted.load(std::memory_order_acquire) && thread.stopCall.load(std::memory_order_relaxed) == call;
      // The first error leaves whoever catches it time to clean up. A second in the same call was caught inside a loop,
      // which would start the same again for ever: from then on every step fails until the whole call is over.
      if (!ends || call != thread.said) {
        thread.stopWanted.store(false, std::memory_order_relaxed);
        PointTables(thread, false);
      }
    }
    if (!ends) {
      return; // that call came back by itself in the meantime
    }
    if (call != thread.said) {
      thread.said = call;
      thread.stops.fetch_add(1, std::memory_order_relaxed);
      thread.strikes.store(
        std::min(thread.strikes.load(std::memory_order_relaxed) + 1u, kMostStrikes), std::memory_order_relaxed
      );
      thread.lastStop.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
      // Here too, because a script can catch the error and say nothing.
      scfa::Warnf(
        "An interface script did not come back and was stopped (ui_ScriptSeconds %g). It was at:%s",
        static_cast<double>(moho::ui_ScriptSeconds),
        Places(state).c_str()
      );
    }
    luaG_runerror(state, "stopped, because the script did not come back in time (an endless loop?)");
  }

  std::uint32_t Stops() noexcept
  {
    return detail::tThread != nullptr ? ThisThread().stops.load(std::memory_order_relaxed) : 0;
  }
} // namespace lua::script_watch
