// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/misc/WeakSet.h"
#include "moho/math/Quaternion.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class IFormationInstance;
  class UserUnit;

  class CFormation
  {
  public:
    /**
     * Allocates one formation-node tree head, initializes formation runtime
     * lanes, and resets per-command formation state.
     */
    CFormation();

    /**
     * Releases current formation-instance ownership, tears down the intrusive
     * formation-node tree head/lane, and clears node-count state.
     */
    ~CFormation();

    /**
     * Clears formation-node entries, drops the current formation-instance lane,
     * and restores default orientation/timer state for command processing.
     */
    void Reset();

    /**
     * Per-frame command-formation orientation update. Once the formation timer expires and the mouse has moved far
     * enough.
     */
    static void UpdateOrientation(const moho::math::Vector3f& mouseWorldPos, CFormation* formation);

    /**
     * Rebuilds this formation's own participant-tracking set from `selection`.
     */
    void ChooseFormation(
      const moho::math::Vector3f& mouseWorldPos,
      WeakSet<UserUnit>& selection,
      bool useLastQueuedDestination
    );

    /**
     * Releases whatever formation instance is currently installed, then -- only once a best-formation script has
     * actually been chosen (`mBestFormation >= 0`) -- collects every live participant unit that is not dead.
     */
    void Finalize();

    /**
     * `selection` is the caller's `WeakSet<UserUnit>` (built by `CWldSession::GetSelectionUnits`). When the trigger
     * flag is clear, or the selection prunes down to no live entity, this drops the formation (`mReady = false`,
     * `Reset()`).
     */
    void ProcessMouse(
      WeakSet<UserUnit>* selection,
      bool triggerActive,
      const moho::math::Vector3f& mousePos,
      bool useLastQueuedDestination
    );

    /**
     * Lua-facing re-finalize: only fires once more than one formation script is available.
     */
    void LuaFinalize();

  public:
    /**
     * The units taking part in the drag formation: `ChooseFormation` adds each
     * unit it visits (`this` pushed as the set), and `Finalize` walks them to
     * build the `CFormationInstance`'s unit list. `Reset()` clears it and
     * `~CFormation()` destroys it as a member.
     */
    WeakSet<UserUnit> mParticipants;
    IFormationInstance* mCurInstance;
    bool mReady;
    std::int32_t mType;
    moho::math::Vector3f mStart;
    moho::math::Vector3f mFinish;
    moho::math::Vector3f mMousePos;
    std::int32_t mBestFormation;
    std::int32_t mTravelFormation;
    std::int32_t mNumFormationScripts;
    moho::math::Quaternionf mDirection;
    float mDirectionScale;
    float mTimeLeft;
    float mLastUpdate;
  };
} // namespace moho
