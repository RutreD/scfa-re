// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): Griff Enhanced's scroll at the view's edges
// (docs/playing/TOUCH_CONTROLS.md, "Griff Enhanced"): a finger that draws a selection box or takes a waypoint along
// moves the map on at the edge, as FAF's screen edge scroll does for a mouse on the window's edge pixel. When and how
// fast alone, for its tests (tests/touch/GriffEdgeTests.cpp).

#include <algorithm>
#include <cstdint>
#include <optional>

#include "moho/ui/GriffPlace.h"

namespace moho::griff::edge
{
  /**
   * How long a finger is at an edge before the map moves: one that only passes there, or ends its box, moves nothing.
   */
  constexpr std::int64_t kWaitMilliseconds = 200;
  /**
   * How far the map moves in a second, in parts of the view's shorter side: where a finger comes to the edge's zone,
   * and from the zone's outer half on, which a fingertip reaches without covering the edge.
   */
  constexpr float kSlowest = 0.3f;
  constexpr float kFastest = 1.2f;
  /**
   * The zone is at most this part of the view's shorter side: a small view keeps a middle that moves nothing.
   */
  constexpr float kMostOfView = 0.2f;
  /**
   * A longer frame moves the map as one of this length: no jump after a pause.
   */
  constexpr std::int64_t kLongestFrameMilliseconds = 100;

  /**
   * How far the map goes with the frame, in the picture's pixels to the right and down, as CameraImpl::CameraPan
   * takes it.
   */
  struct Pan
  {
    float x = 0;
    float y = 0;
  };

  /**
   * One drag's scroll.
   */
  class Scroll
  {
  public:
    /**
     * `zone`: how near an edge the finger is at it, in the picture's pixels.
     */
    explicit Scroll(
      const float zone
    )
      : mZone(zone)
    {}

    /**
     * A frame with the finger at this place in the view.
     */
    [[nodiscard]] Pan Step(
      const place::Box& view,
      const float x,
      const float y,
      const std::int64_t now
    )
    {
      const std::int64_t passed = mLast.has_value() ? now - *mLast : 0;
      mLast = now;
      const float side = (std::min)(view.right - view.left, view.bottom - view.top);
      const float zone = (std::min)(mZone, kMostOfView * side);
      if (zone <= 0) {
        return {};
      }
      const float step = side * static_cast<float>((std::min)(passed, kLongestFrameMilliseconds)) / 1000;
      return {
        .x = step * (mLeft.Speed(x - view.left, zone, now) - mRight.Speed(view.right - x, zone, now)),
        .y = step * (mTop.Speed(y - view.top, zone, now) - mBottom.Speed(view.bottom - y, zone, now)),
      };
    }

  private:
    struct Edge
    {
      /**
       * The finger has been away from the edge in this drag: one that began there draws along the edge at first.
       */
      bool away = false;
      std::optional<std::int64_t> since;

      [[nodiscard]] float Speed(
        const float distance,
        const float zone,
        const std::int64_t now
      )
      {
        if (distance >= zone) {
          away = true;
          since.reset();
          return 0;
        }
        if (!away) {
          return 0;
        }
        if (!since.has_value()) {
          since = now;
        }
        if (now - *since < kWaitMilliseconds) {
          return 0;
        }
        const float depth = std::clamp((zone - distance) / (zone / 2), 0.0f, 1.0f);
        return kSlowest + (depth * (kFastest - kSlowest));
      }
    };

    float mZone;
    std::optional<std::int64_t> mLast;
    Edge mLeft;
    Edge mTop;
    Edge mRight;
    Edge mBottom;
  };
} // namespace moho::griff::edge
