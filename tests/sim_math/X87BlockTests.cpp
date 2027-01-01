// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The x87 blocks of the 32-bit engine, inlined between SSE instructions as ThinLTO inlines them. Rosetta computed with
// a wrong register after some of them (src/legacy/math/X87Block.h).
//
// Run by itself a test here shows that only under Rosetta, that is with this program under Wine on a Mac with Apple
// silicon: a processor passes with and without the cure. So the link of the program looks at its code
// (cmake/ScfaX87Registers.cmake), and that fails without the cure on every computer.

#include "legacy/math/X87Block.h"
#include "legacy/math/X87Math.h"

#include <gtest/gtest.h>

#include <cstdint>

namespace
{
  [[gnu::always_inline]] inline float ArcTangent(
    const float y,
    const float x
  )
  {
    float result;
    SCFA_X87(
      "flds %[y]\n"
      "flds %[x]\n"
      "fpatan\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [y] "m"(y),
      [x] "m"(x)
    );
    return result;
  }

  [[gnu::always_inline]] inline float Root(
    const float x
  )
  {
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fsqrt\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
  }

  [[gnu::always_inline]] inline float Quotient(
    const float x,
    const float y
  )
  {
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fdivs %[y]\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x),
      [y] "m"(y)
    );
    return result;
  }

  [[gnu::always_inline]] inline float Tangent(
    const float x
  )
  {
    float result;
    SCFA_X87(
      "flds %[x]\n"
      "fptan\n"
      "fstp %%st\n"
      "fstps %[result]\n",
      ([result] "=m"(result)),
      [x] "m"(x)
    );
    return result;
  }

  /**
   * `held` is a scalar SSE result that is needed again after the block, and the block reads what SSE has just stored:
   * the shape of `CalculateFiringPitch` (src/moho/ai/CAimManipulator.cpp), whose low angle came out wrong. The two
   * operands have different formulas, so that the compiler does not compute both at once before the first block.
   */
  template <typename Block>
  [[gnu::noinline]] void AroundBlock(
    const double value,
    const float distance,
    const float divisor,
    const Block& block,
    float& first,
    float& second
  )
  {
    const float held = static_cast<float>(value);
    first = block((held + distance) / divisor);
    second = block(distance * held - divisor);
  }

  /**
   * Runs `block` in that shape, and again with nothing held: each block then stands alone in a function.
   */
  template <typename Block>
  int WrongOnes(
    const Block& block
  )
  {
    struct Alone
    {
      [[gnu::noinline]] static float Of(
        const Block& block,
        const float x
      )
      {
        return block(x);
      }
    };
    int wrong = 0;
    for (int n = 1; n <= 2000; ++n) {
      const float distance = 40.0f + 0.003f * static_cast<float>(n);
      const float divisor = 3.0f + 0.001f * static_cast<float>(n);
      const double value = 34.28288 + 0.0025 * n;
      float first = 0.0f;
      float second = 0.0f;
      AroundBlock(value, distance, divisor, block, first, second);
      const volatile float held = static_cast<float>(value);
      const volatile float sum = held + distance;
      const volatile float product = distance * held;
      wrong += first != Alone::Of(block, sum / divisor) || second != Alone::Of(block, product - divisor) ? 1 : 0;
    }
    return wrong;
  }
} // namespace

TEST(
  X87Block,
  AValueHeldInARegisterOutlivesIt
)
{
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return ArcTangent(x, 1.0f);
  }),
    0
  ) << "fpatan";
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return Root(x);
  }),
    0
  ) << "fsqrt";
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return Quotient(x, 0.7f);
  }),
    0
  ) << "fdiv";
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return Tangent(x);
  }),
    0
  ) << "fptan";
}

/**
 * The engine's own helpers, which ThinLTO inlines here.
 */
TEST(
  X87Block,
  AValueHeldOutlivesTheHelpers
)
{
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return fa::atan2(x, 1.0f);
  }),
    0
  ) << "fa::atan2";
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return fa::sin(x);
  }),
    0
  ) << "fa::sin";
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return fa::cos(x);
  }),
    0
  ) << "fa::cos";
  EXPECT_EQ(
    WrongOnes([](const float x) {
    return fa::IntrinsicLn(x + 1.0f);
  }),
    0
  ) << "fa::IntrinsicLn";
}
