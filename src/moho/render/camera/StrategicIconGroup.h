// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace moho
{
  /**
   * Whether a strategic icon is drawn in the group over all other unselected icons.
   *
   * Changed in our engine implementation: a radar contact that isn't identified never is, as that would tell that it is
   * something important. The original goes by the blueprint's priority alone.
   */
  [[nodiscard]] constexpr bool IsHighPriorityStrategicIcon(
    const std::uint8_t sortPriority,
    const bool isIdentified
  ) noexcept
  {
    return isIdentified && sortPriority < static_cast<std::uint8_t>('A');
  }
} // namespace moho
