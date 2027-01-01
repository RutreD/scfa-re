// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_HdrBeginRect): where the head was drawn into since its clear, as far as every
// draw said so. The interface frames under the world view are a picture or two, so the float frame needs only their
// part of the head (HdrRenderer::BeginView). The prim batcher's draws and, with ren_HdrBeginUi, those of
// MsdfTextGpuRenderer say it. Header only: tests/render/HeadDrawsTests.cpp.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

#include "moho/render/ScreenCover.h"

namespace moho
{
  /**
   * The pixels of `view` that lines and triangles between these points can cover, with ScreenCover::kRoom round them.
   * `toClip` is for row vectors, row by row. The whole view when a point isn't in front of the eye or isn't a number.
   */
  template <class Point>
  [[nodiscard]] ScreenRect PointsCover(
    const float* const toClip,
    const Point* const points,
    const std::size_t count,
    const ScreenRect& view
  ) noexcept
  {
    if (count == 0U || view.Empty()) {
      return {};
    }
    const double width = static_cast<double>(view.right) - view.left;
    const double height = static_cast<double>(view.bottom) - view.top;
    constexpr double kFar = std::numeric_limits<double>::infinity();
    double low[2] = {kFar, kFar};
    double high[2] = {-kFar, -kFar};
    for (std::size_t index = 0; index < count; ++index) {
      const Point& point = points[index];
      const auto along = [&](const int column) {
        return static_cast<double>(point.mX) * toClip[column] + static_cast<double>(point.mY) * toClip[4 + column] +
          static_cast<double>(point.mZ) * toClip[8 + column] + static_cast<double>(toClip[12 + column]);
      };
      const double w = along(3);
      const double across = (along(0) / w * 0.5 + 0.5) * width;
      const double down = (0.5 - along(1) / w * 0.5) * height;
      if (!(w > 1.0e-6) || !std::isfinite(across) || !std::isfinite(down)) {
        return view;
      }
      low[0] = std::min(low[0], across);
      low[1] = std::min(low[1], down);
      high[0] = std::max(high[0], across);
      high[1] = std::max(high[1], down);
    }
    const auto pixel = [](const double at, const double size) {
      return static_cast<int>(std::clamp(at, 0.0, size));
    };
    constexpr double kRoom = ScreenCover::kRoom;
    return {
      view.left + pixel(std::floor(low[0]) - kRoom, width),
      view.top + pixel(std::floor(low[1]) - kRoom, height),
      view.left + pixel(std::ceil(high[0]) + kRoom, width),
      view.top + pixel(std::ceil(high[1]) + kRoom, height),
    };
  }

  /**
   * PointsCover of quads that hold their corners as `mX[4]`, `mY[4]` and one `mZ` (MsdfUiQuad); ren_HdrBeginUi.
   */
  template <class Quad>
  [[nodiscard]] ScreenRect QuadsCover(
    const float* const toClip,
    const Quad* const quads,
    const std::size_t count,
    const ScreenRect& view
  ) noexcept
  {
    struct Corner
    {
      float mX, mY, mZ;
    };
    ScreenRect rect{};
    for (std::size_t index = 0; index < count && rect != view; ++index) {
      const Quad& quad = quads[index];
      const Corner corners[4] = {
        {quad.mX[0], quad.mY[0], quad.mZ},
        {quad.mX[1], quad.mY[1], quad.mZ},
        {quad.mX[2], quad.mY[2], quad.mZ},
        {quad.mX[3], quad.mY[3], quad.mZ},
      };
      rect = rect.With(PointsCover(toClip, corners, 4U, view));
    }
    return rect;
  }

  /**
   * Counts the draws after the head's clear against those that said where they are.
   */
  class HeadDraws
  {
  public:
    [[nodiscard]] static HeadDraws& Get() noexcept
    {
      static HeadDraws sDraws;
      return sDraws;
    }

    /**
     * The head was cleared; `draws` is the frame's count of draws so far.
     */
    void Start(
      const std::uint32_t draws
    ) noexcept
    {
      mKnown = draws;
      mRect = {};
      mWatching = true;
    }

    /**
     * Draws that come from here on are not asked for their place.
     */
    void Stop() noexcept
    {
      mWatching = false;
    }

    [[nodiscard]] bool Watching() const noexcept
    {
      return mWatching;
    }

    /**
     * `drawn` draws that touch no pixel beside `rect`.
     */
    void Note(
      const std::uint32_t drawn,
      const ScreenRect& rect
    ) noexcept
    {
      if (drawn != 0U) {
        mKnown += drawn;
        mRect = mRect.With(rect);
      }
    }

    /**
     * What was drawn into since the clear, when all of the frame's `draws` said it: empty without any.
     */
    [[nodiscard]] std::optional<ScreenRect> Part(
      const std::uint32_t draws
    ) const noexcept
    {
      return draws == mKnown ? std::optional<ScreenRect>(mRect) : std::nullopt;
    }

  private:
    std::uint32_t mKnown = 0U;
    ScreenRect mRect{};
    bool mWatching = false;
  };
} // namespace moho
