// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/core/utils (ParseNum, the die handler, LocalCache) and scfa/core/time (Timer and the cycle conversions).

#include <cstdint>
#include "platform/EnvNames.h"
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "CoreTestSupport.h"
#include "scfa/core/time/Timer.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/LocalCache.h"

namespace
{
  bool Parse(
    const char* const text,
    int* const out
  )
  {
    return scfa::ParseNum(text, text + std::char_traits<char>::length(text), out);
  }

  // ---------------------------------------------------------------------------------------------
  // ParseNum
  // ---------------------------------------------------------------------------------------------

  TEST(
    ScfaParseNum,
    DecimalHexAndOctal
  )
  {
    int value = 0;
    EXPECT_TRUE(Parse("12345", &value));
    EXPECT_EQ(value, 12345);
    EXPECT_TRUE(Parse("-42", &value));
    EXPECT_EQ(value, -42);
    EXPECT_TRUE(Parse("0x1f", &value));
    EXPECT_EQ(value, 31);
    EXPECT_TRUE(Parse("-0xff", &value));
    EXPECT_EQ(value, -255);
    EXPECT_TRUE(Parse("017", &value)); // a leading 0 is octal
    EXPECT_EQ(value, 15);
    EXPECT_TRUE(Parse("0", &value));
    EXPECT_EQ(value, 0);
    EXPECT_TRUE(Parse("7", &value));
    EXPECT_EQ(value, 7);
  }

  TEST(
    ScfaParseNum,
    StopsAtTheEndPointer
  )
  {
    const char* const text = "123456";
    int value = 0;
    EXPECT_TRUE(scfa::ParseNum(text, text + 3, &value));
    EXPECT_EQ(value, 123);
    // The end test comes after the first digit, when the cursor has already passed
    // an empty range's end: such a range reads on to the terminator.
    EXPECT_TRUE(scfa::ParseNum(text, text, &value));
    EXPECT_EQ(value, 123456);
  }

  TEST(
    ScfaParseNum,
    RejectsBadDigitsAndLeavesTheOutputAlone
  )
  {
    int value = 99;
    EXPECT_FALSE(Parse("", &value));
    EXPECT_FALSE(Parse("-", &value));
    EXPECT_FALSE(Parse("08", &value));  // 8 is not octal
    EXPECT_FALSE(Parse("12a", &value)); // 'a' is 10, not below 10
    EXPECT_FALSE(Parse("0xg", &value));
    EXPECT_FALSE(Parse("0xB", &value)); // capitals other than A fail the letter check
    EXPECT_FALSE(Parse(" 1", &value));
    EXPECT_FALSE(Parse("1 ", &value));
    EXPECT_EQ(value, 99);
  }

  TEST(
    ScfaParseNum,
    CapitalAIsTheRetailQuirk
  )
  {
    int value = 0;
    EXPECT_TRUE(Parse("0xA", &value));
    EXPECT_EQ(value, -22);
    EXPECT_TRUE(Parse("0x1A", &value));
    EXPECT_EQ(value, 16 - 22);
  }

  // ---------------------------------------------------------------------------------------------
  // Die handler
  // ---------------------------------------------------------------------------------------------

  std::string gCaptured;
  void Capture(
    const char* const message
  )
  {
    gCaptured = message != nullptr ? message : "";
  }

  TEST(
    ScfaDieHandler,
    SetReturnsThePreviousHandlerAndAssertionsReachIt
  )
  {
    const scfa::die_handler_t previous = scfa::SetDieHandler(&Capture);
    EXPECT_NE(previous, nullptr); // the suite's own handler (CoreTestSupport.cpp)

    scfa::InvokeDieHandler("direct");
    EXPECT_EQ(gCaptured, "direct");

    scfa::HandleAssertFailure("x == y", 42, "c:\\some\\file.cpp");
    EXPECT_EQ(gCaptured, "Assertion broken: x == y\nFile: c:\\some\\file.cpp\nLine: 42");

    EXPECT_EQ(scfa::SetDieHandler(previous), &Capture);
  }

  /**
   * What scfa::TakeAssertFailureReport gave inside the handler: the first report of a failed assertion is the
   * assertion's, a second one in the same handler (a fault in the crash dialog) is not, nor a nested assertion's
   * once the outer one took it.
   */
  std::string gTakes;
  void TakeTwiceAndNest(
    const char* const message
  )
  {
    gTakes += scfa::TakeAssertFailureReport() ? '1' : '0';
    gTakes += scfa::TakeAssertFailureReport() ? '1' : '0';
    if (std::string_view(message).find("outer") != std::string_view::npos) {
      scfa::HandleAssertFailure("inner", 2, "UtilTests.cpp");
      gTakes += scfa::TakeAssertFailureReport() ? '1' : '0'; // the outer's, already taken
    }
  }

  TEST(
    ScfaDieHandler,
    AFailedAssertionGrantsOneReport
  )
  {
    EXPECT_FALSE(scfa::TakeAssertFailureReport()); // no assertion
    const scfa::die_handler_t previous = scfa::SetDieHandler(&TakeTwiceAndNest);
    scfa::HandleAssertFailure("outer", 1, "UtilTests.cpp");
    (void)scfa::SetDieHandler(previous);
    EXPECT_EQ(
      gTakes,
      "10"
      "10"
      "0"
    );                                            // outer: first, second; inner: first, second; outer after inner
    EXPECT_FALSE(scfa::TakeAssertFailureReport()); // after the handler returned
  }

  // ---------------------------------------------------------------------------------------------
  // LocalCache
  // ---------------------------------------------------------------------------------------------

  TEST(
    ScfaLocalCache,
    ExecutableIdentityIsStableAndReadTheExe
  )
  {
    const std::uint64_t identity = scfa::ExecutableIdentity();
    EXPECT_EQ(scfa::ExecutableIdentity(), identity);
    // The FNV-1a offset basis is what comes back when the exe's size and time could not be read.
    EXPECT_NE(identity, 0xCBF29CE484222325ULL);
  }

  TEST(
    ScfaLocalCache,
    DirectoryComesFromTheEnvironmentAndExists
  )
  {
    // The directory is fixed on first use, so this is the process's first call (nothing in this suite or in
    // the engine's static initialisers asks for it before).
    const scfa_core_tests::TempDir folder;
    const std::filesystem::path wanted = folder.Path() / "cache";
#if SCFA_PLATFORM_WINDOWS
    ASSERT_EQ(_putenv_s(SCFA_ENV("SHADER_CACHE_DIR"), wanted.string().c_str()), 0);
    const std::string& directory = scfa::LocalCacheDirectory();
    (void)_putenv_s(SCFA_ENV("SHADER_CACHE_DIR"), "");
#else
    ASSERT_EQ(setenv(SCFA_ENV("SHADER_CACHE_DIR"), wanted.string().c_str(), 1), 0);
    const std::string& directory = scfa::LocalCacheDirectory();
    (void)unsetenv(SCFA_ENV("SHADER_CACHE_DIR"));
#endif
    EXPECT_EQ(directory, wanted.string() + static_cast<char>(std::filesystem::path::preferred_separator));
    EXPECT_TRUE(std::filesystem::is_directory(wanted));
    EXPECT_EQ(&scfa::LocalCacheDirectory(), &directory);
  }

  // ---------------------------------------------------------------------------------------------
  // Timer
  // ---------------------------------------------------------------------------------------------

  LONGLONG Frequency()
  {
    LARGE_INTEGER frequency{};
    EXPECT_TRUE(::QueryPerformanceFrequency(&frequency));
    return frequency.QuadPart;
  }

  TEST(
    ScfaTimer,
    GetCycleNeverGoesBack
  )
  {
    LONGLONG previous = scfa::time::GetCycle();
    for (int index = 0; index < 10000; ++index) {
      const LONGLONG now = scfa::time::GetCycle();
      ASSERT_GE(now, previous);
      previous = now;
    }
  }

  TEST(
    ScfaTimer,
    ConversionsUseThePerformanceFrequency
  )
  {
    const LONGLONG frequency = Frequency();
    ASSERT_GT(frequency, 0);
    EXPECT_EQ(scfa::time::CyclesToMicroseconds(frequency), 1000000);
    EXPECT_EQ(scfa::time::CyclesToMicroseconds(frequency * 3), 3000000);
    EXPECT_EQ(scfa::time::CyclesToMicroseconds(0), 0);
    EXPECT_EQ(scfa::time::MicrosecondsToCycles(1000000), frequency);
    EXPECT_EQ(scfa::time::MicrosecondsToCycles(5000000), frequency * 5);

    // The float conversions round through a float; allow one part in a million.
    const double tolerance = static_cast<double>(frequency) * 1e-6 + 1.0;
    EXPECT_NEAR(static_cast<double>(scfa::time::SecondsToCycles(1.0f)), static_cast<double>(frequency), tolerance);
    EXPECT_NEAR(
      static_cast<double>(scfa::time::MillisecondsToCycles(1000.0f)), static_cast<double>(frequency), tolerance
    );
    EXPECT_NEAR(scfa::time::CyclesToSeconds(frequency), 1.0f, 1e-5f);
    EXPECT_NEAR(scfa::time::CyclesToMilliseconds(frequency), 1000.0f, 1e-2f);
  }

  TEST(
    ScfaTimer,
    MicrosecondsRoundTrip
  )
  {
    for (const LONGLONG micro : {LONGLONG{1}, LONGLONG{999}, LONGLONG{123456}, LONGLONG{86400000000}}) {
      const LONGLONG back = scfa::time::CyclesToMicroseconds(scfa::time::MicrosecondsToCycles(micro));
      EXPECT_LE(back, micro); // both directions truncate
      EXPECT_GE(back, micro - 1) << micro;
    }
  }

  TEST(
    ScfaTimer,
    ElapsedTimeFollowsTheClock
  )
  {
    scfa::time::Timer timer;
    ::Sleep(30);
    const float milliseconds = timer.ElapsedMilliseconds();
    EXPECT_GE(milliseconds, 25.0f);
    EXPECT_LT(milliseconds, 5000.0f);
    EXPECT_GE(timer.ElapsedMicroseconds(), 25000);
    EXPECT_GE(timer.ElapsedSeconds(), 0.025f);

    const LONGLONG elapsed = timer.ElapsedCyclesAndReset();
    EXPECT_GE(elapsed, scfa::time::MillisecondsToCycles(25.0f));
    EXPECT_LT(timer.ElapsedCycles(), elapsed); // the baseline moved to now

    // Relative, not a fixed bound: a test on capped cores can be stalled for tens of milliseconds.
    ::Sleep(100);
    const float beforeReset = timer.ElapsedMilliseconds();
    timer.Reset();
    EXPECT_LT(timer.ElapsedMilliseconds(), beforeReset);
  }

  TEST(
    ScfaTimer,
    SystemTimerIsOneObject
  )
  {
    const scfa::time::Timer& first = scfa::time::GetSystemTimer();
    EXPECT_EQ(&scfa::time::GetSystemTimer(), &first);
    EXPECT_GE(first.ElapsedCycles(), 0);
  }
} // namespace
