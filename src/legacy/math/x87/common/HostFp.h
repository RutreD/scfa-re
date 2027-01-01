// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the host's floating-point operations the software x87 rests on: the fused multiply-add and
// the square root, each rounded once, and what the compiler may not do to them.
#pragma once

#pragma clang fp contract(off)

// GUARDED(sim-parity): nothing that lets the compiler rearrange or approximate floating-point math reaches these files.
//   Why: the kernels split numbers into exact sums ((v + c) - c, a - b * c), which such a setting cancels, and the
//     stored bits then differ between players.
//   Evidence: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#compiler-settings
//   Guard: this block, and x87_compile_commands for the options no macro shows:
//     https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Commands.cmake
//   To change it: do not. A faster form must be written in the kernels, where its error is bounded.
#if defined(__FAST_MATH__) || defined(__ASSOCIATIVE_MATH__) || defined(__RECIPROCAL_MATH__) ||                         \
  defined(__NO_SIGNED_ZEROS__) || (defined(__FINITE_MATH_ONLY__) && __FINITE_MATH_ONLY__) ||                           \
  (defined(__ROUNDING_MATH__) && __ROUNDING_MATH__) || (defined(__FLT_EVAL_METHOD__) && __FLT_EVAL_METHOD__ != 0)
#error "The software x87 needs precise floating-point math: docs/development/X87_MATH.md, Compiler settings"
#endif

namespace fa::x87::detail
{
  /**
   * @brief Whether Fma() is one instruction of the target.
   *
   * Without one the compiler calls the host library's `fma`, and not every library rounds it once
   * (Android's does not below the normal range). Only the fast paths use Fma(), and they are then not
   * taken. The x86-64 baseline has none; ARM64 always does.
   */
#if defined(__ARM_FEATURE_FMA) || defined(__FMA__) // math/rounding#x87-in-software
  inline constexpr bool kHardwareFma = true;
#else
  inline constexpr bool kHardwareFma = false;
#endif
#if SCFA_ARCH_ARM64
  /**
   * Every ARM64 processor has it. Without this macro the results stay the same and each call takes the exact
   * model's 60 to 260 ns instead of 1 to 12 (Apple M4).
   */
  static_assert(
    kHardwareFma,
    "ARM64 always has a fused multiply-add: without __ARM_FEATURE_FMA the software x87 loses every fast path "
    "(docs/development/X87_MATH.md, Compiler settings)"
  );
#endif

  /**
   * a * b + c rounded once. The elementwise builtin has no `errno`, so it is never a guarded call.
   */
  [[nodiscard, gnu::always_inline]] inline double Fma(
    const double a,
    const double b,
    const double c
  ) noexcept
  {
    return __builtin_elementwise_fma(a, b, c);
  }

  [[nodiscard, gnu::always_inline]] inline double Abs(
    const double a
  ) noexcept
  {
    return __builtin_elementwise_abs(a);
  }

  [[nodiscard, gnu::always_inline]] inline double Sqrt(
    const double a
  ) noexcept
  {
    return __builtin_elementwise_sqrt(a);
  }
} // namespace fa::x87::detail
