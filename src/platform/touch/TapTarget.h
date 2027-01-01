// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): a finger is wider than FAF's small controls, so a tap beside one
// should still hit it (docs/playing/TOUCH_CONTROLS.md, "Tap help"): the choice among the controls around a tap, which
// the engine's control tree offers one by one (UI_TapTarget, src/moho/ui/CUIWorldViewEvents.cpp).

#include <algorithm>
#include <cmath>

namespace platform::touch::tap_target
{
  /**
   * A thing of fewer pixels across is a line of the UI, not a thing to hit.
   */
  constexpr float kLeastSide = 2;

  struct Place
  {
    float x;
    float y;
  };

  struct Box
  {
    float left;
    float top;
    float right;
    float bottom;

    /**
     * Too small for a finger, but no line (kLeastSide).
     */
    [[nodiscard]] bool IsSmall(
      const float smallSide
    ) const
    {
      const float side = (std::min)(right - left, bottom - top);
      return side >= kLeastSide && side < smallSide;
    }

    /**
     * How far a place is from the box: 0 inside. The square of it, as only the order counts.
     */
    [[nodiscard]] float SquaredDistanceTo(
      const float x,
      const float y
    ) const
    {
      const float dx = x < left ? left - x : (x >= right ? x - right : 0);
      const float dy = y < top ? top - y : (y >= bottom ? y - bottom : 0);
      return dx * dx + dy * dy;
    }

    /**
     * The pixel of the box nearest to a place, which a press there hits (a control's hit test takes its left and top
     * edges and leaves out its right and bottom ones).
     */
    [[nodiscard]] Place NearestPixel(
      const float x,
      const float y
    ) const
    {
      return Place{
        (std::min)((std::max)(x, std::ceil(left)), std::ceil(right) - 1),
        (std::min)((std::max)(y, std::ceil(top)), std::ceil(bottom) - 1)
      };
    }
  };

  /**
   * Whether a control's handlers can act on a press: it has one of its own, not `plain`, which a plain Text, Bitmap or
   * Group has.
   */
  template <class Handler>
  [[nodiscard]] bool ActsOnAPress(
    const Handler& handler,
    const Handler& wrapped,
    const Handler& plain
  )
  {
    return !handler.IsNil() && !(handler == plain) && (wrapped.IsNil() || !(wrapped == plain));
  }

  /**
   * The nearest small control to a tap, within reach. The first of equally near ones stays.
   */
  template <class Control>
  class Nearest
  {
  public:
    Nearest(
      const float x,
      const float y,
      const float reach,
      const float smallSide
    )
      : mX(x)
      , mY(y)
      , mSmallSide(smallSide)
      , mReachSquared(reach * reach)
    {}

    /**
     * Whether a control across these columns can be one that Wants takes, before its Top and Bottom are read: what is
     * thinner than kLeastSide is a line, and what lies further across than the reach is out of it.
     */
    [[nodiscard]] bool MayWant(
      const float left,
      const float right
    ) const
    {
      const float across = mX < left ? left - mX : (mX >= right ? mX - right : 0);
      return right - left >= kLeastSide && across * across <= mReachSquared;
    }

    /**
     * Whether the control with this box would be the best so far, if it is one a finger can act on. What a tap is on
     * stays ahead of what is in it and only near: the lobby's AI choice holds its Fill Slots button below.
     */
    [[nodiscard]] bool Wants(
      const Box& box
    ) const
    {
      const float distance = box.SquaredDistanceTo(mX, mY);
      return box.IsSmall(mSmallSide) && distance <= mReachSquared && (mBest == nullptr || distance < mBestDistance);
    }

    void Take(
      Control* const control,
      const Box& box
    )
    {
      mBest = control;
      mBox = box;
      mBestDistance = box.SquaredDistanceTo(mX, mY);
    }

    [[nodiscard]] Control* Best() const
    {
      return mBest;
    }

    /**
     * Where the tap goes to hit the best: the tap's place on it, or what is nearest to that.
     */
    [[nodiscard]] Place Target() const
    {
      return mBox.NearestPixel(mX, mY);
    }

  private:
    float mX;
    float mY;
    float mSmallSide;
    float mReachSquared;
    float mBestDistance = 0;
    Control* mBest = nullptr;
    Box mBox{};
  };
} // namespace platform::touch::tap_target
