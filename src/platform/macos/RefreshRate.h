// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/1190
#pragma once

struct objc_object;

namespace platform::window::mac
{
  /**
   * Where a display lies on the desktop, as SDL_GetDisplayBounds gives it.
   */
  struct Place
  {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool operator==(const Place&) const = default;
  };

  /**
   * @brief The shortest time between two pictures of a screen as it runs now, asked of the screen itself.
   *
   * The mode of a display names a rate too, but not always the one that the display runs at: with a tool such as
   * BetterDisplay it says 60 Hz while the screen shows 120 pictures a second. The screen tells what it is set to, not
   * what it could do: one that can do 164.99 Hz says 120 while it runs at 120. With a variable rate it is the highest.
   * @return Seconds. 0 where no screen lies there, where the program has no application object, as with SDL's drivers
   * without a screen, and on another thread than the main one, which alone may ask AppKit.
   * @see https://developer.apple.com/documentation/appkit/nsscreen/minimumrefreshinterval
   */
  [[nodiscard]] double ShortestRefreshInterval(const Place& wanted);

  /**
   * @brief The same, among the screens that are given.
   * @param screens An NSArray of NSScreen, or of what stands for them in a test.
   * @param placeOf The place of the display with a number of CoreGraphics.
   */
  [[nodiscard]] double
  ShortestRefreshInterval(objc_object* screens, Place (*placeOf)(unsigned int display), const Place& wanted);
} // namespace platform::window::mac
