// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

/**
 * x86's rule for the NaN that an operation gives, written out (https://github.com/Draiget/scfa-re/issues/978): the
 * first operand that is a NaN goes on, and without one the operation gives FFC00000. On x86-64 the tests that use this
 * compare the rule with the processor, and on ARM64 the engine with the rule.
 */
namespace nan_sign_tests
{
  inline constexpr std::array<std::uint32_t, 12> kNumbers{
    0x00000000u,
    0x80000000u,
    0x3F800000u,
    0xBF800000u,
    0x7F7FFFFFu,
    0xFF7FFFFFu,
    0x7F800000u,
    0xFF800000u,
    0x7FC00000u,
    0xFFC00000u,
    0x7FFFFFFFu,
    0xFFFFFFFFu
  };

  [[nodiscard]] inline std::uint32_t Bits(
    const float value
  )
  {
    return std::bit_cast<std::uint32_t>(value);
  }

  [[nodiscard]] inline std::uint32_t OnPc(
    const float result,
    const std::uint32_t first,
    const std::uint32_t second
  )
  {
    if (!std::isnan(result)) {
      return Bits(result);
    }
    if (std::isnan(std::bit_cast<float>(first))) {
      return first;
    }
    return std::isnan(std::bit_cast<float>(second)) ? second : 0xFFC00000u;
  }
} // namespace nan_sign_tests
