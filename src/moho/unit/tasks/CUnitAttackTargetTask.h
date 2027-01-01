// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "scfa/core/reflection/Reflection.h"
#include "moho/math/Vector3.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/EAiAttackerEvent.h"
#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CAiFormationInstance;
  class CAiTarget;
  class CCommandTask;
  struct SOCellPos;
  class UnitWeapon;

  /**
   * Shared base for the two concrete attack-target tasks, and the home of the
   * dispatch allocation helpers.
   *
   * Deriving from the raw-storage stub instead left the embedded command task
   * holding `CCommandTask`'s own vtable, so `CTaskStage::UserFrame` dispatched
   * every attack task into `CCommandTask::Execute` -- the `_purecall` slot,
   * whose stand-in calls `std::terminate()`. Issuing any attack order aborted
   * the process from the sim thread.
   */
  class CAttackTargetTask : public CCommandTask, public Listener<EAiAttackerEvent>, public Listener<ECommandEvent>
  {
  public:
    using CCommandTask::CCommandTask;

    /**
     * Chooses melee-vs-ranged attack task allocation from dispatch unit state, then forwards into the corresponding
     * dispatch-bound constructor lane. Returns nothing: a script of the constructor can end the order, which deletes
     * the new task at once.
     */
    static void Create(CCommandTask* dispatchTask, CAiTarget* target, CAiFormationInstance* formation);

    /**
     * Formation-respecting attack task allocation overload.
     */
    static void CreateRespectFormation(
      CCommandTask* dispatchTask,
      CAiTarget* target,
      CAiFormationInstance* formation,
      bool enableOverchargeWeapon
    );
  };

  // The base ends here: what used to be padding is the
  // two siblings' own fields, and they now declare them.

  /**
   * Minimal layout owner for attack-target task lanes.
   */
  class CUnitAttackTargetTask : public CAttackTargetTask
  {
  public:
    static scfa::RType* sType;

    /**
     * Initializes one detached ranged attack-target task with self-linked
     * listener nodes and default target/cache state.
     */
    CUnitAttackTargetTask();

    /**
     * Initializes one ranged attack-target task from dispatch context, target
     * payload, formation lane, and overcharge toggle state.
     */
    CUnitAttackTargetTask(
      CCommandTask* dispatchTask,
      CAiTarget* target,
      CAiFormationInstance* formation,
      bool ignoreFormation,
      bool enableOverchargeWeapon
    );

    /**
     * Clears attack-task unit/listener lanes, disables temporary weapon state,
     * and tears down the embedded command-task base slice.
     */
    ~CUnitAttackTargetTask();

    /**
     * Builds one rectangular navigator goal around `targetPosition` using
     * weapon max radius and dispatches it to the owner unit navigator.
     */
    void SetWeaponGoal(const moho::math::Vector3f& targetPosition, UnitWeapon* weapon);

    /**
     * Builds one single-cell navigation goal from `targetCell` and submits it
     * through the owner unit navigator when present.
     */
    void SetPosGoal(const SOCellPos& targetCell);

    /**
     * Refreshes cached attack-target world position from current `mTarget`,
     * then falls back to owner-unit position when the cached vector is invalid.
     */
    void UpdatePos();

    /**
     * Advances one ranged attack-target task tick through preparation,
     * movement/range management, attack handoff, and final fire gating.
     */
    [[nodiscard]] int TaskTick();

    /**
     * Dispatches the command-task execute slot into `TaskTick`, the same way
     * `CUnitReclaimTask` and the other command tasks do.
     */
    int Execute() override;

    /**
     * Deserializes base command-task state, attack-task pointer lanes, target
     * payload, and boolean state flags.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes base command-task state, attack-task pointer lanes, target
     * payload, and boolean state flags.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    /**
     * Refreshes formation/target-driven navigation goals, updates current
     * attack position cache, and applies per-layer targeting movement. False when a script ended the order, which
     * deletes this task.
     */
    [[nodiscard]] bool Update();

    /**
     * Converts one world-space position to owner-footprint cell origin and
     * routes it through `SetPosGoal`.
     */
    void SetPosGoalFromWorldPosition(const moho::math::Vector3f& position);

    /**
     * Returns true when horizontal distance from owner to target cache is
     * below `distance`.
     */
    [[nodiscard]] bool IsWithinHorizontalDistance(float distance) const;

    /**
     * Returns true when formation-lead attacker already has one desired target
     * while this task is still honoring formation updates.
     */
    [[nodiscard]] bool HasFormationLeadDesiredTarget() const;

    /**
     * Refreshes navigation destination from current target/formation context.
     */
    void RefreshNavigationGoal();

    /**
     * Re-enables formation influence on navigator and aborts current move.
     */
    void AbortNavigation();

    /**
     * Handles attacker-event state transitions for the ranged attack task, updates dispatch-result lanes, and wakes the
     * owner thread for immediate re-evaluation.
     */
    void HandleAiAttackerEvent(EAiAttackerEvent event);

    /**
     * Synchronizes task target payload from current command-event context,
     * refreshes attacker desired-target state, and wakes owner-thread flow.
     */
    void HandleCommandEvent(ECommandEvent event);

    /**
     * installed by the constructor.
     */
    void OnEvent(
      EAiAttackerEvent event
    ) override
    {
      HandleAiAttackerEvent(event);
    }

    /**
     * installed by the constructor.
     */
    void OnEvent(
      ECommandEvent event
    ) override
    {
      HandleCommandEvent(event);
    }

    /**
     * Updates owner attacker desired-target payload and relinks this task into
     * the attacker event-list lane when the entity target changed. False when a script ended the order, which deletes
     * this task.
     */
    [[nodiscard]] bool UpdateAttacker(CAiTarget* desiredTarget);

  public:
    /**
     * Are the bases: `CCommandTask`, the
     * attacker-event listener and the command-event listener.
     */
    CAiFormationInstance* mFormation;
    UnitWeapon* mWeapon;
    CAiTarget mTarget;
    moho::math::Vector3f mTargetPosition;
    std::uint8_t mHasMobileTarget;
    std::uint8_t mIgnoreFormationUpdates;
    std::uint8_t mIsGrounded;
    CCommandTask* mDispatchTask;
    CUnitCommand* mCommand;
  };
} // namespace moho

namespace scfa
{
} // namespace scfa
