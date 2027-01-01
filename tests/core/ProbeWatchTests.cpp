// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The debugging probes and memory watches (src/scfa/core/diagnostics/ProbeWatch.cpp, armed in the game by /w, /p,
// scfa_watch, scfa_probe and FADeepProbe requests from Lua): the spec parsers turn down what they can't arm, a watch on
// a variable reports the write to it, a probe (an int3 written into code) reports each call and arms its watch, and the
// crash report's section lists them. Windows only: watches use the debug registers, as in the game. A probe cannot be
// taken off again, so the probed functions here are called by their own test alone.

#if SCFA_PLATFORM_WINDOWS

#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/diagnostics/ProbeWatch.h"

#include <gtest/gtest.h>

#include <Windows.h>

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <future>
#include <latch>
#include <regex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace
{
  /**
   * Two values side by side in memory.
   */
  struct Neighbours
  {
    std::uint32_t watched; ///< What the watch covers and its report shows.
    std::uint32_t behind;  ///< Never 0, so that a report which reads on into it shows another value.
  };
  /**
   * Aligned to 8 bytes, so that a read which is too wide stays inside it.
   */
  alignas(8) volatile Neighbours gPair = {0, 7};

  std::string Hex(
    const std::uintptr_t value
  )
  {
    char text[32] = {};
    (void)std::snprintf(text, sizeof(text), "%llX", static_cast<unsigned long long>(value));
    return text;
  }

  std::string Section()
  {
    std::FILE* const sink = std::tmpfile();
    if (sink == nullptr) {
      return {};
    }
    scfa::diag::CrashSectionInfo info{};
    scfa::diag::WriteProbeWatchSection(sink, info);
    std::fflush(sink);
    std::rewind(sink);
    std::string text;
    char buffer[512];
    while (std::fgets(buffer, sizeof(buffer), sink) != nullptr) {
      text += buffer;
    }
    std::fclose(sink);
    return text;
  }

  std::string DiagLogText()
  {
    std::ifstream in(scfa::diag::DiagLogPath());
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
  }

  /**
   * What the log holds since <address> was last armed as the first watch; it keeps earlier tests' reports too.
   */
  std::string LogSinceArmed(
    const std::uintptr_t address
  )
  {
    const std::string section = Section();
    const std::size_t armed = section.rfind(Hex(address) + " armed (watch 0)");
    return (armed != std::string::npos) ? section.substr(armed) : std::string();
  }

  /**
   * The calling thread's debug registers as the system holds them, which only another thread can read.
   */
  CONTEXT DebugRegistersOfThisThread()
  {
    const HANDLE self = ::OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, ::GetCurrentThreadId());
    CONTEXT registers{};
    // All ones stay when the registers can't be read.
    registers.Dr7 = static_cast<decltype(registers.Dr7)>(-1);

    std::thread([&] { // nothing here may allocate while the thread is suspended: it may hold the heap's lock
      if (::SuspendThread(self) == static_cast<DWORD>(-1)) {
        return;
      }
      CONTEXT context{};
      context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
      if (::GetThreadContext(self, &context)) {
        registers = context;
      }
      (void)::ResumeThread(self);
    })
      .join();
    (void)::CloseHandle(self);
    return registers;
  }

  /**
   * The probed functions: not inlined, and unlike each other, so that the linker does not fold them into one.
   */
  __declspec(noinline) int Probed(
    const int value
  )
  {
    return value * 3 + 1;
  }

  volatile std::uint32_t* volatile gTaken = nullptr;

  __declspec(noinline) void __fastcall ProbedWithAPointer(
    volatile std::uint32_t* const at
  )
  {
    gTaken = at;
  }

  /**
   * The page the next write's report finds unreadable.
   */
  void* gPageToClose = nullptr;

  LONG CALLBACK ClosePageBeforeTheReport(
    EXCEPTION_POINTERS* const info
  )
  {
    if (info->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP) {
      DWORD before = 0;
      (void)::VirtualProtect(gPageToClose, 1, PAGE_NOACCESS, &before);
    }
    return EXCEPTION_CONTINUE_SEARCH;
  }

  /**
   * Whether a debug register of the thread is on; only another thread can read them.
   */
  bool AnyWatchIsOn(
    const DWORD watchedThread = ::GetCurrentThreadId()
  )
  {
    CONTEXT context{};
    context.ContextFlags = CONTEXT_DEBUG_REGISTERS;
    BOOL read = FALSE;
    std::thread([&] {
      const HANDLE thread = ::OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, watchedThread);
      if (thread != nullptr && ::SuspendThread(thread) != static_cast<DWORD>(-1)) {
        read = ::GetThreadContext(thread, &context);
        (void)::ResumeThread(thread);
      }
      (void)::CloseHandle(thread);
    }).join();
    EXPECT_NE(read, FALSE);
    return (context.Dr7 & 0xFF) != 0;
  }

  /**
   * A watch left on would stop whatever uses its memory after the test.
   */
  struct ProbeWatch : testing::Test
  {
    void TearDown() override
    {
      scfa::diag::ClearWatches();
      EXPECT_FALSE(AnyWatchIsOn());
    }
  };
} // namespace

TEST_F(
  ProbeWatch,
  SpecsItCannotArmAreTurnedDown
)
{
  EXPECT_FALSE(scfa::diag::ParseWatchSpec(nullptr));
  EXPECT_FALSE(scfa::diag::ParseWatchSpec(""));
  EXPECT_FALSE(scfa::diag::ParseProbeSpec(nullptr));
  EXPECT_FALSE(scfa::diag::ParseProbeSpec(""));
  EXPECT_FALSE(scfa::diag::ParseProbeSpec("0"));
  EXPECT_FALSE(scfa::diag::ParseProbeSpec(":ecx+474")); // an expression without an address
  EXPECT_FALSE(scfa::diag::ParseFadepProbeRequest(nullptr));
  EXPECT_FALSE(scfa::diag::ParseFadepProbeRequest("FADeepProbe nothing"));
  EXPECT_FALSE(scfa::diag::ParseFadepProbeRequest("something else"));
}

TEST_F(
  ProbeWatch,
  AWatchReportsTheWrite
)
{
  scfa::diag::InstallProbeWatchHandler();

  // The watch, armed the way a FADeepProbe request from Lua arms it, by an address inside the watched dword.
  const std::uintptr_t watched = reinterpret_cast<std::uintptr_t>(&gPair.watched);
  ASSERT_TRUE(scfa::diag::ParseFadepProbeRequest(("FADeepProbe watchaddr " + Hex(watched + 1)).c_str()));
  EXPECT_TRUE(AnyWatchIsOn());
  gPair.watched = 0x42;
  reinterpret_cast<volatile std::uint8_t*>(&gPair.watched)[3] = 1; // the last byte it covers
  gPair.behind = 8;                                                // not covered

  // The values are those of the watched dword alone: https://github.com/Draiget/scfa-re/issues/919
  const std::string section = Section();
  EXPECT_NE(section.find("watch " + Hex(watched) + ": 2 report(s)"), std::string::npos) << section;
  const std::string log = LogSinceArmed(watched);
  const std::string line = Hex(watched) + " written, next instruction [0-9A-F]+, ";
  EXPECT_TRUE(std::regex_search(log, std::regex(line + "value 42, report 1\n"))) << section;
  EXPECT_TRUE(std::regex_search(log, std::regex(line + "value 1000042, report 2\n"))) << section;
}

TEST_F(
  ProbeWatch,
  ClearingTakesTheWatchOffEveryThread
)
{
  std::promise<DWORD> started;
  std::promise<void> end;
  std::thread other([&] {
    started.set_value(::GetCurrentThreadId());
    end.get_future().wait();
  });
  const DWORD otherId = started.get_future().get();

  EXPECT_TRUE(scfa::diag::ParseWatchSpec(Hex(reinterpret_cast<std::uintptr_t>(&gPair.watched)).c_str()));
  EXPECT_TRUE(AnyWatchIsOn());
  EXPECT_TRUE(AnyWatchIsOn(otherId));
  scfa::diag::ClearWatches();
  EXPECT_FALSE(AnyWatchIsOn());
  EXPECT_FALSE(AnyWatchIsOn(otherId));

  end.set_value();
  other.join();
}

/**
 * Each of the four debug registers covers its own 4 bytes and nothing behind them.
 */
TEST_F(
  ProbeWatch,
  FourWatchesEachCoverTheirOwnBytes
)
{
  scfa::diag::InstallProbeWatchHandler();

  alignas(8) static volatile Neighbours pairs[4] = {};
  std::string spec;
  for (const volatile Neighbours& pair : pairs) {
    spec += (spec.empty() ? "" : ",") + Hex(reinterpret_cast<std::uintptr_t>(&pair.watched));
  }
  ASSERT_TRUE(scfa::diag::ParseWatchSpec(spec.c_str()));
  for (volatile Neighbours& pair : pairs) {
    reinterpret_cast<volatile std::uint8_t*>(&pair.watched)[3] = 1; // the last byte it covers
    pair.behind = 8;                                                // not covered
  }

  const std::string section = Section();
  for (const volatile Neighbours& pair : pairs) {
    const std::string address = Hex(reinterpret_cast<std::uintptr_t>(&pair.watched));
    EXPECT_NE(section.find("watch " + address + ": 1 report(s)"), std::string::npos) << section;
  }
}

/**
 * An offset from an address that is no multiple of 4: the start of the watch lies before that address.
 */
TEST_F(
  ProbeWatch,
  AWatchThatStartsBeforeItsBaseIsNamedByItsAddress
)
{
  scfa::diag::InstallProbeWatchHandler();

  const std::uintptr_t watched = reinterpret_cast<std::uintptr_t>(&gPair.watched);
  ASSERT_TRUE(scfa::diag::ParseWatchSpec((Hex(watched + 3) + "+0").c_str()));
  gPair.watched = 0x43;

  const std::string log = LogSinceArmed(watched);
  EXPECT_TRUE(
    std::regex_search(log, std::regex("\n" + Hex(watched) + " written, next instruction [0-9A-F]+, value 43, "))
  ) << log;
}

/**
 * Memory that goes away between the write and its report: the report says so, and the program goes on.
 */
TEST_F(
  ProbeWatch,
  AReportOnMemoryThatIsGoneDoesNotCrash
)
{
  scfa::diag::InstallProbeWatchHandler();

  gPageToClose = ::VirtualAlloc(nullptr, 1, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  ASSERT_NE(gPageToClose, nullptr);
  const std::uintptr_t watched = reinterpret_cast<std::uintptr_t>(gPageToClose);
  ASSERT_TRUE(scfa::diag::ParseWatchSpec(Hex(watched).c_str()));
  void* const first = ::AddVectoredExceptionHandler(1, &ClosePageBeforeTheReport);
  ASSERT_NE(first, nullptr);
  *static_cast<volatile std::uint32_t*>(gPageToClose) = 0x42;
  (void)::RemoveVectoredExceptionHandler(first);
  (void)::VirtualFree(gPageToClose, 0, MEM_RELEASE);

  const std::string log = LogSinceArmed(watched);
  EXPECT_TRUE(std::regex_search(log, std::regex(", value unavailable, report 1\n"))) << log;
}

TEST_F(
  ProbeWatch,
  ARefusedRequestLeavesTheWatchesAsTheyWere
)
{
  scfa::diag::InstallProbeWatchHandler();

  const std::uintptr_t watched = reinterpret_cast<std::uintptr_t>(&gPair.watched);
  ASSERT_TRUE(scfa::diag::ParseWatchSpec(Hex(watched).c_str()));
  for (const char* const spec : {"G", ",1000", "1000x", "1000,", "1000+", "1,2,3,4,5"}) {
    EXPECT_FALSE(scfa::diag::ParseWatchSpec(spec)) << spec;
    EXPECT_NE(Section().find("refused watches \"" + std::string(spec) + "\""), std::string::npos) << spec;
    EXPECT_NE(Section().find("watch " + Hex(watched) + ": 0 report(s)"), std::string::npos) << spec << Section();
    const CONTEXT registers = DebugRegistersOfThisThread();
    EXPECT_EQ(registers.Dr7 & 0xFF, 1U) << spec;
    EXPECT_EQ(registers.Dr0, watched) << spec;
  }
  gPair.watched = 0x44;
  EXPECT_NE(Section().find("watch " + Hex(watched) + ": 1 report(s)"), std::string::npos) << Section();
}

/**
 * A probe in a DLL's start code asks while its thread holds the loader's lock, and no new thread begins until then.
 */
TEST_F(
  ProbeWatch,
  ARequestUnderTheLoadersLockComesBack
)
{
  using Lock = LONG(NTAPI*)(ULONG flags, ULONG * disposition, ULONG_PTR * cookie);
  using Unlock = LONG(NTAPI*)(ULONG flags, ULONG_PTR cookie);
  const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
  const auto lock = reinterpret_cast<Lock>(::GetProcAddress(ntdll, "LdrLockLoaderLock"));
  const auto unlock = reinterpret_cast<Unlock>(::GetProcAddress(ntdll, "LdrUnlockLoaderLock"));
  ASSERT_NE(lock, nullptr);
  ASSERT_NE(unlock, nullptr);

  ULONG_PTR cookie = 0;
  ASSERT_GE(lock(0, nullptr, &cookie), 0);
  const bool armed = scfa::diag::ParseWatchSpec(Hex(reinterpret_cast<std::uintptr_t>(&gPair.watched)).c_str());
  ASSERT_GE(unlock(0, cookie), 0);

  ::Sleep(200); // a helper that begins only now must change nothing
  EXPECT_EQ(AnyWatchIsOn(), armed);
}

/**
 * Threads that write at once: each report gets a line of its own and is counted.
 */
TEST_F(
  ProbeWatch,
  ThreadsThatReportAtOnceLoseNothing
)
{
  scfa::diag::InstallProbeWatchHandler();

  constexpr int kThreads = 8; // the reports one watch gives
  constexpr int kRounds = 3;
  static volatile std::uint32_t targets[4] = {};
  std::string spec;
  for (const volatile std::uint32_t& target : targets) {
    spec += (spec.empty() ? "" : ",") + Hex(reinterpret_cast<std::uintptr_t>(&target));
  }

  for (int round = 0; round < kRounds; ++round) {
    std::ofstream(scfa::diag::DiagLogPath()).close(); // empty: it grows with every run
    // The threads first: a watch is set in the threads that there are. They block, as on a busy processor threads that
    // spin or yield keep the helper that sets the watches from beginning in time.
    std::latch begun(kThreads);
    std::latch go(1);
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
      threads.emplace_back([&begun, &go] {
        begun.count_down();
        go.wait();
        for (volatile std::uint32_t& target : targets) {
          target = 1;
        }
      });
    }
    begun.wait();
    const bool armed = scfa::diag::ParseWatchSpec(spec.c_str());
    go.count_down();
    for (std::thread& thread : threads) {
      thread.join();
    }
    ASSERT_TRUE(armed);

    const std::string log = LogSinceArmed(reinterpret_cast<std::uintptr_t>(&targets[0]));
    const std::string file = "\n" + DiagLogText();
    for (const volatile std::uint32_t& target : targets) {
      const std::string address = Hex(reinterpret_cast<std::uintptr_t>(&target));
      ASSERT_NE(log.find("watch " + address + ": 8 report(s)"), std::string::npos) << log;
      for (int report = 1; report <= kThreads; ++report) {
        // A whole line of its own, whatever the words between the address and the value are.
        const std::regex line("\n" + address + " [^\n]*, value 1, report " + std::to_string(report) + "\n");
        ASSERT_TRUE(std::regex_search(log, line)) << "round " << round << ", report " << report << "\n" << log;
        const std::regex inFile(
          "\n\\[WATCH\\] " + address + " [^\n]*, value 1, report " + std::to_string(report) + "\n"
        );
        ASSERT_TRUE(std::regex_search(file, inFile)) << "round " << round << ", report " << report << "\n" << file;
      }
    }
  }
}

TEST_F(
  ProbeWatch,
  AProbeReportsEachCallAndTheProgramGoesOn
)
{
  scfa::diag::InstallProbeWatchHandler();

  const std::uintptr_t site = reinterpret_cast<std::uintptr_t>(&Probed);
  int (*volatile call)(int) = &Probed;
  ASSERT_TRUE(scfa::diag::ParseProbeSpec(Hex(site).c_str()));
  EXPECT_EQ(call(2), 7);
  EXPECT_EQ(call(5), 16);

  const std::string section = Section();
  const std::size_t armed = section.rfind("probe " + Hex(site) + " armed");
  ASSERT_NE(armed, std::string::npos) << section;
  EXPECT_NE(section.find("probe " + Hex(site) + " hit 1\n", armed), std::string::npos) << section;
  EXPECT_NE(section.find("probe " + Hex(site) + " hit 2\n", armed), std::string::npos) << section;
}

/**
 * The watch a probe arms is on in the thread that hit the probe, after the handler has returned.
 */
TEST_F(
  ProbeWatch,
  AProbeArmsItsWatchInTheThreadThatHitIt
)
{
  scfa::diag::InstallProbeWatchHandler();

  static volatile std::uint32_t target = 0;
  const std::uintptr_t watched = reinterpret_cast<std::uintptr_t>(&target);
  void(__fastcall* volatile call)(volatile std::uint32_t*) = &ProbedWithAPointer;
#if SCFA_ARCH_X86
  const std::string expression = ":ecx"; // where __fastcall puts the first argument
#else
  const std::string expression = ":rcx";
#endif
  ASSERT_TRUE(
    scfa::diag::ParseProbeSpec((Hex(reinterpret_cast<std::uintptr_t>(&ProbedWithAPointer)) + expression).c_str())
  );
  call(&target);
  target = 0x5A;

  const std::string section = Section();
  const std::size_t armed = section.rfind(Hex(watched) + " armed by probe");
  ASSERT_NE(armed, std::string::npos) << section;
  const std::regex line("\n" + Hex(watched) + " written, next instruction [0-9A-F]+, value 5A, report 1\n");
  EXPECT_TRUE(std::regex_search(section.substr(armed), line)) << section;
}

/**
 * The game's own end-to-end check (/crashtest watch): arms a watch on a local and writes it.
 */
TEST_F(
  ProbeWatch,
  SelfTestRunsThroughTheWholeWatchPath
)
{
  scfa::diag::InstallProbeWatchHandler();
  const std::uintptr_t watched = reinterpret_cast<std::uintptr_t>(&gPair.watched);
  ASSERT_TRUE(scfa::diag::ParseWatchSpec(Hex(watched).c_str()));
  scfa::diag::ProbeWatchSelfTest();
  EXPECT_NE(Section().find("selftest: wrote, scratch=42"), std::string::npos) << Section();
  const CONTEXT registers = DebugRegistersOfThisThread();
  EXPECT_EQ(registers.Dr7 & 0xFF, 1U) << "not the earlier watch alone";
  EXPECT_EQ(registers.Dr0, watched) << "the watch on the self-test's local is still on";
  gPair.watched = 0x45;
  EXPECT_NE(Section().find("watch " + Hex(watched) + ": 1 report(s)"), std::string::npos) << Section();
}

#endif
