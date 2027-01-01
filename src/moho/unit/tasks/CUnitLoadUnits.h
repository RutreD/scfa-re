// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/Vector.h"
#include "moho/ai/SPickUpInfo.h"
#include "moho/entity/Entity.h"
#include "moho/task/CCommandTask.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class RRef;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CUnitLoadUnits : public CCommandTask
  {
  public:
    static scfa::RType* sType;

    /**
     * Initializes one detached load-units task lane with empty pickup queue,
     * empty requested-unit set, and cleared runtime flags.
     */
    CUnitLoadUnits();

    /**
     * Initializes one parent-linked load-units task, copies requested units, binds transport mode flags, links unit-set
     * ownership in EntityDB, and starts transport-loading script/state.
     */
    CUnitLoadUnits(CCommandTask* parentTask, const EntitySetTemplate<Unit>& requestedUnits);

    /**
     * Stops transport-loading task state, clears waiting-formation lanes, aborts pending pickup units on failure paths,
     * and finalizes dispatch result/status.
     */
    ~CUnitLoadUnits() override;

    /**
     * Allocates one load-units task and forwards constructor arguments into in-place construction. Returns nothing: a
     * script of the constructor can end the order, which deletes the new task at once.
     */
    static void Create(CCommandTask* parentTask, const EntitySetTemplate<Unit>* requestedUnits);

    /**
     * Rebuilds pickup candidates, selects loadable units by transport slot availability, computes pickup center, and
     * submits pickup orders into transport AI.
     */
    void DoTask();

    /**
     * Executes the transport-loading task state machine across prepare/wait/ start/process/complete phases, including
     * teleporter checks and retry transitions.
     */
    int Execute() override;

    /**
     * Loads base task state, pickup queue lanes, requested-unit set, pickup
     * center, counters, and transport mode flags from archive storage.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves base task state, pickup queue lanes, requested-unit set, pickup
     * center, counters, and transport mode flags into archive storage.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    EntitySetTemplate<Unit> mRequestedUnits;
    fa::vector<SPickUpInfo> mPickupQueue;
    moho::math::Vector3f mPickupCenter;
    std::int32_t mReadyUnitCount;
    std::int32_t mLoadedUnitCount;
    std::int32_t mProcessingTicks;
    bool mIsStagingPlatform;
    bool mIsTeleporter;
    bool mCompletedSuccessfully;
  };
} // namespace moho
