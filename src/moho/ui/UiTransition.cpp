// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see UiTransition.h).

#include "moho/ui/UiTransition.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/misc/WeakPtr.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/ui/UiQuietFrames.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "moho/ui/UiShownList.h"

namespace moho
{
  namespace
  {
    /**
     * Controls whose transition runs, or ended away from rest (a control left half faded), and those placed elsewhere:
     * drawing asks them.
     */
    std::vector<CMauiControl*> sAffected;
    int sPlaced = 0;     // how many controls have a placement
    double sClock = 0.0; // UI_AdvanceTransitions' seconds
    // A placed control of a new size gets its pieces drawn for the raster cache only then: one that is being pulled
    // larger has another size each frame.
    constexpr double kResizeRest = 0.2;

    bool AtRest(
      const UiTransitionState& s
    )
    {
      return s.mAlpha == 1.0f && s.mX == 0.0f && s.mY == 0.0f && s.mScale == 1.0f && s.mScaleX == 1.0f &&
        s.mScaleY == 1.0f && s.mPlacement.IsHome();
    }

    /**
     * The mark of the draw pass last started (CMauiControl::mEffectMark); 0 is a control never marked.
     */
    std::uint32_t sMark = 0u;

    void MarkSubtree(
      CMauiControl* const root
    )
    {
      root->mEffectMark = sMark;
      root->EffectChanged();
      for (CMauiControl* c = root->DepthFirstSuccessor(root); c != nullptr; c = c->DepthFirstSuccessor(root)) {
        c->mEffectMark = sMark;
        c->EffectChanged();
      }
    }

    void Track(
      CMauiControl* const control
    )
    {
      if (std::find(sAffected.begin(), sAffected.end(), control) == sAffected.end()) {
        sAffected.push_back(control);
        // a transition a script starts while a pass draws counts for the controls that pass has yet to reach
        MarkSubtree(control);
      }
    }

    float Lerp(
      const UiTransitionTrack& track,
      const float rest,
      const float e
    )
    {
      return track.mSet ? track.mFrom + (track.mTo - track.mFrom) * e : rest;
    }

    void Evaluate(
      UiTransitionState& s
    )
    {
      const UiTransitionSpec& spec = s.mRunning;
      const float run = s.mElapsed - spec.mDelay;
      const float t = run <= 0.0f ? 0.0f : (spec.mSeconds > 0.0f ? std::min(run / spec.mSeconds, 1.0f) : 1.0f);
      const float e = UiEaseValue(spec.mEase, t);
      s.mAlpha = std::clamp(Lerp(spec.mAlpha, 1.0f, e), 0.0f, 1.0f);
      s.mX = Lerp(spec.mX, 0.0f, e);
      s.mY = Lerp(spec.mY, 0.0f, e);
      s.mScale = std::max(Lerp(spec.mScale, 1.0f, e), 0.0f);
      s.mScaleX = std::max(Lerp(spec.mScaleX, 1.0f, e), 0.0f);
      s.mScaleY = std::max(Lerp(spec.mScaleY, 1.0f, e), 0.0f);
    }

    /**
     * Marks `control` and the descendants not hidden on their own as drawn while their hide transition runs.
     */
    void SetLeaving(
      CMauiControl* const root,
      const bool leaving
    )
    {
      // marking happens before the hide reaches the subtree's flags, so a control hidden on its own stays out
      bool changed = false;
      const auto mark = [&changed, leaving](CMauiControl* const control) {
        const bool value = leaving && !control->mIsHidden;
        changed = changed || control->mLeaving != value;
        control->mLeaving = value;
      };
      mark(root);
      for (CMauiControl* c = root->DepthFirstSuccessor(root); c != nullptr; c = c->DepthFirstSuccessor(root)) {
        mark(c);
      }
      if (changed) {
        UI_ShownListStale(); // the list of shown controls holds the leaving ones while they are drawn
        UI_WatchedChanged(); // and what follows them (a panel's frame, its blur) goes with them
      }
    }

    /**
     * Resolves "from the current value" tracks of `spec` against where `s` is now.
     */
    UiTransitionSpec FromCurrent(
      const UiTransitionSpec& spec,
      const UiTransitionState& s
    )
    {
      UiTransitionSpec out = spec;
      const auto resolve = [](UiTransitionTrack& track, const float current) {
        if (track.mSet && std::isnan(track.mFrom)) {
          track.mFrom = current;
        }
      };
      resolve(out.mAlpha, s.mAlpha);
      resolve(out.mX, s.mX);
      resolve(out.mY, s.mY);
      resolve(out.mScale, s.mScale);
      resolve(out.mScaleX, s.mScaleX);
      resolve(out.mScaleY, s.mScaleY);
      return out;
    }
  } // namespace

  void UI_StartTransition(
    CMauiControl* const control,
    const UiTransitionSpec& spec,
    const bool leaving
  )
  {
    if (control == nullptr) {
      return;
    }
    if (control->mTransitions == nullptr) {
      control->mTransitions = new UiTransitionState();
    }
    UiTransitionState& s = *control->mTransitions;
    if (s.mLeaving && !leaving) {
      SetLeaving(control, false); // shown again before the hide finished
    }
    s.mRunning = FromCurrent(spec, s);
    s.mActive = true;
    s.mLeaving = leaving;
    s.mElapsed = 0.0f;
    s.mFrames = 0;
    Evaluate(s);
    if (leaving) {
      SetLeaving(control, true);
    }
    Track(control);
  }

  void UI_OnHiddenChanged(
    CMauiControl* const control,
    const bool hidden
  )
  {
    UiTransitionState* const s = control != nullptr ? control->mTransitions : nullptr;
    if (s == nullptr) {
      return;
    }
    if (hidden && s->mHasHide) {
      UI_StartTransition(control, s->mHide, true);
    } else if (!hidden && s->mHasShow) {
      UI_StartTransition(control, s->mShow, false);
    } else if (!hidden && s->mLeaving) {
      // shown again while leaving, with no show transition: back at rest at once
      SetLeaving(control, false);
      s->mActive = false;
      s->mLeaving = false;
      s->mAlpha = 1.0f;
      s->mX = s->mY = 0.0f;
      s->mScale = 1.0f;
      s->mScaleX = 1.0f;
      s->mScaleY = 1.0f;
    }
  }

  void UI_AdvanceTransitions(
    const float deltaSeconds
  )
  {
    sClock += deltaSeconds;
    if (sAffected.empty()) {
      return;
    }
    std::vector<std::pair<WeakPtr<CScriptObject>, bool>> finished;
    for (std::size_t i = 0; i < sAffected.size();) {
      CMauiControl* const control = sAffected[i];
      UiTransitionState* const s = control->mTransitions;
      if (s == nullptr) {
        sAffected.erase(sAffected.begin() + static_cast<std::ptrdiff_t>(i));
        continue;
      }
      if (s->mActive) {
        s->mElapsed += UiTransitionStep(s->mFrames++, deltaSeconds);
        Evaluate(*s);
        if (s->mElapsed >= s->mRunning.mDelay + s->mRunning.mSeconds) {
          s->mActive = false;
          const bool leaving = s->mLeaving;
          if (leaving) {
            // hidden now for good: drawn at rest the next time it is shown
            SetLeaving(control, false);
            s->mLeaving = false;
            s->mAlpha = 1.0f;
            s->mX = s->mY = 0.0f;
            s->mScale = 1.0f;
            s->mScaleX = 1.0f;
            s->mScaleY = 1.0f;
          }
          if (s->mRunning.mNotify) {
            finished.emplace_back(WeakPtr<CScriptObject>(static_cast<CScriptObject*>(control)), leaving);
          }
        }
      }
      if (!s->mActive && AtRest(*s)) {
        sAffected.erase(sAffected.begin() + static_cast<std::ptrdiff_t>(i));
        continue;
      }
      ++i;
    }
    // Lua last: a callback may start transitions, destroy controls or hide them.
    for (auto& [weak, leaving] : finished) {
      if (CScriptObject* const object = weak.GetObjectPtr(); object != nullptr) {
        static_cast<CMauiControl*>(object)->RunScriptWithBool("OnTransitionDone", leaving);
      }
    }
  }

  void UI_SetPlacement(
    CMauiControl* const control,
    const UiPlacement& placement
  )
  {
    if (control->mTransitions == nullptr) {
      if (placement.IsHome()) {
        return;
      }
      control->mTransitions = new UiTransitionState();
    }
    UiPlacement& own = control->mTransitions->mPlacement;
    sPlaced += (placement.IsHome() ? 0 : 1) - (own.IsHome() ? 0 : 1);
    if (placement.mScale != own.mScale) {
      control->mTransitions->mResizedAt = sClock;
    }
    own = placement;
    MarkSubtree(control);
    UI_WatchedChanged(); // its glass goes with it
    if (!placement.IsHome()) {
      Track(control);
    }
  }

  bool UI_HasPlacements() noexcept
  {
    return sPlaced > 0;
  }

  void UI_OnReparented(
    CMauiControl* const control
  )
  {
    if (control == nullptr || !control->mLeaving) {
      return;
    }
    if (control->mTransitions != nullptr && control->mTransitions->mLeaving) {
      return; // its own hide transition: it goes on fading where it now is
    }
    SetLeaving(control, false);
  }

  void UI_ForgetTransitions(
    CMauiControl* const control
  )
  {
    sAffected.erase(std::remove(sAffected.begin(), sAffected.end(), control), sAffected.end());
    if (control->mTransitions != nullptr && !control->mTransitions->mPlacement.IsHome()) {
      --sPlaced;
    }
    delete control->mTransitions;
    control->mTransitions = nullptr;
  }

  bool UI_TransitionsRunning()
  {
    return !sAffected.empty();
  }

  bool UI_TransitionsDrawHidden()
  {
    return std::any_of(sAffected.begin(), sAffected.end(), [](const CMauiControl* const control) {
      return control->mLeaving || (control->mTransitions != nullptr && control->mTransitions->mLeaving);
    });
  }

  std::uint32_t UI_MarkTransitionSubtrees()
  {
    if (++sMark == 0u) {
      ++sMark;
    }
    for (CMauiControl* const root : sAffected) {
      MarkSubtree(root);
    }
    return sMark;
  }

  bool UI_ShowsOrLeaves(
    const CMauiControl* const control
  )
  {
    for (const CMauiControl* c = control; c != nullptr; c = c->mParent) {
      if (c->mIsHidden && !c->mLeaving) {
        return false;
      }
    }
    return true;
  }

  UiDrawEffect UI_TransitionEffect(
    const CMauiControl* const control
  )
  {
    UiDrawEffect effect;
    for (const CMauiControl* c = control; c != nullptr; c = c->mParent) {
      const UiTransitionState* const s = c->mTransitions;
      if (s == nullptr || (!s->mActive && AtRest(*s))) {
        continue;
      }
      effect.mAlpha *= s->mAlpha;
      const float scaleX = s->mScale * s->mScaleX;
      const float scaleY = s->mScale * s->mScaleY;
      if (scaleX != 1.0f || scaleY != 1.0f || s->mX != 0.0f || s->mY != 0.0f) {
        // p -> (p - centre) * scale + centre + offset, after what the inner transitions did
        auto* const lv = const_cast<CMauiControl*>(c);
        const float cx =
          (lv->Layout(moho::CMauiControl::kLayoutLeft) + lv->Layout(moho::CMauiControl::kLayoutRight)) * 0.5f;
        const float cy =
          (lv->Layout(moho::CMauiControl::kLayoutTop) + lv->Layout(moho::CMauiControl::kLayoutBottom)) * 0.5f;
        effect.mX = (effect.mX - cx) * scaleX + cx + s->mX;
        effect.mY = (effect.mY - cy) * scaleY + cy + s->mY;
        effect.mScaleX *= scaleX;
        effect.mScaleY *= scaleY;
        effect.mRests = false;
      }
      if (const UiPlacement& placement = s->mPlacement; !placement.IsHome()) {
        effect.mX = effect.mX * placement.mScale + placement.mX;
        effect.mY = effect.mY * placement.mScale + placement.mY;
        effect.mScaleX *= placement.mScale;
        effect.mScaleY *= placement.mScale;
        effect.mRests = effect.mRests && sClock - s->mResizedAt > kResizeRest;
      }
    }
    return effect;
  }

  UiEffectBatch::UiEffectBatch(
    CD3DPrimBatcher* const primBatcher
  )
    : mBatcher(primBatcher)
  {}

  UiEffectBatch::~UiEffectBatch()
  {
    Restore();
  }

  void UiEffectBatch::Restore()
  {
    if (!mApplied) {
      return;
    }
    // what was queued under the effect goes out before the batcher is put back
    MSDF_FlushPendingText();
    mBatcher->Flush();
    mBatcher->mAlphaMultiplier = mAlpha;
    mBatcher->SetViewMatrix(mView);
    MsdfTextGpuRenderer::Get().SetViewRests(false);
    mApplied = false;
    mCurrent = UiDrawEffect{};
  }

  bool UiEffectBatch::Use(
    const UiDrawEffect& effect
  )
  {
    if (mBatcher == nullptr) {
      return effect.IsIdentity();
    }
    if (effect.mAlpha <= 0.0f || effect.mScaleX <= 0.0f || effect.mScaleY <= 0.0f) {
      return false;
    }
    if (
      effect.mAlpha == mCurrent.mAlpha && effect.mScaleX == mCurrent.mScaleX && effect.mScaleY == mCurrent.mScaleY &&
      effect.mX == mCurrent.mX && effect.mY == mCurrent.mY && effect.mRests == mCurrent.mRests
    ) {
      return true; // the same as the control before: one batch
    }
    Restore();
    if (effect.IsIdentity()) {
      return true;
    }
    // what is queued was drawn without this effect: out it goes first
    MSDF_FlushPendingText();
    mBatcher->Flush();
    mView = mBatcher->mViewMatrix;
    mAlpha = mBatcher->mAlphaMultiplier;
    VMatrix4 transform = VMatrix4::Identity();
    transform.r[0].x = effect.mScaleX;
    transform.r[1].y = effect.mScaleY;
    transform.r[3].x = effect.mX;
    transform.r[3].y = effect.mY;
    mBatcher->SetViewMatrix(VMatrix4::Multiply(transform, mView));
    MsdfTextGpuRenderer::Get().SetViewRests(effect.mRests);
    mBatcher->mAlphaMultiplier = mAlpha * effect.mAlpha;
    mCurrent = effect;
    mApplied = true;
    return true;
  }
} // namespace moho
