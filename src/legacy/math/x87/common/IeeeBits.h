// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): a double as its bits.
#pragma once

#include "legacy/math/x87/common/WideInt.h"

#include <bit>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  [[nodiscard, gnu::always_inline]] inline u64 Bits(
    const double a
  ) noexcept
  {
    return std::bit_cast<u64>(a);
  }

  [[nodiscard, gnu::always_inline]] inline double FromBits(
    const u64 bits
  ) noexcept
  {
    return std::bit_cast<double>(bits);
  }

  /**
   * 2^n, -1022 <= n <= 1023.
   */
  [[nodiscard, gnu::always_inline]] inline double PowerOfTwo(
    const i64 n
  ) noexcept
  {
    return FromBits(static_cast<u64>(n + 1023) << 52);
  }
} // namespace fa::x87::detail
