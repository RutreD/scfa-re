// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/entity/Entity.h"
#include "moho/task/CCommandTask.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  /**
   * Task lane used by carrier transport retrieval command flow.
   */
  class CUnitCarrierRetrieve : public CCommandTask
  {
  public:
    /**
     * `CUnitCarrierRetrieveTypeInfo::NewRef` and its `CtrRef` sibling: past the
     * `CCommandTask` base only the completion flag is written.
     */
    CUnitCarrierRetrieve();
    static scfa::RType* sType;

    /**
     * Initializes one retrieve-task from parent dispatch context, copies the tracked-unit set template into the task's
     * local storage, runs the unit's `OnStartTransportLoading` script callback.
     */
    CUnitCarrierRetrieve(CCommandTask* parentTask, const EntitySetTemplate<Unit>& trackedUnits);

    /**
     * Tears down one retrieve-task. Runs the unit's `OnStopTransportLoading` script callback, releases the transport
     * reservation, clears the carrier- retrieve in-progress state bit (0x100).
     */
    ~CUnitCarrierRetrieve() override;

    /**
     * Allocates one retrieve-task and forwards constructor arguments into in-place construction. Returns nothing: a
     * script of the constructor can end the order, which deletes the new task at once.
     */
    static void Create(CCommandTask* parentTask, const EntitySetTemplate<Unit>& trackedUnits);

    /**
     * Executes one carrier-retrieve task tick. Pre-switch guard returns -1 (task complete) on dead carrier or on
     * `UNITSTATE_MovingDown` once the task has reached Starting.
     */
    int Execute() override;

    /**
     * Serializes one retrieve-task payload: base `CCommandTask` state,
     * retrieval-complete flag, and tracked transport-unit set.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Deserializes one retrieve-task payload: base `CCommandTask` state,
     * retrieval-complete flag, and tracked transport-unit set.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

  public:
    bool mRetrievalComplete;
    EntitySetTemplate<Unit> mTrackedUnits;
  };
} // namespace moho
