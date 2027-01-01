// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/MotionPrepass.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/EntityDb.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"

namespace moho
{
  bool sim_MotionPrepass = true;
  TConVar<bool> gTConVar_sim_MotionPrepass(
    "sim_MotionPrepass",
    "64-bit: the grid gathers of the units' surface-collision checks run on sim workers before the motion stage (when "
    "sim_Workers > 0); a unit takes its gather only when nothing it read has changed (same results).",
    &sim_MotionPrepass
  );
  bool sim_MotionPrepassCheck = false;
  TConVar<bool> gTConVar_sim_MotionPrepassCheck(
    "sim_MotionPrepassCheck",
    "With sim_MotionPrepass: every taken gather is compared with the gather run in the unit's turn, which is then the "
    "one used (MOTIONPREP mismatch lines).",
    &sim_MotionPrepassCheck
  );

  std::uint64_t gCollidePlacesVersion = 0u;

#if SCFA_ARCH_64BIT // sim_MotionPrepass
  namespace
  {
    struct SSlot
    {
      const CUnitMotion* mMotion = nullptr;
      moho::math::Box3f mBox{};
      EEntityType mFlags = ENTITYTYPE_Unit;
      SGatherArea mArea; // sim_GatherAreaStamps
      scfa::core::FastVectorN<CollisionResult, 10> mHits;
    };

    std::deque<SSlot> sSlots;            // slot i: the unit of sPrepare[i]
    std::vector<std::uint32_t> sPrepare; // ids of the units that gathered in the tick before
    std::vector<std::uint32_t> sNoted;   // ids of the units that gather this tick
    std::size_t sCount = 0u;
    const CEntityFlatList* sFlat = nullptr;
    COGrid* sGrid = nullptr;
    std::uint64_t sVersion = 0u;
    SGatherStart sStart; // sim_GatherAreaStamps
    std::uint32_t sTick = 0u;
    std::uint64_t sTaken = 0u;
    std::uint64_t sTakenByArea = 0u; // of sTaken: something had changed, but nowhere the gather looked
    std::uint64_t sStale = 0u;
    std::uint64_t sMissed = 0u;
    std::uint64_t sMismatch = 0u;
    constexpr std::size_t kMinPrepared = 64u; // fewer gathers than this are not worth a dispatch

    void PrepareOne(
      const std::size_t index
    )
    {
      SSlot& slot = sSlots[index];
      slot.mMotion = nullptr;
      Entity* const entity = sFlat->Find(sPrepare[index]);
      if (entity == nullptr) {
        return;
      }
      Unit* const unit = static_cast<Unit*>(entity);
      CUnitMotion* const motion = unit->UnitMotion;
      if (motion == nullptr || unit->IsBeingBuilt()) {
        return;
      }
      // CUnitMotion::MotionTick's gate in front of ProcessSurfaceCollisionFromLastMove.
      if (!(moho::math::Vector3f::LengthSq(motion->mVelocity) > 0.000001f || motion->mProcessSurfaceCollision)) {
        return;
      }
      if (!motion->SurfaceCollisionQuery(slot.mBox, slot.mFlags)) {
        return;
      }
      sGrid->CollectEntitiesInBox(slot.mHits, slot.mFlags, slot.mBox);
      slot.mArea = sStart.mPeriod != 0u ? sGrid->AreaOfBox(slot.mBox) : SGatherArea{};
      slot.mMotion = motion;
      motion->mPrepassSlot = static_cast<std::uint32_t>(index);
    }

    /**
     * Field by field, floats by their bits: the padding inside a hit holds whatever the stack held.
     */
    [[nodiscard]] bool SameHit(
      const CollisionResult& a,
      const CollisionResult& b
    ) noexcept
    {
      return a.sourceEntity == b.sourceEntity && a.reserved00 == b.reserved00 &&
        std::memcmp(&a.direction, &b.direction, sizeof(a.direction)) == 0 &&
        std::memcmp(&a.penetrationDepth, &b.penetrationDepth, sizeof(a.penetrationDepth)) == 0;
    }

    [[nodiscard]] bool SameHits(
      const scfa::core::FastVectorN<CollisionResult, 10>& a,
      const scfa::core::FastVectorN<CollisionResult, 10>& b
    ) noexcept
    {
      return std::equal(a.begin(), a.end(), b.begin(), b.end(), SameHit);
    }
  } // namespace

  void MOTION_PrepareStage(
    Sim& sim
  )
  {
    sCount = 0u;
    sPrepare.swap(sNoted);
    sNoted.clear();
    if (!sim_MotionPrepass || !CSimWorkerPool::ParallelEnabled() || sim.mOGrid == nullptr || sim.mEntityDB == nullptr) {
      sPrepare.clear();
      return;
    }
    const CEntityFlatList* const flat = sim.mEntityDB->FlatUnits();
    const std::size_t count = sPrepare.size();
    if (flat == nullptr || count < kMinPrepared) {
      return;
    }
    while (sSlots.size() < count) {
      sSlots.emplace_back();
    }
    sFlat = flat;
    sGrid = sim.mOGrid;
    sVersion = gCollidePlacesVersion;
    sStart = sGrid->mEntityOccupationManager.BeginAreaStamps();
    sTick = sim.mCurTick;
    CSimWorkerPool::Get().ParallelFor(count, 32u, [](const std::size_t begin, const std::size_t end) {
      for (std::size_t i = begin; i < end; ++i) {
        PrepareOne(i);
      }
    });
    sCount = count;
    if (sim.mCurTick % 5000u == 0u && sTaken + sStale + sMissed != 0u) {
      scfa::Logf(
        "sim_MotionPrepass: %llu gathers taken (%llu after a change elsewhere), %llu out of date, %llu not prepared, "
        "%llu mismatched",
        static_cast<unsigned long long>(sTaken),
        static_cast<unsigned long long>(sTakenByArea),
        static_cast<unsigned long long>(sStale),
        static_cast<unsigned long long>(sMissed),
        static_cast<unsigned long long>(sMismatch)
      );
    }
  }

  void MOTION_NoteQuery(
    const CUnitMotion& motion
  )
  {
    if (sim_MotionPrepass) {
      sNoted.push_back(static_cast<std::uint32_t>(motion.mUnit->GetEntityId()));
    }
  }

  std::size_t MOTION_NotedQueries() noexcept
  {
    return sNoted.size();
  }

  void MOTION_EndStage(
    Sim& sim
  )
  {
    sCount = 0u;
    if (sim.mOGrid != nullptr) {
      sim.mOGrid->mEntityOccupationManager.EndAreaStamps();
    }
  }

  bool MOTION_TakeSurfaceHits(
    const CUnitMotion& motion,
    const EEntityType flags,
    const moho::math::Box3f& box,
    scfa::core::FastVectorN<CollisionResult, 10>& out
  )
  {
    if (sCount == 0u) {
      return false;
    }
    const Sim* const sim = motion.mUnit->SimulationRef;
    const std::size_t index = motion.mPrepassSlot;
    if (sim == nullptr || sTick != sim->mCurTick || sGrid != sim->mOGrid || index >= sCount) {
      ++sMissed;
      return false;
    }
    SSlot& slot = sSlots[index];
    if (slot.mMotion != &motion) {
      ++sMissed;
      return false;
    }
    slot.mMotion = nullptr; // one use
    const bool unchanged = sVersion == gCollidePlacesVersion;
    if (
      slot.mFlags != flags || std::memcmp(&slot.mBox, &box, sizeof(box)) != 0 ||
      (!unchanged && !sGrid->mEntityOccupationManager.AreaUnchanged(slot.mArea, flags, sStart))
    ) {
      ++sStale;
      return false;
    }
    sTakenByArea += unchanged ? 0u : 1u;
    ++sTaken;
    if (sim_MotionPrepassCheck) {
      sGrid->CollectEntitiesInBox(out, flags, box);
      if (!SameHits(out, slot.mHits)) {
        ++sMismatch;
        scfa::Logf(
          "MOTIONPREP mismatch tick %u unit %d: %d prepared, %d now",
          sTick,
          motion.mUnit->GetEntityId(),
          static_cast<int>(slot.mHits.end() - slot.mHits.begin()),
          static_cast<int>(out.end() - out.begin())
        );
      }
      return true;
    }
    out.ResetStorageToInline();
    for (const CollisionResult& hit : slot.mHits) {
      out.PushBack(hit);
    }
    return true;
  }
#else
  void MOTION_PrepareStage(
    Sim&
  )
  {}

  void MOTION_EndStage(
    Sim&
  )
  {}

  std::size_t MOTION_NotedQueries() noexcept
  {
    return 0u;
  }

  void MOTION_NoteQuery(
    const CUnitMotion&
  )
  {}

  bool MOTION_TakeSurfaceHits(
    const CUnitMotion&,
    const EEntityType,
    const moho::math::Box3f&,
    scfa::core::FastVectorN<CollisionResult, 10>&
  )
  {
    return false;
  }
#endif
} // namespace moho
