// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>

namespace moho::meshdraw
{
  /**
   * The primitive limit applies to a draw. A single mesh larger than that limit
   * still needs one instance record, reused by each slice of the index buffer.
   */
  [[nodiscard]] constexpr std::int32_t InstanceBudget(
    const std::uint32_t primitiveLimit,
    const std::int32_t triangles
  ) noexcept
  {
    if (primitiveLimit == 0U || triangles <= 0) {
      return 0;
    }
    constexpr auto maxCount = static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
    const auto count = primitiveLimit / static_cast<std::uint32_t>(triangles);
    return static_cast<std::int32_t>(std::clamp(count, 1U, maxCount));
  }

  /**
   * A triangle list can be split anywhere between whole triangles. Keep the
   * requested LOD's absolute start, even when the pass is repeated. Limit the
   * multiplication before doing it, including on D3D9 drivers reporting UINT_MAX.
   */
  template <class Submit>
  inline void ForEachSlice(
    std::uint32_t first,
    const std::uint32_t indexCount,
    const std::uint32_t primitiveLimit,
    Submit&& submit
  )
  {
    if (
      primitiveLimit == 0U || indexCount < 3U || indexCount - 1U > std::numeric_limits<std::uint32_t>::max() - first
    ) {
      return;
    }
    std::uint32_t remaining = indexCount / 3U;
    while (remaining > primitiveLimit) {
      const std::uint32_t count = 3U * primitiveLimit;
      submit(first, count);
      first += count;
      remaining -= primitiveLimit;
    }
    submit(first, remaining * 3U);
  }
} // namespace moho::meshdraw
