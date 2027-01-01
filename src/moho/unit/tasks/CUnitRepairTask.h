// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/misc/Listener.h"
#include "moho/misc/WeakPtr.h"
#include "moho/task/CCommandTask.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/tasks/CBuildTaskHelper.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class IAiCommandDispatchImpl;
  class CUnitCommand;
  class Unit;

  /**
   * Builds the repair-task command/listener subobjects, initializes the shared
   * build helper, binds the target weak lane, and primes the repair mode flags.
   */
  class CUnitRepairTask : public CCommandTask, public Listener<ECommandEvent>
  {
  public:
    static scfa::RType* sType;

    /**
     * Deserializes repair-task runtime state in binary lane order: command-task
     * base, helper lane, command pointer lane, weak target lanes, then flags.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes repair-task runtime state (base command-task lane, build
     * helper, bound command pointer, weak target lanes, and state flags).
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Builds the repair-task command/listener subobjects, initializes the shared build helper, binds the target weak
     * lane, and primes the repair mode flags.
     */
    CUnitRepairTask(CCommandTask* parentTask, Unit* targetUnit, bool isSiloBuild);

    CUnitRepairTask();

    /**
     * Allocates one repair task and constructs it in place. Returns nothing: a script of the constructor can end the
     * order, which deletes the new task at once.
     */
    static void Allocate(CCommandTask* parentTask, Unit* targetUnit, bool isSiloBuild);

    /**
     * Runs the "ClearWork" unit script, detaches the embedded command-event listener, clears the owner unit's repairing
     * state bit, zeros its work progress and builder aim target.
     */
    ~CUnitRepairTask() override;

    /**
     * Repair/assist build-task state machine (Preparing/Waiting/Starting/ Processing/Complete): bails when the target
     * is gone, is the owner, or is fully healed and CanRepair() clears it.
     */
    int Execute() override;

    /**
     * Command-event handler: cancels the active repair (clears the build-target's NoReclaim bit, zeros owner work
     * progress, stops the build helper, unlinks the build-target lane).
     */
    void OnEvent(ECommandEvent event) override;

  private:
    /**
     * Returns whether the target may currently be repaired: false when the target needs refuel (fuel-using blueprint
     * with fuel ratio below full) or is a SHIELD whose shielded focus is itself damaged; true otherwise.
     */
    [[nodiscard]] bool CanRepair();

  public:
    CBuildTaskHelper mBuildHelper;
    WeakPtr<Unit> mTargetUnit;
    WeakPtr<Unit> mBuildTargetUnit;
    bool mInPosition;
    bool mIsSilo;
    bool mGuardAssistMode;
    bool mInheritingWork;
    CUnitCommand* mCommand;
  };
} // namespace moho
