// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/math/Box3.h"
#include "moho/entity/Entity.h"
#include "moho/misc/Listener.h"
#include "moho/path/SNavGoal.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/ECommandEvent.h"

namespace scfa
{
  class RRef;
  class RType;
} // namespace scfa

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class CCommandTask;
  class CUnitCommand;
  class Entity;
  class IAiCommandDispatchImpl;
  class IFormationInstance;

  /**
   * Runtime owner for the patrol/target command task.
   *
   * Layout from the two constructors and the four behavior bodies.
   * Complete-object size stays 0xF0.
   */
  class CUnitPatrolTask : public CCommandTask, public Listener<ECommandEvent>, public Listener<EFormationdStatus>
  {
  public:
    static scfa::RType* sType;

    /**
     * Default-constructs one patrol-task lane. Publishes the task/listener vtables, self-links the two listener
     * intrusive nodes and the embedded `EntitySetTemplate<Entity>` membership node.
     */
    CUnitPatrolTask() noexcept;

    /**
     * Initializes one patrol-task lane from dispatch context, goal payload,
     * optional formation instance, and formation-mode flag.
     */
    CUnitPatrolTask(
      CCommandTask* dispatchTask,
      const void* goalPayload,
      IFormationInstance* formationInstance,
      bool inFormation
    );

    /**
     * Complete-object destructor. In order: (1) unconditionally unlink the command-event listener lane; (2) if
     * the owner unit still has a navigator, stop honoring its formation.
     */
    ~CUnitPatrolTask() override;

    /**
     * Allocates one patrol-task object and forwards constructor arguments into
     * in-place construction.
     */
    static void Create(CCommandTask* dispatchTask, const void* goalPayload, bool inFormation);

    /**
     * Formation-instance allocation overload. Called by `IAiCommandDispatchImpl::DispatchTask` when the task dispatch
     * lane has an existing `IFormationInstance` to bind rather than a simple "in-formation" flag.
     */
    static void
    CreateWithFormation(CCommandTask* dispatchTask, const void* goalPayload, IFormationInstance* formationInstance);

    /**
     * Advances one patrol tick: refuel/repair-platform handoff, best-enemy attack handoff, patrol reclaim/attack
     * evaluation, and navigator goal resubmission. Returns a scheduler status word (7 = wait, -1 = done).
     */
    int Execute() override;

    /**
     * Rebuilds `mGoal` as a 1-cell rect around the bound command's resolved cell position
     * (`CUnitCommand::GetPosition(mBoundCommand, mUnit, ...)`): `{minX=cellX, minZ=cellZ, maxX=cellX+1, maxZ=cellZ+1}`.
     */
    void OnEvent(ECommandEvent event) override;

    /**
     * Sets `mNavStalled` when the formation reports it has reached its goal
     * (`event == FORMATIONSTATUS_FormationAtGoal`); ignores every other status.
     */
    void OnEvent(EFormationdStatus event) override;

    /**
     * Builds a new `CUnitPatrolTask` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads patrol-task state from an archive in binary lane order: the base `CCommandTask` sub-object (by reflected
     * type), the dispatch / formation binding / formation instance pointer lanes, the navigator goal payload.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Line-for-line mirror of `MemberDeserialize`: saves the same field set in the same order using the reflection
     * write path, `RRef_*` + WriteRawPointer for the tracked pointer lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    /**
     * Collects in-range blips that overlap the patrol search box, then asks the owner attacker for the best enemy
     * within guard-scan radius. Returns that enemy entity, or null.
     */
    [[nodiscard]] Entity* FindTarget();

    /**
     * Scores COGrid entities within the patrol search box for reclaim/attack handling. Applies the
     * PATROLHELPER/COMMAND/SACU_BEHAVIOR gates, the army no-rush zone, per-entity alliance/reclaimable checks.
     */
    [[nodiscard]] Entity* EvaluatePatrolReclaimAttack();

    /**
     * Rebuilds the oriented world-space `mSearchBox` (moho::math::Box3f) covering the patrol leg.
     */
    void RecomputePatrolSearchBox();

  public:
    /**
     * Navigator goal rectangle payload (copied from ctor goal argument).
     */
    SNavGoal mGoal;
    bool mMoving;      // task has an active navigator move in flight
    bool mNavStalled;  // navigator reported a stall on the current move
    bool mInFormation; // task is operating in formation-follow mode
    // World-space search box used for the patrol reclaim/attack query.
    moho::math::Box3f mSearchBox;
    /**
     * Per-tick counter (incremented every tick; patrol-arrival gate uses > 3).
     */
    std::int32_t mTickCounter;
    /**
     * Dispatch owner used to issue refuel/reclaim/attack/repair sub-tasks.
     */
    IAiCommandDispatchImpl* mDispatch;

    /**
     * The patrol command this task is bound to - the queue-head command at
     * construction time, and the leg-start reference every search-box rebuild
     * resolves through `CUnitCommand::GetPosition`.
     */
    CUnitCommand* mBoundCommand;

    /**
     * Bound formation instance (null when patrolling without a formation).
     */
    IFormationInstance* mFormationInstance;

    /**
     * Per-army entity-membership node: an intrusive
     * `EntitySetTemplate<Entity>` linked into `mUnit->mSim->mEntityDB`.
     * The default ctor self-links this node and the arg ctor links it into the
     * sim entity DB; it is NOT a goal-payload copy (the goal lives in mGoal).
     */
    EntitySetTemplate<Entity> mMembership;
  };
} // namespace moho
