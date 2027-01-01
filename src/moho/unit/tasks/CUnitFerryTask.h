// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/misc/WeakPtr.h"
#include "moho/task/CCommandTask.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class RRef;
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CUnitCommand;
  class IAiCommandDispatchImpl;
  template <class T>
  class EntitySetTemplate;
  class Unit;

  /**
   * Runtime owner for ferry task command lanes.
   */
  class CUnitFerryTask : public CCommandTask
  {
  public:
    static scfa::RType* sType;

    /**
     * Aborts active navigation for the owner unit, clears ferry-task state bits,
     * and unlinks ferry/beacon weak-reference lanes before base-task teardown.
     */
    ~CUnitFerryTask() override;

    /**
     * Initializes one ferry task from dispatch + world-position context, snapshots transport-load state, and binds
     * current ferry-beacon command ownership when present.
     */
    CUnitFerryTask(IAiCommandDispatchImpl* dispatch, const moho::math::Vector3f& ferryPosition);

    /**
     * Initializes one ferry-task lane from parent command-task and target-unit
     * payload context.
     */
    CUnitFerryTask(CCommandTask* parentTask, Unit* targetUnit);

    /**
     * Builds an empty task for the serializer to fill (what `CUnitFerryTaskTypeInfo::NewRef`,
     * constructs).
     */
    CUnitFerryTask();

    /**
     * Allocates one ferry-task object and forwards dispatch-position context into in-place construction. Returns
     * nothing: a script of the constructor can end the order, which deletes the new task at once.
     */
    static void CreateFromDispatch(IAiCommandDispatchImpl* dispatch, const moho::math::Vector3f& ferryPosition);

    /**
     * Allocates one ferry-task object and forwards constructor arguments into in-place construction. Returns nothing,
     * as above.
     */
    static void Create(CCommandTask* parentTask, Unit* targetUnit);

    /**
     * Collects the owner army's LAND units that are waiting for a ferry (`UNITSTATE_WaitForFerry`, no assigned
     * transport, not attached/loading), that this ferry can carry and has space for.
     */
    void FilterTransportableUnits(EntitySetTemplate<Unit>& outUnits);

    /**
     * Returns true when an upcoming transportable unit is headed to this ferry: either the ferry factory's head build
     * command produces a blueprint the transport has space for.
     */
    [[nodiscard]] bool HasNewUnit();

    /**
     * When transportable units are waiting, spawns a `CUnitLoadUnits` child task and reports true. Otherwise reports
     * true only when units are already loaded (and no new unit is inbound from the ferry factory).
     */
    [[nodiscard]] bool HasNextUnitToLoad();

    /**
     * Copies the owner unit's queued commands into `outCommands`, then replaces them with the route source when one
     * exists: the ferry factory's builder queue, the route unit's own command queue.
     */
    void GetUnitCommands(fa::vector<WeakPtr<CUnitCommand>>& outCommands);

    /**
     * Per-tick ferry state machine. Aborts (-1) when the route/ferry/beacon liveness guards fail; warps the beacon onto
     * the current command target when it drifted more than 1.0 world unit; snapshots `mPos` from the beacon.
     */
    int Execute() override;

    /**
     * Loads this ferry task's own state on top of the base `CCommandTask` load: `mDispatch` (typed pointer read),
     * `mCommandIndex` (int), `mFollowsExistingRoute` (bool), `mPos` (Vector3f).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Mirrors `MemberDeserialize`: writes the base `CCommandTask` state, `mDispatch` (as an unowned `CCommandTask*`
     * tracked pointer via `scfa::RRef_CCommandTask`/`WriteRawPointer`), `mCommandIndex`, `mFollowsExistingRoute`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    /**
     * Waiting-phase worker.
     */
    void MoveToNextRoutePoint();

    /**
     * Starting-phase worker. Clamps `mCommandIndex` into the route range, builds a one-cell unload goal at that
     * command's target (offset by half the owner footprint), spawns a `CUnitUnloadUnits` child task.
     */
    void IssueUnloadAtRoutePoint();

    /**
     * Processing-phase worker. Steps `mCommandIndex` back one route point and issues a move to that command's target
     * cell; with no previous point (or a dead command link) enters `TASKSTATE_Complete`.
     */
    void MoveToPreviousRoutePoint();

    /**
     * Complete-phase worker. When the owner unit is grounded (`LAYER_Land`) within
     * `RUnitBlueprintAir::StartTurnDistance` of `mPos`, simply restarts the cycle.
     */
    void ResumeFerryRoute();

  public:
    WeakPtr<Unit> mBeacon;
    IAiCommandDispatchImpl* mDispatch;
    std::int32_t mCommandIndex;
    /**
     * Set only by the (parentTask, targetUnit) constructor when the
     * target already belongs to a ferry route (an attached rider or a
     * FERRYBEACON). When set, route commands come from `mRouteUnit` (or the
     * transport ferrying to the same beacon) instead of the owner queue.
     */
    bool mFollowsExistingRoute;
    moho::math::Vector3f mPos;
    /**
     * The unit the ferry command targeted; when `mFollowsExistingRoute`
     * is set its command queue defines the route.
     */
    WeakPtr<Unit> mRouteUnit;
    WeakPtr<Unit> mFerryUnit;
  };
} // namespace moho

namespace scfa
{

} // namespace scfa
