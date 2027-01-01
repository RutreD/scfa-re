// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the error of each fast kernel, and the margin of each decision that rests on it.
#pragma once

#include "legacy/math/x87/fast/Binary64.h"

#pragma clang fp contract(off)

/**
 * The kernels approximate the function to between 2^-43 and 2^-40, relative: a 24-bit rounding is then undecided
 * about thirty times in a million, and a more exact kernel would cost every call more than that. A result that a sum
 * may cancel gets 2^-47, and the arctangent stored as a double 2^-65. Polynomials are evaluated by [Estrin's
 * scheme](https://doi.org/10.1145/1460361.1460365), the logarithm and the exponential after [Tang
 * 1989](https://doi.org/10.1145/63522.214389).
 *
 * @pre `detail::kHardwareFma`, and round-to-nearest. The bounds assume `Fma` rounds once.
 */
namespace fa::x87::fast
{
  // ---- Error margins ------------------------------------------------------------------------------
  // A margin bounds the distance from the approximation to the register the model hands to the same rounding.
  // It counts ulps of the approximated double. An ulp is 2^-53 to 2^-52 of the value, so n ulps guarantee
  // only n units of 2^-53, relative. Every term below is in that unit and rounded up.
  //
  // GUARDED(sim-parity): a margin is never smaller than the sum of those errors.
  //   Why: a rounding decided too early stores another last bit than the exact model, and players'
  //     simulations diverge.
  //   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#keeping-the-margins
  //   Guard: X87Fast.HardCasesKeepTheExactBits fails when a margin is removed:
  //     https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87FastTests.cpp
  //   To change it: derive the new bound, run scfa_x87_fast_proof over everything, then update this block,
  //     its doc entry and its guard together.

  /**
   * The errors of one kernel's result.
   */
  struct KernelError
  {
    double truncation; ///< Derived: the series cut off, at the end of the reduced operand's range.
    double evaluation; ///< Derived: the roundings of the polynomial and of the table's entries.

    [[nodiscard]] constexpr double Sum() const noexcept
    {
      return truncation + evaluation;
    }
  };

  /**
   * Reduction adds nothing: Reduce() and the model take the same exact remainder by the 66-bit pi. Where they
   * choose neighbouring quadrants the angle shifts by pi66/2 - pi/2, 2^-68.7: part of `evaluation`.
   */
  constexpr KernelError kSineError{47.0, 8.0};
  constexpr KernelError kCosineError{690.0, 4.0};
  constexpr KernelError kArctangentError{3074.0, 58.0}; ///< Atan2() for a store.
  constexpr KernelError kArctangentSumError{2.7, 58.0}; ///< Atan2() for a sum.
  constexpr KernelError kUnitAngleError{924.0, 65.0};   ///< UnitAngle(), with the second order of its scaling.
  constexpr KernelError kLnError{3075.0, 9.0};          ///< Ln() for a store.
  constexpr KernelError kLnPowerError{0.1, 9.0};        ///< Ln() for a power.
  constexpr KernelError kExp2Error{3802.0, 4.0};

  constexpr double kRoundingError = 1.0; ///< Derived: one operation in double.
  constexpr double kConstantError = 0.5; ///< Derived: fldln2, fldlg2 or fldl2e as a double.

  /**
   * Measured: an instruction against the true function, 2^-62.
   * Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#error-bounds
   */
  constexpr double kInstructionError = 0x1p-9;

  /**
   * A sine or a cosine.
   */
  constexpr u64 kSineMargin = 1024;
  static_assert(kSineError.Sum() + kInstructionError <= kSineMargin);
  static_assert(kCosineError.Sum() + kInstructionError <= kSineMargin);

  /**
   * A sine over a cosine.
   */
  constexpr u64 kTangentMargin = 1024;
  static_assert(kSineError.Sum() + kCosineError.Sum() + kRoundingError + kInstructionError <= kTangentMargin);

  /**
   * The product of two sines or cosines.
   */
  constexpr u64 kSineProductMargin = 2048;
  static_assert(2 * (kCosineError.Sum() + kInstructionError) + kRoundingError <= kSineProductMargin);

  /**
   * A sine or cosine, times or under an exact operand.
   */
  constexpr u64 kSineTimesMargin = 1024;
  static_assert(kSineError.Sum() + kInstructionError + kRoundingError <= kSineTimesMargin);
  static_assert(kCosineError.Sum() + kInstructionError + kRoundingError <= kSineTimesMargin);

  /**
   * Atan2() for a store.
   */
  constexpr u64 kArctangentMargin = 8192;
  static_assert(kArctangentError.Sum() + kInstructionError <= kArctangentMargin);

  /**
   * UnitAngle(), and the sum with a multiple of pi.
   */
  constexpr u64 kUnitAngleMargin = 1024;
  static_assert(kUnitAngleError.Sum() + kInstructionError <= kUnitAngleMargin);

  /**
   * The high half of Atan2Pair(). Its low half is at most 1/2 ulp; the pair's own error and fpatan's follow.
   */
  constexpr u64 kPairHighMargin = 1;
  static_assert(0.5 + 0x1p-12 + kInstructionError <= kPairHighMargin);

  /**
   * Ln(), also times a constant and an operand.
   */
  constexpr u64 kLogMargin = 8192;
  static_assert(kLnError.Sum() + kConstantError + 2 * kRoundingError + kInstructionError <= kLogMargin);

  /**
   * The quotient of two logarithms.
   */
  constexpr u64 kLogQuotientMargin = 8192;
  static_assert(2 * (kLnError.Sum() + kInstructionError) + kRoundingError <= kLogQuotientMargin);

  /**
   * Exp2().
   */
  constexpr u64 kPowerMargin = 8192;
  static_assert(kExp2Error.Sum() + 2 * kInstructionError <= kPowerMargin);

  /**
   * The double product with fldl2e. No float's product comes near.
   */
  constexpr u64 kExpArgumentMargin = 4;
  static_assert(kConstantError + kRoundingError <= kExpArgumentMargin);

  // Relative margins, for the terms of a sum.

  /**
   * Atan2() for a sum.
   */
  constexpr double kArctangentRelative = 0x1p-47;
  static_assert((kArctangentSumError.Sum() + kInstructionError) * 0x1p-53 <= kArctangentRelative);

  /**
   * A sum in double, and the end of the interval that DecideFloatWithin() rounds.
   */
  constexpr double kRoundingRelative = 0x1.1p-52;
  static_assert(2 * kRoundingError * 0x1p-53 <= kRoundingRelative);

  /**
   * Ln(x) log2(e) y, and the end of the interval that DecideFloatWithin() rounds.
   */
  constexpr double kPowArgumentRelative = 0x1.ap-50;
  static_assert(
    (kLnPowerError.Sum() + kConstantError + 3 * kRoundingError + kInstructionError) * 0x1p-53 <= kPowArgumentRelative
  );

  /**
   * Atan2Pair(), 2^-65.
   */
  constexpr double kArctangent53Relative = 0x1.3p-62;
  static_assert(0x1p-65 + kInstructionError * 0x1p-53 <= kArctangent53Relative);
} // namespace fa::x87::fast
