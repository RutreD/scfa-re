// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113, docs/graphics/RESOLUTION_AND_SIZE.md, "The frame"): the interface is
// drawn after the picture was fitted into the window, in the window's own pixels, so its text and lines are as sharp
// at a small resolution as at the display's.

#include "moho/math/IVector2.h"

namespace moho
{
  /**
   * While one lives, head 0 is the part of its window that shows the picture: what asks the device for the head's size
   * or binds its target gets that, and a unit of the interface is that many of the window's pixels. Code that draws
   * the interface needs no word of it; the 3D view, the mouse and the layout stay in the picture's pixels, so nothing
   * of them may run meanwhile. Does nothing where the picture is the window's image (Head::mFitted), and with
   * ren_InterfaceInWindow 0, where the interface is a part of the picture.
   */
  class InterfaceInWindow
  {
  public:
    explicit InterfaceInWindow(int head);
    ~InterfaceInWindow();
    InterfaceInWindow(const InterfaceInWindow&) = delete;
    InterfaceInWindow& operator=(const InterfaceInWindow&) = delete;

    /**
     * Whether it does anything. Then `Corner` and `Size` are the part of the window.
     */
    [[nodiscard]] bool Active() const noexcept
    {
      return mActive;
    }
    [[nodiscard]] math::Vector2i Corner() const noexcept
    {
      return mCorner;
    }
    [[nodiscard]] math::Vector2i Size() const noexcept
    {
      return mSize;
    }

    /**
     * The whole window, with the bars beside the picture.
     */
    [[nodiscard]] math::Vector2i Window() const noexcept
    {
      return mWindow;
    }

  private:
    bool mActive = false;
    math::Vector2i mCorner{0, 0};
    math::Vector2i mSize{0, 0};
    math::Vector2i mWindow{0, 0};
  };

  /**
   * Whether the interface is drawn so wherever a picture is fitted (ren_InterfaceInWindow), and its size then counts in
   * the window's pixels (UI_SetPixelsPerUnit).
   */
  [[nodiscard]] bool REN_DrawsInterfaceInWindow() noexcept;
} // namespace moho
