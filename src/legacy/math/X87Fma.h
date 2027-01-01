// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_FmaMath): the x87 routines with a sine, an arctangent, a logarithm or a
// power on an x86-64 processor's fused multiply-add, which takes a fraction of the time of the x87 unit's
// instructions. They are the fast paths of legacy/math/x87 and give an Intel x87 unit's bits on every processor.
//
// For legacy/math/X87Math.cpp alone, which asks Usable() and the switch before each call: the routines' instructions
// do not exist on every x86-64 processor.
#pragma once

namespace fa::x87::fma
{
  /**
   * Whether this processor and its system run the routines below: FMA3 and AVX, with the registers saved by the
   * system.
   */
  [[nodiscard]] bool Usable() noexcept;

  struct SineCosine
  {
    float sine;
    float cosine;
  };

  /**
   * @name As the routines of the same names in legacy/math/X87Soft.h, bit for bit.
   * @{
   */
  [[nodiscard]] float Sinf(float x) noexcept;
  [[nodiscard]] float Cosf(float x) noexcept;
  [[nodiscard]] SineCosine SinCosf(float x) noexcept;
  [[nodiscard]] float Tanf(float x) noexcept;
  [[nodiscard]] float Atan2f(float y, float x) noexcept;
  [[nodiscard]] double Acos(double x) noexcept;
  [[nodiscard]] double Asin(double x) noexcept;
  [[nodiscard]] float Acosf(float x) noexcept;
  [[nodiscard]] float Asinf(float x) noexcept;
  [[nodiscard]] double Pow(double x, double y) noexcept;
  [[nodiscard]] float Atan2Difference(float firstY, float firstX, float secondY, float secondX) noexcept;
  [[nodiscard]] float Atan2Plus(float y, float x, float addend) noexcept;
  [[nodiscard]] float SinTimesCos(float sinArg, float cosArg) noexcept;
  [[nodiscard]] float SinOfProductTimes(float a, float b, float factor) noexcept;
  void SlerpSphericalBlend(
    float* outLanes,
    const float* q1Lanes,
    const float* rhsLanes,
    float angle,
    float oneMinusT,
    float t
  ) noexcept;
  [[nodiscard]] float IntrinsicExp(float x) noexcept;
  [[nodiscard]] float IntrinsicLn(float x) noexcept;
  [[nodiscard]] float IntrinsicLog10(float x) noexcept;
  [[nodiscard]] float IntrinsicLnQuotient(float x, double base) noexcept;
  [[nodiscard]] float ScaledLnQuotient(float numerator, float denominator, float scale) noexcept;
  [[nodiscard]] float CosTimesCos(float firstArg, float secondArg) noexcept;
  /**
   * @}
   */

  /**
   * fmod(x, y) as x87::SmallRemainder gives it where the fused multiply-add is one instruction; false for the rest.
   */
  [[nodiscard]] bool SmallRemainder(double x, double y, double& remainder) noexcept;
} // namespace fa::x87::fma
