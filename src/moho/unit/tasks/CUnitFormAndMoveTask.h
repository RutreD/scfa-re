// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/EFormationdStatusTypeInfo.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/ECommandEvent.h"

namespace moho
{
  class CAiFormationInstance;
  class IAiCommandDispatchImpl;

  /**
   * form-and-move command task.
   */
  class CUnitFormAndMoveTask :
    public CCommandTask,
    public Listener<EAiNavigatorEvent>,
    public Listener<EFormationdStatus>,
    public Listener<ECommandEvent>
  {
  public:
    SCFA_TYPE_POOLED(
      CUnitFormAndMoveTask
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    static scfa::RType* sType;

    /**
     * Initializes one detached form-move task with self-linked listener lanes.
     */
    CUnitFormAndMoveTask();

    /**
     * Initializes one form-move task from dispatch/formation context, seeds
     * the current formation-adjusted navigator goal, and links listener lanes.
     */
    CUnitFormAndMoveTask(CCommandTask* dispatchTask, CAiFormationInstance* formation);

    /**
     * Unlinks all listener lanes, aborts navigator movement, clears unit
     * form-move state bit, and tears down command-task ownership.
     */
    ~CUnitFormAndMoveTask() override;

    /**
     * Allocates one form-move task when formation and dispatch navigator lanes
     * are valid, then forwards into constructor logic.
     */
    static void Create(CAiFormationInstance* formation, IAiCommandDispatchImpl* dispatchTask);

    /**
     * Returns active-task status when formation lane is valid and the unit has
     * not yet consumed cached formation-speed data.
     */
    int Execute() override;

    /**
     * Deserializes base command-task state, weak formation pointer lane, and
     * the formation-arrival flag.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes base command-task state, weak formation pointer lane, and the
     * formation-arrival flag.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Applies navigator event state transitions and resumes owner thread
     * processing.
     */
    void OnEvent(EAiNavigatorEvent event) override;

    /**
     * Handles formation status transitions by refreshing current formation goal
     * or marking form-move completion when the unit reaches valid formation lane.
     */
    void OnEvent(EFormationdStatus event) override;

    /**
     * Re-applies current formation-adjusted navigator goal when command
     * dispatch payload changes.
     */
    void OnEvent(ECommandEvent event) override;

  private:
    void ApplyFormationGoalFromCurrentUnit();
    void ResumeOwnerThreadNow();

  public:
    CAiFormationInstance* mFormation;
    std::uint8_t mFormationArrivalSatisfied;
  };
} // namespace moho

namespace scfa
{

} // namespace scfa
