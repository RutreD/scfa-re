// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The crash report writer without a crash: Windows (src/scfa/core/diagnostics/CrashReport.cpp) writes a report from
// a made-up access violation beside this test program (<exe dir>\scfa_crash_<time>.txt, mirrored to
// scfa_crash_latest.txt), with one registered section before the thread stacks and one after, then the minidump;
// POSIX (scfa/core/diagnostics/posix/DiagnosticsPosix.cpp) writes its text report. On both, that fatal report comes
// from another thread while a failed assertion's report is being written: it waits for it, and the assertion's
// report keeps a name of its own (scfa_crash_<time>_assert.txt), as the game goes on after one. A second crash, while
// the fatal report is being written, waits for its end too. Once a fatal report is written the writer refuses every
// later one for the rest of the process, so everything is one test.
//
// POSIX also crashes for real, in a process of its own for each case: what is on the disk afterwards, and who gets the
// signal after the engine.

#include "platform/PlatformDefines.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <print>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <gtest/gtest.h>

#include "CommitLimit.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/BackgroundLogFile.h"
#include "scfa/core/utils/Global.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#include <dbghelp.h>
#else
#include <csignal>
#include <cstdlib>
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/posix/KeptSignalHandlers.h"
#include "platform/posix/SystemPosix.h"
#endif

// Counts what a thread takes from glibc's heap: the program's own malloc is the one the C library calls too. The
// sanitizers bring a malloc of theirs, and ThreadSanitizer reports by itself what a signal handler may not call.
#if SCFA_PLATFORM_LINUX && defined(__GLIBC__) && !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define CORE_TESTS_COUNT_HEAP 1

namespace
{
  constinit thread_local bool tCountHeap = false;
  constinit thread_local int tHeapCalls = 0;
} // namespace

extern "C" {
void* __libc_malloc(std::size_t size) noexcept;
void* __libc_calloc(std::size_t count, std::size_t size) noexcept;
void* __libc_realloc(void* block, std::size_t size) noexcept;
void __libc_free(void* block) noexcept;

void* malloc(
  const std::size_t size
) noexcept
{
  tHeapCalls += tCountHeap ? 1 : 0;
  return __libc_malloc(size);
}

void* calloc(
  const std::size_t count,
  const std::size_t size
) noexcept
{
  tHeapCalls += tCountHeap ? 1 : 0;
  return __libc_calloc(count, size);
}

void* realloc(
  void* const block,
  const std::size_t size
) noexcept
{
  tHeapCalls += tCountHeap ? 1 : 0;
  return __libc_realloc(block, size);
}

void free(
  void* const block
) noexcept
{
  tHeapCalls += tCountHeap && block != nullptr ? 1 : 0;
  __libc_free(block);
}
}
#else
#define CORE_TESTS_COUNT_HEAP 0
#endif

namespace
{
  /**
   * What the die handler saw, from both threads: a report is written for every assertion that fails while none is
   * being written.
   */
  struct DieHandlerLog
  {
    std::atomic<int> calls = 0;
    std::atomic<int> written = 0;
    std::atomic<int> nestedWritten = 0; // assertions inside a report being written whose report was written

    void Reset()
    {
      calls = 0;
      written = 0;
      nestedWritten = 0;
    }
  };
  DieHandlerLog gDieLog{};
  thread_local bool tInSection = false;

  /**
   * The fatal report the asserting section starts on another thread, and its result (read after the join).
   */
  const scfa::diag::CrashReportContext* gFatalCrash = nullptr;
  std::thread gFatalThread;
  bool gFatalWritten = false;
  std::string gFatalReportPath;
  std::string gAssertReportPath; // seen inside the assertion's report, while it holds the writer

  /**
   * The crash that section starts on a third thread while the fatal report is being written, and how long that report
   * was when the crash had its answer: the process ends then.
   */
  std::thread gSecondCrash;
  std::uintmax_t gReportAtSecondCrash = 0;

  /**
   * The game's die handler, minus the dialog: the report for the message.
   */
  void WriteReportForDie(
    const char* const message
  )
  {
    ++gDieLog.calls;
    scfa::diag::CrashReportContext context{};
    context.reason = message;
    if (scfa::diag::WriteCrashReport(context)) {
      ++gDieLog.written;
      if (tInSection) {
        ++gDieLog.nestedWritten;
      }
    }
  }

  std::uintmax_t ReportSize()
  {
    std::error_code ignored;
    return std::filesystem::file_size(scfa::diag::CrashLatestReportPath(), ignored);
  }

  /**
   * A section whose writer fails an assertion, as engine code reached from a section can: that report is refused.
   * In the first report (the assertion's) it also starts the fatal report on another thread, which must wait, and in
   * the fatal one a second crash.
   */
  void AssertingSection(
    std::FILE* sink,
    const scfa::diag::CrashSectionInfo&
  )
  {
    std::println(sink, "asserting section");
    tInSection = true;
    scfa::HandleAssertFailure("inside a report", 1, "CrashReportTests.cpp");
    tInSection = false;

    if (gFatalCrash != nullptr && !gFatalThread.joinable()) {
      gAssertReportPath = scfa::diag::CrashReportPath();
      gFatalThread = std::thread([] {
        gFatalWritten = scfa::diag::WriteCrashReport(*gFatalCrash);
        gFatalReportPath = scfa::diag::CrashReportPath();
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(200)); // the fatal report waits meanwhile
    } else if (gFatalCrash != nullptr && !gSecondCrash.joinable()) {
      gSecondCrash = std::thread([] {
        EXPECT_FALSE(scfa::diag::WriteCrashReport(*gFatalCrash));
        gReportAtSecondCrash = ReportSize();
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
  }

  std::string ReadAll(
    const char* path
  )
  {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
  }

  /**
   * The game may lie beside this program, and so may its crash reports: afterwards they are as before, and those that
   * name this program are gone.
   */
  class OwnReports
  {
  public:
    OwnReports()
      : aside_(std::string(scfa::diag::CrashLatestReportPath()) + ".before-test")
    {
      // A death test starts this program again, whose newest report is then the one of the death test before, and the
      // game's is put aside already.
      std::error_code none; // there is no newest report
      if (std::filesystem::exists(aside_) && IsOwn(scfa::diag::CrashLatestReportPath())) {
        std::filesystem::remove(scfa::diag::CrashLatestReportPath(), none);
      } else {
        std::filesystem::rename(scfa::diag::CrashLatestReportPath(), aside_, none);
      }
      before_ = Reports();
    }

    OwnReports(const OwnReports&) = delete;
    OwnReports& operator=(const OwnReports&) = delete;

    ~OwnReports()
    {
      for (const std::filesystem::path& report : Reports()) {
        if (IsOwn(report) && !before_.contains(report)) {
          Remove(report);
        }
      }
      std::error_code none;
      if (std::filesystem::exists(scfa::diag::CrashLatestReportPath())) { // the game wrote a newer one
        std::filesystem::remove(aside_, none);
      } else {
        std::filesystem::rename(aside_, scfa::diag::CrashLatestReportPath(), none);
      }
    }

  private:
    static bool IsOwn(
      const std::filesystem::path& report
    )
    {
      return ReadAll(report.string().c_str()).contains("scfa_core_tests"); // in its exe line, or in its stack
    }

    static std::set<std::filesystem::path> Reports()
    {
      std::set<std::filesystem::path> reports;
      const std::filesystem::path latest = scfa::diag::CrashLatestReportPath();
      for (const auto& file : std::filesystem::directory_iterator(latest.parent_path())) {
        if (file.path().filename().string().starts_with("scfa_crash_")) {
          reports.insert(file.path());
        }
      }
      return reports;
    }

    static void Remove(
      const std::filesystem::path& report
    )
    {
      std::error_code ignored;
      std::filesystem::remove(report, ignored);
    }

    std::set<std::filesystem::path> before_;
    std::filesystem::path aside_;
  };

  /**
   * A failed assertion, a fatal report from another thread while the assertion's is written, then the paths:
   * returns the assertion's report path.
   */
  std::string ReportAnAssertionAndACrash(
    const scfa::diag::CrashReportContext& crash
  )
  {
    gFatalCrash = &crash;
    const scfa::die_handler_t previous = scfa::SetDieHandler(&WriteReportForDie);
    scfa::HandleAssertFailure("x == y", 42, "CrashReportTests.cpp");
    if (gFatalThread.joinable()) {
      gFatalThread.join();
    }
    if (gSecondCrash.joinable()) {
      gSecondCrash.join();
    }
    (void)scfa::SetDieHandler(previous);
    gFatalCrash = nullptr;
    const std::string assertPath = gAssertReportPath;

    // The assertion, the one inside its report, and the one inside the fatal report: only the first one's written.
    EXPECT_EQ(gDieLog.calls, 3);
    EXPECT_EQ(gDieLog.written, 1);
    EXPECT_EQ(gDieLog.nestedWritten, 0);
    EXPECT_FALSE(scfa::TakeAssertFailureReport());
    gDieLog.Reset();

    EXPECT_TRUE(gFatalWritten) << "the fatal report after a failed assertion's report was refused";
    EXPECT_NE(assertPath.find("_assert.txt"), std::string::npos) << assertPath;
    EXPECT_EQ(gFatalReportPath.find("_assert"), std::string::npos) << gFatalReportPath;
    EXPECT_NE(gFatalReportPath, assertPath);
    EXPECT_EQ(gReportAtSecondCrash, ReportSize()) << "a second crash did not wait for the report's end";
    return assertPath;
  }

  /**
   * After the fatal report, nothing writes another: a second fatal one, or an assertion.
   */
  void ExpectWriterClosed(
    const scfa::diag::CrashReportContext& crash
  )
  {
    EXPECT_FALSE(scfa::diag::WriteCrashReport(crash));
    const scfa::die_handler_t previous = scfa::SetDieHandler(&WriteReportForDie);
    scfa::HandleAssertFailure("after the crash", 7, "CrashReportTests.cpp");
    (void)scfa::SetDieHandler(previous);
    EXPECT_EQ(gDieLog.calls, 1);
    EXPECT_EQ(gDieLog.written, 0);
  }

#if SCFA_PLATFORM_WINDOWS
  void EarlySection(
    std::FILE* sink,
    const scfa::diag::CrashSectionInfo& info
  )
  {
    std::println(sink, "early section, access target {}", info.accessTarget);
  }

  void LateSection(
    std::FILE* sink,
    const scfa::diag::CrashSectionInfo&
  )
  {
    std::println(sink, "late section text");
  }

  /**
   * A report as a failed assertion writes it: not fatal, so the writer takes the next one.
   */
  void WriteAssertionReport(
    const char* const message
  )
  {
    scfa::diag::CrashReportContext context{};
    context.reason = message;
    EXPECT_TRUE(scfa::diag::WriteCrashReport(context));
  }

  /**
   * Takes the lock of the process heap and keeps it for a while.
   */
  void HoldHeapLock()
  {
    (void)::HeapLock(::GetProcessHeap());
    for (volatile int i = 0; i < 20000; i = i + 1) {}
    (void)::HeapUnlock(::GetProcessHeap());
    (void)::SwitchToThread();
  }

  [[gnu::noinline]] void StackProbeInner(
    const HANDLE release
  )
  {
    (void)::WaitForSingleObject(release, INFINITE);
    ::SetLastError(0); // no tail call: the frame stays
  }

  [[gnu::noinline]] void StackProbeOuter(
    const HANDLE release
  )
  {
    StackProbeInner(release);
    ::SetLastError(0);
  }

  /**
   * Ends the program when the report does not: no end of it after 60 s (loading this program's symbols alone takes up
   * to 15 s). No stdio and no allocation, as the report that hangs has stopped a thread that may hold their locks.
   */
  void EndAHangingReport(
    const HANDLE reported
  )
  {
    if (::WaitForSingleObject(reported, 60000) == WAIT_OBJECT_0) {
      return;
    }
    static constexpr char kText[] = "\nHANG: the crash report did not end while another thread held the heap lock\n";
    DWORD written = 0;
    (void)::WriteFile(::GetStdHandle(STD_ERROR_HANDLE), kText, sizeof(kText) - 1, &written, nullptr);
    (void)::TerminateProcess(::GetCurrentProcess(), 1);
  }

#endif
  constexpr int kReported = 9;

  /**
   * The game's hooks and its die handler, without the window of the report.
   */
  void InstallAsTheGame()
  {
#if SCFA_PLATFORM_WINDOWS
    (void)::SetEnvironmentVariableA("SCFA_MINIDUMP", "0");
    scfa::diag::sCrashReportDialog = nullptr;
#endif
    scfa::diag::InstallCrtDiagnosticHooks();
    (void)scfa::SetDieHandler([](const char* const message) {
      scfa::diag::CrashReportContext context{};
      context.reason = message;
      scfa::diag::HandleFatalPath(context);
      std::_Exit(kReported);
    });
    scfa::RefusalsEndTheProgram();
  }

  /**
   * A way on which refused memory ends the game (issue #1415), and what the report says of it.
   */
  struct WayOut
  {
    const char* name;
    void (*take)();
    const char* reason;
  };
  constexpr WayOut kWaysOut[] = {
    {"at the request itself",
     [] {
    try {
      scfa::MemoryRefused::Throw(4321);
    } catch (...) {}
  },
     "The system gave no memory: 4321 bytes were asked for"},
    {"the main function",
     [] {
    try {
      throw std::bad_alloc(); // of a library with a heap of its own
    } catch (const std::bad_alloc& refusal) {
      scfa::EndGameForRefusedMemory(refusal);
    }
  },
     "The system gave no memory (how much was asked for is not known)"},
    {"the border of the scripts",
     [] {
    const LuaPlus::LuaState vm(LuaPlus::LuaState::LIB_BASE);
    lua_pushcclosure(vm.m_state, [](lua_State*) -> int {
      throw std::bad_alloc();
    }, 0);
    (void)LuaCallProtected(vm.m_state, 0, 0);
  },
     "The system gave no memory (how much was asked for is not known)"},
    {"with no memory for the report either",
     [] {
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
    const NoMemoryLeft none(sizeof(void*));
    if (none.Holds()) {
      for (int i = 0; i < 1'000'000; ++i) {
        (void)::operator new(4096);
      }
    }
#endif
    scfa::MemoryRefused::Throw(4096); // macOS keeps to no limit, and a sanitizer needs memory of its own
  },
     "The system gave no memory: 4096 bytes were asked for"},
    {"with none, in a function that promises no exception", []() noexcept {
    const scfa::MayBeRefused without(scfa::RefusableRequest::LogLine); // so that the request itself ends nothing
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
    const NoMemoryLeft none(sizeof(void*));
    if (none.Holds()) {
      for (int i = 0; i < 1'000'000; ++i) {
        (void)::operator new(4096);
      }
    }
#endif
    scfa::MemoryRefused::Throw(4096);
  }, "The system gave no memory"},
  };

  /**
   * Whether the newest report gives `reason` for the end, in the line of its own, and no part of it is left out.
   */
  ::testing::AssertionResult ReportSays(
    const std::string& reason
  )
  {
    const std::string report = ReadAll(scfa::diag::CrashLatestReportPath());
    constexpr const char* kLine = SCFA_PLATFORM_WINDOWS ? "Reason    : " : "\nreason: ";
    return report.contains(kLine + reason) && !report.contains("is left out: there is no memory")
      ? ::testing::AssertionSuccess()
      : ::testing::AssertionFailure() << "the report: " << report;
  }
} // namespace

/**
 * As the game's exception filter does: it writes the report by itself, without any of the ways above.
 */
TEST(
  CrashReportEndDeathTest,
  AThreadWithoutMemoryDoesNotCutOffACrashsReport
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  const OwnReports reports;
  EXPECT_EXIT(
    {
      InstallAsTheGame();
      (void)scfa::SetDieHandler([](const char*) {
        std::_Exit(3);
      });
      if (!scfa::diag::WriteCrashReport({})) {
        std::_Exit(4);
      }
      std::atomic<bool> asks{false};
      std::thread([&asks] {
        asks.store(true);
        scfa::MemoryRefused::Throw(99);
      }).detach();
      while (!asks.load()) {
        std::this_thread::yield();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the report's window is open meanwhile
      std::_Exit(kReported);
    },
    ::testing::ExitedWithCode(kReported),
    ""
  );
}

#if SCFA_PLATFORM_WINDOWS
/**
 * Refused memory that no handler gets to (issue #1415). The files that the ended program leaves go again.
 */
TEST(
  CrashReportDeathTest,
  TheReportNamesTheMemoryThatWasRefused
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  const std::filesystem::path latest = scfa::diag::CrashLatestReportPath();
  const auto files = [&latest] {
    std::set<std::filesystem::path> found;
    for (const auto& file : std::filesystem::directory_iterator(latest.parent_path())) {
      if (file.path().filename().string().starts_with("scfa_crash")) {
        found.insert(file.path());
      }
    }
    return found;
  };
  const std::set<std::filesystem::path> before = files();
  EXPECT_EXIT(
    {
      (void)::SetEnvironmentVariableA("SCFA_MINIDUMP", "0");
      scfa::diag::sCrashReportDialog = nullptr;
      scfa::diag::InstallCrtDiagnosticHooks();
      []() noexcept {
        scfa::MemoryRefused::Throw(4321);
      }();
    },
    ::testing::ExitedWithCode(3), // abort's
    ""
  );
  const std::string report = ReadAll(latest.string().c_str());
  EXPECT_NE(report.find("Reason    : The system gave no memory"), std::string::npos) << report;
  EXPECT_NE(report.find("4321 bytes were asked for"), std::string::npos) << report;
  for (const WayOut& way : kWaysOut) {
    std::error_code none;
    std::filesystem::remove(latest, none);
    EXPECT_DEATH( // std::terminate ends it with abort, the others with kReported
      {
        InstallAsTheGame();
        way.take();
      },
      ""
    ) << way.name;
    EXPECT_TRUE(ReportSays(way.reason)) << way.name;
  }
  for (const std::filesystem::path& file : files()) {
    if (!before.contains(file)) {
      std::error_code ignored;
      std::filesystem::remove(file, ignored);
    }
  }
}

/**
 * Writes to an address as a broken pointer would, and goes on.
 */
static void FaultAt(
  const ULONG_PTR address
)
{
  const ULONG_PTR writing[] = {1, address};
  __try {
    ::RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 2, writing);
  } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

/**
 * The log names each fault once, and nothing else: the address sanitizer gives its own memory in such a handler, too.
 */
TEST(
  CrashReportDeathTest,
  TheLogNamesAFaultOnce
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  const std::size_t before = ReadAll(scfa::diag::DiagLogPath()).size();
  EXPECT_EXIT(
    {
      InstallAsTheGame();
      FaultAt(0x123450);
      std::_Exit(kReported);
    },
    ::testing::ExitedWithCode(kReported),
    ""
  );
  const std::string log = ReadAll(scfa::diag::DiagLogPath()).substr(before);
  const std::size_t fault = log.find("[FAULT]");
  ASSERT_NE(fault, std::string::npos) << log;
  EXPECT_TRUE(log.substr(fault, log.find('\n', fault) - fault).contains("writing address 00123450")) << log;
  EXPECT_EQ(log.find("[FAULT]", fault + 1), std::string::npos) << log;
}

/**
 * Ends with kReported when the window after the report opens.
 */
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
[[noreturn]] static void CrashWithoutMemory()
{
  InstallAsTheGame();
  (void)::SetEnvironmentVariableA("SCFA_MINIDUMP", "1");
  scfa::diag::sCrashReportDialog = [](const char*) {
    std::_Exit(kReported);
  };
  CONTEXT context{};
  ::RtlCaptureContext(&context);
  EXCEPTION_RECORD record{};
  record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
  record.ExceptionAddress = reinterpret_cast<void*>(&ReadAll);
  EXCEPTION_POINTERS pointers{&record, &context};
  scfa::diag::CrashReportContext crash{};
  crash.exceptionInfo = &pointers;
  const NoMemoryLeft none(sizeof(void*));
  if (none.Holds()) {
    scfa::diag::HandleFatalPath(crash);
  }
  std::_Exit(4);
}
#endif

/**
 * A crash of its own in a program that has used up its memory. The stack comes without function names; the dump and the
 * window follow the report.
 */
TEST(
  CrashReportEndDeathTest,
  ACrashWithoutMemoryHasItsStackAndGetsToTheWindow
)
{
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block";
#else
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  const OwnReports reports;
  EXPECT_EXIT(CrashWithoutMemory(), ::testing::ExitedWithCode(kReported), "");
  const std::string report = ReadAll(scfa::diag::CrashLatestReportPath());
  EXPECT_TRUE(report.contains("[fault]   #03 ")) << report;
  EXPECT_FALSE(report.contains(".cpp:")) << "a name from the symbols, for which there was no memory: " << report;
  EXPECT_TRUE(report.contains(" ntdll.dll")) << report;
#endif
}

/**
 * The list was cut off with the program's end: the system's snapshot of the modules needs memory.
 */
TEST(
  CrashReport,
  NamesTheModulesWithoutMemory
)
{
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block";
#else
  std::FILE* const list = std::tmpfile();
  ASSERT_NE(list, nullptr);
  std::array<char, 4096> buffer{};
  ASSERT_EQ(std::setvbuf(list, buffer.data(), _IOFBF, buffer.size()), 0);
  bool held = false;
  bool symbols = true;
  {
    const NoMemoryLeft none(sizeof(void*));
    held = none.Holds();
    symbols = scfa::diag::DiagSymbolsReady();
    scfa::diag::WriteModuleList(list);
  }
  EXPECT_TRUE(held);
  EXPECT_FALSE(symbols) << "the system's symbol library ends a program that has no memory for it";
  EXPECT_TRUE(scfa::diag::DiagSymbolsReady()) << "with memory the stacks have names";
  std::string text(64 * 1024, '\0');
  std::rewind(list);
  text.resize(std::fread(text.data(), 1, text.size(), list));
  (void)std::fclose(list);

  std::array<char, MAX_PATH> program{};
  ASSERT_NE(::GetModuleFileNameA(nullptr, program.data(), MAX_PATH), 0U);
  EXPECT_TRUE(text.contains(std::filesystem::path(program.data()).filename().string())) << text;
  EXPECT_TRUE(text.contains("ntdll.dll")) << text;
#endif
}

/**
 * The report stops each other thread to read its stack. A stopped thread may hold a lock that the stack walk takes.
 * Stands before the fatal report of the next test, after which none is written.
 */
TEST(
  CrashReport,
  EndsWhileAnotherThreadHoldsTheHeapLock
)
{
  const scfa::die_handler_t previous = scfa::SetDieHandler(&WriteAssertionReport);

  // Symbols not loaded yet: only the first stack walk into a module loads them, and that takes locks.
  (void)::SymCleanup(::GetCurrentProcess());
  (void)::SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS);
  ASSERT_TRUE(::SymInitialize(::GetCurrentProcess(), nullptr, TRUE));

  // One thread, so that it holds the lock nearly all the time. It starts first: the report goes through the threads
  // in the order of their start.
  std::atomic<bool> stop = false;
  std::thread busy([&stop] {
    while (!stop) {
      HoldHeapLock();
    }
  });
  const HANDLE release = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread probe(&StackProbeOuter, release);
  const DWORD probeId = ::GetThreadId(probe.native_handle());
  const HANDLE reported = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread watchdog(&EndAHangingReport, reported);

  scfa::HandleAssertFailure("a report beside busy threads", 1, "CrashReportTests.cpp");

  (void)::SetEvent(reported);
  watchdog.join();
  stop = true;
  busy.join();
  (void)::SetEvent(release);
  probe.join();
  (void)::CloseHandle(release);
  (void)::CloseHandle(reported);
  (void)scfa::SetDieHandler(previous);

  const std::string report = ReadAll(scfa::diag::CrashReportPath());
  const std::size_t begin = report.find("[thread] tid=" + std::to_string(probeId) + " ");
  ASSERT_NE(begin, std::string::npos) << report;
  const std::size_t next = report.find(" frames=", report.find(" frames=", begin) + 1);
  const std::string stack = report.substr(begin, next - begin);
  EXPECT_NE(stack.find("StackProbeInner"), std::string::npos) << stack;
  EXPECT_NE(stack.find("StackProbeOuter"), std::string::npos) << stack;

  std::error_code ignored;
  std::filesystem::remove(scfa::diag::CrashReportPath(), ignored);
  std::filesystem::remove(scfa::diag::CrashLatestReportPath(), ignored);
}

TEST(
  CrashReport,
  WritesEverySectionForAnAccessViolation
)
{
  scfa::diag::AddCrashSection("Test early", &EarlySection, 10);
  scfa::diag::AddCrashSection("Test asserting", &AssertingSection, 20);
  scfa::diag::AddCrashSection("Test late", &LateSection, scfa::diag::kAfterModulesPriority + 10);

  CONTEXT context{};
  ::RtlCaptureContext(&context);
  EXCEPTION_RECORD record{};
  record.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
  record.ExceptionAddress = reinterpret_cast<void*>(&ReadAll);
  record.NumberParameters = 2;
  record.ExceptionInformation[0] = 0; // a read
  record.ExceptionInformation[1] = 0x10;
  EXCEPTION_POINTERS pointers{&record, &context};
  scfa::diag::CrashReportContext crash{};
  crash.exceptionInfo = &pointers;

  const std::string assertPath = ReportAnAssertionAndACrash(crash);
  ASSERT_TRUE(gFatalWritten);
  const std::string assertReport = ReadAll(assertPath.c_str());
  EXPECT_NE(assertReport.find("Assertion broken: x == y"), std::string::npos);
  EXPECT_NE(assertReport.find("--- Test asserting ---"), std::string::npos);

  const std::string report = ReadAll(scfa::diag::CrashReportPath());
  ASSERT_FALSE(report.empty()) << scfa::diag::CrashReportPath();
  for (const char* part :
       {"=== FAF crash report ===",
        "--- Exception ---",
        "EXCEPTION_ACCESS_VIOLATION",
        "--- Test early ---",
        "early section, access target",
        "--- Test late ---",
        "late section text",
        "--- Log (recent) ---",
        "--- Game ---", // moho/sim/CrashUpload.cpp: the game the crash happened in
        "game id   : "}) {
    EXPECT_NE(report.find(part), std::string::npos) << "no \"" << part << "\" in the report";
  }
  // Game sections come before the thread stacks, later ones after the module list.
  EXPECT_LT(report.find("--- Test early ---"), report.find("--- Test late ---"));
  EXPECT_EQ(ReadAll(scfa::diag::CrashLatestReportPath()), report);

  ExpectWriterClosed(crash);

  ASSERT_TRUE(scfa::diag::WriteCrashMinidump(&pointers));
  std::error_code ignored;
  EXPECT_GT(std::filesystem::file_size(scfa::diag::CrashDumpPath(), ignored), 0u);

  for (const char* path :
       {assertPath.c_str(),
        scfa::diag::CrashReportPath(),
        scfa::diag::CrashLatestReportPath(),
        scfa::diag::CrashDumpPath()}) {
    std::filesystem::remove(path, ignored);
  }
  std::filesystem::path latestDump = scfa::diag::CrashLatestReportPath();
  latestDump.replace_extension(".dmp");
  std::filesystem::remove(latestDump, ignored);
}

#else
TEST(
  CrashReport,
  WritesTheFatalReportAfterAFailedAssertion
)
{
  scfa::diag::AddCrashSection("Test asserting", &AssertingSection, 20);
  const OwnReports reports;

  scfa::diag::CrashReportContext crash{};
  crash.reason = "SIGSEGV (segmentation fault) at address 0x10";
  const std::string assertPath = ReportAnAssertionAndACrash(crash);
  ASSERT_TRUE(gFatalWritten);
  const std::string assertReport = ReadAll(assertPath.c_str());
  EXPECT_NE(assertReport.find("reason: Assertion broken: x == y"), std::string::npos) << assertReport;

  const std::string report = ReadAll(scfa::diag::CrashReportPath());
  EXPECT_NE(report.find("reason: SIGSEGV"), std::string::npos) << report;
  EXPECT_NE(report.find("== Test asserting =="), std::string::npos) << report;
  EXPECT_NE(report.find("== Game ==\ngame id   : "), std::string::npos) << report; // moho/sim/CrashUpload.cpp
  EXPECT_NE(report.find("\nCommit    : "), std::string::npos) << report; // the build, as the Windows report names it
  // Which program crashed and how it was started, from the system: this test, whose name both lines hold.
  for (const char* const line : {"\nexe       : ", "\ncmdline   : "}) {
    const std::size_t begin = report.find(line);
    ASSERT_NE(begin, std::string::npos) << line << report;
    const std::string text = report.substr(begin + 1, report.find('\n', begin + 1) - begin - 1);
    EXPECT_NE(text.find("scfa_core_tests"), std::string::npos) << text;
  }
  // Beside the program, whatever folder it was started from.
  EXPECT_EQ(
    std::filesystem::path(scfa::diag::CrashReportPath()).parent_path(),
    std::filesystem::path(platform::posix::ExecutablePath()).parent_path()
  );
  EXPECT_EQ(ReadAll(scfa::diag::CrashLatestReportPath()), report);

  ExpectWriterClosed(crash);
}

namespace
{
  /**
   * A crash in a process of its own.
   */
  class CrashReportDeathTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      GTEST_FLAG_SET(death_test_style, "threadsafe"); // a program started anew, not a copy of this one
      diagLogBefore_ = ReadAll(scfa::diag::DiagLogPath()).size();
    }

    /**
     * What the crash added to scfa_diag.log.
     */
    [[nodiscard]] std::string DiagLog() const
    {
      return ReadAll(scfa::diag::DiagLogPath()).substr(diagLogBefore_);
    }

    static std::string Report()
    {
      return ReadAll(scfa::diag::CrashLatestReportPath());
    }

  private:
    OwnReports reports_;
    std::size_t diagLogBefore_ = 0;
  };

  /**
   * Memory no one may touch, for a fault at a known address.
   */
  void* NoAccess()
  {
    return reinterpret_cast<void*>(0x1000);
  }

  /**
   * The fault has to come from this line. A volatile write is an atomic one here (-fms-volatile), which goes through
   * ThreadSanitizer's runtime even with no_sanitize("thread"): the fault came while the runtime held a lock that the
   * report's snprintf needs, and macOS ended the program for it.
   */
  [[clang::disable_sanitizer_instrumentation, gnu::noinline]] void WriteTo(
    void* const place
  )
  {
    *static_cast<volatile int*>(place) = 1;
  }

  void* gFaultsAt = nullptr;

  /**
   * The system's own handler on a phone, which the engine's takes the place of: ends the process with 3 for a fault
   * with its address, 4 for an abort.
   */
  void SystemHandler(
    const int signalNumber,
    siginfo_t* const info,
    void*
  )
  {
    ::_exit(signalNumber == SIGSEGV && info->si_addr == gFaultsAt ? 3 : signalNumber == SIGABRT ? 4 : 5);
  }

  void InstallOverASystemHandler()
  {
    struct sigaction action{};
    action.sa_sigaction = &SystemHandler;
    action.sa_flags = SA_SIGINFO;
    (void)::sigaction(SIGSEGV, &action, nullptr);
    (void)::sigaction(SIGABRT, &action, nullptr);
    scfa::diag::InstallCrtDiagnosticHooks();
  }

  void InstallWithNoFileToOpen()
  {
    rlimit files{};
    (void)::getrlimit(RLIMIT_NOFILE, &files);
    const rlimit none{0, files.rlim_max};
    (void)::setrlimit(RLIMIT_NOFILE, &none);
    InstallOverASystemHandler();
    (void)::setrlimit(RLIMIT_NOFILE, &files);
  }

  void FailingSection(
    std::FILE*,
    const scfa::diag::CrashSectionInfo&
  )
  {
    std::abort();
  }

  std::atomic<bool> gCrashNow{false};

  /**
   * A thread that crashes once CrashingThreadSection says so. Started before the first crash: a crash handler may not
   * start one.
   */
  void StartTheOtherThread()
  {
    std::thread([] {
      while (!gCrashNow.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      WriteTo(NoAccess());
    }).detach();
  }

  /**
   * Another thread crashes while the report is being written, which then goes on for a while.
   */
  void CrashingThreadSection(
    std::FILE* const sink,
    const scfa::diag::CrashSectionInfo&
  )
  {
    gCrashNow.store(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    std::fprintf(sink, "written after the other thread's crash\n");
  }

#if CORE_TESTS_COUNT_HEAP
  /**
   * Where the crash goes after the engine: ends the process with 0 when the engine's handler left the heap alone.
   */
  void EndWithTheHeapCalls(
    int,
    siginfo_t*,
    void*
  )
  {
    tCountHeap = false;
    std::fprintf(stderr, "heap calls: %d\n", tHeapCalls);
    ::_exit(tHeapCalls == 0 ? 0 : 1);
  }
#endif
} // namespace

TEST_F(
  CrashReportDeathTest,
  TheSignalGoesOnToWhoHadItBeforeTheEngine
)
{
  EXPECT_EXIT(
    {
      InstallOverASystemHandler();
      gFaultsAt = NoAccess();
      WriteTo(gFaultsAt);
    },
    ::testing::ExitedWithCode(3),
    "FAF crashed; report: "
  );
  EXPECT_NE(Report().find("reason: SIGSEGV"), std::string::npos) << Report();
  EXPECT_EXIT(
    {
      InstallOverASystemHandler();
      std::abort();
    },
    ::testing::ExitedWithCode(4),
    "FAF crashed; report: "
  );
  EXPECT_NE(Report().find("reason: SIGABRT"), std::string::npos) << Report();
}

/**
 * What a compiler puts where the code may never come. On x86 the program would go on behind it.
 */
TEST_F(
  CrashReportDeathTest,
  ATrapIsACrash
)
{
  EXPECT_EXIT(
    {
      scfa::diag::InstallCrtDiagnosticHooks();
      __builtin_debugtrap();
      ::_exit(0);
    },
    ::testing::KilledBySignal(SIGTRAP),
    "FAF crashed; report: "
  );
  EXPECT_NE(Report().find("reason: SIGTRAP"), std::string::npos) << Report();
}

/**
 * A crash that broke the heap ends in the report's writer too.
 */
TEST_F(
  CrashReportDeathTest,
  ACrashInTheReportLeavesTheReasonAndTheStack
)
{
  EXPECT_EXIT(
    {
      InstallOverASystemHandler();
      scfa::diag::AddCrashSection("Test failing", &FailingSection, 20);
      WriteTo(NoAccess());
    },
    ::testing::ExitedWithCode(4),
    ""
  );
  EXPECT_NE(DiagLog().find("crash: SIGSEGV"), std::string::npos) << DiagLog();
  EXPECT_NE(DiagLog().find("  #00 "), std::string::npos) << DiagLog();
  EXPECT_NE(Report().find("reason: SIGSEGV"), std::string::npos) << Report();
}

// Issue #1436: free() finds the damage while it holds the heap's lock, which it takes once a second thread has been
// there. A handler that takes memory waits for itself then. The sanitizers find the second free before the heap does.
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
TEST_F(
  CrashReportDeathTest,
  ABrokenHeapEndsTheProgramBeforeItsHooks
)
{
  EXPECT_EXIT(
    {
      std::thread([] {}).join();
      (void)::alarm(20); // stands still: ended by another signal, not by the time limit of the tests
      void* volatile block = std::malloc(4096); // no small one, which each thread keeps for itself without the lock
      std::free(block);
      std::free(block);
    },
    [](const int status) { // macOS has its own for a broken heap
    return WIFSIGNALED(status) && (WTERMSIG(status) == SIGABRT || WTERMSIG(status) == SIGTRAP);
  },
    "before the diagnostic hooks; stack:\n(.|\n)*0x"
  );
}
#endif

/**
 * Refused memory that no handler gets to (issue #1415).
 */
TEST_F(
  CrashReportDeathTest,
  TheReportNamesTheMemoryThatWasRefused
)
{
  EXPECT_EXIT(
    {
      scfa::diag::InstallCrtDiagnosticHooks();
      []() noexcept {
        scfa::MemoryRefused::Throw(4321);
      }();
    },
    ::testing::KilledBySignal(SIGABRT),
    ""
  );
  EXPECT_NE(Report().find("\nreason: The system gave no memory"), std::string::npos) << Report();
  EXPECT_NE(Report().find("4321 bytes were asked for"), std::string::npos) << Report();
  for (const WayOut& way : kWaysOut) {
    std::error_code none;
    std::filesystem::remove(scfa::diag::CrashLatestReportPath(), none);
    EXPECT_DEATH( // std::terminate ends it with abort, the others with kReported
      {
        InstallAsTheGame();
        way.take();
      },
      ""
    ) << way.name;
    EXPECT_TRUE(ReportSays(way.reason)) << way.name;
  }
}

TEST_F(
  CrashReportDeathTest,
  AnotherThreadsCrashDoesNotCutTheReport
)
{
  EXPECT_EXIT(
    {
      scfa::diag::InstallCrtDiagnosticHooks();
      scfa::diag::AddCrashSection("Test crashing thread", &CrashingThreadSection, 20);
      StartTheOtherThread();
      std::abort();
    },
    ::testing::KilledBySignal(SIGABRT),
    ""
  );
  EXPECT_NE(Report().find("written after the other thread's crash"), std::string::npos) << Report();
  EXPECT_NE(Report().find("== Stack =="), std::string::npos) << Report();
}

/**
 * Whatever keeps the engine from opening the report's stream at the start.
 */
TEST_F(
  CrashReportDeathTest,
  AReportIsWrittenWithoutAStreamFromTheStart
)
{
  EXPECT_EXIT(
    {
      InstallWithNoFileToOpen();
      gFaultsAt = NoAccess();
      WriteTo(gFaultsAt);
    },
    ::testing::ExitedWithCode(3),
    "FAF crashed; report: "
  );
  EXPECT_NE(Report().find("reason: SIGSEGV"), std::string::npos) << Report();
  EXPECT_NE(Report().find("== Stack ==\n  #00 0x"), std::string::npos) << Report();
}

#if CORE_TESTS_COUNT_HEAP
/**
 * The crash may have broken the heap, or have stopped a thread that holds its lock: then a report that takes memory
 * hangs or ends early.
 */
TEST_F(
  CrashReportDeathTest,
  TheReportLeavesTheHeapAlone
)
{
  const std::string log = ::testing::TempDir() + "crash_report_test.log";
  EXPECT_EXIT(
    {
      struct sigaction action{};
      action.sa_sigaction = &EndWithTheHeapCalls;
      action.sa_flags = SA_SIGINFO;
      (void)::sigaction(SIGSEGV, &action, nullptr);
      scfa::diag::InstallCrtDiagnosticHooks();
      std::ostream* const logged = scfa::OpenBackgroundLogFile(log.c_str());
      *logged << "the log's last line\n";                      // the crash writes it
      const LuaPlus::LuaState vm(LuaPlus::LuaState::LIB_BASE); // the Lua section describes it
      tCountHeap = true;
      WriteTo(NoAccess());
    },
    ::testing::ExitedWithCode(0),
    "FAF crashed; report: (.|\n)*heap calls: 0"
  );
  EXPECT_EQ(ReadAll(log.c_str()), "the log's last line\n");
  std::error_code ignored;
  std::filesystem::remove(log, ignored);
  // Whole all the same.
  const std::string report = Report();
  for (const char* const part :
       {"FAF crash report (POSIX)\ntime: ",
        "\nprocess: ",
        "\nreason: SIGSEGV",
        "\nCommit    : ",
        "\nexe       : ",
        "\ncmdline   : ",
        "\nOS        : Linux ",
        "\nCPUs      : ",
        "\nRAM       : ",
        "\n== Game ==\n",
        "\n== Stack ==\n  #00 0x",
        "\n== Lua ==\nregistered VMs: 1\n",
        " globals table:\n"}) {
    EXPECT_NE(report.find(part), std::string::npos) << "no \"" << part << "\" in " << report;
  }
}
#endif
#endif

#if SCFA_PLATFORM_POSIX
/**
 * The shader compiler takes the crash signals at its first compile, long after the hooks were installed. A function of
 * the C library stands for its handler here.
 */
TEST(
  KeptSignalHandlers,
  AreTakenBackFromTheLibraryThatTookThem
)
{
  const auto handlerOf = [](const int signalNumber) {
    struct sigaction action{};
    (void)::sigaction(signalNumber, nullptr, &action);
    return action.sa_handler;
  };
  void (*const ours)(int) = [](int) {};
  void (*const newer)(int) = [](int) {
    (void)::getpid();
  };
  const auto librarys = reinterpret_cast<void (*)(int)>(::dlsym(RTLD_DEFAULT, "abs"));
  ASSERT_NE(librarys, nullptr);
  void (*const user1)(int) = std::signal(SIGUSR1, ours);
  void (*const user2)(int) = std::signal(SIGUSR2, ours);
  void (*const pipe)(int) = std::signal(SIGPIPE, SIG_IGN);

  platform::posix::KeptSignalHandlers kept;
  kept.Read();
  (void)std::signal(SIGUSR1, librarys);
  (void)std::signal(SIGPIPE, librarys);
  (void)std::signal(SIGUSR2, newer); // the program's own change stays
  EXPECT_EQ(kept.TakeBackFrom(reinterpret_cast<const void*>(librarys)), 2);
  EXPECT_EQ(handlerOf(SIGUSR1), ours);
  EXPECT_EQ(handlerOf(SIGPIPE), SIG_IGN);
  EXPECT_EQ(handlerOf(SIGUSR2), newer);
  EXPECT_EQ(kept.TakeBackFrom(reinterpret_cast<const void*>(librarys)), 0);

  (void)std::signal(SIGUSR1, user1);
  (void)std::signal(SIGUSR2, user2);
  (void)std::signal(SIGPIPE, pipe);
}
#endif

/**
 * A file more in a signed Mac app breaks its signature.
 */
TEST(
  CrashReport,
  LiesBesideTheProgramButNotInAMacApp
)
{
  EXPECT_EQ(scfa::diag::ReportFolderOf("/games/fa/scfa_client"), "/games/fa/");
  EXPECT_EQ(scfa::diag::ReportFolderOf("/Applications/My Game.app/Contents/MacOS/scfa_client"), "./");
  EXPECT_EQ(scfa::diag::ReportFolderOf("/Applications/My scfa_client.app/Contents/MacOS/scfa_client"), "./");
  // The client's bundle in a build folder: the folder that holds the bundle.
  EXPECT_EQ(scfa::diag::ReportFolderOf("/build/scfa_client.app/Contents/MacOS/scfa_client"), "/build/");
  EXPECT_EQ(scfa::diag::ReportFolderOf("/games/fa.app/scfa_client"), "/games/fa.app/");
  EXPECT_EQ(scfa::diag::ReportFolderOf("/scfa_client"), "/");
  EXPECT_EQ(scfa::diag::ReportFolderOf("scfa_client"), "./");
  EXPECT_EQ(scfa::diag::ReportFolderOf(""), "./");
}
