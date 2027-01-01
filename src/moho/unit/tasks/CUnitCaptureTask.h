// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include "moho/misc/CEconomyEvent.h"
#include "moho/misc/Listener.h"
#include "moho/misc/WeakPtr.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"

namespace moho
{
  class CAiTarget;
  class CUnitCommand;
  class Entity;
  class Unit;

  /**
   * Runtime owner for unit-capture command task state.
   */
  class CUnitCaptureTask : public CCommandTask, public Listener<ECommandEvent>
  {
  public:
    SCFA_TYPE_POOLED(
      CUnitCaptureTask
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    /**
     * Initializes capture-task command/listener slices and zeroes capture
     * bookkeeping/economy lanes.
     */
    CUnitCaptureTask();

    /**
     * Initializes one capture-task lane from parent dispatch context, binds
     * target/listener ownership links, and seeds owner focus/target blip state.
     */
    CUnitCaptureTask(CCommandTask* parentTask, Entity* targetEntity);

    /**
     * Unlinks command/listener lanes, clears capture state from owner/target,
     * flushes economy request ownership, and tears down weak-target links.
     */
    ~CUnitCaptureTask() override;

    /**
     * Resolves one capture target from command payload, writes dispatch failure
     * result when absent, and constructs one capture-task object. Returns nothing: a script of the constructor can end
     * the order, which deletes the new task at once.
     */
    static void Create(CCommandTask* parentTask, CAiTarget* commandTarget);

    /**
     * Runs capture-task state transitions from range/setup through capture-cost
     * budgeting, economy-consumption progress, and final capture callbacks.
     */
    [[nodiscard]] int TaskTick();

    int Execute() override;

    /**
     * Saves base command-task state plus capture-task command/target/economy
     * ownership lanes and capture progress/rate values.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads base command-task state plus capture-task command/target/economy ownership lanes and capture progress/rate
     * values, replacing the owned economy request and unlinking the prior one from its intrusive lane.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Refreshes target/focus links from current command payload, resets capture
     * progress/economy lanes, and wakes owner task thread for immediate retick.
     */
    void OnEvent(ECommandEvent event) override;

  private:
    /**
     * Toggles target capture-state/captor-count bookkeeping and dispatches
     * start/failed capture script callbacks on owner and target lanes.
     */
    void DoCallback(bool start);

  public:
    CUnitCommand* mCommand;
    WeakPtr<Entity> mTargetEntity;
    bool mHasStarted;
    std::int32_t mCaptureProgress;
    std::int32_t mCaptureTime;
    CEconRequest* mConsumptionData;
    SEconValue mCaptureRate;
  };
} // namespace moho
