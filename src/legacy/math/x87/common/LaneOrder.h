// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): whether lanes read at once instead of one by one can be told apart.
#pragma once

#include <cstddef>
#include <cstdint>

#pragma clang fp contract(off)

namespace fa::x87::detail
{
  /**
   * Whether `kLanes` floats stored at `out` in order start inside those at `in`: a stored lane is then read
   * as a later operand.
   */
  template <std::size_t kLanes>
  [[nodiscard, gnu::always_inline]] inline bool StoresAheadOfReads(
    const float* const out,
    const float* const in
  ) noexcept
  {
    constexpr std::uintptr_t kBytes = kLanes * sizeof(float);
    return reinterpret_cast<std::uintptr_t>(out) - reinterpret_cast<std::uintptr_t>(in) - 1 < kBytes - 1;
  }
} // namespace fa::x87::detail
