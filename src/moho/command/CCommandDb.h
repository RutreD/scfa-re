// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>

#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "moho/command/CmdDefs.h"
#include "moho/sim/IdPool.h"
#include "moho/unit/CUnitCommand.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Sim;
}

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{

  class CCommandDB
  {
  public:
    /**
     * Initializes one command DB with its owning Sim and container/id-pool lanes.
     */
    explicit CCommandDB(Sim* sim);

    /**
     * Validates destruction preconditions for command ownership, emits a fatal diagnostic dump when commands remain,
     * and releases command-db runtime map/id-pool storage lanes.
     */
    ~CCommandDB();

    Sim* sim;
    /**
     * Command id -> owned command. The ids compare as unsigned values: script ids have the high bit set, and so follow
     * player ids when commands publish events or retire.
     */
    using CommandMap = fa::map<CmdId, CUnitCommand*, std::less<std::uint32_t>>;
    CommandMap commands;
    IdPool pool;
    fa::vector<CmdId> pendingReleasedCmdIds;

    /**
     * Reads the owning `Sim` and builds a new `CCommandDB` for an archive load and hands it back unowned; its members
     * are loaded over it afterwards. Inlined into `SerConstructHelper<CCommandDB>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Saves `sim` unowned for `MemberConstruct` to read back. Inlined into
     * `SerSaveConstructHelper<CCommandDB>::SaveConstructArgs`.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    /**
     * Reads owned `CUnitCommand` pointer lanes from archive, assigns command ids
     * from the id-pool, and inserts each command into the command map.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Resolves a command id for `issueData`, constructs one `CUnitCommand`,
     * inserts it into the command database map, and returns the new command.
     */
    [[nodiscard]] CUnitCommand* AddIssueData(SSTICommandIssueData issueData);

    /**
     * Serializes each command-db entry as an owned tracked `CUnitCommand`
     * pointer and emits the terminating null pointer lane.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Publishes per-command sync event deltas into `syncData`, swaps pending released command-id lanes into the
     * outgoing packet, then advances id-pool recycle state for the next beat. Without `withRecords`
     * (`sim_SkipUnreadSync`) finished commands are still deleted, but none is described in the packet.
     */
    void PublishSyncData(SSyncData* syncData, bool forceRefresh, bool withRecords = true);

    /**
     * Retires one command id: drops its entry from `commands`, returns a sim-sourced low id to the recycle ring's tail
     * bucket.
     */
    void RemoveCmd(CmdId cmdId);
  };
} // namespace moho
