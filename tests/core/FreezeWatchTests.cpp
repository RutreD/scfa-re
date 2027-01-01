// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// When a window that draws no frame counts as frozen (FreezeWatch.h), and on Windows the report about it: the stack of
// a thread that waits for ever and of one that never stops, written while both go on.

#include "platform/PlatformDefines.h"

#include <atomic>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <gtest/gtest.h>

#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/diagnostics/FreezeWatch.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#endif

namespace
{
  using scfa::diag::FreezeJudge;
  using Verdict = FreezeJudge::Verdict;

  struct Window
  {
    FreezeJudge judge;
    std::uint64_t frames = 1;
    bool inMatch = true;
    bool answers = false;
    int limit = 3;
    int asked = 0;

    Verdict Look()
    {
      return judge.Look(frames, inMatch, limit, [this] {
        ++asked;
        return answers;
      });
    }

    /**
     * The last of `times` looks.
     */
    Verdict LookTimes(
      const int times
    )
    {
      Verdict last = Verdict::Fine;
      for (int i = 0; i < times; ++i) {
        last = Look();
      }
      return last;
    }
  };

  TEST(
    FreezeWatch,
    ReportsOnceAtTheLimitAndSaysWhenItEnds
  )
  {
    Window window;
    EXPECT_EQ(window.Look(), Verdict::Fine);
    EXPECT_EQ(window.LookTimes(window.limit - 1), Verdict::Fine);
    EXPECT_EQ(window.asked, 0);
    EXPECT_EQ(window.Look(), Verdict::Frozen);
    for (int i = 0; i < 10; ++i) {
      EXPECT_EQ(window.Look(), Verdict::Fine);
    }
    ++window.frames;
    EXPECT_EQ(window.Look(), Verdict::Recovered);
    ++window.frames;
    EXPECT_EQ(window.Look(), Verdict::Fine);
  }

  TEST(
    FreezeWatch,
    AWindowThatAnswersIsNotFrozen
  )
  {
    Window window;
    window.answers = true;
    for (int i = 0; i < 100; ++i) {
      EXPECT_EQ(window.Look(), Verdict::Fine);
    }
    window.answers = false;
    EXPECT_EQ(window.Look(), Verdict::Frozen);
  }

  TEST(
    FreezeWatch,
    OnlyAMatchIsWatched
  )
  {
    Window window;
    window.inMatch = false;
    for (int i = 0; i < 100; ++i) {
      EXPECT_EQ(window.Look(), Verdict::Fine);
    }
    window.inMatch = true;
    EXPECT_EQ(window.LookTimes(window.limit - 1), Verdict::Fine);
    EXPECT_EQ(window.Look(), Verdict::Frozen);
  }

  TEST(
    FreezeWatch,
    ZeroSecondsTurnItOff
  )
  {
    Window window;
    window.limit = 0;
    for (int i = 0; i < 100; ++i) {
      EXPECT_EQ(window.Look(), Verdict::Fine);
    }
    EXPECT_EQ(window.asked, 0);
  }

  TEST(
    FreezeWatch,
    ARunGetsAFewReportsAtMost
  )
  {
    Window window;
    int reports = 0;
    for (int freeze = 0; freeze < 10; ++freeze) {
      ++window.frames;
      for (int look = 0; look < window.limit * 2; ++look) {
        reports += window.Look() == Verdict::Frozen ? 1 : 0;
      }
    }
    EXPECT_EQ(reports, FreezeJudge::kMaxReports);
  }

#if SCFA_PLATFORM_WINDOWS
  std::string ReadWhole(
    const char* const path
  )
  {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  }

  /**
   * The processor time beside the `nth` stack of a thread, -1 without one.
   */
  double ProcessorTime(
    const std::string& text,
    const std::string& tag,
    const int nth
  )
  {
    const std::string start = tag + " processor time ";
    std::size_t at = text.find(start);
    for (int i = 1; i < nth && at != std::string::npos; ++i) {
      at = text.find(start, at + 1);
    }
    return at == std::string::npos ? -1.0 : std::stod(text.substr(at + start.size()));
  }

  TEST(
    FreezeWatch,
    TheReportTellsALoopFromAWait
  )
  {
    std::atomic<bool> stop{false};
    std::atomic<DWORD> waitingId{0};
    std::atomic<DWORD> loopingId{0};
    const HANDLE release = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread waiting([&] {
      waitingId = ::GetCurrentThreadId();
      (void)::WaitForSingleObject(release, INFINITE);
    });
    std::thread looping([&] {
      loopingId = ::GetCurrentThreadId();
      while (!stop) {}
    });
    while (waitingId == 0 || loopingId == 0) {
      ::Sleep(1);
    }

    char path[MAX_PATH * 2] = {};
    const bool begun = scfa::diag::BeginFreezeReport(path, sizeof(path), 10);
    if (begun) {
      scfa::diag::AddFreezeStacks(path, waitingId, scfa::diag::FreezeLook::First);
      ::Sleep(500);
      scfa::diag::AddFreezeStacks(path, waitingId, scfa::diag::FreezeLook::Second);
      scfa::diag::AddFreezeModules(path);
      scfa::diag::EndFreezeReport(path, 12);
    }
    stop = true;
    (void)::SetEvent(release);
    waiting.join();
    looping.join();
    (void)::CloseHandle(release);

    ASSERT_TRUE(begun);
    const std::string text = ReadWhole(path);
    (void)::DeleteFileA(path);
    const std::string window = "[window] tid=" + std::to_string(waitingId);
    const std::string loop = "[thread] tid=" + std::to_string(loopingId);
    ASSERT_NE(text.find("--- Threads, first look, without function names ---"), std::string::npos) << text;
    ASSERT_NE(text.find("--- Threads, 2 s later ---"), std::string::npos) << text;
    // The window's thread comes first, and it isn't listed again among the others.
    EXPECT_LT(text.find(window), text.find("[thread] tid="));
    EXPECT_EQ(text.find("[thread] tid=" + std::to_string(waitingId) + " "), std::string::npos);
    // Both looks walk the same stack: the waiting thread's call into Windows.
    const std::size_t first = text.find("[window]   #00 ");
    const std::size_t second = text.find("[window]   #00 ", first + 1);
    ASSERT_NE(second, std::string::npos) << text;
    const std::string where = text.substr(first, text.find_first_of("\r\n", first) - first);
    EXPECT_NE(where.find(".dll+0x"), std::string::npos) << where;
    EXPECT_EQ(text.compare(second, where.size(), where), 0) << text.substr(second, 200);
    EXPECT_GE(ProcessorTime(text, window, 1), 0.0);
    EXPECT_NEAR(ProcessorTime(text, window, 2), ProcessorTime(text, window, 1), 0.05);
    EXPECT_GT(ProcessorTime(text, loop, 2), ProcessorTime(text, loop, 1) + 0.05);
    EXPECT_LT(text.find("--- Threads, 2 s later ---"), text.find("--- Modules ---"));
    EXPECT_NE(text.find("responded again after about 12 s"), std::string::npos);
  }

  TEST(
    FreezeWatch,
    TheFirstLookNeedsNoLockThatAFrozenThreadMayHold
  )
  {
    using LockLoader = LONG(NTAPI*)(ULONG flags, ULONG * state, ULONG_PTR * cookie);
    using UnlockLoader = LONG(NTAPI*)(ULONG flags, ULONG_PTR cookie);
    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    const auto lock = reinterpret_cast<LockLoader>(::GetProcAddress(ntdll, "LdrLockLoaderLock"));
    const auto unlock = reinterpret_cast<UnlockLoader>(::GetProcAddress(ntdll, "LdrUnlockLoaderLock"));
    if (lock == nullptr || unlock == nullptr) {
      GTEST_SKIP() << "this Windows doesn't hand out the lock";
    }
    std::atomic<DWORD> frozenId{0};
    std::atomic<bool> writtenInTime{false};
    const HANDLE written = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread frozen([&] {
      ULONG_PTR cookie = 0;
      (void)lock(0, nullptr, &cookie);
      frozenId = ::GetCurrentThreadId();
      writtenInTime = ::WaitForSingleObject(written, 20000) == WAIT_OBJECT_0;
      (void)unlock(0, cookie);
    });
    while (frozenId == 0) {
      ::Sleep(1);
    }

    char path[MAX_PATH * 2] = {};
    const bool begun = scfa::diag::BeginFreezeReport(path, sizeof(path), 10);
    if (begun) {
      scfa::diag::AddFreezeStacks(path, frozenId, scfa::diag::FreezeLook::First);
    }
    (void)::SetEvent(written);
    frozen.join();
    (void)::CloseHandle(written);

    ASSERT_TRUE(begun);
    const std::string text = ReadWhole(path);
    (void)::DeleteFileA(path);
    EXPECT_TRUE(writtenInTime) << "the report waited for the loader lock";
    EXPECT_NE(text.find("[window]   #01 "), std::string::npos) << text;
  }
#endif
} // namespace
