// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "legacy/containers/Deque.h"
#include "moho/command/CmdDefs.h"
#include "moho/command/SSTICommandConstantData.h"
#include "moho/command/SSTICommandVariableData.h"
#include "moho/command/UserTarget.h"
#include "moho/sim/SOCellPos.h"
#include "moho/misc/WeakObject.h"
#include "moho/misc/WeakSet.h"

namespace moho
{

  /**
   * Kind of one local command-issue event. The values are the literals the
   * queueing bodies pass to the event constructor: 0, 1, 2, 3, 4, 5.
   */
  enum class ECommandIssueEvent : std::uint32_t
  {
    SelectUnit = 0,
    IncreaseCount = 1,
    DecreaseCount = 2,
    DeselectUnit = 3,
    SetTarget = 4,
    SetCommandType = 5,
  };

  /**
   * One edit the UI made to a command before the sim confirmed it: the helper
   * keeps these in `mLocalQueue` and replays them over the last replicated
   * command state until the sim's beat catches up
   * (`UserCommandIssueHelper::AdvanceLocalEventsToBeat`).
   */
  struct UserCommandIssueLocalEvent
  {
    CmdId mCmdId; // the sim beat the edit is due on
    ECommandIssueEvent mType;
    WeakSet<UserUnit> mUnits;      // SelectUnit / DeselectUnit
    std::int32_t mCount;           // IncreaseCount / DecreaseCount
    UserTarget mTarget;            // SetTarget
    EUnitCommandType mCommandType; // SetCommandType
    scfa::fastvector_n<SOCellPos, 2> mCells;

    /**
     * Stores the beat and kind, brings the unit set up empty, zeroes the count and the target's type and weak link, and
     * points the cell vector at its inline storage.
     */
    UserCommandIssueLocalEvent(CmdId cmdId, ECommandIssueEvent type);
  };

  /**
   * The UI's record of one issued command. It can be weakly referenced: the
   * command queues' link runs and the command graph's draw nodes hold
   * `WeakPtr<UserCommandIssueHelper>`s, whose owner slot is the helper itself
   * (`WeakObject`, so the decode is `slot - 0`). The destructor
   * detaches them last, after every member.
   */
  struct UserCommandIssueHelper : WeakObject
  {
    SSTICommandConstantData mConstantData;
    SSTICommandVariableData mVariableData;
    std::uint8_t mDeleteWhenDue;
    std::uint8_t mVariableDataDirty;
    /**
     * Added in our engine implementation: engineers wait for this order (`moho/ui/WaypointFollowers.h`), and its end
     * is told to them.
     */
    std::uint8_t mFollowed{0u};
    std::int32_t mDueSeqNo;
    /**
     * Local edits not yet confirmed by the sim, oldest first. Block size 1,
     * so each map slot owns one event.
     */
    fa::deque<UserCommandIssueLocalEvent> mLocalQueue;
    /**
     * Units the command applies to, rebuilt from `mVariableData.mEntIds` plus
     * the queued select/deselect edits (`GetEntitiesUnderCursor`).
     */
    WeakSet<UserUnit> mCursorEntitySet;

    /**
     * Copies command constant data, initializes variable command payload
     * state and local queue lanes, and creates an empty cursor weak-set.
     */
    UserCommandIssueHelper(
      const SSTICommandConstantData& constantData,
      std::uint8_t deleteWhenDue,
      std::int32_t dueSeqNo
    );

    /**
     * Retires this helper once its due sequence is reached, otherwise drains
     * due local command-issue events and marks variable data dirty.
     */
    void AdvanceLocalEventsToBeat(std::int32_t beat) noexcept;

    /**
     * Removes this helper from the active session command map, releases its cursor weak-set and local event queue, then
     * lets typed command payload members destroy in source order.
     */
    ~UserCommandIssueHelper() noexcept;
  };
} // namespace moho
