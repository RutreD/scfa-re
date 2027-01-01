// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/command/CCommandDb.h"
#include "moho/sim/SimArchiveMode.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <sstream>
#include <utility>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/core/Unit.h"
#include "moho/sim/Sim.h"

namespace
{
  [[nodiscard]] const scfa::RRef& NullOwnerRef() noexcept
  {
    static const scfa::RRef kNullOwner{nullptr, nullptr};
    return kNullOwner;
  }

  void WriteCommandEntryDump(
    std::ostringstream& stream,
    const moho::CmdId key,
    const moho::CUnitCommand* const command
  )
  {
    stream << scfa::STR_Printf("  0x%08x =>", static_cast<std::uint32_t>(key)).c_str();

    if (command == nullptr) {
      stream << " NULL\n";
      return;
    }

    stream << "\n";
    stream << scfa::STR_Printf("    GetType() => %d\n", static_cast<int>(command->mVarDat.mCmdType)).c_str();

    const auto& entries = command->mUnitSet.mVec;
    const int unitCount = static_cast<int>(entries.size());
    const char* unitSuffix = "s";
    if (unitCount != 0) {
      unitSuffix = (unitCount == 1) ? ":" : "s:";
    }
    stream << scfa::STR_Printf("    %d Unit%s\n", unitCount, unitSuffix).c_str();

    for (const moho::Entity* const entry : entries) {
      stream << scfa::STR_Printf("      %p\n", static_cast<const void*>(static_cast<const moho::Unit*>(entry))).c_str();
    }
  }

  /**
   * Dies with a dump of every still-owned command when the command map is
   * destroyed non-empty.
   */
  void ValidateCommandMapEmptyOrDie(
    const moho::CCommandDB::CommandMap& commands
  )
  {
    if (commands.empty()) {
      return;
    }

    std::ostringstream message{};
    message << "Tried to destroy the sim's command database, but it is not empty.\n\n";

    for (const auto& entry : commands) {
      WriteCommandEntryDump(message, entry.first, entry.second);
    }

    scfa::Die("%s", message.str().c_str());
  }
} // namespace

namespace moho
{
  /**
   * Initializes one command database with its owning Sim and empty container/id-pool lanes.
   */
  CCommandDB::CCommandDB(
    Sim* const sim
  )
    : sim(sim)
    , commands()
    , pool()
    , pendingReleasedCmdIds()
  {}

  /**
   * Validates that the command map is empty (dumping and terminating if not),
   * then releases id-pool recycle lanes.
   */
  CCommandDB::~CCommandDB()
  {
    ValidateCommandMapEmptyOrDie(commands);

    pool.mSubRes2.Reset();
    pool.mReleasedLows.mWords.ResetStorageToInline();
  }

  /**
   * Resolves a fresh command id when the incoming id is unresolved, constructs one command from issue-data lanes,
   * inserts it into the command map, and returns the command pointer.
   */
  CUnitCommand* CCommandDB::AddIssueData(
    SSTICommandIssueData issueData
  )
  {
    CmdId commandId = issueData.nextCommandId;

    if ((static_cast<std::uint32_t>(commandId) & 0xFF000000u) == 0xFF000000u) {
      unsigned int nextLowId = 0u;
      if (pool.mReleasedLows.mWords.Empty()) {
        nextLowId = static_cast<unsigned int>(pool.mNextLowId);
        pool.mNextLowId = static_cast<std::int32_t>(nextLowId + 1u);
      } else {
        nextLowId = pool.mReleasedLows.GetNext(std::numeric_limits<unsigned int>::max());
        (void)pool.mReleasedLows.Remove(nextLowId);
      }

      commandId = static_cast<CmdId>(nextLowId | 0x80000000u);
      issueData.nextCommandId = commandId;
    }

    CUnitCommand* const command = new CUnitCommand(sim, issueData, commandId);

    commands.insert(CommandMap::value_type(command->mConstDat.cmd, command));
    return command;
  }

  /**
   * Publishes per-command sync event lanes into one outgoing sync packet, swaps pending released command-id vectors
   * with packet storage, and updates id-pool recycle state.
   */
  void CCommandDB::PublishSyncData(
    SSyncData* const syncData,
    const bool forceRefresh,
    const bool withRecords
  )
  {
    // The iterator is advanced *before* the call, then runs the successor walk.
    // That order is load-bearing -- `RefreshPublishedCommandEvent` deletes the
    // command once its live-unit set empties, and `~CUnitCommand` erases its
    // own node from this very map. A range-for increments after the body, so it
    // stepped through a freed node the moment any command retired: the sim
    // wedged on the first completed build order, and the ids that never reached
    // `pendingReleasedCmdIds` left the UI's build ghosts on screen forever.
    for (auto entry = commands.begin(); entry != commands.end();) {
      CUnitCommand* const command = entry->second;
      ++entry;
      if (command != nullptr) {
        command->RefreshPublishedCommandEvent(forceRefresh, withRecords ? syncData : nullptr);
      }
    }

    std::swap(pendingReleasedCmdIds, syncData->mPendingReleasedCommandIds);
    pool.Update();
  }

  /**
   * See the declaration.
   */
  void CCommandDB::RemoveCmd(
    const CmdId cmdId
  )
  {
    if (const auto it = commands.find(cmdId); it != commands.end()) {
      commands.erase(it);
    }

    if ((static_cast<std::uint32_t>(cmdId) & 0xFF000000u) == 0x80000000u) {
      (void)pool.QueueReleasedLowId(static_cast<std::uint32_t>(cmdId) & 0x00FFFFFFu);
    }

    pendingReleasedCmdIds.push_back(cmdId);
  }

  /**
   * Serializes each stored command pointer as `OWNED`, then writes the
   * terminating null command-pointer lane.
   */
  void CCommandDB::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    for (const auto& entry : commands) {
      archive->WritePointer<moho::CUnitCommand>(entry.second, scfa::TrackedPointerState::Owned, NullOwnerRef());
    }

    archive->WritePointer<moho::CUnitCommand*>(nullptr, scfa::TrackedPointerState::Owned, NullOwnerRef());

    // Added in our engine implementation (replay keyframes): see
    // MemberDeserialize.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->Write(scfa::RTypeOf<IdPool>(), &pool, NullOwnerRef());
      archive->WriteUInt(static_cast<unsigned int>(pendingReleasedCmdIds.size()));
      for (const CmdId cmdId : pendingReleasedCmdIds) {
        archive->WriteInt(static_cast<int>(cmdId));
      }
    }
  }

  /**
   * Reads owned command pointers until null terminator, assigns command ids
   * from the id-pool lanes, and inserts commands into the runtime map.
   */
  void CCommandDB::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    CUnitCommand* command = nullptr;
    scfa::RRef ownerRef{};
    (void)archive->ReadPointerOwned(&command, &ownerRef);

    // A keyframe keeps the game's ids, which the checksum and the replay's later commands name.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      while (command != nullptr) {
        commands.insert(CommandMap::value_type(command->mConstDat.cmd, command));
        command = nullptr;
        (void)archive->ReadPointerOwned(&command, &ownerRef);
      }
      archive->Read(scfa::RTypeOf<IdPool>(), &pool, NullOwnerRef());
      unsigned int pending = 0u;
      archive->ReadUInt(&pending);
      for (unsigned int index = 0u; index < pending; ++index) {
        int cmdId = 0;
        archive->ReadInt(&cmdId);
        pendingReleasedCmdIds.push_back(static_cast<CmdId>(cmdId));
      }
      return;
    }

    while (command != nullptr) {
      BVIntSet& releasedLowIds = pool.mReleasedLows;
      std::uint32_t nextLowId = 0u;

      if (releasedLowIds.mWords.Empty()) {
        nextLowId = static_cast<std::uint32_t>(pool.mNextLowId);
        pool.mNextLowId = static_cast<std::int32_t>(nextLowId + 1u);
      } else {
        nextLowId = releasedLowIds.GetNext(std::numeric_limits<unsigned int>::max());
        // `Remove` has its own out-of-line body with eight other callers.
        (void)releasedLowIds.Remove(nextLowId);
      }

      const CmdId commandId = static_cast<CmdId>(nextLowId | 0x80000000u);
      command->mConstDat.cmd = commandId;
      commands.insert(CommandMap::value_type(commandId, command));

      ownerRef.mObj = nullptr;
      ownerRef.mType = nullptr;
      command = nullptr;
      (void)archive->ReadPointerOwned(&command, &ownerRef);
    }
  }

} // namespace moho

namespace moho
{
  void CCommandDB::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    Sim* sim = nullptr;
    const scfa::RRef owner{};
    archive.ReadPointer(&sim, &owner);
    result.SetUnowned(scfa::MakeRRef(new CCommandDB(sim)), 0u);
  }

  void CCommandDB::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    archive.WritePointer(sim, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    result.SetUnowned(0u);
  }

  struct CCommandDBConstruct : scfa::SerConstructHelper<CCommandDB>
  {};

  struct CCommandDBSaveConstruct : scfa::SerSaveConstructHelper<CCommandDB>
  {};

  struct CCommandDBSerializer : scfa::SerSaveLoadHelper<CCommandDB>
  {};
} // namespace moho

namespace
{
  moho::CCommandDBConstruct gCCommandDBConstruct;

  moho::CCommandDBSaveConstruct gCCommandDBSaveConstruct;

  moho::CCommandDBSerializer gCCommandDBSerializer;
} // namespace
