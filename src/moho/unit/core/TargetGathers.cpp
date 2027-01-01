// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/core/TargetGathers.h"

#include <array>
#include <deque>
#include <unordered_map>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/EntityDb.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/unit/core/Unit.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/COGrid.h"

namespace moho
{
  bool sim_ParallelTargetGather = true;
  TConVar<bool> gTConVar_sim_ParallelTargetGather(
    "sim_ParallelTargetGather",
    "The units around a unit that is about to search for targets are gathered on sim workers (when sim_Workers > 0); "
    "the result is the serial one.",
    &sim_ParallelTargetGather
  );

#if SCFA_ARCH_64BIT // sim_TargetGatherSlots
  bool sim_TargetGatherSlots = true;
  TConVar<bool> gTConVar_sim_TargetGatherSlots(
    "sim_TargetGatherSlots",
    "With sim_ParallelTargetGather: a unit keeps the place of its noted search, so the sim workers look the units up "
    "too and the search finds its gather without a table (64-bit; same gathers).",
    &sim_TargetGatherSlots
  );
#endif

  namespace
  {
    struct SDue
    {
      std::uint32_t mEntityId = 0u;
      std::uint32_t mTick = 0u;
      float mRadius = 0.0f;
    };
    struct SGather
    {
      const Unit* mUnit = nullptr;
      float mRadius = 0.0f;
      moho::math::Vector3f mCenter{};
      std::uint64_t mSkipArmies = 0u; // sim_TargetSkipAllyCells: the ally mask the gather skipped with
      scfa::core::FastVectorN<CollisionResult, 10> mHits;
    };

    /**
     * The mask the unit's own gather would skip with now (0: none), as Unit::UpdateBlipsInRange computes it.
     */
    [[nodiscard]] std::uint64_t SkipArmiesOf(
      const Unit& unit
    ) noexcept
    {
#if SCFA_ARCH_64BIT
      return (sim_TargetSkipAllyCells && unit.ArmyRef != nullptr) ? COGRID_AllyArmyBits(unit.ArmyRef->mVarDat.mAllies)
                                                                  : 0u;
#else
      (void)unit;
      return 0u;
#endif
    }

    constexpr std::uint32_t kTicksAhead = 64u;
    std::array<std::vector<SDue>, kTicksAhead> sDue; // by tick
    std::deque<SGather> sGathers;                    // the first sGatherCount hold this tick's
    std::size_t sGatherCount = 0u;
    std::unordered_map<const Unit*, std::size_t> sPlaces;
    COGrid* sGrid = nullptr;
    std::uint64_t sVersion = 0u;
    std::uint32_t sTick = 0u;
    std::uint64_t sTaken = 0u;
    std::uint64_t sStale = 0u;
    std::uint64_t sMissed = 0u;

    /**
     * Gathers what `unit` will ask for. Nobody moves a unit while it runs.
     */
    void Gather(
      SGather& gather,
      const Unit& unit,
      const float radius
    )
    {
      gather.mUnit = &unit;
      gather.mRadius = radius;
      gather.mCenter = unit.GetPosition();
      gather.mSkipArmies = SkipArmiesOf(unit);
      EntitiesAroundPoint(gather.mHits, radius, *sGrid, ENTITYTYPE_Unit, gather.mCenter, gather.mSkipArmies);
    }

#if SCFA_ARCH_64BIT       // sim_TargetGatherSlots
    bool sBySlot = false; // this tick's gathers lie at their notes' places
    std::vector<SDue> sNotes;

    /**
     * One gather for each of this tick's notes, at the note's place. Empty (no unit) when the unit is gone or has
     * noted another search since.
     */
    void GatherBySlot(
      const Sim& sim
    )
    {
      if (sGathers.size() < sNotes.size()) {
        sGathers.resize(sNotes.size());
      }
      sGatherCount = sNotes.size();
      CSimWorkerPool::Get().ParallelFor(sGatherCount, 4u, [&sim](const std::size_t begin, const std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
          const SDue& note = sNotes[i];
          sGathers[i].mUnit = nullptr;
          if (note.mTick != sim.mCurTick) {
            continue; // from another game
          }
          Entity* const entity = sim.mEntityDB->FindEntityById(note.mEntityId);
          const Unit* const unit = entity != nullptr ? entity->IsUnit() : nullptr;
          if (unit != nullptr && unit->mGatherTick == note.mTick && unit->mGatherSlot == i) {
            Gather(sGathers[i], *unit, note.mRadius);
          }
        }
      });
    }
#endif

    /**
     * As above with a table of the units, filled on the sim thread.
     */
    void GatherByTable(
      const Sim& sim,
      const std::vector<SDue>& due
    )
    {
      for (const SDue& entry : due) {
        if (entry.mTick != sim.mCurTick) {
          continue; // from another game
        }
        Entity* const entity = sim.mEntityDB->FindEntityById(entry.mEntityId);
        const Unit* const unit = entity != nullptr ? entity->IsUnit() : nullptr;
        if (unit == nullptr) {
          continue;
        }
        if (sGatherCount == sGathers.size()) {
          sGathers.emplace_back();
        }
        SGather& gather = sGathers[sGatherCount];
        gather.mUnit = unit;
        gather.mRadius = entry.mRadius;
        sPlaces[unit] = sGatherCount++;
      }
      CSimWorkerPool::Get().ParallelFor(sGatherCount, 4u, [](const std::size_t begin, const std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
          Gather(sGathers[i], *sGathers[i].mUnit, sGathers[i].mRadius);
        }
      });
    }

    /**
     * The gather prepared for `unit` in this tick, or null.
     */
    [[nodiscard]] const SGather* FindGather(
      const Unit& unit
    ) noexcept
    {
#if SCFA_ARCH_64BIT // sim_TargetGatherSlots
      if (sBySlot) {
        const bool noted = unit.mGatherTick == sTick && unit.mGatherSlot < sGatherCount;
        return noted && sGathers[unit.mGatherSlot].mUnit == &unit ? &sGathers[unit.mGatherSlot] : nullptr;
      }
#endif
      const auto found = sPlaces.find(&unit);
      return found != sPlaces.end() ? &sGathers[found->second] : nullptr;
    }
  } // namespace

  void GATHER_PrepareTargets(
    Sim& sim
  )
  {
    sGatherCount = 0u;
    sPlaces.clear();
    std::vector<SDue>& due = sDue[sim.mCurTick % kTicksAhead];
    if (
      !sim_ParallelTargetGather || !CSimWorkerPool::ParallelEnabled() || sim.mOGrid == nullptr ||
      sim.mEntityDB == nullptr
    ) {
      due.clear();
      return;
    }
    sGrid = sim.mOGrid;
    sVersion = gUnitPlacesVersion;
    sTick = sim.mCurTick;
#if SCFA_ARCH_64BIT // sim_TargetGatherSlots
    sBySlot = sim_TargetGatherSlots;
    if (sBySlot) {
      sNotes.swap(due);
      due.clear();
      GatherBySlot(sim);
    } else
#endif
    {
      GatherByTable(sim, due);
      due.clear();
    }
    if (sim.mCurTick % 5000u == 0u && sTaken + sStale + sMissed != 0u) {
      scfa::Logf(
        "sim_ParallelTargetGather: %llu gathers taken, %llu out of date, %llu not prepared",
        static_cast<unsigned long long>(sTaken),
        static_cast<unsigned long long>(sStale),
        static_cast<unsigned long long>(sMissed)
      );
    }
  }

  const scfa::core::FastVectorN<CollisionResult, 10>* GATHER_TakeTargets(
    const Unit& unit,
    const float radius,
    const moho::math::Vector3f& center
  )
  {
    if (sGatherCount == 0u || sGrid != unit.SimulationRef->mOGrid || sTick != unit.SimulationRef->mCurTick) {
      return nullptr;
    }
    const SGather* const prepared = FindGather(unit);
    if (prepared == nullptr) {
      ++sMissed;
      return nullptr;
    }
    const SGather& gather = *prepared;
    if (
      sVersion != gUnitPlacesVersion || gather.mRadius != radius || gather.mCenter.x != center.x ||
      gather.mCenter.y != center.y || gather.mCenter.z != center.z || gather.mSkipArmies != SkipArmiesOf(unit)
    ) {
      ++sStale;
      return nullptr;
    }
    ++sTaken;
    return &gather.mHits;
  }

  void GATHER_NoteTargets(
    Unit& unit,
    const float radius,
    const std::uint32_t tick,
    const std::uint32_t lastTick
  )
  {
    const std::uint32_t period = tick - lastTick;
    if (sim_ParallelTargetGather && period > 0u && period < kTicksAhead && CSimWorkerPool::ParallelEnabled()) {
      std::vector<SDue>& notes = sDue[(tick + period) % kTicksAhead];
#if SCFA_ARCH_64BIT // sim_TargetGatherSlots
      unit.mGatherTick = tick + period;
      unit.mGatherSlot = static_cast<std::uint32_t>(notes.size());
#endif
      notes.push_back(SDue{static_cast<std::uint32_t>(unit.id_), tick + period, radius});
    }
  }
} // namespace moho
