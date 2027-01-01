// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: transitions of a control and everything under it (fade, slide, scale), run
// by the engine each frame with no Lua per frame, and show and hide transitions that play when Lua shows or hides
// a control. A transition changes only how the control is drawn: its layout, hit test and hidden state are the
// ones Lua set, so legacy code that reads them sees no difference. A hidden control whose hide transition runs is
// still drawn until it ends, though `IsHidden()` already answers true. A world view's 3D picture is drawn outside the
// interface batcher and is not faded or moved.

#include <cstdint>
#include <string>

#include "moho/math/VMatrix4.h"
#include "moho/ui/UiPlacement.h"

struct lua_State;

namespace moho
{
  class CMauiControl;
  class CD3DPrimBatcher;

  enum class UiEase : std::uint8_t
  {
    Linear,
    In,    // cubic, slow start
    Out,   // cubic, slow end (the default)
    InOut, // cubic both ends
    Back,  // overshoots a little, then settles
  };

  /**
   * [0, 1] eased; `Back` may leave that range on the way.
   */
  [[nodiscard]] float UiEaseValue(UiEase ease, float t);

  /**
   * One property's run: from `from` to `to`. Unset properties keep their resting value.
   */
  struct UiTransitionTrack
  {
    bool mSet = false;
    float mFrom = 0.0f;
    float mTo = 0.0f;
  };

  struct UiTransitionSpec
  {
    UiTransitionTrack mAlpha;  // multiplies the drawn alpha (1 at rest)
    UiTransitionTrack mX;      // units of the interface right of where layout puts it (0 at rest)
    UiTransitionTrack mY;      // units down
    UiTransitionTrack mScale;  // about the control's centre (1 at rest)
    UiTransitionTrack mScaleX; // the width alone, on top of mScale (1 at rest): a title that unfolds
    UiTransitionTrack mScaleY; // the height alone, the same way: a panel that opens from a line
    float mSeconds = 0.2f;
    float mDelay = 0.0f;
    UiEase mEase = UiEase::Out;
    bool mNotify = false; // call Lua `OnTransitionDone(self, leaving)` at the end
  };

  /**
   * What a control's transitions keep (owned by the control, made on first use).
   */
  struct UiTransitionState
  {
    UiTransitionSpec mRunning{};
    bool mActive = false;
    bool mLeaving = false; // a hide transition: the subtree is hidden when it ends
    int mFrames = 0;       // advanced so far: the first ones count little (UiTransitionStep)
    float mElapsed = 0.0f;
    float mAlpha = 1.0f;
    float mX = 0.0f;
    float mY = 0.0f;
    float mScale = 1.0f;
    float mScaleX = 1.0f;
    float mScaleY = 1.0f;
    bool mHasShow = false;
    bool mHasHide = false;
    UiTransitionSpec mShow{};
    UiTransitionSpec mHide{};
    UiPlacement mPlacement{};   // for good, after what the transition does
    double mResizedAt = -1.0e9; // UI_AdvanceTransitions' clock when its size changed last
  };

  /**
   * A control's draw transform and alpha from its own and its ancestors' transitions.
   */
  struct UiDrawEffect
  {
    float mAlpha = 1.0f;
    float mScaleX = 1.0f; // a point p of the layout is drawn at p * (mScaleX, mScaleY) + (mX, mY)
    float mScaleY = 1.0f;
    float mX = 0.0f;
    float mY = 0.0f;
    bool mRests = true; // moved and scaled by placements alone (UiPlacement.h), of a size that stays
    [[nodiscard]] bool IsIdentity() const
    {
      return mAlpha == 1.0f && mScaleX == 1.0f && mScaleY == 1.0f && mX == 0.0f && mY == 0.0f;
    }
  };

  /**
   * Starts `spec` on `control`; with `leaving`, its subtree stays drawn though hidden until the end.
   */
  void UI_StartTransition(CMauiControl* control, const UiTransitionSpec& spec, bool leaving);

  /**
   * The show transition after `SetHidden(false)`, or the hide one after `SetHidden(true)`, when Lua set one.
   */
  void UI_OnHiddenChanged(CMauiControl* control, bool hidden);

  /**
   * How far a transition advanced `frames` times goes in a frame of `deltaSeconds`: not at all in the first, which
   * draws its start, and little in the second, whose time is that of the long frame that built and first drew what
   * moves; later a hitch counts for a tenth of a second at most.
   */
  [[nodiscard]] float UiTransitionStep(int frames, float deltaSeconds);

  /**
   * Advances every running transition by `deltaSeconds`; once per UI tick.
   */
  void UI_AdvanceTransitions(float deltaSeconds);

  /**
   * Gives `control` its own place and size (UiPlacement.h), or takes it back with one that is home.
   */
  void UI_SetPlacement(CMauiControl* control, const UiPlacement& placement);

  /**
   * Clears the leaving marks a parent's hide transition put on `control`'s subtree; from SetParent.
   */
  void UI_OnReparented(CMauiControl* control);

  /**
   * Drops `control` from the running list; from its destructor.
   */
  void UI_ForgetTransitions(CMauiControl* control);

  /**
   * Any transition running, or a control placed elsewhere: drawing then asks for each control's effect.
   */
  [[nodiscard]] bool UI_TransitionsRunning();

  /**
   * A hide transition runs: its subtree is drawn though hidden, so drawing walks every control.
   */
  [[nodiscard]] bool UI_TransitionsDrawHidden();

  /**
   * Notes on each control with a transition, and on everything under it, that its look changes this frame and gives
   * it a new mark (CMauiControl::mEffectMark), which is returned: only controls with that mark can have an effect.
   */
  [[nodiscard]] std::uint32_t UI_MarkTransitionSubtrees();

  /**
   * Whether `control` is on screen as far as hiding goes: nothing above it hidden, or still leaving.
   */
  [[nodiscard]] bool UI_ShowsOrLeaves(const CMauiControl* control);

  /**
   * The effect of `control`'s own and its ancestors' running transitions and placements.
   */
  [[nodiscard]] UiDrawEffect UI_TransitionEffect(const CMauiControl* control);

  /**
   * Draws a frame's controls in order with their effects: the batcher's view and alpha change (with a flush) only
   * where the effect differs from the previous control's, so the children of one moving panel draw as one batch.
   */
  class UiEffectBatch
  {
  public:
    explicit UiEffectBatch(CD3DPrimBatcher* primBatcher);
    ~UiEffectBatch();
    UiEffectBatch(const UiEffectBatch&) = delete;
    UiEffectBatch& operator=(const UiEffectBatch&) = delete;

    /**
     * Makes `effect` the one what is drawn next gets; false when it hides the control entirely.
     */
    bool Use(const UiDrawEffect& effect);

  private:
    void Restore();

    CD3DPrimBatcher* mBatcher;
    UiDrawEffect mCurrent;
    bool mApplied = false;
    VMatrix4 mView;
    float mAlpha = 1.0f;
  };

  /**
   * Reads a transition table at `index`: `alpha`, `x`, `y`, `scale` (a number: to that from the resting value,
   * or { from, to }), `seconds`, `delay`, `ease` ('linear', 'in', 'out', 'inout', 'back'), `notify`.
   */
  [[nodiscard]] bool UiTransitionSpecFromLua(lua_State* L, int index, UiTransitionSpec& spec, std::string& why);
} // namespace moho
