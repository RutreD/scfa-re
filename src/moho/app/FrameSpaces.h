// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/Window.h"
#include "scfa/view/ResolveScreen.h"
#include "scfa/view/ScreenSpaces.h"

namespace scfa::gal
{
  class Head;
} // namespace scfa::gal

namespace moho
{
  /**
   * @brief The sizes of the frame that is being made, for the game's main window (docs/graphics/RESOLUTION_AND_SIZE.md,
   * "Spaces"). Mouse, touch, text entry, the cursor and its lock ask here.
   *
   * The window system counts in the window's pixels, the game in the picture's. They are the same, except in full
   * screen at a resolution of the picture's own (APP_TakeResolution).
   */
  [[nodiscard]] const scfa::view::ScreenSpaces& APP_ScreenSpaces() noexcept;

  /**
   * @brief The plan of the main window's screen: what was chosen, resolved for the display and the graphics card, each
   * size with what decided it. The log names each one that lasts.
   */
  [[nodiscard]] scfa::view::ScreenPlan APP_ScreenPlan();

  /**
   * @brief Makes them: as a frame starts, and when the device was bound to other sizes in it (APP_BindDevice).
   */
  void APP_MakeScreenSpaces();

  /**
   * Issue #1113: the device is about to be made anew for `head`. What is laid out while that happens then has the size
   * that it keeps.
   */
  void APP_ExpectPicture(const scfa::gal::Head& head);

  /**
   * @brief Turns a mouse event of the main window from the window's pixels into the picture's.
   *
   * A place on a bar beside the picture lies outside it, as one outside the window does: a drag goes on there.
   * @return False for what does nothing there: a press, its release, and a turn of the wheel.
   */
  [[nodiscard]] bool APP_MouseToPicture(platform::window::Event& event);

  /**
   * @brief The picture's pixel nearest to the mouse cursor, for a picture of another size than the window.
   * @return False, with the values left alone, when another program has the keyboard or the cursor is not over the
   * window.
   */
  [[nodiscard]] bool APP_CursorInPicture(int& x, int& y);

  /**
   * @brief Tells the window system on which part of the picture the player types, so that the windows of an input
   * method open beside it.
   * @param always Also when that is where it was last.
   */
  void APP_PlaceTextInput(const scfa::view::Area& picture, bool always);

  /**
   * @brief Keeps the mouse cursor on the picture, or on the main window's frame where that shows no bars.
   */
  void APP_LockCursor();

  /**
   * @brief How many units of the window system one of the picture's pixels is wide, which it draws the mouse cursor in:
   * pixels, or points where the window has several pixels to one.
   */
  [[nodiscard]] float APP_CursorEnlargement();
} // namespace moho
