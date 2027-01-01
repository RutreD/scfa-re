// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/NavRangeStop.h"

#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <type_traits>
#include <unordered_map>

#include "moho/console/CConCommand.h"
#include "moho/entity/EntityDb.h"
#include "moho/path/SNavGoal.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"

namespace moho
{
  namespace
  {
    struct SStop
    {
      std::uint32_t target{0};
      float lastX{0.0f};
      float lastZ{0.0f};
      std::int32_t stalledTicks{0};
    };

    /**
     * builder entity id -> its stop. Looked up only, never walked.
     */
    std::unordered_map<std::uint32_t, SStop>& Stops()
    {
      static std::unordered_map<std::uint32_t, SStop> stops;
      return stops;
    }

    [[nodiscard]] std::uint32_t IdOf(
      const Unit& unit
    ) noexcept
    {
      return static_cast<std::uint32_t>(unit.GetEntityId());
    }

    /**
     * A builder in range that has moved less than this (squared, per tick) for `kStallTicks` ticks in a row is
     * blocked by the crowd: it stops where it is and works from there.
     */
    constexpr float kStallStepSq = 0.05f * 0.05f;
    constexpr std::int32_t kStallTicks = 10;

    int path_AssistSpread = kAssistSpreadOuterSpot | kAssistSpreadRangeStop | kCrowdArrival;
    TConVar<int> gTConVar_path_AssistSpread(
      "path_AssistSpread",
      "Flow-field pathing, for measuring the crowd rules (bits): 1 assist spot at the edge of build range, 2 assist "
      "stop once in range and blocked, 4 crowd arrival at a shared goal. Every player must use the same value.",
      &path_AssistSpread
    );

    /**
     * Crowd arrival: one stall record per walking unit, one arrival count per goal.
     * The closest the walk has come to its goal (squared) and the ticks since it last came closer.
     */
    struct SWalk
    {
      float bestDistSq{0.0f};
      std::int32_t stalledTicks{0};
      std::array<std::int32_t, 4> goal{}; // a new goal (a new order, or a new unit with a reused id) starts afresh
      float anchorX{0.0f};                // where the walk was when it last came closer (or last moved on)
      float anchorZ{0.0f};
    };

    /**
     * A walk that wanders this far (squared cells) from where it stopped coming closer is going round something, not
     * held by a crowd: it starts counting again from there.
     */
    constexpr float kWanderSq = 1.5f * 1.5f;

    /**
     * A walk that has not come this much closer (in squared cells) for `kStallTicks` ticks is held by the crowd:
     * pushed about, maybe, but no nearer its goal.
     */
    constexpr float kProgressSq = 1.0f;

    std::unordered_map<std::uint32_t, SWalk>& Walks()
    {
      static std::unordered_map<std::uint32_t, SWalk> walks;
      return walks;
    }

    struct SArrivals
    {
      std::int32_t count{0};
      std::uint32_t lastTick{0};
    };

    /**
     * Arrivals are counted per 8x8-cell block of the goal's centre and read over the 3x3 blocks around a goal: units
     * moved to one point share one goal, but a formation gives each unit its own slot, and its arrivals must still
     * count together.
     */
    using BlockKey = std::array<std::int32_t, 2>;
    constexpr int kBlockShift = 3;

    /**
     * Ordered, so the one sweep that drops old blocks erases in the same order everywhere.
     */
    std::map<BlockKey, SArrivals>& Arrivals()
    {
      static std::map<BlockKey, SArrivals> arrivals;
      return arrivals;
    }

    [[nodiscard]] BlockKey KeyOf(
      const SNavGoal& goal
    ) noexcept
    {
      // Cells are never negative here, so the shift is a floor division.
      return BlockKey{((goal.minX + goal.maxX) / 2) >> kBlockShift, ((goal.minZ + goal.maxZ) / 2) >> kBlockShift};
    }

    /**
     * Arrivals older than this stop counting: the crowd that made them has moved on.
     */
    constexpr std::uint32_t kArrivalTicks = 600;

    [[nodiscard]] std::uint32_t TickOf(
      const Unit& unit
    ) noexcept
    {
      return unit.SimulationRef != nullptr ? unit.SimulationRef->mCurTick : 0u;
    }
  } // namespace

  bool NAV_CrowdArrived(
    const Unit& unit,
    const SNavGoal& goal
  )
  {
    const moho::math::Vector3f& pos = unit.GetPosition();
    const float centreX = static_cast<float>(goal.minX + goal.maxX) * 0.5f;
    const float centreZ = static_cast<float>(goal.minZ + goal.maxZ) * 0.5f;
    const float dx = pos.x - centreX;
    const float dz = pos.z - centreZ;
    const float distSq = (dx * dx) + (dz * dz);
    const std::array<std::int32_t, 4> goalKey{goal.minX, goal.minZ, goal.maxX, goal.maxZ};
    auto [walkIt, inserted] = Walks().try_emplace(IdOf(unit), SWalk{distSq, 0, goalKey, pos.x, pos.z});
    SWalk& walk = walkIt->second;
    if (!inserted && walk.goal != goalKey) {
      walk = SWalk{distSq, 0, goalKey, pos.x, pos.z};
    } else if (!inserted) {
      const float wanderX = pos.x - walk.anchorX;
      const float wanderZ = pos.z - walk.anchorZ;
      if (distSq + kProgressSq < walk.bestDistSq) {
        walk.bestDistSq = distSq;
        walk.stalledTicks = 0;
        walk.anchorX = pos.x;
        walk.anchorZ = pos.z;
      } else if ((wanderX * wanderX) + (wanderZ * wanderZ) > kWanderSq) {
        walk.stalledTicks = 0; // moving on without coming closer: going round something
        walk.anchorX = pos.x;
        walk.anchorZ = pos.z;
      } else {
        ++walk.stalledTicks;
      }
    }
    if (walk.stalledTicks < kStallTicks) {
      return false;
    }

    const auto& arrivals = Arrivals();
    const BlockKey home = KeyOf(goal);
    const std::uint32_t tick = TickOf(unit);
    std::int32_t count = 0;
    for (int dz = -1; dz <= 1; ++dz) {
      for (int dx = -1; dx <= 1; ++dx) {
        const auto it = arrivals.find(BlockKey{home[0] + dx, home[1] + dz});
        if (it != arrivals.end() && tick - it->second.lastTick <= kArrivalTicks) {
          count += it->second.count;
        }
      }
    }
    if (count <= 0) {
      return false;
    }
    // The crowd packs a disc whose area grows with the units in it: about six times their footprints' area
    // (units keep gaps, and their collision shapes are larger than their footprints).
    const SFootprint& footprint = unit.GetFootprint();
    const float side = static_cast<float>(footprint.mSizeX > footprint.mSizeZ ? footprint.mSizeX : footprint.mSizeZ);
    const float reachSq = side * side * (4.0f + 2.0f * static_cast<float>(count));
    return distSq <= reachSq;
  }

  void NAV_NoteArrival(
    const Unit& unit,
    const SNavGoal& goal
  )
  {
    const std::uint32_t tick = TickOf(unit);
    auto& arrivals = Arrivals();
    SArrivals& entry = arrivals[KeyOf(goal)];
    if (tick - entry.lastTick > kArrivalTicks) {
      entry.count = 0;
    }
    ++entry.count;
    entry.lastTick = tick;
    if (arrivals.size() > 4096) {
      for (auto old = arrivals.begin(); old != arrivals.end();) {
        old = (tick - old->second.lastTick > kArrivalTicks) ? arrivals.erase(old) : std::next(old);
      }
    }
  }

  namespace
  {
    struct SSettle
    {
      std::uint32_t lastTick{0};
      std::int32_t ticks{0};
    };

    /**
     * group leader entity id -> its settle count. Looked up only; stale entries restart on their next tick.
     */
    std::unordered_map<std::uint32_t, SSettle>& Settles()
    {
      static std::unordered_map<std::uint32_t, SSettle> settles;
      return settles;
    }
  } // namespace

  bool NAV_FormationSettled(
    const std::uint32_t leaderId,
    const std::uint32_t tick,
    const int nearCount,
    const int checked
  )
  {
    auto& settles = Settles();
    if (checked <= 0 || nearCount * 10 < checked * 8) {
      if (!settles.empty()) {
        settles.erase(leaderId);
      }
      return false;
    }
    SSettle& settle = settles[leaderId];
    settle.ticks = (settle.ticks > 0 && settle.lastTick + 1u == tick) ? settle.ticks + 1 : 1;
    settle.lastTick = tick;
    if (settle.ticks < kFormationSettleTicks) {
      return false;
    }
    settles.erase(leaderId);
    return true;
  }

  void NAV_ResetSession()
  {
    Settles().clear();
    Stops().clear();
    Walks().clear();
    Arrivals().clear();
  }

  namespace
  {
    template <class Records>
    void SaveRecords(
      scfa::WriteArchive* const archive,
      const Records& records
    )
    {
      static_assert(std::is_trivially_copyable_v<typename Records::key_type>);
      static_assert(std::is_trivially_copyable_v<typename Records::mapped_type>);
      archive->WriteUInt(static_cast<std::uint32_t>(records.size()));
      for (const auto& [key, record] : records) {
        archive->WriteBytes(&key, sizeof(key));
        archive->WriteBytes(&record, sizeof(record));
      }
    }

    template <class Records>
    void LoadRecords(
      scfa::ReadArchive* const archive,
      Records& records
    )
    {
      records.clear();
      std::uint32_t count = 0;
      archive->ReadCount(&count);
      for (std::uint32_t index = 0; index < count; ++index) {
        typename Records::key_type key{};
        archive->ReadBytes(&key, sizeof(key));
        archive->ReadBytes(&records[key], sizeof(typename Records::mapped_type));
      }
    }
  } // namespace

  void NAV_SaveExact(
    scfa::WriteArchive* const archive
  )
  {
    SaveRecords(archive, Settles());
    SaveRecords(archive, Stops());
    SaveRecords(archive, Walks());
    SaveRecords(archive, Arrivals());
  }

  void NAV_LoadExact(
    scfa::ReadArchive* const archive
  )
  {
    LoadRecords(archive, Settles());
    LoadRecords(archive, Stops());
    LoadRecords(archive, Walks());
    LoadRecords(archive, Arrivals());
  }

  void NAV_ForgetWalk(
    const Unit& unit
  )
  {
    auto& walks = Walks();
    if (!walks.empty()) {
      walks.erase(IdOf(unit));
    }
  }

  int NAV_AssistSpread() noexcept
  {
    return SCFA_FlowFieldTestSwitches() ? path_AssistSpread
                                        : (kAssistSpreadOuterSpot | kAssistSpreadRangeStop | kCrowdArrival);
  }

  float NAV_BuildRangeGap(
    const Unit& builder,
    const Unit& target
  )
  {
    // CUnitRepairTask's BuildRangeGap, expression for expression.
    const moho::math::Vector3f& builderPos = builder.GetPosition();
    const moho::math::Vector3f& targetPos = target.GetPosition();
    const float dx = builderPos.x - targetPos.x;
    const float dz = builderPos.z - targetPos.z;
    const float planarDist = std::sqrt(dx * dx + dz * dz);
    const SFootprint& footprint = builder.GetFootprint();
    const float footprintExtent =
      static_cast<float>(footprint.mSizeX > footprint.mSizeZ ? footprint.mSizeX : footprint.mSizeZ);
    const RUnitBlueprint& blueprint = *target.GetBlueprint();
    const float skirtX = blueprint.Physics.SkirtSizeX;
    const float skirtZ = blueprint.Physics.SkirtSizeZ;
    const float skirtExtent = skirtZ > skirtX ? skirtZ : skirtX;
    return (planarDist - footprintExtent) - skirtExtent;
  }

  void NAV_SetBuildRangeStop(
    const Unit& builder,
    const Unit& target
  )
  {
    const moho::math::Vector3f& pos = builder.GetPosition();
    Stops()[IdOf(builder)] = SStop{IdOf(target), pos.x, pos.z, 0};
  }

  void NAV_ClearBuildRangeStop(
    const Unit& builder
  )
  {
    auto& stops = Stops();
    if (!stops.empty()) {
      stops.erase(IdOf(builder));
    }
  }

  bool NAV_InBuildRangeStop(
    const Unit& builder
  )
  {
    auto& stops = Stops();
    if (stops.empty()) {
      return false;
    }
    const auto it = stops.find(IdOf(builder));
    if (it == stops.end() || builder.SimulationRef == nullptr || builder.SimulationRef->mEntityDB == nullptr) {
      return false;
    }
    SStop& stop = it->second;
    const moho::math::Vector3f& pos = builder.GetPosition();
    const float stepX = pos.x - stop.lastX;
    const float stepZ = pos.z - stop.lastZ;
    stop.lastX = pos.x;
    stop.lastZ = pos.z;
    stop.stalledTicks = ((stepX * stepX) + (stepZ * stepZ) < kStallStepSq) ? stop.stalledTicks + 1 : 0;
    if (stop.stalledTicks < kStallTicks) {
      return false;
    }

    Entity* const entity = builder.SimulationRef->mEntityDB->FindEntityById(stop.target);
    Unit* const target = entity != nullptr ? entity->IsUnit() : nullptr;
    if (target == nullptr) {
      return false;
    }
    return NAV_BuildRangeGap(builder, *target) <= builder.GetBlueprint()->Economy.MaxBuildDistance;
  }
} // namespace moho
