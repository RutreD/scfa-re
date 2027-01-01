// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87's exact division (legacy/math/x87/common/WideInt.h).

#include "legacy/math/x87/common/WideInt.h"

#include <gtest/gtest.h>

#include <iterator>

namespace
{
  using namespace fa::x87::detail;

  constexpr u128 kTop = u128{1} << 127;
  constexpr u128 kLowWord = ~u64{0};

  /**
   * Whether q * d + r = n * 2^128 and r < d. One pair (q, r) satisfies this, so it proves the division.
   */
  [[nodiscard]] constexpr bool IsExact(
    const u128 n,
    const u128 d
  ) noexcept
  {
    const Division v = DivideFraction(n, d);
    const u128 q1 = v.quotient >> 64;
    const u128 q0 = v.quotient & kLowWord;
    const u128 d1 = d >> 64;
    const u128 d0 = d & kLowWord;
    const u128 low = q0 * d0;
    const u128 middle = q1 * d0 + (low >> 64); // cannot overflow: (2^64 - 1)^2 + 2^64 - 1 < 2^128
    const u128 other = q0 * d1 + (middle & kLowWord);
    const u128 productHigh = q1 * d1 + (middle >> 64) + (other >> 64);
    const u128 productLow = (other << 64) | (low & kLowWord);
    const u128 sumLow = productLow + v.remainder;
    return v.remainder < d && sumLow == 0 && productHigh + (sumLow < productLow ? 1 : 0) == n;
  }

  static_assert(IsExact(0, kTop));
  static_assert(IsExact(kTop - 1, kTop));
  static_assert(IsExact(~u128{0} - 1, ~u128{0}));
} // namespace

/**
 * Words at every edge the algorithm branches on: zeros, ones, single bits and their neighbours.
 */
TEST(
  X87Division,
  EdgeWordsDivideExactly
)
{
  u64 words[2 + 64 * 3];
  std::size_t count = 0;
  words[count++] = 0;
  words[count++] = ~u64{0};
  for (int bit = 0; bit < 64; ++bit) {
    const u64 power = u64{1} << bit;
    words[count++] = power;
    words[count++] = power - 1;
    words[count++] = ~power;
  }
  ASSERT_EQ(count, std::size(words));
  u64 wrong = 0;
  for (const u64 d1 : words) {
    for (const u64 d0 : words) {
      const u128 d = kTop | (static_cast<u128>(d1) << 64) | d0;
      for (const u64 n1 : words) {
        const u128 n = (static_cast<u128>(n1) << 64) | d0;
        wrong += IsExact(n < d ? n : n - d, d) ? 0 : 1;
      }
      wrong += IsExact(d - 1, d) ? 0 : 1;
    }
  }
  EXPECT_EQ(wrong, 0u);
}

TEST(
  X87Division,
  RandomOperandsDivideExactly
)
{
  u64 state = 0x9E3779B97F4A7C15ull;
  const auto next = [&state] {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
  };
  u64 wrong = 0;
  for (int i = 0; i < 2'000'000; ++i) {
    const u128 d = kTop | (static_cast<u128>(next()) << 64) | next();
    const u128 n = (static_cast<u128>(next()) << 64) | next();
    wrong += IsExact(n < d ? n : n - d, d) ? 0 : 1;
  }
  EXPECT_EQ(wrong, 0u);
}
