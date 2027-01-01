// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/math/Vector3.h"
#include "moho/ai/CAiTarget.h"
#include "moho/misc/Listener.h"
#include "moho/misc/WeakPtr.h"
#include "moho/path/SNavGoal.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/ECommandEvent.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CAiTarget;
  class CUnitCommand;
  class Entity;
  class IAiCommandDispatchImpl;
  struct RUnitBlueprint;
  template <class T>
  class EntitySetTemplate;
  struct SOCellPos;
  class Unit;

  /**
   * command-task owner for unit guard behavior state.
   */
  class CUnitGuardTask : public CCommandTask, public Listener<ECommandEvent>
  {
  public:
    static scfa::RType* sType;

    /**
     * Deserializes guard-task runtime state, including command links, target
     * payload, guard-state flags, weak unit lanes, and movement goal vectors.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes guard-task runtime state, including command links, target
     * payload, guard-state flags, weak unit lanes, and movement goal vectors.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Initializes guard-task command/listener lanes, clears weak references,
     * resets target payload, and zeros guard-goal rectangle state.
     */
    CUnitGuardTask();

    /**
     * Constructs one dispatch-bound guard task: binds the command/listener lanes to the owner's current command, copies
     * the guard target payload, sets the owner's Guarding state bit, refreshes the guarded-unit lanes.
     */
    CUnitGuardTask(IAiCommandDispatchImpl* dispatch, CAiTarget* target);

    /**
     * Allocates one guard-task object and forwards the dispatch/target arguments
     * into in-place construction.
     */
    static void Create(IAiCommandDispatchImpl* dispatch, CAiTarget* target);

    /**
     * Clears owner unit guard/guard-busy state bits, drops the guarded-unit association, zeros the unit's
     * guarded-position lane.
     */
    ~CUnitGuardTask() override;

    /**
     * Advances one guard-task tick: reconciles linked command ownership lanes, refreshes guarded-unit state, dispatches
     * follow-up guard subtasks (refuel/ferry/build/combat/reclaim/assist), and updates move-goal steering state.
     */
    int Execute() override;

  private:
    /**
     * Marks owner unit move-abort state flag and forwards one navigator abort
     * call when a navigator lane is present.
     */
    void AbortMove();

    /**
     * Handles command-listener refresh flow by copying the linked command target payload into `mTarget` and refreshing
     * guarded-unit lanes.
     */
    void OnEvent(ECommandEvent event) override;

    /**
     * Refreshes guarded-unit weak lanes and guard position state from the
     * current `mTarget` payload, including transport/ferry preference flags.
     */
    void RefreshGuardedUnitFromTarget();

    /**
     * Walks the guarded-unit chain and chooses the unit that should source
     * guard-follow-up commands while avoiding previously visited units.
     */
    [[nodiscard]] Unit* ResolveGuardCommandSourceUnit(Unit* guardedUnit, EntitySetTemplate<Unit>& visitedUnits) const;

    /**
     * Computes and reserves one guard move-anchor world position when the
     * cached move-anchor lane is still zero, then returns that lane.
     */
    [[nodiscard]] moho::math::Vector3f EnsureReservedGuardMoveAnchorPosition();

    /**
     * Resolves one rebuilder guard anchor from queued guard commands, caches
     * it into the secondary guard-anchor lane, and reserves owner ogrid space.
     */
    [[nodiscard]] moho::math::Vector3f ResolveRebuilderGuardQueueAnchorPosition();

    /**
     * Resolves the current guard reference world position from guarded-unit,
     * rebuilder queue, or queue-head command lanes.
     */
    [[nodiscard]] moho::math::Vector3f ResolveGuardReferencePosition();

    /**
     * Returns whether owner distance to the current guard reference position
     * exceeds guarded-footprint threshold plus `extraRange`.
     */
    [[nodiscard]] bool IsOutsideGuardReferenceRange(float extraRange);

    /**
     * Returns whether owner footprint-min cell lies inside one goal rectangle
     * bounds.
     */
    [[nodiscard]] bool IsOwnerCellInsideGoalBounds(const SNavGoal& goal) const;

    /**
     * Compares the primary goal rectangle bounds lanes (`min/max X/Z`) for
     * exact equality.
     */
    [[nodiscard]] static bool IsSameGoalBounds(const SNavGoal& lhs, const SNavGoal& rhs);

    /**
     * Updates guard-follow movement goal state, including move-target
     * preparation/clamping and navigator-goal submission gates.
     */
    void UpdateGuardFollowMoveGoal();

    /**
     * Evaluates engineer/pod guard completion gates using queue-next-command
     * and guarded-unit idle-state lanes.
     */
    [[nodiscard]] bool ShouldAbortGuardForBuilderContext() const;

    /**
     * Tries to dispatch factory-build/upgrade follow-up tasks from owner or
     * guarded-unit build queues for builder-guard lanes.
     */
    void TryDispatchFactoryOrUpgradeFromGuardQueues();

    /**
     * Resolves one guard-context structure blueprint and build-cell target from
     * rebuilder queues or guarded-unit build-mobile command lanes.
     */
    [[nodiscard]] const RUnitBlueprint* TryResolveGuardBuildBlueprint(SOCellPos& outBuildCellPos);

    /**
     * Converts one resolved build-cell target into world-space placement and
     * dispatches one mobile-build task for `buildBlueprint`.
     */
    void DispatchMobileBuildTask(const RUnitBlueprint* buildBlueprint, const SOCellPos& buildCellPos);

    /**
     * Returns whether owner builder queue already contains a guard command that
     * targets the candidate unit's current world position.
     */
    [[nodiscard]] bool HasGuardCommandAtUnitPosition(const Unit* candidateUnit) const;

    /**
     * Selects one assist/capture candidate unit from guarded focus lanes or
     * nearby guard-area scan lanes for follow-up dispatch.
     */
    [[nodiscard]] Unit* SelectAssistOrCaptureCandidateUnit();

    /**
     * Dispatches guard follow-up work for one candidate unit: allied targets
     * route to repair/silo-assist tasks, enemy targets route to capture.
     */
    void DispatchAssistOrCaptureTask(Unit* targetUnit);

    /**
     * Builds one target payload for `enemy` and dispatches an attack-target
     * task bound to this guard task's command-dispatch lane.
     */
    void SetEnemy(Entity* enemy);

    /**
     * Builds one target payload for `targetEntity` and dispatches a reclaim
     * task through this guard task's command-dispatch lane.
     */
    void IssueReclaimTaskForEntity(Entity* targetEntity);

    /**
     * Returns the guarded unit's reclaim focus entity when this guard owner is
     * reclaim-capable and the guarded unit is actively reclaiming.
     */
    [[nodiscard]] Entity* ResolveGuardedReclaimFocusEntity() const;

    /**
     * Uses the owner's attacker interface to pick the best enemy in guard-scan range and clears any cached guard-move
     * reservation direction when a new enemy target is acquired.
     */
    [[nodiscard]] Entity* GetBestEnemy();

  public:
    bool mTrackGuardedUnit;
    bool mRefreshGuardedUnitFromNearby;
    bool mDisableBestEnemySearch;
    bool mDisableReactionState;
    bool mPreferTransportRefuel;
    bool mAllowFerryBeaconRedirect;
    /**
     * The guarded unit is being built or upgraded and is not a factory, shield, silo or mobile unit.
     */
    bool mGuardingConstruction;
    WeakPtr<Unit> mSecondaryUnit;
    CCommandTask* mCommandTask;
    WeakPtr<CUnitCommand> mPrimaryCommandRef;
    WeakPtr<CUnitCommand> mCommandRef;
    CAiTarget mTarget;
    moho::math::Vector3f mGuardDirection;
    moho::math::Vector3f mGuardMoveAnchorPosition;
    SNavGoal mGuardGoal;
  };
} // namespace moho
