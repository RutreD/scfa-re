// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: where the performance panel stands once the player has moved it. Arithmetic
// alone, in the pixels of the picture; PerformancePanel.cpp asks the mouse, the preferences and the screen.

#include <algorithm>
#include <cmath>
#include <optional>

namespace moho::perfpanel
{
  /**
   * A width and a height in pixels.
   */
  struct Size
  {
    float width = 0.0f;
    float height = 0.0f;
  };

  /**
   * The panel's upper right corner, in pixels. The corner with the keys: they stay under the mouse while the small
   * window becomes the large one.
   */
  struct Corner
  {
    float right = 0.0f;
    float top = 0.0f;
  };

  /**
   * The same corner as shares of the screen's width and height, so that it holds in every resolution.
   */
  struct Place
  {
    float right = 0.0f;
    float top = 0.0f;
  };

  /**
   * What the preferences say. Nothing where they hold none, or no share of a screen.
   */
  [[nodiscard]] inline std::optional<Place> PlaceFrom(
    const float right,
    const float top
  ) noexcept
  {
    const auto isShare = [](const float value) {
      return value >= 0.0f && value <= 1.0f; // false for what is no number
    };
    return isShare(right) && isShare(top) ? std::optional(Place{right, top}) : std::nullopt;
  }

  /**
   * The nearest corner that keeps the whole panel on the screen; of one that is too large, the corner with the keys.
   */
  [[nodiscard]] inline Corner KeptOnScreen(
    const Corner corner,
    const Size panel,
    const Size screen
  ) noexcept
  {
    return {
      std::min(std::max(corner.right, panel.width), screen.width),
      std::max(std::min(corner.top, screen.height - panel.height), 0.0f),
    };
  }

  /**
   * Where a panel of this size stands. The place itself stays: a smaller panel goes back to it.
   */
  [[nodiscard]] inline Corner CornerAt(
    const Place place,
    const Size panel,
    const Size screen
  ) noexcept
  {
    const Corner corner{std::round(place.right * screen.width), std::round(place.top * screen.height)};
    return KeptOnScreen(corner, panel, screen);
  }

  /**
   * The mouse holds the panel by its handle.
   */
  class Drag
  {
  public:
    Drag(
      const float x,
      const float y,
      const Corner corner
    ) noexcept
      : mFromX(corner.right - x)
      , mFromY(corner.top - y)
      , mStartX(x)
      , mStartY(y)
    {}

    /**
     * The mouse is at (`x`, `y`): where the panel is to stand. Nothing until the mouse has left its first pixel.
     */
    [[nodiscard]] std::optional<Place> To(
      const float x,
      const float y,
      const Size panel,
      const Size screen
    ) noexcept
    {
      mMoved = mMoved || x != mStartX || y != mStartY;
      if (!mMoved || screen.width <= 0.0f || screen.height <= 0.0f) {
        return std::nullopt;
      }
      const Corner corner = KeptOnScreen({x + mFromX, y + mFromY}, panel, screen);
      return Place{corner.right / screen.width, corner.top / screen.height};
    }

    [[nodiscard]] bool Moved() const noexcept
    {
      return mMoved;
    }

  private:
    float mFromX;
    float mFromY;
    float mStartX;
    float mStartY;
    bool mMoved = false;
  };
} // namespace moho::perfpanel
