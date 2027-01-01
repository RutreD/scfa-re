// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #879): the core of the drawing code (docs/graphics/ARCHITECTURE.md).
// Numbers alone: no window, no graphics card and no class of the original game, so that each case is a test without
// them.

#include <cmath>

namespace scfa::view
{
  /**
   * @brief A width and a height in pixels.
   */
  struct Extent
  {
    int width = 0;
    int height = 0;

    friend constexpr bool operator==(const Extent&, const Extent&) noexcept = default;
  };

  /**
   * @brief A pixel, by its column and row.
   */
  struct Point
  {
    int x = 0;
    int y = 0;

    friend constexpr bool operator==(const Point&, const Point&) noexcept = default;
  };

  /**
   * @brief A rectangle of pixels: its first column and row, and its size.
   */
  struct Area
  {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    friend constexpr bool operator==(const Area&, const Area&) noexcept = default;
  };

  /**
   * @brief Where an area of a window's pixels lies on the screen, in the units that the window system places windows
   * in.
   * @param pixels The area, from the window's corner.
   * @param corner The window's corner on the screen, in those units.
   * @param pixelsPerUnit 2 on a Retina display, where a unit is a point; 1 on Windows and X11.
   */
  [[nodiscard]] inline Area ToScreenUnits(
    const Area& pixels,
    const Point corner,
    const float pixelsPerUnit
  ) noexcept
  {
    const float density = pixelsPerUnit > 0.0f ? pixelsPerUnit : 1.0f;
    const auto units = [density](const int value) {
      return static_cast<int>(std::lround(static_cast<float>(value) / density));
    };
    const int left = units(pixels.x);
    const int top = units(pixels.y);
    return {
      corner.x + left, corner.y + top, units(pixels.x + pixels.width) - left, units(pixels.y + pixels.height) - top
    };
  }

  /**
   * @brief The sizes of one frame, and the only conversions between them (docs/graphics/RESOLUTION_AND_SIZE.md,
   * "Spaces").
   *
   * The game draws a picture and the window shows it on an area of its own: as large as the picture's shape allows, in
   * the middle, with bars beside it where the window has another shape. A window of the picture's size shows it pixel
   * by pixel, and then each conversion gives back what it was given, also for a place outside.
   */
  class ScreenSpaces
  {
  public:
    ScreenSpaces() = default;
    ScreenSpaces(Extent window, Extent picture) noexcept;

    /**
     * @brief The window's client area, in the display's pixels.
     */
    [[nodiscard]] Extent Window() const noexcept
    {
      return mWindow;
    }
    /**
     * @brief The picture that the game draws and lays its interface out in.
     */
    [[nodiscard]] Extent Picture() const noexcept
    {
      return mPicture;
    }
    /**
     * @brief The part of the window that the picture covers.
     */
    [[nodiscard]] Area PictureArea() const noexcept
    {
      return mArea;
    }
    /**
     * @brief Whether the picture has another size than the window.
     */
    [[nodiscard]] bool Fitted() const noexcept
    {
      return mPicture != mWindow;
    }
    /**
     * @brief How many of the window's pixels one of the picture's is wide.
     */
    [[nodiscard]] float Enlargement() const noexcept;
    /**
     * @brief The display's scale for what is drawn in the picture: without the part that enlarging the picture does
     * already, so that it is as large on the display as in a picture of the window's size. At least 1 while the picture
     * has another size than the window.
     */
    [[nodiscard]] float ScaleInPicture(float displayScale) const noexcept;

    /**
     * @brief Whether a pixel of the window shows the picture, and not a bar.
     */
    [[nodiscard]] bool ShowsPicture(Point window) const noexcept;
    /**
     * @brief The picture's pixel at a pixel of the window; below 0 or past the last one beside the picture.
     *
     * The first and the last pixel of the area are always the picture's: made smaller, the middle of one lies further
     * in, and the mouse at the window's edge would not be at the picture's.
     */
    [[nodiscard]] Point ToPicture(Point window) const noexcept;
    /**
     * @brief The picture's pixel nearest to a pixel of the window: on a bar that of the edge it lies at.
     */
    [[nodiscard]] Point ToNearestInPicture(Point window) const noexcept;
    /**
     * @brief The window's pixel in the middle of a pixel of the picture.
     */
    [[nodiscard]] Point ToWindow(Point picture) const noexcept;
    /**
     * @brief The part of the window that shows a part of the picture.
     */
    [[nodiscard]] Area AreaInWindow(const Area& picture) const noexcept;

    friend bool operator==(const ScreenSpaces&, const ScreenSpaces&) noexcept = default;

  private:
    Extent mWindow;
    Extent mPicture;
    Area mArea;
  };
} // namespace scfa::view
