// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): a hover tip that a finger held on the screen stays after the lift
// (docs/playing/TOUCH_CONTROLS.md, "Fingers as a mouse"). A finger has no hover: FAF shows a control's tooltip while
// the finger is on it, and the pointer leaves what it is over 300 ms after the last finger lifted
// (TouchInput::kLeaveMilliseconds, moho::touch::mouse::PointerLeaveAfterLift), which took the tip away as soon as the
// finger no longer covered it. A tip that had shown for kReadMilliseconds when the finger lifted was being read: the
// pointer stays with it, and leaves when the next finger comes, ahead of what that finger does, or when the tip goes by
// itself. A tap's tip goes as before, so that a tap on a button leaves none.
//
// A finger that rests on a control and lifts is a click of the right button there, which most of FAF's controls take
// as they take the left one: reading the tip of Stop stopped the units. While a tip shows, a rest was for reading it
// and clicks nothing (ReadsTip), but on the few controls whose right click does something of its own, which a finger
// has no other way to give, such as Overcharge's automatic mode or a factory's queue. A quick tap of two fingers is the
// right button too, and reads nothing: its click goes through whatever tip shows (RightButtonGoes).
//
// FAF's UI says when a tip shows and goes, and which of the two its control is (/scfa/modules/lua/ui/core/
// touchtips.lua, Touch_TipShown): FAF's tooltips and the launcher's tips. On the game's thread.

#include "platform/touch/Numbers.h"

namespace platform::touch
{
  class HeldTip
  {
  public:
    /**
     * How long a tip has to have shown before the finger's lift to stay after it.
     */
    static constexpr Millis kReadMilliseconds = 300;

    /**
     * A tip shows now, or none (`shown`), at `time`, of a control whose right click does something of its own or not
     * (`rightClicks`): whether the pointer leaves now, as the tip it stayed for went.
     */
    [[nodiscard]] bool Shown(
      const bool shown,
      const bool rightClicks,
      const Millis time
    ) noexcept
    {
      mRightClicks = rightClicks;
      if (shown && !mShown) {
        mShownAt = time;
      }
      mShown = shown;
      return !shown && Release();
    }

    /**
     * A finger rested on a control, whose right click it would be: whether it only read the control's tip.
     */
    [[nodiscard]] bool ReadsTip() const noexcept
    {
      return mShown && !mRightClicks;
    }

    /**
     * A finger rested, and the right button would go down where it is until it lifts: whether it does. It does not for
     * a rest that reads a tip.
     */
    [[nodiscard]] bool RestPresses() noexcept
    {
      mRestHeldBack = ReadsTip();
      return !mRestHeldBack;
    }

    /**
     * The right button goes down or up otherwise, a tap of two fingers' or the lift of a finger that rested: whether
     * it does. Only the lift of a rest that did not press does not.
     */
    [[nodiscard]] bool RightButtonGoes(
      const bool down
    ) noexcept
    {
      const bool goes = down || !mRestHeldBack;
      mRestHeldBack = false;
      return goes;
    }

    /**
     * The last finger lifted at `lift`, and the pointer would leave now: whether it stays for the tip.
     */
    [[nodiscard]] bool KeepsPointer(
      const Millis lift
    ) noexcept
    {
      mKeeps = mShown && lift - mShownAt >= kReadMilliseconds;
      return mKeeps;
    }

    /**
     * A finger came: whether the pointer leaves now, as it stayed for a tip.
     */
    [[nodiscard]] bool FingerCame() noexcept
    {
      return Release();
    }

  private:
    [[nodiscard]] bool Release() noexcept
    {
      const bool kept = mKeeps;
      mKeeps = false;
      return kept;
    }

    bool mShown = false;
    bool mRightClicks = false;
    Millis mShownAt = 0;
    bool mKeeps = false;
    bool mRestHeldBack = false;
  };
} // namespace platform::touch
