// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CUnitCommandQueue.h"
#include <algorithm>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/entity/Entity.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/EUnitCommandQueueStatus.h"
#include "moho/unit/UnitTickStamps.h"

using namespace moho;

namespace
{
  scfa::RType* gQueueBaseType = nullptr;
  scfa::RType* gQueueWeakCommandVectorType = nullptr;
  scfa::RType* gQueueCommandTypeEnumType = nullptr;

  template <class TObject>
  [[nodiscard]] scfa::RType* ResolveCachedType(
    scfa::RType*& cache
  )
  {
    if (cache == nullptr) {
      cache = scfa::LookupRType(typeid(TObject));
    }
    SCFA_ASSERT(cache != nullptr);
    return cache;
  }

  template <class TObject>
  [[nodiscard]] TObject* ReadTrackedPointerAs(
    scfa::ReadArchive& archive,
    scfa::RType*& cache
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(&archive, scfa::RRef{});
    if (tracked.object == nullptr) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, ResolveCachedType<TObject>(cache));
    return static_cast<TObject*>(upcast.mObj);
  }

  [[nodiscard]] bool ShouldMarkOwnerSyncStateForQueueHead(
    const CUnitCommandQueue& queue
  )
  {
    if (queue.mCommandVec.empty()) {
      return false;
    }

    const CUnitCommand* const headCommand = queue.mCommandVec.front().GetObjectPtr();
    if (!headCommand) {
      return false;
    }

    switch (headCommand->mVarDat.mCmdType) {
    case EUnitCommandType::UNITCOMMAND_BuildSiloTactical:
    case EUnitCommandType::UNITCOMMAND_BuildSiloNuke:
    case EUnitCommandType::UNITCOMMAND_BuildFactory:
    case EUnitCommandType::UNITCOMMAND_Reclaim:
    case EUnitCommandType::UNITCOMMAND_Repair:
    case EUnitCommandType::UNITCOMMAND_Capture:
    case EUnitCommandType::UNITCOMMAND_TransportLoadUnits:
    case EUnitCommandType::UNITCOMMAND_TransportReverseLoadUnits:
    case EUnitCommandType::UNITCOMMAND_TransportUnloadUnits:
    case EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits:
    case EUnitCommandType::UNITCOMMAND_Upgrade:
    case EUnitCommandType::UNITCOMMAND_Dock:
      return true;
    default:
      return false;
    }
  }

  void EmitQueueEvent(
    CUnitCommandQueue& queue,
    const EUnitCommandQueueStatus event
  )
  {
    queue.BroadcastEvent(event);
  }

  void MarkOwningUnitSyncDirty(
    Unit* const unit
  )
  {
    if (!unit) {
      return;
    }
    unit->MarkNeedsSyncGameData();
  }

} // namespace

scfa::RType* CUnitCommandQueue::sType = nullptr;

/**
 * Initializes queue owner pointer, command lanes, and queue-head state.
 */
CUnitCommandQueue::CUnitCommandQueue(
  Unit* const unit
)
  : mUnit(unit)
  , mCommandVec()
  , mCommandType(EUnitCommandType::UNITCOMMAND_None)
  , unk0(0)
  , mNeedsRefresh(true)
{}

/**
 * Clears the queued commands. `mCommandVec`'s destructor then drops each weak link and frees the storage, and the
 * `Broadcaster` base unlinks the queue's listener ring.
 */
CUnitCommandQueue::~CUnitCommandQueue()
{
  ClearCommandQueue();
}

void CUnitCommandQueue::MemberSaveConstructArgs(
  scfa::WriteArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerSaveConstructArgsResult& result
)
{
  archive.WritePointer(mUnit, scfa::TrackedPointerState::Unowned, scfa::RRef{});
  result.SetUnowned(0u);
}

void CUnitCommandQueue::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  Unit* unit = nullptr;
  const scfa::RRef owner{};
  archive.ReadPointer(&unit, &owner);
  result.SetUnowned(scfa::MakeRRef(new CUnitCommandQueue(unit)), 0u);
}

/**
 * Loads queue base/vector/type lanes and marks UI refresh state dirty.
 */
void CUnitCommandQueue::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  scfa::RRef ownerRef{};
  archive->Read(
    ResolveCachedType<Broadcaster<EUnitCommandQueueStatus>>(gQueueBaseType),
    static_cast<Broadcaster<EUnitCommandQueueStatus>*>(this),
    ownerRef
  );
  archive->Read(
    ResolveCachedType<fa::vector<WeakPtr<CUnitCommand>>>(gQueueWeakCommandVectorType), &mCommandVec, ownerRef
  );
  archive->Read(ResolveCachedType<EUnitCommandType>(gQueueCommandTypeEnumType), &mCommandType, ownerRef);

  unsigned int decodedCounter = 0u;
  archive->ReadUInt(&decodedCounter);
  unk0 = static_cast<std::int32_t>(decodedCounter);
  MarkNeedsRefresh();
}

/**
 * Saves queue base/vector/type lanes and queue local counter lane.
 */
void CUnitCommandQueue::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  scfa::RRef ownerRef{};
  archive->Write(
    ResolveCachedType<Broadcaster<EUnitCommandQueueStatus>>(gQueueBaseType),
    static_cast<const Broadcaster<EUnitCommandQueueStatus>*>(this),
    ownerRef
  );
  archive->Write(
    ResolveCachedType<fa::vector<WeakPtr<CUnitCommand>>>(gQueueWeakCommandVectorType), &mCommandVec, ownerRef
  );
  archive->Write(ResolveCachedType<EUnitCommandType>(gQueueCommandTypeEnumType), &mCommandType, ownerRef);
  archive->WriteUInt(static_cast<unsigned int>(unk0));
}

/**
 * Resolves/refetches reflection descriptor for CUnitCommandQueue.
 */
scfa::RType* CUnitCommandQueue::StaticGetClass()
{
  return ResolveCachedType<CUnitCommandQueue>(sType);
}

/**
 * Finds the first queued command with the requested command id.
 */
int CUnitCommandQueue::FindCommandIndex(
  const CmdId cmdId
) const
{
  for (std::size_t i = 0; i < mCommandVec.size(); ++i) {
    const CUnitCommand* const command = mCommandVec[i].GetObjectPtr();
    if (command && command->mConstDat.cmd == cmdId) {
      return static_cast<int>(i);
    }
  }

  return -1;
}

/**
 * Returns the active head command when present.
 */
CUnitCommand* CUnitCommandQueue::GetCurrentCommand()
{
  if (mCommandVec.empty()) {
    return nullptr;
  }

  return mCommandVec.front().GetObjectPtr();
}

/**
 * Returns the queued command immediately after the head command when present.
 */
CUnitCommand* CUnitCommandQueue::GetNextCommand()
{
  if (mCommandVec.size() < 2u) {
    return nullptr;
  }

  return mCommandVec[1].GetObjectPtr();
}

/**
 * Returns the current queue-tail command when present.
 */
CUnitCommand* CUnitCommandQueue::GetLastCommand()
{
  if (mCommandVec.empty()) {
    return nullptr;
  }

  return mCommandVec.back().GetObjectPtr();
}

/**
 * Returns one queued command by index when that slot is valid.
 */
CUnitCommand* CUnitCommandQueue::GetCommandInQueue(
  const unsigned int index
) const
{
  const std::size_t queueIndex = static_cast<std::size_t>(index);
  if (queueIndex >= mCommandVec.size()) {
    return nullptr;
  }

  return mCommandVec[queueIndex].GetObjectPtr();
}

/**
 * Returns true when no queued command entries remain.
 */
bool CUnitCommandQueue::Finished() const
{
  return mCommandVec.empty();
}

/**
 * Inserts one command into this queue at `index`, updates command digest lanes,
 * marks refresh state, and emits inserted-event.
 */
void CUnitCommandQueue::InsertCommandToQueue(
  CUnitCommand* const command,
  const int index
)
{
  if (!command || !mUnit) {
    return;
  }

  Sim* const sim = command->mSim;
  if (sim != nullptr) {
    const EntId unitId = mUnit->GetEntityId();
    const CmdId commandId = command->mConstDat.cmd;
    sim->Logf(
      "InsertCommandToQueue, mUnit=0x%08x, cmd=0x%08x\n",
      static_cast<std::uint32_t>(unitId),
      static_cast<std::uint32_t>(commandId)
    );
    sim->mContext.Update(&unitId, sizeof(unitId));
    sim->mContext.Update(&commandId, sizeof(commandId));
  }

  command->AddUnit(mUnit, mCommandVec, index);
  MarkNeedsRefresh();
  EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_CommandInserted);
}

/**
 * Selects insertion lane for one command (including patrol-chain ordering)
 * and forwards into `InsertCommandToQueue`.
 */
void CUnitCommandQueue::AddCommandToQueue(
  CUnitCommand* const command
)
{
  const int queueSize = static_cast<int>(mCommandVec.size());
  int insertIndex = queueSize;

  if (
    command != nullptr && queueSize > 1 &&
    (command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_Patrol ||
     command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_FormPatrol)
  ) {
    const CUnitCommand* const head = GetCurrentCommand();
    if (
      head != nullptr &&
      (head->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_Patrol ||
       head->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_FormPatrol)
    ) {
      int minSerialIndex = 0;
      std::uint32_t minSerial = std::numeric_limits<std::uint32_t>::max();

      for (int i = 0; i < queueSize; ++i) {
        const CUnitCommand* const queued = mCommandVec[static_cast<std::size_t>(i)].GetObjectPtr();
        if (!queued) {
          continue;
        }

        const std::uint32_t serial = static_cast<std::uint32_t>(queued->mInstanceSerial);
        if (serial < minSerial) {
          minSerial = serial;
          minSerialIndex = i;
        }
      }

      insertIndex = (minSerialIndex > 0) ? minSerialIndex : queueSize;
    }
  }

  InsertCommandToQueue(command, insertIndex);
}

/**
 * Removes the head command and emits needs-refresh/changed events.
 */
void CUnitCommandQueue::RemoveFirstCommandFromQueue()
{
  if (GetCurrentCommand() == nullptr) {
    return;
  }

  if (NeedsUIRefresh()) {
    MarkOwningUnitSyncDirty(mUnit);
  }

  MarkNeedsRefresh();
  EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_NeedsRefresh);

  if (CUnitCommand* const command = GetCurrentCommand()) {
    command->RemoveUnit(mUnit, mCommandVec);
    MarkNeedsRefresh();
    EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_Changed);
  }
}

/**
 * Checks whether current queue-head command type requires owner sync/UI
 * refresh signaling during queue-head transitions.
 */
bool CUnitCommandQueue::NeedsUIRefresh()
{
  return ShouldMarkOwnerSyncStateForQueueHead(*this);
}

/**
 * Finds and removes a queued command by pointer identity.
 */
bool CUnitCommandQueue::RemoveCommandFromQueue(
  const CUnitCommand* command
)
{
  for (std::size_t i = 0; i < mCommandVec.size(); ++i) {
    if (mCommandVec[i].GetObjectPtr() == command) {
      return RemoveCommandFromQueue(static_cast<unsigned int>(i));
    }
  }

  return false;
}

/**
 * Removes a queued command by index and marks queue refresh state. Removing the head raises the refresh event before
 * the index is checked, so an out-of-range 0 still refreshes.
 */
bool CUnitCommandQueue::RemoveCommandFromQueue(
  const unsigned int index
)
{
  if (index == 0u) {
    if (NeedsUIRefresh()) {
      MarkOwningUnitSyncDirty(mUnit);
    }
    MarkNeedsRefresh();
    EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_NeedsRefresh);
  }

  if (static_cast<std::size_t>(index) >= mCommandVec.size()) {
    return false;
  }

  mCommandVec[index].GetObjectPtr()->RemoveUnit(mUnit, mCommandVec);

  MarkNeedsRefresh();
  EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_Changed);
  return true;
}

/**
 * Rotates the current queue-head entry to queue tail and emits a reorder event.
 */
void CUnitCommandQueue::MoveFirstCommandToBackOfQueue()
{
  if (mCommandVec.size() <= 1u) {
    return;
  }

  CUnitCommand* const command = mCommandVec.front().GetObjectPtr();
  mCommandVec.erase(mCommandVec.begin());
  mCommandVec.push_back(WeakPtr<CUnitCommand>(command));

  MarkNeedsRefresh();
  EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_Reordered);
}

/**
 * Finds one queue entry matching the selected command-object identity, moves
 * it to queue tail, and emits one reorder event.
 */
bool CUnitCommandQueue::MoveCommandToBackOfQueue(
  const unsigned int index
)
{
  const std::size_t queueSize = mCommandVec.size();
  const std::size_t requestedIndex = static_cast<std::size_t>(index);
  if (queueSize == 0u || requestedIndex >= queueSize) {
    return false;
  }

  CUnitCommand* const targetCommand = mCommandVec[requestedIndex].GetObjectPtr();

  WeakPtr<CUnitCommand>* const match = std::find(mCommandVec.begin(), mCommandVec.end(), targetCommand);
  if (match == mCommandVec.end()) {
    return false;
  }

  mCommandVec.erase(match);
  mCommandVec.push_back(WeakPtr<CUnitCommand>(targetCommand));

  MarkNeedsRefresh();
  EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_Reordered);
  return true;
}

/**
 * Finds the first queued slot matching `command` and moves that entry to tail.
 */
bool CUnitCommandQueue::MoveCommandToBackOfQueue(
  const CUnitCommand* const command
)
{
  for (std::size_t i = 0; i < mCommandVec.size(); ++i) {
    if (mCommandVec[i].GetObjectPtr() == command) {
      return MoveCommandToBackOfQueue(static_cast<unsigned int>(i));
    }
  }

  return false;
}

/**
 * Clears queued commands in reverse order, marks owner sync dirty when needed,
 * and resets queue-local cleanup state.
 */
void CUnitCommandQueue::ClearCommandQueue()
{
  if (NeedsUIRefresh()) {
    MarkOwningUnitSyncDirty(mUnit);
  }

  EmitQueueEvent(*this, EUnitCommandQueueStatus::UCQS_Cleared);

  // Each command takes itself out of the queue; the count is taken once and the
  // walk runs from the back, then whatever is left is cleared.
  for (int index = static_cast<int>(mCommandVec.size()) - 1; index >= 0; --index) {
    mCommandVec[index].GetObjectPtr()->RemoveUnit(mUnit, mCommandVec);
  }
  mCommandVec.clear();

  mCommandType = EUnitCommandType::UNITCOMMAND_None;
  MarkNeedsRefresh();
}

/**
 * Walks `mCommandVec` in order, decodes each command and, for
 * `mVarDat.mCmdType == UNITCOMMAND_BuildFactory`.
 */
int CUnitCommandQueue::CountFactoryBuildCommands(
  int& totalBuildCount
) const
{
  int factoryBuildCommands = 0;
  for (const WeakPtr<CUnitCommand>& entry : mCommandVec) {
    const CUnitCommand* const command = entry.GetObjectPtr();
    if (command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_BuildFactory) {
      totalBuildCount += command->mVarDat.mCount;
      ++factoryBuildCommands;
    }
  }
  return factoryBuildCommands;
}

/**
 * Rebinds one queued command target from `targetEntity` and marks this queue
 * refresh lane dirty.
 */
void CUnitCommandQueue::SetCommandTarget(
  const unsigned int index,
  Entity* const targetEntity
)
{
  if (targetEntity == nullptr || targetEntity->mVarDat.mIsDead != 0u) {
    return;
  }

  CUnitCommand* const command = GetCommandInQueue(index);
  if (command == nullptr) {
    return;
  }

  CAiTarget targetPayload{};
  (void)targetPayload.UpdateTarget(targetEntity);
  command->SetTarget(targetPayload);
  MarkNeedsRefresh();
}

void moho::CUnitCommandQueue::MarkNeedsRefresh() noexcept
{
  mNeedsRefresh = true;
#if SCFA_ARCH_64BIT
  if (mUnit != nullptr) {
    mUnit->NoteQueueChanged(!mCommandVec.empty()); // sim_QueueHint
    if (!mCommandVec.empty()) {
      AI_WakeCommandDispatch(*mUnit); // sim_DispatchSleep
    }
    UNIT_NoteSeenInput(*mUnit);
  }
#endif
}
