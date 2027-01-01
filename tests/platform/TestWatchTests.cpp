// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// tools/testwatch/TestWatch.cpp names a test that stands and leaves one that works alone. This program plays all parts:
// it starts the watcher, which starts it as `ctest`, which starts it as two tests.

#include "platform/PlatformDefines.h"

#include <chrono>
#include <cstdio>
#include <cstdint>
#include <mutex>
#include <regex>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#if SCFA_PLATFORM_WINDOWS
#include <windows.h>

#include <process.h>
#define popen _popen
#define pclose _pclose
#else
#include <csignal>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace
{
  std::string gSelf;

  constexpr int kStatusOfCtest = 8;

#if SCFA_PLATFORM_WINDOWS
  using Child = std::intptr_t;
#else
  using Child = pid_t;
#endif

  /**
   * Starts this program in another part, as ctest does: through scfa_test_end. Not std::system: on macOS the second
   * call waits for the first one's end.
   */
  Child Start(
    const char* const part
  )
  {
#if SCFA_PLATFORM_WINDOWS
    return ::_spawnl(_P_NOWAIT, SCFA_TEST_END, "\"" SCFA_TEST_END "\"", ("\"" + gSelf + "\"").c_str(), part, nullptr);
#else
    std::string own = part;
    std::string starter = SCFA_TEST_END;
    char* const words[] = {starter.data(), gSelf.data(), own.data(), nullptr};
    pid_t child = -1;
    return ::posix_spawn(&child, starter.c_str(), nullptr, nullptr, words, environ) == 0 ? child : -1;
#endif
  }

  void WaitFor(
    const Child child
  )
  {
    int status = 0;
#if SCFA_PLATFORM_WINDOWS
    (void)::_cwait(&status, child, 0);
#else
    (void)::waitpid(child, &status, 0);
#endif
  }

  void SayWho(
    const char* const part
  )
  {
#if SCFA_PLATFORM_WINDOWS
    std::printf("%s as %lu\n", part, ::GetCurrentProcessId());
#else
    std::printf("%s as %d\n", part, static_cast<int>(::getpid()));
#endif
    std::fflush(stdout);
  }

  /**
   * The mistake: it holds the lock that the thread it waits for needs. Not inlined, as the test looks for its name.
   */
  [[gnu::noinline]] void WaitForAThreadThatWaitsForUs()
  {
    std::mutex mutex;
    const std::lock_guard lock(mutex);
    std::thread([&mutex] {
      const std::lock_guard never(mutex);
    }).join();
  }

  void WorkFor(
    const std::chrono::steady_clock::duration time
  )
  {
    volatile unsigned long long number = 0;
    for (const auto begin = std::chrono::steady_clock::now(); std::chrono::steady_clock::now() - begin < time;) {
      number = number + 1;
    }
  }

  void End(
    const Child child
  )
  {
    if (child == 0 || child == -1) { // to kill() that is this program's whole group, or every program of this person
      return;
    }
#if SCFA_PLATFORM_WINDOWS
    ::TerminateProcess(reinterpret_cast<HANDLE>(child), 1);
#else
    (void)::kill(child, SIGKILL);
#endif
  }

  /**
   * The child with the number that it printed. On Windows a handle, so that no other program gets the number before it
   * is ended; macOS and Linux count through all their numbers first.
   */
  Child ByNumber(
    const unsigned long id
  )
  {
#if SCFA_PLATFORM_WINDOWS
    return reinterpret_cast<Child>(::OpenProcess(PROCESS_TERMINATE, FALSE, id));
#else
    return static_cast<Child>(id);
#endif
  }

  struct Round
  {
    std::string text; ///< all that the watcher and its programs printed
    unsigned long stands = 0;
    bool early = false; ///< the program that stands was named before its first line ran, as on a busy computer
    int status = -1;
  };

  Round Watch()
  {
    Round round;
#if SCFA_PLATFORM_WINDOWS
    const std::string command =
      std::string("\"\"") + SCFA_TEST_WATCH + "\" --look 500 \"" + gSelf + "\" --ctest 2>&1\"";
#else
    const std::string command = std::string("'") + SCFA_TEST_WATCH + "' --look 500 '" + gSelf + "' --ctest 2>&1";
#endif
    std::FILE* const pipe = popen(command.c_str(), "r");
    if (pipe == nullptr) {
      return round;
    }
    bool over = false; ///< the one that works has ended
    bool ended = false;
    Child stands = 0;
    char part[4096];
    while (std::fgets(part, sizeof(part), pipe) != nullptr) {
      const std::string line = part;
      round.text += line;
      std::smatch found;
      if (std::regex_search(line, found, std::regex(R"(stands as (\d+))"))) {
        round.stands = std::stoul(found[1]);
        stands = ByNumber(round.stands);
        round.early = round.text.contains("has done next to nothing");
      }
      over |= line.contains("the work is done");
      // It ends when it was named with its threads, so the watcher ended nothing itself. When it was not named while
      // the other one worked, it ends too: this test has to fail then and not to stand.
      const bool named = round.text.contains("has done next to nothing") && !round.early;
      if (!ended && (named ? line.contains("is left alone") : over)) {
        End(stands);
        ended = true; // its number may belong to another program from now on
      }
    }
#if SCFA_PLATFORM_WINDOWS
    if (stands != 0) {
      ::CloseHandle(reinterpret_cast<HANDLE>(stands));
    }
#endif
    round.status = pclose(pipe);
#if !SCFA_PLATFORM_WINDOWS
    round.status = WIFEXITED(round.status) ? WEXITSTATUS(round.status) : -1;
#endif
    return round;
  }

  TEST(
    TestWatch,
    NamesTheOneThatStandsAndNotTheOneThatWorks
  )
  {
    Round round = Watch();
    for (int again = 0; again < 9 && round.early; ++again) {
      round = Watch();
    }
    const std::string& text = round.text;
    EXPECT_FALSE(round.early) << text;
    EXPECT_EQ(round.status, kStatusOfCtest) << "the watcher has to end as ctest did\n" << text;
    EXPECT_TRUE(text.contains(", process " + std::to_string(round.stands) + ", ")) << text;
    std::smatch worker;
    ASSERT_TRUE(std::regex_search(text, worker, std::regex(R"(works as (\d+))"))) << text;
    EXPECT_FALSE(text.contains(", process " + worker[1].str() + ", ")) << "the one that works was stopped\n" << text;
    EXPECT_FALSE(text.contains("(process " + worker[1].str() + ") has done next to nothing")) << text;
    EXPECT_TRUE(text.contains("(process " + std::to_string(round.stands) + ") has done next to nothing"))
      << "the program that starts the test was named in its place\n"
      << text;
    // Linux has names only with a debugger, which not every computer has.
#if SCFA_PLATFORM_WINDOWS || SCFA_PLATFORM_MACOS // where the stacks have names without a debugger
    EXPECT_TRUE(text.contains("WaitForAThreadThatWaitsForUs")) << text;
#else
    EXPECT_TRUE(text.contains("waits for another thread")) << text;
#endif
  }
} // namespace

int main(
  int count,
  char** arguments
)
{
  gSelf = arguments[0];
  const std::string part = count > 1 ? arguments[1] : "";
  if (part == "--ctest") {
    const Child stands = Start("--stands");
    const Child works = Start("--works");
    if (stands == -1 || works == -1) {
      End(stands);
      End(works);
      return 1;
    }
    WaitFor(works);
    std::printf("the work is done\n");
    std::fflush(stdout);
    WaitFor(stands);
    return kStatusOfCtest;
  }
  if (part == "--stands") {
    SayWho("stands");
    WaitForAThreadThatWaitsForUs();
    return 0;
  }
  if (part == "--works") {
    SayWho("works");
    WorkFor(std::chrono::seconds(5));
    return 0;
  }
  ::testing::InitGoogleTest(&count, arguments);
  return RUN_ALL_TESTS();
}
