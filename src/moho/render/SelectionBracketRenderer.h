// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/containers/TDatList.h"
#include "moho/misc/WeakSet.h"

namespace moho
{
  class CD3DPrimBatcher;
  class CWldSession;
  class ScreenCover;
  class UserEntity;

  struct GeomCamera3;

  /**
   * One entry of the process-global "blinky box" list - a selection bracket the
   * UI flashes on and off around a unit for a bounded amount of time, published
   * from Lua through `AddBlinkyBox(entityId, onTime, offTime, totalTime)`
   * (`cfunc_AddBlinkyBoxL`) and pushed onto the list by `func_PushBlinkyBox`.
   */
  struct BlinkyBox final : TDatListItem<BlinkyBox, void>
  {
    WeakPtr<UserEntity> mUnit;
    std::uint8_t mIsOn;
    float mCurDuration;
    float mCurCycleTime;
    float mOnTime;
    float mOffTime;
    float mTotalTime;
  };

  /**
   * Sentinel node of the process-global blinky-box ring. `func_RenUI` walks it
   * from `mNext` and stops when it comes back around to the sentinel. Defined
   * once, in `SelectionBracketRenderer.cpp`.
   */
  extern TDatListItem<BlinkyBox, void> sBlinkyBoxes;

  /**
   * Console toggle gating the whole world-view selection pass. Defined in
   * `SelectionBracketRenderer.cpp`; `func_RenUI` reads it and the convar
   * registration exposes it.
   */
  extern bool ren_SelectBoxes;

  /**
   * Draws the four corner brackets of one entity's selection box into `batcher`. Sizes come from the entity's mesh
   * bounding box scaled by `ren_SelectionSizeFudge`.
   */
  void DrawSelectionBrackets(
    UserEntity* entity,
    CD3DPrimBatcher* batcher,
    const GeomCamera3* camera,
    float interpolationAlpha
  );

  struct SelectionBracketInstance;

  /**
   * Added in our engine implementation: the geometry half of `DrawSelectionBrackets` - the four ground corners of
   * `entity`'s flattened selection box (in drawing order) and the four rotated tile corner offsets.
   */
  bool BuildSelectionBracketGeometry(
    UserEntity* entity,
    const GeomCamera3* camera,
    float interpolationAlpha,
    SelectionBracketInstance& out
  );

  /**
   * The world-view UI selection pass, gated on `ren_SelectBoxes`. Runs three sub-passes through one prim batcher: the
   * shared player-bracket texture over every live entity in the session selection and in the `sSelectionBrackets` set.
   */
  void RenUI(
    CWldSession* session,
    const GeomCamera3* camera,
    CD3DPrimBatcher* batcher,
    float interpolationAlpha,
    float elapsedSeconds
  );

  /**
   * Added in our engine implementation (`ren_HdrUiRect`): adds the brackets the next `RenUI` with the same session,
   * camera and time can draw to `cover`, the whole view when they aren't built here. Those it built are kept for it.
   */
  void CoverWorldUi(CWldSession* session, const GeomCamera3& camera, float interpolationAlpha, ScreenCover& cover);

  /**
   * Empties the process-global `sSelectionBrackets` weak-set in place.
   */
  void ClearSelectionBrackets();
} // namespace moho
