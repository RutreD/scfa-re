// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the entries of legacy/math/x87/X87Soft*.cpp compiled a second time, as `fa::counted`,
// with every call of the exact model counted. An entry may try more than one fast path, so its own calls
// are the share that costs the model's time; the shipped entries carry no counter.
#pragma once

#include "legacy/math/X87Routines.h"
#include "legacy/math/X87Soft.h"
#include "legacy/math/x87/fast/AnglesAttempt.h"
#include "legacy/math/x87/fast/ArithmeticAttempt.h"
#include "legacy/math/x87/fast/LogExpAttempt.h"
#include "legacy/math/x87/fast/TrigAttempt.h"
#include "legacy/math/x87/model/Angles.h"
#include "legacy/math/x87/model/Arithmetic.h"
#include "legacy/math/x87/model/LogExp.h"
#include "legacy/math/x87/model/Trig.h"

#include <cstdint>

namespace fa::counted
{
  using namespace fa::x87;
  namespace detail = fa::x87::detail;
  namespace fast = fa::x87::fast;

  namespace testing
  {
    using namespace fa::x87::testing;
  }

  /**
   * Calls of the exact model by the entries below. One thread only.
   */
  inline std::uint64_t modelCalls = 0;

  /**
   * Stands in for `fa::x87::exact`.
   */
  namespace tallied
  {
#define SCFA_X87_TALLIED(NAME)                                                                                         \
  inline constexpr auto NAME = [](const auto... args) noexcept {                                                       \
    ++modelCalls;                                                                                                      \
    return fa::x87::exact::NAME(args...);                                                                              \
  };
    /**
     * For the models that store their results: `kOfEngine` as in x87/common/EngineNaN.h.
     */
#define SCFA_X87_TALLIED_STORE(NAME)                                                                                   \
  template <bool kOfEngine, class... Args>                                                                             \
  void NAME(const Args... args) noexcept                                                                               \
  {                                                                                                                    \
    ++modelCalls;                                                                                                      \
    fa::x87::exact::NAME<kOfEngine>(args...);                                                                          \
  }
    SCFA_X87_TALLIED(
      Sinf
    )
    SCFA_X87_TALLIED(
      Cosf
    )
    SCFA_X87_TALLIED(
      Tanf
    )
    SCFA_X87_TALLIED(
      Atan2f
    )
    SCFA_X87_TALLIED(
      Acos
    )
    SCFA_X87_TALLIED(
      Asin
    )
    SCFA_X87_TALLIED(
      Acosf
    )
    SCFA_X87_TALLIED(
      Asinf
    )
    SCFA_X87_TALLIED(
      Pow
    )
    SCFA_X87_TALLIED(
      Atan2Difference
    )
    SCFA_X87_TALLIED(
      Atan2Plus
    )
    SCFA_X87_TALLIED(
      SinTimesCos
    )
    SCFA_X87_TALLIED(
      CosTimesCos
    )
    SCFA_X87_TALLIED(
      SinOfProductTimes
    )
    SCFA_X87_TALLIED_STORE(
      SlerpSphericalBlend
    )
    SCFA_X87_TALLIED(
      IntrinsicExp
    )
    SCFA_X87_TALLIED(
      IntrinsicLn
    )
    SCFA_X87_TALLIED(
      IntrinsicLog10
    )
    SCFA_X87_TALLIED(
      IntrinsicLnQuotient
    )
    SCFA_X87_TALLIED(
      ScaledLnQuotient
    )
    SCFA_X87_TALLIED(
      Multiply
    )
    SCFA_X87_TALLIED(
      TwisterWordInRange
    )
    SCFA_X87_TALLIED(
      BilinearHeight
    )
    SCFA_X87_TALLIED(
      SubtractBilinearHeight
    )
    SCFA_X87_TALLIED_STORE(
      ScaleVectorMaxLength
    )
    SCFA_X87_TALLIED_STORE(
      ScaleVectorToLength
    )
    SCFA_X87_TALLIED_STORE(
      ScaleVector
    )
    SCFA_X87_TALLIED_STORE(
      ScaleVectorToLengthOf
    )
    SCFA_X87_TALLIED(
      BoxRadiusOnAxis
    )
    SCFA_X87_TALLIED(
      VectorLengthZYX
    )
#undef SCFA_X87_TALLIED
#undef SCFA_X87_TALLIED_STORE
  } // namespace tallied
} // namespace fa::counted

// The headers above are included already, so only the entries are compiled under the new names. The C names
// belong to the shipped build.
#pragma push_macro("SCFA_SOFT_X87")
#undef SCFA_SOFT_X87
#define SCFA_SOFT_X87 0
#define x87 counted
#define exact tallied
#include "legacy/math/x87/X87SoftAngles.cpp"
#include "legacy/math/x87/X87SoftArithmetic.cpp"
#include "legacy/math/x87/X87SoftLogExp.cpp"
#include "legacy/math/x87/X87SoftTrig.cpp"
#undef exact
#undef x87
#pragma pop_macro("SCFA_SOFT_X87")
