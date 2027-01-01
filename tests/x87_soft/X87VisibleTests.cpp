// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87 where the compiler sees a routine's body and a caller's constants together,
// as with link-time optimization. It then folds operations, and a routine that relies on a side effect of one (a
// sticky flag) returns a wrong result. Built twice: with the source included here, and with it linked by ThinLTO.

#if SCFA_X87_VISIBLE_SOURCE
#include "X87SoftTesting.cpp"
#include "legacy/math/x87/X87SoftAngles.cpp"
#include "legacy/math/x87/X87SoftArithmetic.cpp"
#include "legacy/math/x87/X87SoftLogExp.cpp"
#include "legacy/math/x87/X87SoftTrig.cpp"
#else
#include "legacy/math/X87Soft.h"
#include "platform/NanSign.h"
#endif

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <type_traits>
#include <utility>

namespace
{
  namespace x87 = fa::x87;

  /**
   * Ordinary operands, both ends of the float range, and values whose squares or products leave it.
   */
  constexpr float kInputs[] = {
    0.0f,
    -0.0f,
    1.0f,
    -1.0f,
    0.5f,
    2.5f,
    0x1.921fb6p+1f,
    -0x1.921fb6p+0f,
    0x1.4p-3f,
    0x1p-80f,
    0x1p65f,
    -0x1p70f,
    0x1p-126f,
    0x1p-149f,
    0x1.fffffep127f,
    std::numeric_limits<float>::infinity(),
    -std::numeric_limits<float>::infinity(),
    std::numeric_limits<float>::quiet_NaN(),
  };
  constexpr std::size_t kCount = std::size(kInputs);

  /**
   * The routines take and give numbers as the engine holds them, the exact model has a PC's (platform/NanSign.h).
   */
  template <class T>
  void ExpectSameBits(
    const T fast,
    const T exact,
    const char* const routine,
    const std::size_t input
  )
  {
    using Word = std::conditional_t<sizeof(T) == sizeof(float), std::uint32_t, std::uint64_t>;
    EXPECT_EQ(std::bit_cast<Word>(platform::NanToPc(fast)), std::bit_cast<Word>(exact))
      << routine << ", input " << input;
  }

  /**
   * An operand of the engine for the exact model. The compiler does not know it, so the model cannot be folded along.
   */
  [[nodiscard]] float Unknown(
    const float x
  )
  {
    volatile float value = platform::NanToPc(x);
    return value;
  }

  template <std::size_t kIndex>
  void CompareAt()
  {
    constexpr float x = platform::NanFromPc(kInputs[kIndex]);
    constexpr float y = platform::NanFromPc(kInputs[(kIndex + 5) % kCount]);
    constexpr float z = platform::NanFromPc(kInputs[(kIndex + 11) % kCount]);
    const float ux = Unknown(x);
    const float uy = Unknown(y);
    const float uz = Unknown(z);
#define SCFA_COMPARE(routine, constants, unknowns)                                                                     \
  ExpectSameBits(x87::routine constants, x87::testing::routine##Exact unknowns, #routine, kIndex)
    SCFA_COMPARE(Sinf, (x), (ux));
    SCFA_COMPARE(Cosf, (x), (ux));
    SCFA_COMPARE(Tanf, (x), (ux));
    SCFA_COMPARE(Atan2f, (y, x), (uy, ux));
    SCFA_COMPARE(Acos, (x), (ux));
    SCFA_COMPARE(Asin, (x), (ux));
    SCFA_COMPARE(Acosf, (x), (ux));
    SCFA_COMPARE(Asinf, (x), (ux));
    SCFA_COMPARE(Pow, (x, y), (ux, uy));
    SCFA_COMPARE(Atan2Difference, (x, y, z, x), (ux, uy, uz, ux));
    SCFA_COMPARE(Atan2Plus, (x, y, z), (ux, uy, uz));
    SCFA_COMPARE(SinTimesCos, (x, y), (ux, uy));
    SCFA_COMPARE(CosTimesCos, (x, y), (ux, uy));
    SCFA_COMPARE(SinOfProductTimes, (x, y, z), (ux, uy, uz));
    SCFA_COMPARE(IntrinsicExp, (x), (ux));
    SCFA_COMPARE(IntrinsicLn, (x), (ux));
    SCFA_COMPARE(IntrinsicLog10, (x), (ux));
    SCFA_COMPARE(IntrinsicLnQuotient, (x, y), (ux, uy));
    SCFA_COMPARE(ScaledLnQuotient, (x, y, z), (ux, uy, uz));
    SCFA_COMPARE(TwisterWordInRange, (x, y, 0x9E3779B9u), (ux, uy, 0x9E3779B9u));
    SCFA_COMPARE(BilinearHeight, (x, y, z, x, 0.25f, 0.75f), (ux, uy, uz, ux, Unknown(0.25f), Unknown(0.75f)));

    constexpr float lanes[3][3] = {{x, 0.0f, 0.0f}, {x, y, z}, {0.0f, z, x}};
    for (const auto& vector : lanes) {
      const float unknown[3] = {Unknown(vector[0]), Unknown(vector[1]), Unknown(vector[2])};
      SCFA_COMPARE(VectorLengthZYX, (vector), (unknown));
    }
    // {x, 0, 0} spelled as a constant, which is what folds the whole sum of squares.
    constexpr float alone[3] = {x, 0.0f, 0.0f};
    const float unknownAlone[3] = {ux, 0.0f, 0.0f};
    SCFA_COMPARE(VectorLengthZYX, (alone), (unknownAlone));
#undef SCFA_COMPARE
  }
} // namespace

TEST(
  X87Visible,
  ConstantOperandsGiveTheExactBits
)
{
  []<std::size_t... kIndex>(std::index_sequence<kIndex...>) {
    (CompareAt<kIndex>(), ...);
  }(std::make_index_sequence<kCount>{});
}

/**
 * Calls next to each other share their common operations, so a flag one of them would set may already be cleared.
 */
TEST(
  X87Visible,
  NeighbouringCallsGiveTheExactBits
)
{
  for (const float x : {0x1p65f, 0x1p-80f, 0x1.8p64f, 3.0f}) {
    const float base = Unknown(x);
    std::array<float, 3> fast;
    for (int i = 0; i < 3; ++i) {
      const float lanes[3] = {base, static_cast<float>(i), static_cast<float>(i)};
      fast[i] = fa::x87::VectorLengthZYX(lanes);
    }
    for (int i = 0; i < 3; ++i) {
      const float lanes[3] = {base, Unknown(static_cast<float>(i)), Unknown(static_cast<float>(i))};
      ExpectSameBits(fast[i], fa::x87::testing::VectorLengthZYXExact(lanes), "VectorLengthZYX", i);
    }
  }
}
