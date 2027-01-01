// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "moho/ai/IAiCommandDispatch.h"
#include "moho/misc/Listener.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/EUnitCommandQueueStatus.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class SerConstructResult;
  class RRef;
} // namespace scfa

namespace moho
{
  class CUnitCommandQueue;
  class CAiTarget;
  struct SNavGoal;
  class Unit;

  enum ETaskStatus : std::int32_t;

  /**
   * Bases:
   * - base `CCommandTask`.
   * - base `IAiCommandDispatch`.
   * - base `Listener<EUnitCommandQueueStatus>`.
   */
  class IAiCommandDispatchImpl :
    public CCommandTask,
    public IAiCommandDispatch,
    public Listener<EUnitCommandQueueStatus>
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): a unit's own one sits in the
     * block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED

    /**
     * Initializes base command-task/listener lanes and clears dispatch state
     * with no bound command queue.
     */
    IAiCommandDispatchImpl();

    /**
     * Binds this dispatch task to one unit, creates one task-thread lane on the simulation task stage, and links this
     * object as queue-status listener into the unit command queue broadcaster ring.
     */
    explicit IAiCommandDispatchImpl(Unit* unit);

    ~IAiCommandDispatchImpl() override;

    /**
     * Drives the command-dispatch task state machine, starting queue-head dispatch when the unit is ready and consuming
     * queue-result transitions when the linked command task finishes.
     */
    int Execute() override;

    /**
     * Handles queue-status events from the owner command queue by either refreshing unit speed-through status on
     * insertion or interrupting active subtasks when queue clear/refresh events arrive.
     */
    void OnEvent(EUnitCommandQueueStatus event) override;

    /**
     * Stops active attacker/silo-side work on the owned unit, requests a UI
     * refresh, and marks the dispatch result as stopped.
     */
    int Stop();

    int KillSelf();

    /**
     * Applies a new movement layer to the owned unit's motion controller from
     * the navigation goal payload.
     */
    void SetNewTargetLayer(const SNavGoal& goal);

    /**
     * Validates a carrier target, reports illegal carriers, and schedules the
     * carrier-land task lane as a child of `parentTask`.
     */
    static void IssueCarrierLandTask(Unit* unit, CCommandTask* parentTask);

    /**
     * Validates one candidate unit for teleport-call support and either emits a warning for illegal categories or
     * allocates one `CUnitCallTeleport` task bound to this dispatch context.
     */
    void IssueCallTeleportTask(Unit* unit);

    /**
     * Validates one candidate unit for air-staging-call support and either emits a warning for illegal categories or
     * allocates one `CUnitCallAirStagingPlatform` task bound to this dispatch context.
     */
    void IssueCallAirStagingPlatformTask(Unit* unit);

    /**
     * Validates one candidate unit for land-transport-call support and either emits an illegal-transport warning or
     * allocates one `CUnitCallLandTransport` task bound to this dispatch context.
     */
    void IssueCallLandTransportTask(Unit* unit);

    /**
     * Validates one candidate unit for refuel dispatch (alive, not being built, and backed by an air-staging transport)
     * and allocates one `CUnitRefuel` task bound to this dispatch context.
     */
    void IssueRefuelTask(Unit* unit);

    /**
     * Allocates one command-dispatch object and stores it as an unowned
     * construct result payload.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads reflected `CCommandTask` base state, dispatch state byte, and
     * `CUnitCommandQueue*` pointer lane.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves reflected `CCommandTask` base state, dispatch state byte, and
     * `CUnitCommandQueue*` pointer lane.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    static scfa::RType* sType;

    std::uint8_t mState;
    CUnitCommandQueue* mCommandQueue;
  };

  /**
   * Allocates one `IAiCommandDispatchImpl`, warms the built-task child lane used by unit start-up dispatch flow, and
   * returns the `IAiCommandDispatch` base view.
   */
  [[nodiscard]] IAiCommandDispatch* AI_CreateCommandDispatch(Unit* unit);

#if SCFA_ARCH_64BIT // sim_DispatchSleep
  /**
   * Added in our engine implementation (sim_DispatchSleep): the unit's queue holds a command, so the task that hands
   * commands out runs again at its own place in its stage's walk.
   */
  void AI_WakeCommandDispatch(const Unit& unit) noexcept;
#endif
} // namespace moho
