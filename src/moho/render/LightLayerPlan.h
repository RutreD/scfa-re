// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

/**
 * Added in our engine implementation (`ren_LightLayer`): which call of a view draws the light layer (LightLayer.h).
 * Ambient light, the lamps and bounce light are drawn by three calls in that order with nothing drawn between them, so
 * the last of them that runs can put the light of all three on the frame. Header only:
 * tests/render/LightLayerPlanTests.cpp.
 */
namespace moho
{
  /**
   * The light that goes into the layer when the call that makes it comes.
   */
  struct LightLayerTerms
  {
    bool ambient = false; // traced ambient light
    bool lamps = false;
    bool bounce = false;
  };

  /**
   * The call that draws the layer: none when a term is alone and draws itself.
   */
  enum class LightLayerOwner : std::uint8_t
  {
    None,
    Lamps,
    Bounce,
  };

  /**
   * The last call of the terms, when there are at least two.
   */
  [[nodiscard]] constexpr LightLayerOwner LightLayerOwnerOf(
    const LightLayerTerms& terms
  ) noexcept
  {
    if (terms.bounce) {
      return (terms.ambient || terms.lamps) ? LightLayerOwner::Bounce : LightLayerOwner::None;
    }
    return (terms.ambient && terms.lamps) ? LightLayerOwner::Lamps : LightLayerOwner::None;
  }

  /**
   * What waits for a later call of the view. The bounce call has conditions of its own the layer can't ask; light that
   * still waits when the view ends is drawn then (LightLayer::EndView).
   */
  class LightLayerPass
  {
  public:
    /**
     * Ambient light waits for `owner`'s call.
     */
    void HoldAmbient(
      const LightLayerOwner owner
    ) noexcept
    {
      mOwner = owner;
      mAmbient = owner != LightLayerOwner::None;
    }

    /**
     * The lamps wait for the bounce call.
     */
    void HoldLamps() noexcept
    {
      mOwner = LightLayerOwner::Bounce;
    }

    /**
     * The bounce call comes next. True when it puts lamps over a copy of the frame; else it only blends onto it.
     */
    [[nodiscard]] bool BounceNeedsFrameCopy(
      const bool lampsInView
    ) const noexcept
    {
      return mOwner == LightLayerOwner::Bounce && lampsInView;
    }

    /**
     * The view's light is on the frame.
     */
    void Finish() noexcept
    {
      mOwner = LightLayerOwner::None;
      mAmbient = false;
    }

    [[nodiscard]] LightLayerOwner Owner() const noexcept
    {
      return mOwner;
    }

    [[nodiscard]] bool HoldsAmbient() const noexcept
    {
      return mAmbient;
    }

  private:
    LightLayerOwner mOwner = LightLayerOwner::None;
    bool mAmbient = false;
  };

  /**
   * Which draw of a view puts the clouds' shadows on the frame (ren_LightFuse): the light layer's, when they were
   * worked out ahead of it and it asks for them, or their own after all light.
   */
  class CloudShadowPass
  {
  public:
    /**
     * The view's shadows are worked out, `ahead` of the call that draws them; `any`: there are some to draw.
     */
    void Write(
      const bool any,
      const bool ahead
    ) noexcept
    {
      mWait = any;
      mAhead = ahead;
    }

    /**
     * They were worked out ahead, so their own call needn't.
     */
    [[nodiscard]] bool WrittenAhead() const noexcept
    {
      return mAhead;
    }

    /**
     * Another draw can take them along.
     */
    [[nodiscard]] bool CanTake() const noexcept
    {
      return mAhead && mWait;
    }

    /**
     * That draw puts them on the frame.
     */
    void Take() noexcept
    {
      mWait = false;
    }

    /**
     * Their own call came, the last of the view. True when it has them to draw.
     */
    [[nodiscard]] bool Finish() noexcept
    {
      const bool draw = mWait;
      mWait = false;
      mAhead = false;
      return draw;
    }

  private:
    bool mWait = false;
    bool mAhead = false;
  };
} // namespace moho
