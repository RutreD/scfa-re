// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "Broadcaster.h"
#include "CUnitCommand.h"
#include "legacy/containers/Vector.h"
#include "moho/command/CmdDefs.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/misc/WeakPtr.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class RRef;
  class RType;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
} // namespace scfa

namespace moho
{
  class Entity;
  class Unit;

  class CUnitCommandQueue : public Broadcaster<EUnitCommandQueueStatus>
  {
  public:
    SCFA_PART_SLAB_ALLOCATED // Added in our engine implementation, sim_UnitParts
      /**
       * Initializes queue owner pointer, command lanes, and queue-head state.
       */
      explicit CUnitCommandQueue(Unit* unit);

    /**
     * Clears queued commands, releases weak-command storage, and unlinks the
     * queue from broadcaster intrusive lanes.
     */
    ~CUnitCommandQueue();

    /**
     * Saves the owning unit as an unowned pointer.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    /**
     * Reads the owning unit and builds a queue on it for an archive load.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads queue base/vector/type lanes and marks UI refresh state dirty.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves queue base/vector/type lanes and queue local counter lane.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Resolves/refetches reflection descriptor for CUnitCommandQueue.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    int FindCommandIndex(CmdId cmdId) const;

    /**
     * Returns the first queued command, or `nullptr` when the queue is empty
     * or the head weak pointer is expired.
     */
    CUnitCommand* GetCurrentCommand();

    /**
     * Returns the second queued command, or `nullptr` when fewer than two
     * commands are available or the second weak pointer is expired.
     */
    CUnitCommand* GetNextCommand();

    /**
     * Returns the current queue-tail command, or `nullptr` when the queue is
     * empty or the tail weak pointer is expired.
     */
    CUnitCommand* GetLastCommand();

    /**
     * Returns one command at `index`, or `nullptr` when index is out of range
     * or the weak pointer at that slot is expired.
     */
    CUnitCommand* GetCommandInQueue(unsigned int index) const;

    /**
     * Returns true when the queue has no remaining command entries.
     */
    bool Finished() const;

    /**
     * Inserts one command into this queue at `index`, updates sim command-digest
     * lanes, marks refresh state, and emits queue inserted-event.
     */
    void InsertCommandToQueue(CUnitCommand* command, int index);

    /**
     * Chooses one insertion index for `command` (including patrol/follow-up
     * ordering lane) and forwards into `InsertCommandToQueue`.
     */
    void AddCommandToQueue(CUnitCommand* command);

    /**
     * Removes the current head command from this queue and emits refresh/changed
     * queue-status events.
     */
    void RemoveFirstCommandFromQueue();

    /**
     * Rotates the current queue-head command to queue tail and emits a
     * reorder queue-status event.
     */
    void MoveFirstCommandToBackOfQueue();

    /**
     * Finds one queued command by command-object identity and moves that
     * entry to queue tail, then emits a reorder queue-status event.
     */
    bool MoveCommandToBackOfQueue(unsigned int index);

    /**
     * Finds one queued entry by command pointer and forwards to indexed
     * move-to-back queue reordering.
     */
    bool MoveCommandToBackOfQueue(const CUnitCommand* command);

    bool RemoveCommandFromQueue(const CUnitCommand* command);

    bool RemoveCommandFromQueue(unsigned int index);

    /**
     * Clears queued commands in reverse order and marks owner sync state dirty
     * for specific head command families.
     */
    void ClearCommandQueue();

    /**
     * Counts the queued `UNITCOMMAND_BuildFactory` orders and adds each
     * one's remaining build count (`mVarDat.mCount`) into `totalBuildCount`.
     */
    [[nodiscard]] int CountFactoryBuildCommands(int& totalBuildCount) const;

    /**
     * Updates one queued command target payload from `targetEntity` and marks
     * queue refresh state dirty when index/target are valid.
     */
    void SetCommandTarget(unsigned int index, Entity* targetEntity);

    /**
     * `mNeedsRefresh = true`, and (added in our engine implementation, sim_QueueHint) the owner unit's queue
     * hint: called after every change of `mCommandVec`, so the hint knows whether the queue holds commands.
     */
    void MarkNeedsRefresh() noexcept;

  private:
    /**
     * Returns true when the current head command family requires owner sync/UI
     * refresh updates on queue-head transition.
     */
    bool NeedsUIRefresh();

  public:
    static scfa::RType* sType;

    Unit* mUnit;
    fa::vector<WeakPtr<CUnitCommand>> mCommandVec;
    EUnitCommandType mCommandType; // mirrors queue head command family
    int32_t unk0;
    bool mNeedsRefresh;
  };
} // namespace moho
