// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>
#include <vector>

#include "platform/Window.h"

namespace platform::window
{
  /**
   * @brief The rate in the key of a picture size (`1920,1080,60`), which the display's own does not have to match.
   *
   * A key is saved with the profile, so it stays the same when the display gets another rate. 60 is what the game's own
   * default has. Only for a display that is never switched: elsewhere a key may still be asked for as a mode.
   */
  inline constexpr int kPictureSizeRate = 60;

  /**
   * @brief The sizes to choose the picture from where the game leaves the display's mode alone: the 3D picture on macOS
   * (ChangesDisplayMode), the whole one where the device fits it into the window (moho::APP_FitsResolution).
   * @param modes The display's modes.
   * @param chosen The size the profile holds, with its rate, or none (0, 0). It is listed under its own key, also when
   * the display has no such mode: the options show a choice only when its key is in the list.
   * @param mayBeSwitchedTo Direct3D 9, `wnd_SwitchDisplayMode` or an older build of the game may switch the display to
   * a saved size after all. Its key then has the rate of the display's first mode of that size.
   * @return Each size once, in pixels, widest first, then highest, the others at kPictureSizeRate or at that rate.
   */
  [[nodiscard]] inline std::vector<DisplayMode> PictureSizes(
    const std::vector<DisplayMode>& modes,
    const DisplayMode& chosen,
    const bool mayBeSwitchedTo = false
  )
  {
    std::vector<DisplayMode> sizes;
    if (chosen.width > 0 && chosen.height > 0) {
      sizes.push_back(DisplayMode{chosen.width, chosen.height, chosen.refreshHz});
    }
    for (const DisplayMode& mode : modes) {
      const int width = static_cast<int>(std::lround(static_cast<float>(mode.width) * mode.pixelsPerUnit));
      const int height = static_cast<int>(std::lround(static_cast<float>(mode.height) * mode.pixelsPerUnit));
      const bool listed = std::any_of(sizes.begin(), sizes.end(), [&](const DisplayMode& size) {
        return size.width == width && size.height == height;
      });
      if (!listed) {
        sizes.push_back(DisplayMode{width, height, mayBeSwitchedTo ? mode.refreshHz : kPictureSizeRate});
      }
    }
    std::ranges::stable_sort(sizes, std::ranges::greater{}, [](const DisplayMode& size) {
      return std::pair(size.width, size.height);
    });
    return sizes;
  }

  /**
   * @brief A size's own row under a rate of its own, beside a held key of the same size.
   *
   * `PictureSizes` lists each size once, so a profile's held key whose size the display also offers stands in
   * the size's row under the generic rate (`kPictureSizeRate`): where that key means something else, the size
   * itself could not be chosen. This puts the size's row under `rate` — an entry a held key of another rate
   * already stands under keeps it — and the held key beside it, where the two differ.
   * @param sizes `PictureSizes`' list, widest first.
   * @param width,height The size whose row changes rate.
   * @param rate The rate of the size's own row.
   * @param held The held key of the same size to keep beside it, or no size (0, 0) for none.
   * @return The list with the size's row under `rate` and, where `held` differs from it, `held` right after it.
   */
  [[nodiscard]] inline std::vector<DisplayMode> WithSizeRowRate(
    std::vector<DisplayMode> sizes,
    const int width,
    const int height,
    const int rate,
    const DisplayMode& held
  )
  {
    const bool heldHere = held.width == width && held.height == height;
    for (std::size_t index = 0; index < sizes.size(); ++index) {
      if (sizes[index].width != width || sizes[index].height != height) {
        continue;
      }
      if (sizes[index].refreshHz == kPictureSizeRate) {
        sizes[index].refreshHz = rate;
      }
      const bool listed = std::any_of(sizes.begin(), sizes.end(), [&](const DisplayMode& size) {
        return size.width == held.width && size.height == held.height && size.refreshHz == held.refreshHz;
      });
      if (heldHere && !listed && held.refreshHz != sizes[index].refreshHz) {
        sizes.insert(sizes.begin() + static_cast<std::ptrdiff_t>(index) + 1, held);
      }
      return sizes;
    }
    if (heldHere) {
      const std::pair wanted{width, height};
      const auto at = std::find_if(sizes.begin(), sizes.end(), [&](const DisplayMode& size) {
        return std::pair(size.width, size.height) < wanted;
      });
      const auto inserted = sizes.insert(at, DisplayMode{width, height, rate});
      sizes.insert(inserted + 1, held);
    }
    return sizes;
  }
} // namespace platform::window
