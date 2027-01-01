// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): a finger's clicks on the game's thread, for the touch host's
// tasks (TouchMouse.cpp), and whether Griff's own clicks run.

namespace moho::touch::clicks
{
  /**
   * A click of `button` (platform::touch::kButtonLeft, kButtonRight, kButtonMiddle), press and release, where a
   * finger's tap at this place goes: on the small control it meant within `reach` (`smallSide`: what counts as small).
   */
  void ClickNear(float x, float y, float reach, float smallSide, int button);

  /**
   * Whether Griff's own clicks run, the draft's tick's or the undo's (Griff.cpp): a finger's input reaches the game no
   * more meanwhile.
   */
  [[nodiscard]] bool GriffClicking() noexcept;

  /**
   * Whether Griff holds the cursor where it put it (Griff.cpp): its Distribute orders waits for a frame drawn with the
   * cursor at the group's middle, within the clicks' patience.
   */
  [[nodiscard]] bool GriffHoldsCursor() noexcept;

  /**
   * Griff holds the cursor no more (Griff.cpp): the pointer's leave that waited for it comes now, unless a finger came
   * since it was asked (TouchMouse.cpp). On the game's thread.
   */
  void CursorFreed();
} // namespace moho::touch::clicks
