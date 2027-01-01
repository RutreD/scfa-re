// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #620): the POSIX FileTimeToSystemTime and
// FileTimeToLocalFileTime convert an instant before 1970 as Windows does. FILETIME counts 100 ns
// ticks from 1601-01-01 UTC.

#include <gtest/gtest.h>

#include <Windows.h>

#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <string>

namespace
{
  constexpr std::uint64_t kUnixEpochTicks = 116444736000000000ull; // 1970-01-01 00:00:00 UTC

  FILETIME ToFileTime(
    const std::uint64_t ticks
  )
  {
    FILETIME out{};
    out.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFu);
    out.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
    return out;
  }

  SYSTEMTIME ToSystemTime(
    const std::uint64_t ticks
  )
  {
    const FILETIME fileTime = ToFileTime(ticks);
    SYSTEMTIME out{};
    EXPECT_NE(::FileTimeToSystemTime(&fileTime, &out), FALSE);
    return out;
  }

  /**
   * US Pacific time as a POSIX rule, which needs no zoneinfo files; TZ is restored afterwards.
   */
  class LocalFileTime : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      const char* const value = std::getenv("TZ");
      mSaved = value != nullptr ? std::optional<std::string>(value) : std::nullopt;
      ::setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
      ::tzset();
    }

    void TearDown() override
    {
      if (mSaved.has_value()) {
        ::setenv("TZ", mSaved->c_str(), 1);
      } else {
        ::unsetenv("TZ");
      }
      ::tzset();
    }

  private:
    std::optional<std::string> mSaved;
  };
} // namespace

TEST(
  SystemTime,
  AnInstantBefore1970KeepsItsDate
)
{
  const SYSTEMTIME time = ToSystemTime(kUnixEpochTicks - 5000000ull); // 1969-12-31 23:59:59.500 UTC
  EXPECT_EQ(time.wYear, 1969);
  EXPECT_EQ(time.wMonth, 12);
  EXPECT_EQ(time.wDay, 31);
  EXPECT_EQ(time.wDayOfWeek, 3); // Wednesday
  EXPECT_EQ(time.wHour, 23);
  EXPECT_EQ(time.wMinute, 59);
  EXPECT_EQ(time.wSecond, 59);
  EXPECT_EQ(time.wMilliseconds, 500);
}

TEST(
  SystemTime,
  TheFirstTickIsTheStartOf1601
)
{
  const SYSTEMTIME time = ToSystemTime(0);
  EXPECT_EQ(time.wYear, 1601);
  EXPECT_EQ(time.wMonth, 1);
  EXPECT_EQ(time.wDay, 1);
  EXPECT_EQ(time.wDayOfWeek, 1); // Monday
  EXPECT_EQ(time.wHour, 0);
  EXPECT_EQ(time.wMinute, 0);
  EXPECT_EQ(time.wSecond, 0);
  EXPECT_EQ(time.wMilliseconds, 0);
}

/**
 * The shim takes the zone's offset at the instant itself, as it does for every date (Windows takes the current
 * one): winter, UTC-8. The unsigned arithmetic took the offset of a date in May 60425, daylight time where the C
 * library applies the rule that far ahead (glibc, bionic).
 */
TEST_F(
  LocalFileTime,
  AnInstantBefore1970TakesItsOwnOffset
)
{
  const std::uint64_t utcTicks = kUnixEpochTicks - 5000000ull; // 1969-12-31 23:59:59.500 UTC
  const FILETIME utc = ToFileTime(utcTicks);
  FILETIME local{};
  ASSERT_NE(::FileTimeToLocalFileTime(&utc, &local), FALSE);
  const std::uint64_t localTicks = (static_cast<std::uint64_t>(local.dwHighDateTime) << 32) | local.dwLowDateTime;
  EXPECT_EQ(utcTicks - localTicks, 8ull * 3600ull * 10000000ull);
}

TEST_F(
  LocalFileTime,
  WestOfUtcTheLocalTimeOfTheEpochFallsIn1969
)
{
  const FILETIME utc = ToFileTime(kUnixEpochTicks + 456789000ull); // 1970-01-01 00:00:45.6789 UTC
  FILETIME local{};
  ASSERT_NE(::FileTimeToLocalFileTime(&utc, &local), FALSE);
  SYSTEMTIME time{};
  ASSERT_NE(::FileTimeToSystemTime(&local, &time), FALSE);
  EXPECT_EQ(time.wYear, 1969);
  EXPECT_EQ(time.wMonth, 12);
  EXPECT_EQ(time.wDay, 31);
  EXPECT_EQ(time.wHour, 16); // UTC-8
  EXPECT_EQ(time.wMinute, 0);
  EXPECT_EQ(time.wSecond, 45);
  EXPECT_EQ(time.wMilliseconds, 678);
}
