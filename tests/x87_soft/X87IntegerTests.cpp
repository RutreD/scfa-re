// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): fa::FloorToIntX87, CeilToIntX87 and RoundToInt (legacy/math/X87Math.h) against
// integer arithmetic on the float's bits, and TruncateToInt against stored results.

#include "tests/x87_soft/X87Reference.h"

#include "legacy/math/X87Math.h"

#include <bit>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>

namespace
{
  using x87ref::IntegerRounding;
  using x87ref::ToInt32;

  constexpr std::uint32_t kSign = 0x80000000;

  /**
   * Both conversions the engine can select (`fa::gSseIntRounding`; one path where the target has no SSE).
   */
  class X87Integer : public testing::TestWithParam<bool>
  {
  protected:
    X87Integer()
      : mKept(fa::gSseIntRounding)
    {
      fa::gSseIntRounding = GetParam();
    }
    ~X87Integer() override
    {
      fa::gSseIntRounding = mKept;
    }

    static void Check(
      const std::uint32_t bits
    )
    {
      const float value = std::bit_cast<float>(bits);
      ASSERT_EQ(fa::FloorToIntX87(value), ToInt32(bits, IntegerRounding::Down)) << value;
      ASSERT_EQ(fa::CeilToIntX87(value), ToInt32(bits, IntegerRounding::Up)) << value;
      ASSERT_EQ(fa::RoundToInt(value), ToInt32(bits, IntegerRounding::NearestEven)) << value;
    }

  private:
    bool mKept;
  };
} // namespace

INSTANTIATE_TEST_SUITE_P(SseIntRounding, X87Integer, testing::Bool());

/**
 * Every exponent, infinity's too, at the fractions around whole numbers and halves.
 */
TEST_P(
  X87Integer,
  EveryBinade
)
{
  for (std::uint32_t biased = 0; biased < 256; ++biased) {
    for (int bit = 0; bit < 23; ++bit) {
      const std::uint32_t half = 1u << bit;
      for (const std::uint32_t fraction : {0u, half - 1, half, half + 1, 2 * half - 1, 0x7FFFFFu, 0x7FFFFFu ^ half}) {
        if (biased == 255 && (fraction & 0x7FFFFF) != 0) {
          continue; // NaNs are below
        }
        Check(biased << 23 | (fraction & 0x7FFFFF));
        Check(kSign | biased << 23 | (fraction & 0x7FFFFF));
        if (HasFatalFailure()) {
          return;
        }
      }
    }
  }
}

/**
 * Whole numbers, halves and their neighbours; the last floats inside int32 and the first outside.
 */
TEST_P(
  X87Integer,
  WholeNumbersHalvesAndTheRangesEnds
)
{
  const auto around = [](const float value) {
    const auto bits = std::bit_cast<std::uint32_t>(value);
    Check(bits);
    Check(bits + 1);
    Check(bits - 1);
  };
  for (int twice = 1; twice <= 2048; ++twice) {
    around(static_cast<float>(twice) * 0.5f);
    around(static_cast<float>(twice) * -0.5f);
  }
  around(0x1p23f);
  around(0x1p31f);
  around(-0x1p31f);
  Check(0);
  Check(kSign);
  EXPECT_EQ(fa::FloorToIntX87(-0x1p-149f), -1);
  EXPECT_EQ(fa::CeilToIntX87(0x1p-149f), 1);
  EXPECT_EQ(fa::FloorToIntX87(0x1.fffffep30f), 0x7FFFFF80);
  EXPECT_EQ(fa::CeilToIntX87(0x1p31f), INT_MIN);
}

/**
 * `fistp` stores the integer indefinite for a NaN; the floor then borrows one, its compare being unordered.
 */
TEST_P(
  X87Integer,
  NaNs
)
{
  for (const std::uint32_t bits : {0x7FC00000u, 0xFFC00000u, 0x7F800001u, 0xFFFFFFFFu}) {
    const float value = std::bit_cast<float>(bits);
    EXPECT_EQ(fa::FloorToIntX87(value), INT_MAX);
    EXPECT_EQ(fa::CeilToIntX87(value), INT_MIN);
    EXPECT_EQ(fa::RoundToInt(value), INT_MIN);
  }
}

/**
 * The same numbers on each system, also where a plain cast gives each processor's own.
 */
TEST(
  X87Truncation,
  TheRangesEndsAndNaNs
)
{
  struct Row
  {
    float value;
    std::int32_t narrow;
    std::int64_t wide;
  };
  constexpr float kInfinity = std::numeric_limits<float>::infinity();
  constexpr std::int32_t kNarrow = std::numeric_limits<std::int32_t>::min(); // what x87 stores for "no such number"
  constexpr std::int64_t kWide = std::numeric_limits<std::int64_t>::min();
  for (const Row& row : {
         Row{0.0f, 0, 0},
         Row{-0.0f, 0, 0},
         Row{0x1.fffffep-1f, 0, 0},
         Row{-0x1.fffffep-1f, 0, 0},
         Row{-1.5f, -1, -1},
         Row{0x1.fffffep30f, 0x7FFFFF80, 0x7FFFFF80},
         Row{0x1p31f, kNarrow, 0x80000000},
         Row{-0x1p31f, kNarrow, -0x80000000ll},
         Row{-0x1.000002p31f, kNarrow, -0x80000100ll},
         Row{0x1.fffffep62f, kNarrow, 0x7FFFFF8000000000},
         Row{0x1p63f, kNarrow, kWide},
         Row{-0x1p63f, kNarrow, kWide},
         Row{kInfinity, kNarrow, kWide},
         Row{-kInfinity, kNarrow, kWide},
         Row{std::bit_cast<float>(0x7FC00000u), kNarrow, kWide},
         Row{std::bit_cast<float>(0xFFC00000u), kNarrow, kWide},
       }) {
    EXPECT_EQ(fa::TruncateToInt(row.value), row.narrow) << row.value;
    EXPECT_EQ(fa::TruncateToInt64(row.value), row.wide) << row.value;
  }
}
