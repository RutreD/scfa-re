// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: where a tool window opens whose saved place may be on a display that is gone.
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "platform/Window.h"

namespace moho
{
  /**
   * @brief A window or a display, in window units.
   */
  struct WindowArea
  {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    friend constexpr bool operator==(const WindowArea&, const WindowArea&) noexcept = default;
  };

  /**
   * @brief `saved` while enough of its title bar to drag it by lies on a display, else moved onto the nearest one.
   * @param displays The displays there now; none known leaves the window where it was saved.
   */
  [[nodiscard]] constexpr WindowArea PlaceOnDisplays(
    const WindowArea& saved,
    const std::span<const WindowArea> displays
  ) noexcept
  {
    constexpr int kTitle = 28;
    constexpr int kGrip = 80;
    const int width = std::max(saved.width, kGrip);
    const auto overlap =
      [](const std::int64_t a, const std::int64_t aSize, const std::int64_t b, const std::int64_t bSize) {
      return std::min(a + aSize, b + bSize) - std::max(a, b);
    };
    const WindowArea* nearest = nullptr;
    std::int64_t nearestDistance = 0;
    for (const WindowArea& display : displays) {
      const std::int64_t across = overlap(saved.x, width, display.x, display.width);
      const std::int64_t down = overlap(saved.y, kTitle, display.y, display.height);
      if (across >= kGrip && down >= kTitle / 2) {
        return saved;
      }
      // A negative overlap is the gap between the two.
      const std::int64_t distance = std::max<std::int64_t>(-across, 0) + std::max<std::int64_t>(-down, 0);
      if (nearest == nullptr || distance < nearestDistance) {
        nearest = &display;
        nearestDistance = distance;
      }
    }
    WindowArea placed = saved;
    if (nearest != nullptr) {
      const int height = std::max(saved.height, kTitle);
      // A window larger than the display starts at its near edge.
      placed.x = std::max(nearest->x, std::min(saved.x, nearest->x + nearest->width - width));
      placed.y = std::max(nearest->y, std::min(saved.y, nearest->y + nearest->height - height));
    }
    return placed;
  }

  /**
   * @brief `PlaceOnDisplays` with the displays there now; a negative size is not known.
   */
  [[nodiscard]] inline WindowArea PlaceOnDisplays(
    const WindowArea& saved
  )
  {
    std::vector<WindowArea> displays;
    for (const platform::window::DisplayInfo& display : platform::window::ListDisplays()) {
      displays.push_back({display.x, display.y, display.width, display.height});
    }
    return PlaceOnDisplays(saved, displays);
  }
} // namespace moho
