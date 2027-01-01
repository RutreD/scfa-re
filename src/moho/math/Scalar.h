// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Scalar helpers and constants of the geometry types (moho/math).
//
// The same expressions are kept so every result keeps its last bit: on x86 sqrt
// stays a CRT call under the simulation's 24-bit precision control
// (cmake/ScfaCodegen.cmake), and the trigonometric functions go to the same C
// library entry points as before.

#include "platform/NanSign.h"
#include <cfloat>
#include <cmath>

namespace moho::math
{
  template <class Real>
  inline constexpr Real kZeroTolerance = Real(1e-06);
  template <>
  inline constexpr float kZeroTolerance<float> = 1e-06f;
  template <>
  inline constexpr double kZeroTolerance<double> = 1e-08;

  template <class Real>
  inline constexpr Real kMaxReal = Real(0);
  template <>
  inline constexpr float kMaxReal<float> = FLT_MAX;
  template <>
  inline constexpr double kMaxReal<double> = DBL_MAX;

  template <class Real>
  inline constexpr Real kPi = Real(3.141592653589793);
  template <class Real>
  inline constexpr Real kHalfPi = Real(0.5) * kPi<Real>;

  [[nodiscard]] inline float Sqrt(
    const float value
  ) noexcept
  {
    return static_cast<float>(std::sqrt(static_cast<double>(value)));
  }

  [[nodiscard]] inline float InvSqrt(
    const float value
  ) noexcept
  {
    return static_cast<float>(1.0 / std::sqrt(static_cast<double>(value)));
  }

  [[nodiscard]] inline float FAbs(
    const float value
  ) noexcept
  {
    return static_cast<float>(platform::Abs(static_cast<double>(value)));
  }

  [[nodiscard]] constexpr float Sqr(
    const float value
  ) noexcept
  {
    return value * value;
  }

  /**
   * 1, -1, or 0 for zero and NaN.
   */
  [[nodiscard]] constexpr float Sign(
    const float value
  ) noexcept
  {
    if (value > 0.0f) {
      return 1.0f;
    }
    if (value < 0.0f) {
      return -1.0f;
    }
    return 0.0f;
  }

  /**
   * acos clamped to [0, PI]: 0 at or above 1, PI at or below -1 and for NaN.
   */
  [[nodiscard]] inline float ACos(
    const float value
  ) noexcept
  {
    if (-1.0f < value) {
      if (value < 1.0f) {
        return static_cast<float>(std::acos(static_cast<double>(value)));
      }
      return 0.0f;
    }
    return kPi<float>;
  }

  /**
   * asin clamped to [-PI/2, PI/2]: PI/2 at or above 1, -PI/2 at or below -1 and for NaN.
   */
  [[nodiscard]] inline float ASin(
    const float value
  ) noexcept
  {
    if (-1.0f < value) {
      if (value < 1.0f) {
        return static_cast<float>(std::asin(static_cast<double>(value)));
      }
      return kHalfPi<float>;
    }
    return -kHalfPi<float>;
  }

  [[nodiscard]] inline float ATan(
    const float value
  ) noexcept
  {
    return static_cast<float>(std::atan(static_cast<double>(value)));
  }

  [[nodiscard]] inline float ATan2(
    const float y,
    const float x
  ) noexcept
  {
    return static_cast<float>(std::atan2(static_cast<double>(y), static_cast<double>(x)));
  }

  [[nodiscard]] inline float Sin(
    const float value
  ) noexcept
  {
    return static_cast<float>(std::sin(static_cast<double>(value)));
  }

  [[nodiscard]] inline float Cos(
    const float value
  ) noexcept
  {
    return static_cast<float>(std::cos(static_cast<double>(value)));
  }
} // namespace moho::math
