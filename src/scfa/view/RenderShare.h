// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the size that the 3D picture is drawn at, as a share of the window's width and
// height (docs/graphics/RESOLUTION_AND_SIZE.md, "How it works"). Numbers alone, as all of scfa/view: what the
// graphics card takes stands in scfa/gal/backends/common/RenderScale.h, and Adaptive's choice from frame to frame in
// DynamicResolution.h beside it.

#include <algorithm>
#include <cmath>

namespace scfa::view
{
  /**
   * The largest share of the window's width and height the world is drawn at.
   */
  inline constexpr float kLargestRenderShare = 2.0f;

  /**
   * The smallest one: a ninth of the pixels. Temporal anti-aliasing rebuilds the rest from the last frames.
   */
  inline constexpr float kSmallestRenderShare = 1.0f / 3.0f;

  /**
   * @brief Whether a share of the window is so close to 1 that the world is drawn at the window's size.
   */
  [[nodiscard]] constexpr bool DrawsAtWindowSize(
    const float share
  ) noexcept
  {
    return !(share < 0.999f || share > 1.001f); // one pixel in a thousand is not worth a pass; true for no number
  }

  /**
   * Fraction of the window's width and height the world is drawn at, from `ren_RenderScale` (kSmallestRenderShare to
   * kLargestRenderShare; 1, or anything that is not a number, draws at the window's size and nothing extra).
   */
  [[nodiscard]] inline float RenderScaleFactorFor(
    const float requested
  ) noexcept
  {
    return DrawsAtWindowSize(requested) ? 1.0f : std::clamp(requested, kSmallestRenderShare, kLargestRenderShare);
  }

  /**
   * About how many pixels of world `ren_RenderScaleHighest` 0 (Automatic) draws at most: between 720p and 1080p.
   */
  inline constexpr float kAutomaticRenderPixels = 1.5e6f;

  /**
   * Automatic's fraction for a view of this size: 1 up to kAutomaticRenderPixels, else what leaves about that many. A
   * phone's screen has 2.5 to 4.5 million pixels and can change its resolution at any time; a fixed share would be too
   * much on one setting of it or too little on the other.
   */
  [[nodiscard]] inline float AutomaticRenderScale(
    const float width,
    const float height
  ) noexcept
  {
    const float pixels = width * height;
    return pixels > kAutomaticRenderPixels ? std::sqrt(kAutomaticRenderPixels / pixels) : 1.0f;
  }

  /**
   * @brief The share of each side of the window that Default (`ren_RenderScale` below 0) draws, before its limit.
   */
  inline constexpr float kDefaultRenderShare = 0.75f;

  /**
   * @brief Default's share of each side of a window: kDefaultRenderShare, but at least Full HD, and never more than the
   * window has.
   *
   * The long side is held to 1920 pixels and the short one to 1080, so a display turned on its side counts as the same
   * one, and a very wide one keeps 1080 lines. One share for both sides keeps the picture's shape.
   *
   * | Window | Picture |
   * |---|---|
   * | 3840x2160 | 2880x1620 |
   * | 3440x1440 | 2580x1080 |
   * | 2560x1440 | 1920x1080 |
   * | 1920x1080 and smaller | the window's own size |
   */
  [[nodiscard]] inline float DefaultRenderShare(
    const int windowWidth,
    const int windowHeight
  ) noexcept
  {
    const int longSide = std::max(windowWidth, windowHeight);
    const int shortSide = std::min(windowWidth, windowHeight);
    if (shortSide <= 0) {
      return 1.0f;
    }
    const float fullHd = std::max(1920.0f / static_cast<float>(longSide), 1080.0f / static_cast<float>(shortSide));
    return std::min(1.0f, std::max(kDefaultRenderShare, fullHd));
  }

  /**
   * @brief The size chosen for the 3D picture as a share of the window's, for each side: 1 without such a size.
   */
  struct PictureSizeShare
  {
    float ofWindow = 1.0f;
  };

  /**
   * @brief The share of each side of a window that draws as many pixels as a picture of the size asked for.
   *
   * One share for both sides, so the picture has the window's shape whatever shape was asked for.
   * @param pictureWidth,pictureHeight The size asked for, in pixels; `0` when none is.
   * @param windowWidth,windowHeight The window's size in pixels.
   * @return Above 0, and 1 at most: never more than the window has.
   */
  [[nodiscard]] inline PictureSizeShare PictureShare(
    const int pictureWidth,
    const int pictureHeight,
    const int windowWidth,
    const int windowHeight
  ) noexcept
  {
    const float picture = static_cast<float>(pictureWidth) * static_cast<float>(pictureHeight);
    const float window = static_cast<float>(windowWidth) * static_cast<float>(windowHeight);
    return {pictureWidth > 0 && pictureHeight > 0 && picture < window ? std::sqrt(picture / window) : 1.0f};
  }

  /**
   * @brief The render scale a view asks for, before RenderScaleWithin's limits.
   *
   * The size chosen for full screen comes first, as if the display had been switched to it. The setting is a share of
   * that picture.
   * @param setting REN_RenderScaleSetting: a share, 0 (Automatic) or below 0 (Default).
   * @param picture PictureShare of the window. Automatic takes the smaller of its own picture and this one.
   * @param windowWidth,windowHeight The window's size in pixels, from which Default works out its share.
   * @param viewWidth,viewHeight The view's size in pixels, which Automatic goes by.
   */
  [[nodiscard]] inline float RequestedRenderScale(
    const float setting,
    const PictureSizeShare picture,
    const int windowWidth,
    const int windowHeight,
    const float viewWidth,
    const float viewHeight
  ) noexcept
  {
    if (setting == 0.0f) {
      return std::min(AutomaticRenderScale(viewWidth, viewHeight), picture.ofWindow);
    }
    if (setting > 0.0f) {
      return setting * picture.ofWindow;
    }
    const auto side = [picture](const int pixels) {
      return static_cast<int>(std::lround(static_cast<float>(pixels) * picture.ofWindow));
    };
    return picture.ofWindow * DefaultRenderShare(side(windowWidth), side(windowHeight));
  }

  /**
   * @brief RenderScaleFactorFor's limits for a share of the window, taken from the picture that was chosen: from
   * kSmallestRenderShare of it to kLargestRenderShare.
   *
   * The smallest share is one of the picture, not of the window: a picture of 960x540 on a display of 3840x2160 is a
   * quarter of it, and must not be drawn at 1280x720.
   * @param requested RequestedRenderScale, or less.
   * @param picture PictureShare of the window.
   */
  [[nodiscard]] inline float RenderScaleWithin(
    const float requested,
    const PictureSizeShare picture
  ) noexcept
  {
    const float share = RenderScaleFactorFor(requested / picture.ofWindow) * picture.ofWindow;
    return DrawsAtWindowSize(share) ? 1.0f : share;
  }
} // namespace scfa::view
