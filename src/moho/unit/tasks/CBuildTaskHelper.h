// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/String.h"
#include "moho/misc/WeakPtr.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  struct RUnitBlueprint;
  class CBuildTaskHelper;
  class Sim;
  class Unit;

  /**
   * Applies blueprint build-restriction gating for one target area using the
   * owning sim-resource deposit map.
   */
  [[nodiscard]] bool
  CheckBuildRestriction(const RUnitBlueprint* blueprint, scfa::Rect2i* buildArea, CBuildTaskHelper* buildTaskHelper);

  /**
   * Shared build/assist progress helper used by multiple unit command tasks.
   */
  class CBuildTaskHelper
  {
  public:
    CBuildTaskHelper();

    /**
     * Initializes helper state for one owning builder/unit pair and stores
     * the build-action label used by script callbacks.
     */
    CBuildTaskHelper(const char* actionName, Unit* unit);

    /**
     * Stops active build focus lanes, resets owner work-progress, and unlinks
     * helper weak pointers.
     */
    ~CBuildTaskHelper();

    /**
     * Stops current build focus/script state and clears linked focus weak lanes. A script can end the order and delete
     * the task that holds this helper: `taskDestroyed` (the task's `mDestroyFlag`) says so afterwards.
     */
    void OnStopBuild(bool failed, const bool* taskDestroyed);

    /**
     * Switches helper focus to `focusUnit`, updates owner focus-link state,
     * and dispatches start-build script callbacks, which can delete the task as in `OnStopBuild`.
     */
    void SetFocus(Unit* focusUnit, const bool* taskDestroyed);

    /**
     * Advances build/repair/enhance work-progress lanes and returns true when
     * this helper's current work item has finished. Finishing a unit can kill the builder and delete the task that
     * holds this helper: `taskDestroyed` (the task's `mDestroyFlag`) says so, and the answer is then false.
     */
    [[nodiscard]] bool UpdateWorkProgress(const bool* taskDestroyed);

    /**
     * Reports whether the build focus still resolves to a live (non-null,
     * non-dead) unit.
     */
    [[nodiscard]] bool IsGood() const;

    /**
     * Restores helper owner links, focus weak pointer, and runtime progress
     * lanes from one archive payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Stores helper owner links, focus weak pointer, and runtime progress
     * lanes into one archive payload.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    Unit* mUnit;
    WeakPtr<Unit> mFocus;
    fa::string mActionName;
    float mFractionComplete;
    bool mIsSilo;
    Sim* mSim;
    bool mBeingBuilt;
    /**
     * Saved and loaded with the object; nothing else reads them.
     */
    float mUnusedSaveFloat0;
    float mUnusedSaveFloat1;
    float mDelta;
  };
} // namespace moho
