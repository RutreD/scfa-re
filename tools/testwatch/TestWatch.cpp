// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * Runs `ctest` and says which tests stand, and where.
 *
 *     scfa_test_watch [--look <milliseconds>] <program> [<argument>...]
 *
 * A test whose threads wait for each other never ends, and ctest says nothing about it: the output just stops. This
 * program starts ctest and looks at the tests that run. It names each one that used next to no processor time between
 * two looks, with the stack of each of its threads. When no test has begun or ended since the last look, it lists those
 * that run, the longest first.
 *
 * It ends nothing and changes no result: a test that did nothing may wait for a network or a clock, and go on. So there
 * is no limit of time here; a person decides. Its exit status is that of ctest.
 *
 * Reading a stack stops a program for a moment. That is why only a test that stands is asked, and only once.
 */

#include "platform/PlatformDefines.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <thread>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#include "StartRest.h"

#include <tlhelp32.h>
#else
#include <condition_variable>
#include <csignal>
#include <mutex>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if SCFA_PLATFORM_MACOS // sysctl and libproc; Linux has /proc
#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>
#else
#include <filesystem>
#include <fstream>
#include <sstream>

#include <sys/syscall.h>
#endif
extern char** environ;
#endif

namespace
{
  /**
   * The time between two looks. It decides only how soon a test is named; --look is for the tests of this program.
   */
  std::chrono::milliseconds gBetweenLooks{20'000};

  using Id = std::uint64_t;

  struct Program
  {
    Id parent = 0;
    std::uint64_t begun = 0;         ///< tells it from a later program that gets its number
    std::uint64_t processorTime = 0; ///< in nanoseconds
    std::uint64_t threadsTime = 0;   ///< Linux: that of the threads that live, more exactly
    bool known = false;              ///< whether the system told the processor time
    std::string name;
  };

  using Programs = std::map<Id, Program>;

  /**
   * All that a program prints, and "" when it does not start.
   */
#if SCFA_PLATFORM_WINDOWS
  std::string OutputOf(
    const std::wstring& command
  )
#else
  std::string OutputOf(
    const std::string& command
  )
#endif
  {
#if SCFA_PLATFORM_WINDOWS
    std::FILE* const pipe = _wpopen(command.c_str(), L"r");
#else
    std::FILE* const pipe = popen(command.c_str(), "r");
#endif
    std::string text;
    if (pipe == nullptr) {
      return text;
    }
    char part[4096];
    while (const std::size_t size = std::fread(part, 1, sizeof(part), pipe)) {
      text.append(part, size);
    }
#if SCFA_PLATFORM_WINDOWS
    (void)_pclose(pipe);
#else
    (void)pclose(pipe);
#endif
    return text;
  }

#if SCFA_PLATFORM_WINDOWS
  Programs Running()
  {
    Programs programs;
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) {
      return programs;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(all, &entry); more; more = Process32NextW(all, &entry)) {
      Program& program = programs[entry.th32ProcessID];
      program.parent = entry.th32ParentProcessID;
      for (const wchar_t* letter = entry.szExeFile; *letter != 0; ++letter) {
        program.name += *letter < 128 ? static_cast<char>(*letter) : '?';
      }
      if (const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID)) {
        FILETIME made{};
        FILETIME ended{};
        FILETIME kernel{};
        FILETIME user{};
        if (GetProcessTimes(process, &made, &ended, &kernel, &user)) {
          const auto time = [](const FILETIME& value) {
            return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32 | value.dwLowDateTime) * 100;
          };
          program.begun = time(made);
          program.processorTime = time(kernel) + time(user);
          program.known = true;
        }
        CloseHandle(process);
      }
    }
    CloseHandle(all);
    return programs;
  }

  /**
   * Built beside this program from scripts/stackdump.cpp.
   */
  std::string Stacks(
    const Id id,
    const std::uint64_t begun
  )
  {
    std::wstring path(32'768, L'\0'); // the longest that Windows has
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    path = path.substr(0, path.find_last_of(L'\\') + 1) + L"scfa_stackdump.exe";
    return OutputOf(L"\"\"" + path + L"\" " + std::to_wstring(id) + L" . " + std::to_wstring(begun / 100) + L" 2>&1\"");
  }
#elif SCFA_PLATFORM_MACOS // sysctl and libproc; Linux has /proc
  Programs Running()
  {
    Programs programs;
    int query[] = {CTL_KERN, KERN_PROC, KERN_PROC_UID, static_cast<int>(getuid())};
    std::size_t size = 0;
    if (sysctl(query, 4, nullptr, &size, nullptr, 0) != 0) {
      return programs;
    }
    std::vector<kinfo_proc> all(size / sizeof(kinfo_proc) + 64); // others may start meanwhile
    size = all.size() * sizeof(kinfo_proc);
    if (sysctl(query, 4, all.data(), &size, nullptr, 0) != 0) {
      return programs;
    }
    all.resize(size / sizeof(kinfo_proc));
    mach_timebase_info_data_t base{};
    mach_timebase_info(&base);
    for (const kinfo_proc& one : all) {
      const pid_t id = one.kp_proc.p_pid;
      rusage_info_v2 use{};
      if (proc_pid_rusage(id, RUSAGE_INFO_V2, reinterpret_cast<rusage_info_t*>(&use)) != 0) {
        continue; // it has ended
      }
      char path[PROC_PIDPATHINFO_MAXSIZE]{};
      (void)proc_pidpath(id, path, sizeof(path));
      const std::string file = path;
      programs[static_cast<Id>(id)] = {
        static_cast<Id>(one.kp_eproc.e_ppid),
        static_cast<std::uint64_t>(one.kp_proc.p_starttime.tv_sec) * 1'000'000 +
          static_cast<std::uint64_t>(one.kp_proc.p_starttime.tv_usec),
        (use.ri_user_time + use.ri_system_time) * base.numer / base.denom,
        0,
        true,
        file.substr(file.find_last_of('/') + 1)
      };
    }
    return programs;
  }

  std::string Stacks(
    const Id id,
    const std::uint64_t /*begun*/
  )
  {
    const std::string text =
      OutputOf("/usr/bin/sample " + std::to_string(id) + " 1 1000 -mayDie -file /dev/stdout 2>&1");
    const std::size_t begin = text.find("Call graph:");
    return begin == std::string::npos ? text : text.substr(begin, text.find("Total number in stack", begin) - begin);
  }
#else
  /**
   * What is in the folder. A process that ends meanwhile takes it away, which is no error.
   */
  std::vector<std::filesystem::path> In(
    const std::filesystem::path& folder
  )
  {
    std::vector<std::filesystem::path> paths;
    std::error_code error;
    for (std::filesystem::directory_iterator at(folder, error), end; !error && at != end; at.increment(error)) {
      paths.push_back(at->path());
    }
    return paths;
  }

  std::string FirstLine(
    const std::filesystem::path& file
  )
  {
    std::ifstream in(file);
    std::string line;
    std::getline(in, line);
    return line;
  }

  Programs Running()
  {
    Programs programs;
    for (const auto& entry : In("/proc")) {
      const std::string id = entry.filename();
      if (id.find_first_not_of("0123456789") != std::string::npos) {
        continue;
      }
      // proc_pid_stat(5): the name stands in parentheses and may have any character in it.
      const std::string stat = FirstLine(entry / "stat");
      const std::size_t begin = stat.find('(');
      const std::size_t end = stat.rfind(')');
      if (begin == std::string::npos || end == std::string::npos) {
        continue; // it has ended
      }
      Program program;
      program.name = stat.substr(begin + 1, end - begin - 1);
      std::istringstream rest(stat.substr(end + 1));
      std::string state;
      rest >> state >> program.parent;
      std::uint64_t ticks = 0;
      for (int field = 5; field <= 22; ++field) {
        std::uint64_t value = 0;
        rest >> value;
        ticks +=
          field == 14 || field == 15 ? value : 0; // in the program and in the system, threads that ended included
        program.begun = value;                    // the 22nd
      }
      program.processorTime = ticks * 1'000'000'000 / static_cast<std::uint64_t>(sysconf(_SC_CLK_TCK));
      // A tick is long. /proc/<pid>/task/<tid>/schedstat has nanoseconds, of the threads that live.
      for (const auto& thread : In(entry / "task")) {
        std::istringstream use(FirstLine(thread / "schedstat"));
        std::uint64_t time = 0;
        program.known = static_cast<bool>(use >> time);
        program.threadsTime += time;
        if (!program.known) {
          break;
        }
      }
      programs[std::stoull(id)] = program;
    }
    return programs;
  }

  /**
   * Where a thread is in the kernel: proc_pid_syscall(5).
   */
  std::string PlaceOf(
    const std::filesystem::path& thread
  )
  {
    std::istringstream line(FirstLine(thread / "syscall"));
    std::string call;
    line >> call;
    if (call.empty()) {
      return "not readable";
    }
    if (call == "running") {
      return "runs";
    }
    return call == std::to_string(SYS_futex) ? "waits for another thread" : "in system call " + call;
  }

  std::string Stacks(
    const Id id,
    const std::uint64_t /*begun*/
  )
  {
    std::string text;
    for (const auto& thread : In("/proc/" + std::to_string(id) + "/task")) {
      text +=
        "thread " + thread.filename().string() + " (" + FirstLine(thread / "comm") + "): " + PlaceOf(thread) + '\n';
    }
    const std::string command = "lldb --batch -p " + std::to_string(id) + " -o 'thread backtrace all' 2>&1";
    const std::string stacks = OutputOf(command);
    const std::size_t begin =
      stacks.find("(lldb) thread backtrace"); // before it stand the places where it stopped them
    return text + (begin == std::string::npos ? stacks : stacks.substr(begin));
  }
#endif

  /**
   * `id` and every program below it.
   */
  std::set<Id> Tree(
    const Programs& programs,
    const Id id
  )
  {
    std::set<Id> tree{id};
    for (std::size_t before = 0; before != tree.size();) {
      before = tree.size();
      for (const auto& [other, program] : programs) {
        if (tree.contains(program.parent)) {
          tree.insert(other);
        }
      }
    }
    return tree;
  }

  class Watch
  {
  public:
    explicit Watch(
      const Id ctest
    )
      : mCtest(ctest)
    {}

    /**
     * Compares the tests that run with those of the last look, and names those that stand.
     */
    void Look()
    {
      const auto time = std::chrono::steady_clock::now();
      const Programs programs = Running();
      mBetween = time - std::exchange(mLooked, time);
      std::map<Id, Test> tests;
      bool same = true;
      for (const auto& [id, program] : programs) {
        if (!IsTest(programs, program)) {
          continue;
        }
        Test test;
        for (const Id part : Tree(programs, id)) {
          test.parts.emplace(part, programs.at(part));
        }
        // The system gives a number again, so the beginning has to be the same too.
        const auto last = mTests.find(id);
        if (last != mTests.end() && last->second.parts.at(id).begun == program.begun) {
          test.looks = last->second.looks + 1;
          test.named = last->second.named;
          const bool known = std::ranges::all_of(test.parts, [](const auto& part) {
            return part.second.known;
          });
          if (!test.named && known && Stand(test.parts, last->second.parts)) {
            test.named = true;
            Name(id, test.parts);
          }
        } else {
          same = false;
        }
        tests.emplace(id, std::move(test));
      }
      same &= tests.size() == mTests.size();
      mTests = std::move(tests);
      mListed &= same;
      if (same && !mListed && !mTests.empty()) {
        mListed = true;
        List();
      }
    }

  private:
    /**
     * ctest starts a GoogleTest program through scfa_test_end (TestEnd.cpp), which only waits for it.
     */
    [[nodiscard]] bool IsTest(
      const Programs& programs,
      const Program& program
    ) const
    {
      const auto starts = [](const Program& one) {
        return one.name == "scfa_test_end" || one.name == "scfa_test_end.exe";
      };
      if (program.parent == mCtest) {
        return !starts(program);
      }
      const auto parent = programs.find(program.parent);
      return parent != programs.end() && parent->second.parent == mCtest && starts(parent->second);
    }

    struct Test
    {
      Programs parts; ///< the test and every process below it
      int looks = 0;  ///< how many found it before
      bool named = false;
    };

    /**
     * Whether these are the programs of the last look and each used less than a thousandth of a processor since. Not
     * "none": under ThreadSanitizer each program has a thread more, which wakes ten times a second and uses 0.03 %.
     */
    [[nodiscard]] bool Stand(
      const Programs& now,
      const Programs& before
    ) const
    {
      return now.size() == before.size() && std::ranges::all_of(now, [&](const auto& one) {
        const auto& [id, program] = one;
        const auto last = before.find(id);
        if (last == before.end() || last->second.begun != program.begun || last->second.name != program.name) {
          return false;
        }
        // The time of a thread that ended is gone from the more exact number.
        const std::uint64_t used = std::max(
          program.processorTime - last->second.processorTime,
          program.threadsTime > last->second.threadsTime ? program.threadsTime - last->second.threadsTime : 0
        );
        return used < static_cast<std::uint64_t>(mBetween.count()) / 1000;
      });
    }

    static std::string Seconds()
    {
      return std::to_string(gBetweenLooks.count() / 1000) + " seconds";
    }

    /**
     * Lists the tests that run.
     */
    void List() const
    {
      std::vector<Id> running;
      for (const auto& [id, test] : mTests) {
        running.push_back(id);
      }
      std::ranges::stable_sort(running, std::ranges::greater{}, [&](const Id id) {
        return mTests.at(id).looks;
      });
      std::string text = "\n==== No test has begun or ended for " + Seconds() + ". These run, the longest first:";
      for (const Id id : running) {
        std::uint64_t time = 0;
        bool known = true;
        for (const auto& [part, program] : mTests.at(id).parts) {
          time += program.processorTime;
          known &= program.known;
        }
        text += "\n  " + mTests.at(id).parts.at(id).name + " (process " + std::to_string(id) + "), " +
          (known ? std::to_string(time / 1'000'000'000) + " s of processor time" : "its processor time is not known");
      }
      Say(text + '\n');
    }

    static void Say(
      const std::string& text
    )
    {
      std::fwrite(text.data(), 1, text.size(), stdout);
      std::fflush(stdout);
    }

    /**
     * Reads the stacks on a thread of its own: a debugger can itself wait for a program that the system holds.
     */
    static void Name(
      const Id id,
      const Programs& parts
    )
    {
      Say(
        "\n==== " + parts.at(id).name + " (process " + std::to_string(id) + ") has done next to nothing for " +
        Seconds() + ". It may wait for something that comes, or stand for ever. Its threads follow.\n"
      );
      std::thread([id, parts] {
        std::string text;
        for (const auto& [part, program] : parts) {
          const Programs now = Running();
          if (const auto same = now.find(part); same == now.end() || same->second.begun != program.begun) {
            continue; // it has ended, and another program may have its number
          }
          text += "\n-- " + program.name + ", process " + std::to_string(part) + ", " +
            std::to_string(program.processorTime / 1'000'000) + " ms of processor time\n" + Stacks(part, program.begun);
        }
        Say(text + "\n==== Process " + std::to_string(id) + " is left alone, and the other tests go on.\n");
      }).detach();
    }

    Id mCtest;
    std::map<Id, Test> mTests; ///< of the last look
    bool mListed = false;      ///< the same tests as now
    std::chrono::steady_clock::time_point mLooked = std::chrono::steady_clock::now();
    std::chrono::nanoseconds mBetween{}; ///< the last two looks: more than was asked for on a busy computer
  };

#if SCFA_PLATFORM_WINDOWS
  int Run(
    const int skipped
  )
  {
    PROCESS_INFORMATION child{};
    if (!scfa::testwatch::StartRest(skipped, "scfa_test_watch", child)) {
      return 127;
    }
    Watch watch(child.dwProcessId);
    const auto between = static_cast<DWORD>(gBetweenLooks.count());
    while (WaitForSingleObject(child.hProcess, between) == WAIT_TIMEOUT) {
      watch.Look();
    }
    DWORD status = 1;
    (void)GetExitCodeProcess(child.hProcess, &status);
    CloseHandle(child.hProcess);
    return static_cast<int>(status);
  }
#else
  int Run(
    char** const command
  )
  {
    pid_t child = 0;
    if (const int error = posix_spawnp(&child, command[0], nullptr, nullptr, command, environ); error != 0) {
      std::fprintf(stderr, "scfa_test_watch: %s does not start: %s\n", command[0], std::strerror(error));
      return 127;
    }
    (void)std::signal(SIGINT, SIG_IGN); // Ctrl+C is for ctest, which ends its tests

    std::mutex mutex;
    std::condition_variable changed;
    bool ended = false;
    int status = 0;
    std::thread waiter([&] {
      while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
      const std::lock_guard lock(mutex);
      ended = true;
      changed.notify_one();
    });
    Watch watch(static_cast<Id>(child));
    for (std::unique_lock lock(mutex); !changed.wait_for(lock, gBetweenLooks, [&] {
      return ended;
    });) {
      lock.unlock();
      watch.Look();
      lock.lock();
    }
    waiter.join();
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  }
#endif
} // namespace

int main(
  const int count,
  char** const arguments
)
{
  int first = 1;
  if (count > 2 && std::strcmp(arguments[1], "--look") == 0) {
    gBetweenLooks = std::chrono::milliseconds(std::strtol(arguments[2], nullptr, 10));
    first = 3;
  }
  if (first >= count || gBetweenLooks.count() <= 0) {
    std::fprintf(stderr, "scfa_test_watch [--look <milliseconds>] <program> [<argument>...]\n");
    return 2;
  }
#if SCFA_PLATFORM_WINDOWS
  const int status = Run(first);
#else
  const int status = Run(arguments + first);
#endif
  // Not `return` and no flush: a thread may still read a stack or print one, and ctest is what the person waits for.
  std::_Exit(status);
}
