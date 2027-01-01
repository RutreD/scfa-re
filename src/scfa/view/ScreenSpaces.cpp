// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/view/ScreenSpaces.h"

#include <algorithm>
#include <cstdint>

namespace scfa::view
{
  namespace
  {
    [[nodiscard]] bool HasArea(
      const Extent extent
    ) noexcept
    {
      return extent.width > 0 && extent.height > 0;
    }

    /**
     * The largest area of the window with the picture's shape. Where the two shapes are the same to the nearest pixel,
     * of the window or of the picture, it is the whole window: 1280x720 fills 1366x768, and that fills 1920x1080,
     * without a bar one pixel wide.
     */
    [[nodiscard]] Area Fit(
      const Extent window,
      const Extent picture
    ) noexcept
    {
      if (!HasArea(window) || !HasArea(picture)) {
        return {0, 0, window.width, window.height};
      }
      const auto rounded = [](const std::int64_t size, const std::int64_t of, const std::int64_t to) {
        return static_cast<int>((2 * size * to + of) / (2 * of));
      };
      const int heightAtFullWidth = rounded(window.width, picture.width, picture.height);
      const int widthAtFullHeight = rounded(window.height, picture.height, picture.width);
      const bool sameShape = heightAtFullWidth == window.height || widthAtFullHeight == window.width ||
        rounded(picture.width, window.width, window.height) == picture.height ||
        rounded(picture.height, window.height, window.width) == picture.width;
      Extent area = window;
      if (!sameShape) {
        if (heightAtFullWidth < window.height) {
          area.height = std::max(heightAtFullWidth, 1);
        } else {
          area.width = std::max(widthAtFullHeight, 1);
        }
      }
      return {(window.width - area.width) / 2, (window.height - area.height) / 2, area.width, area.height};
    }

    /**
     * The pixel of a row of `to` under the middle of pixel `value` of a row of `from`, both rows equally long.
     */
    [[nodiscard]] int PixelUnder(
      const int value,
      const int from,
      const int to
    ) noexcept
    {
      if (from <= 0) {
        return value;
      }
      const std::int64_t place = (2 * static_cast<std::int64_t>(value) + 1) * to;
      const std::int64_t length = 2 * static_cast<std::int64_t>(from);
      return static_cast<int>(place >= 0 ? place / length : -((-place + length - 1) / length));
    }
  } // namespace

  ScreenSpaces::ScreenSpaces(
    const Extent window,
    const Extent picture
  ) noexcept
    : mWindow(window)
    , mPicture(picture)
    , mArea(Fit(window, picture))
  {}

  float ScreenSpaces::Enlargement() const noexcept
  {
    return mPicture.width > 0 ? static_cast<float>(mArea.width) / static_cast<float>(mPicture.width) : 1.0f;
  }

  float ScreenSpaces::ScaleInPicture(
    const float displayScale
  ) const noexcept
  {
    return Fitted() ? std::max(displayScale / Enlargement(), 1.0f) : displayScale;
  }

  bool ScreenSpaces::ShowsPicture(
    const Point window
  ) const noexcept
  {
    return window.x >= mArea.x && window.y >= mArea.y && window.x < mArea.x + mArea.width &&
      window.y < mArea.y + mArea.height;
  }

  Point ScreenSpaces::ToPicture(
    const Point window
  ) const noexcept
  {
    const auto under = [](const int value, const int size, const int pictureSize) {
      if (value == 0) {
        return 0;
      }
      return size > 0 && value == size - 1 ? pictureSize - 1 : PixelUnder(value, size, pictureSize);
    };
    return {
      under(window.x - mArea.x, mArea.width, mPicture.width), under(window.y - mArea.y, mArea.height, mPicture.height)
    };
  }

  Point ScreenSpaces::ToNearestInPicture(
    const Point window
  ) const noexcept
  {
    const Point point = ToPicture(window);
    return {
      std::clamp(point.x, 0, std::max(mPicture.width - 1, 0)), std::clamp(point.y, 0, std::max(mPicture.height - 1, 0))
    };
  }

  Point ScreenSpaces::ToWindow(
    const Point picture
  ) const noexcept
  {
    return {
      mArea.x + PixelUnder(picture.x, mPicture.width, mArea.width),
      mArea.y + PixelUnder(picture.y, mPicture.height, mArea.height)
    };
  }

  Area ScreenSpaces::AreaInWindow(
    const Area& picture
  ) const noexcept
  {
    const Point first = ToWindow(Point{picture.x, picture.y});
    const Point next = ToWindow(Point{picture.x + picture.width, picture.y + picture.height});
    return {first.x, first.y, next.x - first.x, next.y - first.y};
  }
} // namespace scfa::view
