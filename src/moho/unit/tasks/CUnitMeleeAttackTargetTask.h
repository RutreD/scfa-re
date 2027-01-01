// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/EAiAttackerEvent.h"
#include "moho/sim/SOCellPos.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CUnitAttackTargetTask.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Entity;
  class Unit;
  struct SOCellPos;

  /**
   * Minimal layout owner for `CUnitMeleeAttackTargetTask` type lanes.
   */
  class CUnitMeleeAttackTargetTask : public CAttackTargetTask
  {
  public:
    static scfa::RType* sType;

    /**
     * Constructs one melee-attack-target task instance in place.
     */
    CUnitMeleeAttackTargetTask();

    /**
     * Initializes one melee attack-target task from dispatch context, target
     * payload, formation lane, and formation-ignore mode.
     */
    CUnitMeleeAttackTargetTask(
      CCommandTask* dispatchTask,
      CAiTarget* target,
      CAiFormationInstance* formation,
      bool ignoreFormation
    );

    /**
     * Clears melee-task focus/target weak lanes, unlinks listeners, resets unit
     * attacking state, and tears down the embedded command-task base slice.
     */
    ~CUnitMeleeAttackTargetTask();

    /**
     * Allocates one melee attack-target task and forwards into the
     * dispatch-bound constructor lane with formation-ignore disabled.
     */
    static void CreateRespectFormation(CCommandTask* dispatchTask, CAiTarget* target, CAiFormationInstance* formation);

    /**
     * Allocates one melee attack-target task and forwards into dispatch-bound
     * constructor lane with formation-ignore enabled.
     */
    static void Create(CCommandTask* dispatchTask, CAiTarget* target, CAiFormationInstance* formation);

    /**
     * Executes one melee attack-task state-machine tick and returns scheduler
     * result code for task-thread dispatch.
     */
    int TaskTick();

    /**
     * Dispatches the command-task execute slot into `TaskTick`, matching every
     * other command task.
     */
    int Execute() override;

    /**
     * Deserializes base command-task state, melee-task pointer lanes, target
     * payload, navigation flags, destination cell, and planted-state lane.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes base command-task state, melee-task pointer lanes, target
     * payload, navigation flags, destination cell, and planted-state lane.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    /**
     * Selects one nearby enemy unit candidate for waiting-state melee engage
     * and writes whether the returned selection has immediate melee-space.
     */
    [[nodiscard]] Unit* SelectWaitingMeleeTarget(bool* outHasImmediateMeleeSpace);

    /**
     * Returns whether owner unit is within melee guard-scan radius of current
     * target (or cached target position when no target exists).
     */
    [[nodiscard]] bool InRange();

    /**
     * Returns true when this task is formation-bound and the formation lead
     * unit currently has one desired attacker target.
     */
    [[nodiscard]] bool HasFormationLeadDesiredTarget();

    /**
     * Releases planted O-grid reservation and aborts active navigator move.
     */
    void FreeSpot();

    /**
     * Returns true when the current destination cell still contacts the target
     * footprint/collision shell for melee engagement.
     */
    [[nodiscard]] bool IsDestinationCellInMeleeContactRange();

    /**
     * Builds one-cell navigator goal bounds from `destinationCell`, pushes the
     * goal to the owner navigator, and caches the destination cell lane.
     */
    void SetDestinationCellGoal(const SOCellPos& destinationCell);

    /**
     * Rebuilds one-cell navigator goal bounds from cached `mDestination`
     * without modifying task destination state.
     */
    void RefreshDestinationCellGoal();

    /**
     * Converts one world-space destination to footprint-origin cell
     * coordinates, then routes through `SetDestinationCellGoal`.
     */
    void SetDestinationGoalFromWorldPosition(const moho::math::Vector3f& worldPosition);

    /**
     * Sets navigator destination-unit follow lane and refreshes the cached
     * destination cell from target footprint-centered world position.
     */
    void SetDestUnit(Entity* destinationEntity);

    /**
     * Refreshes melee destination from formation-adjusted target position when
     * in formation mode, otherwise from live entity target weak-link state.
     */
    void UpdateTarget();

    /**
     * Refreshes cached target world position from current target payload and
     * falls back to owner unit position when result is invalid.
     */
    void UpdatePosition();

    /**
     * Applies a new desired attacker target when it differs by entity;
     * otherwise resets attacker reporting state. False when a script ended the order, which deletes this task.
     */
    [[nodiscard]] bool UpdateDesiredTarget(CAiTarget* desiredTarget);

    /**
     * Reconciles formation/target state and refreshes melee navigator goals
     * from either formation-adjusted cells or current cached target position. False when a script ended the order,
     * which deletes this task.
     */
    [[nodiscard]] bool RefreshMeleeNavigationGoal();

    /**
     * Handles attacker-event transitions for melee task state flow, including target refresh/replant when new melee
     * contact room opens around focus target.
     */
    void HandleAiAttackerEvent(EAiAttackerEvent event);

    /**
     * Syncs command-target payload on event `0` and advances the task from
     * waiting to starting state.
     */
    void HandleCommandEvent(ECommandEvent event);

    /**
     * vtable, installed by the constructor.
     */
    void OnEvent(
      EAiAttackerEvent event
    ) override
    {
      HandleAiAttackerEvent(event);
    }

    /**
     * vtable, installed by the constructor.
     */
    void OnEvent(
      ECommandEvent event
    ) override
    {
      HandleCommandEvent(event);
    }

  public:
    /**
     * Are the bases: `CCommandTask`, the
     * attacker-event listener and the command-event listener.
     */
    CCommandTask* mDispatchTask;
    CUnitCommand* mCommand;
    CAiFormationInstance* mFormation;
    CAiTarget mTarget;
    moho::math::Vector3f mTargetPosition;
    SOCellPos mDestination;
    bool mHasMobileTarget;
    bool mIgnoreFormationUpdates;
    bool mNeedsNavigatorGoalUpdate;
    bool mPlanted;
  };
} // namespace moho

namespace scfa
{
} // namespace scfa
