// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/path/FlowField.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>

#include "scfa/core/algorithms/Cluster.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/path/IPathTraveler.h"
#include "moho/path/PathTables.h"
#include "moho/sim/FafGameVersion.h"

namespace moho
{
  thread_local CFlowField* tFlowPassField = nullptr;

  namespace
  {
    int path_FlowFieldMode = 1;
    TConVar<int> gTConVar_path_FlowFieldMode(
      "path_FlowFieldMode",
      "Flow-field pathing: 1 units that share a goal share its field, 0 no fields (the search cap and the crowd "
      "rules stay on). Every player must use the same value.",
      &path_FlowFieldMode
    );
  } // namespace

  namespace
  {
    int path_LogLongSearches = 0;
    TConVar<int> gTConVar_path_LogLongSearches(
      "path_LogLongSearches",
      "For measuring: log every path search that takes more A* expansions than this (0: none).",
      &path_LogLongSearches
    );
  } // namespace

  int FLOW_LogLongSearches() noexcept
  {
    return path_LogLongSearches;
  }

  namespace
  {
    bool path_ShadowAStar = false;
    TConVar<bool> gTConVar_path_ShadowAStar(
      "path_ShadowAStar",
      "For measuring flow-field pathing: also answer every finished request with the original search, timed apart.",
      &path_ShadowAStar
    );
  } // namespace

  thread_local bool tShadowSearch = false;
  thread_local bool tPathStatsOn = false;

  namespace
  {
    bool path_PathStats = false;
    TConVar<bool> gTConVar_path_PathStats(
      "path_PathStats",
      "For measuring: keep the path-queue totals (PATHSTATS, logged when a session ends) with flow-field pathing off "
      "too.",
      &path_PathStats
    );
  } // namespace

  bool FLOW_PathStatsWanted() noexcept
  {
    return path_PathStats;
  }

  bool FLOW_ShadowAStar() noexcept
  {
    return path_ShadowAStar;
  }

  EFlowFieldMode FLOW_Mode() noexcept
  {
    if (SCFA_FlowFieldTestSwitches() && path_FlowFieldMode == 0) {
      return EFlowFieldMode::None;
    }
    return EFlowFieldMode::Exact;
  }
  thread_local bool tFlowPassJoined = false;

  namespace
  {
    /**
     * The 8-way step table of PathTables.cpp, the same steps the A* takes.
     */
    constexpr std::int8_t kStepOffsetX[8] = {0, -1, 0, 1, -1, -1, 1, 1};
    constexpr std::int8_t kStepOffsetZ[8] = {-1, 0, 1, 0, -1, 1, 1, -1};
    constexpr std::uint8_t kStepGate[8] = {0u, 0u, 0u, 0u, 3u, 6u, 12u, 9u};
    /**
     * The steps' costs in tenths of a cell: 10 straight, 14 diagonal.
     */
    constexpr std::uint32_t kStepCostInt[8] = {10u, 10u, 10u, 10u, 14u, 14u, 14u, 14u};

    [[nodiscard]] bool RectsEqual(
      const scfa::Rect2i& lhs,
      const scfa::Rect2i& rhs
    ) noexcept
    {
      return lhs.x0 == rhs.x0 && lhs.z0 == rhs.z0 && lhs.x1 == rhs.x1 && lhs.z1 == rhs.z1;
    }

    /**
     * Looked up by the queue's search address only, never walked: the order of this map reaches nothing.
     */
    std::unordered_map<const void*, std::unique_ptr<CFlowFieldCache>>& Caches()
    {
      static std::unordered_map<const void*, std::unique_ptr<CFlowFieldCache>> caches;
      return caches;
    }

    SPathQueueStats sStats{};
  } // namespace

  bool SFlowFieldKey::operator==(
    const SFlowFieldKey& other
  ) const noexcept
  {
    return map == other.map && footprintIndex == other.footprintIndex && mode == other.mode &&
      RectsEqual(goalOuter, other.goalOuter) && RectsEqual(goalInner, other.goalInner) &&
      RectsEqual(block, other.block) && std::memcmp(&footprint, &other.footprint, sizeof(footprint)) == 0 &&
      waterLayer == other.waterLayer && useWholeMap == other.useWholeMap &&
      insidePlayableRect == other.insidePlayableRect && maxFootprintSpan == other.maxFootprintSpan &&
      mapWidth == other.mapWidth && mapHeight == other.mapHeight;
  }

  CFlowField::CFlowField(
    const SFlowFieldKey& key,
    const int margin
  )
    : mKey(key)
    , mMargin(std::clamp(margin, kMinWindowMargin, kWindowMargin))
  {}

  int CFlowField::IndexOf(
    const int x,
    const int z
  ) const noexcept
  {
    if (x < mWindow.x0 || x >= mWindow.x1 || z < mWindow.z0 || z >= mWindow.z1) {
      return -1;
    }
    return (x - mWindow.x0) + (z - mWindow.z0) * mWidth;
  }

  bool CFlowField::WasOpen(
    const int index
  ) const noexcept
  {
    return (mCell[static_cast<std::size_t>(index)] & kCellOpen) != 0u;
  }

  /**
   * The cell's fixed answers, asked once: the footprint fits there (terrain and structures) and the bounds allow it.
   */
  bool CFlowField::IsOpen(
    const int index,
    IPathTraveler& traveler
  )
  {
    std::uint8_t& state = mCell[static_cast<std::size_t>(index)];
    if (state == kCellUnknown) {
      SOCellPos cell{};
      cell.x = static_cast<std::int16_t>(mWindow.x0 + index % mWidth);
      cell.z = static_cast<std::int16_t>(mWindow.z0 + index / mWidth);
      float cost = 0.0f;
      state =
        (traveler.CanTraverseCellStatic(cell) && traveler.IsInBounds(cell, cell, &cost)) ? kCellOpen : kCellBlocked;
    }
    return (state & kCellOpen) != 0u;
  }

  void CFlowField::Push(
    const int index,
    const std::uint32_t dist
  )
  {
    mDist[static_cast<std::size_t>(index)] = dist;
    mBuckets[dist % kBucketCount].push_back(static_cast<std::uint32_t>(index));
    ++mPending;
  }

  /**
   * The window: the goal rect and `kWindowMargin` cells around it, inside the map.
   */
  void CFlowField::SetWindow()
  {
    const scfa::Rect2i& goal = mKey.goalOuter;
    const int mapWidth = mKey.mapWidth;
    const int mapHeight = mKey.mapHeight;
    mWindow.x0 = std::max(0, goal.x0 - mMargin);
    mWindow.z0 = std::max(0, goal.z0 - mMargin);
    mWindow.x1 = std::min(mapWidth, goal.x1 + mMargin);
    mWindow.z1 = std::min(mapHeight, goal.z1 + mMargin);
    mWidth = std::max(0, mWindow.x1 - mWindow.x0);
    mHeight = std::max(0, mWindow.z1 - mWindow.z0);
  }

  /**
   * The goal cells are the cells the A* would accept as its goal (`IsGoalCandidateCell`) that are open; they start the
   * wave at distance 0, row by row.
   */
  void CFlowField::Seed(
    IPathTraveler& traveler
  )
  {
    mSeeded = true;
    SetWindow();
    const scfa::Rect2i& goal = mKey.goalOuter;
    const std::size_t cells = static_cast<std::size_t>(mWidth) * static_cast<std::size_t>(mHeight);
    mDist.assign(cells, kUnreached);
    mCell.assign(cells, kCellUnknown);

    for (int z = std::max(goal.z0, mWindow.z0); z < std::min(goal.z1, mWindow.z1); ++z) {
      for (int x = std::max(goal.x0, mWindow.x0); x < std::min(goal.x1, mWindow.x1); ++x) {
        SOCellPos cell{};
        cell.x = static_cast<std::int16_t>(x);
        cell.z = static_cast<std::int16_t>(z);
        const int index = IndexOf(x, z);
        if (!traveler.IsGoalCandidateCell(cell) || !IsOpen(index, traveler)) {
          continue;
        }
        Push(index, 0u);
      }
    }
  }

  bool CFlowField::Build(
    int& budget,
    IPathTraveler& traveler,
    std::uint64_t& settledCount
  )
  {
    if (mComplete) {
      return true;
    }
    if (!mSeeded) {
      Seed(traveler);
    }

    while (mPending > 0) {
      std::vector<std::uint32_t>& bucket = mBuckets[mCurrentDist % kBucketCount];
      std::size_t& read = mBucketRead[mCurrentDist % kBucketCount];
      if (read >= bucket.size()) {
        bucket.clear();
        read = 0;
        ++mCurrentDist;
        continue;
      }
      if (budget <= 0) {
        return false;
      }
      const int index = static_cast<int>(bucket[read++]);
      --mPending;
      std::uint8_t& state = mCell[static_cast<std::size_t>(index)];
      if ((state & kCellSettled) != 0u || mDist[static_cast<std::size_t>(index)] != mCurrentDist) {
        continue; // reached again more cheaply, or already settled
      }
      state |= kCellSettled;
      ++settledCount;
      --budget;

      const int x = mWindow.x0 + index % mWidth;
      const int z = mWindow.z0 + index / mWidth;
      std::uint32_t accepted = 0u;
      for (std::size_t step = 0; step < 8; ++step) {
        if ((accepted & kStepGate[step]) != kStepGate[step]) {
          continue;
        }
        const int next = IndexOf(x + kStepOffsetX[step], z + kStepOffsetZ[step]);
        if (next < 0 || !IsOpen(next, traveler)) {
          continue;
        }
        accepted |= 1u << step;
        const std::uint32_t dist = mCurrentDist + kStepCostInt[step];
        if (dist < mDist[static_cast<std::size_t>(next)]) {
          Push(next, dist);
        }
      }
    }

    mComplete = true;
    for (std::size_t i = 0; i < kBucketCount; ++i) {
      std::vector<std::uint32_t>().swap(mBuckets[i]);
      mBucketRead[i] = 0;
    }
    return true;
  }

  bool CFlowField::SettledCost(
    const SOCellPos& cell,
    float& outCost
  ) const
  {
    const int index = IndexOf(cell.x, cell.z);
    if (index < 0 || (mCell[static_cast<std::size_t>(index)] & kCellSettled) == 0u) {
      return false;
    }
    outCost = static_cast<float>(mDist[static_cast<std::size_t>(index)]) * 0.1f;
    return true;
  }

  /**
   * Downhill from `cell`: each step goes to the first neighbour (in the A*'s step order, under its corner rule)
   * whose distance plus the step's cost is this cell's distance. Every settled cell but a goal cell has one.
   */
  void CFlowField::AppendPathFrom(
    const SOCellPos& cell,
    fa::vector<SOCellPos>& out
  ) const
  {
    int index = IndexOf(cell.x, cell.z);
    if (index < 0 || (mCell[static_cast<std::size_t>(index)] & kCellSettled) == 0u) {
      return;
    }
    std::size_t guard = mDist.size();
    while (mDist[static_cast<std::size_t>(index)] != 0u && guard-- > 0) {
      const int x = mWindow.x0 + index % mWidth;
      const int z = mWindow.z0 + index / mWidth;
      const std::uint32_t dist = mDist[static_cast<std::size_t>(index)];
      std::uint32_t open = 0u;
      int chosen = -1;
      for (std::size_t step = 0; step < 8; ++step) {
        if ((open & kStepGate[step]) != kStepGate[step]) {
          continue;
        }
        const int next = IndexOf(x + kStepOffsetX[step], z + kStepOffsetZ[step]);
        if (next < 0 || !WasOpen(next)) {
          continue;
        }
        open |= 1u << step;
        if (
          chosen < 0 && (mCell[static_cast<std::size_t>(next)] & kCellSettled) != 0u &&
          mDist[static_cast<std::size_t>(next)] + kStepCostInt[step] == dist
        ) {
          chosen = next;
        }
      }
      if (chosen < 0) {
        return;
      }
      index = chosen;
      SOCellPos step{};
      step.x = static_cast<std::int16_t>(mWindow.x0 + index % mWidth);
      step.z = static_cast<std::int16_t>(mWindow.z0 + index / mWidth);
      out.push_back(step);
    }
  }

  namespace
  {
    template <class T>
    void WriteList(
      scfa::WriteArchive* const archive,
      const std::vector<T>& list
    )
    {
      archive->WriteUInt(static_cast<std::uint32_t>(list.size()));
      if (!list.empty()) { // the plain archive takes a write of no bytes for a failed one
        archive->WriteBytes(list.data(), list.size() * sizeof(T));
      }
    }

    template <class T>
    void ReadList(
      scfa::ReadArchive* const archive,
      std::vector<T>& list
    )
    {
      std::uint32_t size = 0;
      archive->ReadCount(&size);
      list.resize(size);
      if (!list.empty()) {
        archive->ReadBytes(list.data(), list.size() * sizeof(T));
      }
    }
  } // namespace

  void CFlowField::SaveExact(
    scfa::WriteArchive* const archive
  ) const
  {
    static_assert(std::is_trivially_copyable_v<SFlowFieldKey>);
    SFlowFieldKey key = mKey;
    key.map = nullptr;
    archive->WriteBytes(&key, sizeof(key));
    archive->WriteUInt(mLastUsedTick);
    archive->WriteInt(mMargin);
    archive->WriteBool(mSeeded);
    archive->WriteBool(mComplete);
    WriteList(archive, mDist);
    WriteList(archive, mCell);
    for (std::size_t i = 0; i < kBucketCount; ++i) {
      WriteList(archive, mBuckets[i]);
      archive->WriteUInt(static_cast<std::uint32_t>(mBucketRead[i]));
    }
    archive->WriteUInt(mCurrentDist);
  }

  void CFlowField::LoadExact(
    scfa::ReadArchive* const archive,
    const scfa::HaStar::ClusterMap* const map
  )
  {
    archive->ReadBytes(&mKey, sizeof(mKey));
    mKey.map = map;
    if (map != nullptr) {
      mKey.mapWidth = map->mWidth;
      mKey.mapHeight = map->mHeight;
    }
    archive->ReadUInt(&mLastUsedTick);
    archive->ReadInt(&mMargin);
    mMargin = std::clamp(mMargin, kMinWindowMargin, kWindowMargin);
    archive->ReadBool(&mSeeded);
    archive->ReadBool(&mComplete);
    if (mSeeded) {
      SetWindow();
    }
    const std::size_t cells = static_cast<std::size_t>(mWidth) * static_cast<std::size_t>(mHeight);
    ReadList(archive, mDist);
    ReadList(archive, mCell);
    const auto inWindow = [cells](const std::uint32_t cell) {
      return cell < cells;
    };
    bool sound = mDist.size() == cells && mCell.size() == cells;
    mPending = 0;
    for (std::size_t i = 0; i < kBucketCount; ++i) {
      ReadList(archive, mBuckets[i]);
      std::uint32_t read = 0;
      archive->ReadUInt(&read);
      sound = sound && read <= mBuckets[i].size() && std::ranges::all_of(mBuckets[i], inWindow);
      mBucketRead[i] = read;
      mPending += mBuckets[i].size() - read;
    }
    archive->ReadUInt(&mCurrentDist);
    if (!sound) {
      throw scfa::SerializationError("Keyframe: a flow field's cells don't fit its window");
    }
  }

  CFlowField* CFlowFieldCache::Acquire(
    const SFlowFieldKey& key,
    const bool create,
    const int margin
  )
  {
    for (const std::unique_ptr<CFlowField>& field : mFields) {
      if (field->Key() == key) {
        field->mLastUsedTick = mTick;
        return field.get();
      }
    }
    if (!create) {
      return nullptr;
    }
    const int fieldMargin = margin;
    if (mFields.size() >= kMaxFields) {
      // The one used longest ago, the earliest made among equals; never the in-flight query's.
      std::size_t oldest = mFields.size();
      for (std::size_t index = 0; index < mFields.size(); ++index) {
        if (mFields[index].get() == mActive) {
          continue;
        }
        if (oldest == mFields.size() || mFields[index]->mLastUsedTick < mFields[oldest]->mLastUsedTick) {
          oldest = index;
        }
      }
      if (oldest == mFields.size()) {
        return nullptr;
      }
      mFields.erase(mFields.begin() + static_cast<std::ptrdiff_t>(oldest));
    }
    mFields.push_back(std::make_unique<CFlowField>(key, fieldMargin));
    mFields.back()->mLastUsedTick = mTick;
    ++sStats.fieldsBuilt;
    return mFields.back().get();
  }

  namespace
  {
    int path_FlowFieldMinGroup = 3;
    TConVar<int> gTConVar_path_FlowFieldMinGroup(
      "path_FlowFieldMinGroup",
      "Flow-field pathing: units that must share a goal, starting near it, before it gets a field. Every player must "
      "use the same value.",
      &path_FlowFieldMinGroup
    );
  } // namespace

  int CFlowFieldCache::MinGroup() noexcept
  {
    if (!SCFA_FlowFieldTestSwitches()) {
      return 3;
    }
    return path_FlowFieldMinGroup < 1 ? 1 : path_FlowFieldMinGroup;
  }

  void CFlowFieldCache::Tick()
  {
    ++mTick;
    mFieldAllowance = kFieldCellsPerTick;
    std::erase_if(mFields, [this](const std::unique_ptr<CFlowField>& field) {
      return field.get() != mActive && mTick - field->mLastUsedTick > kIdleTicks;
    });
  }

  void CFlowFieldCache::Clear()
  {
    mFields.clear();
    mActive = nullptr;
    mJoined = false;
  }

  void CFlowFieldCache::SaveExact(
    scfa::WriteArchive* const archive
  ) const
  {
    archive->WriteUInt(mTick);
    archive->WriteInt(mFieldAllowance);
    archive->WriteBool(mJoined);
    std::int32_t active = -1;
    archive->WriteUInt(static_cast<std::uint32_t>(mFields.size()));
    for (std::size_t index = 0; index < mFields.size(); ++index) {
      const CFlowField& field = *mFields[index];
      archive->WriteInt(field.Key().footprintIndex);
      field.SaveExact(archive);
      if (&field == mActive) {
        active = static_cast<std::int32_t>(index);
      }
    }
    archive->WriteInt(active);
  }

  void CFlowFieldCache::LoadExact(
    scfa::ReadArchive* const archive,
    const PathTables& tables
  )
  {
    Clear();
    archive->ReadUInt(&mTick);
    archive->ReadInt(&mFieldAllowance);
    archive->ReadBool(&mJoined);
    std::uint32_t count = 0;
    archive->ReadCount(&count);
    for (std::uint32_t index = 0; index < count; ++index) {
      std::int32_t footprint = -1;
      archive->ReadInt(&footprint);
      if (footprint < 0 || footprint >= tables.FootprintCount()) {
        throw scfa::SerializationError("Keyframe: a flow field names a footprint that isn't there");
      }
      mFields.push_back(std::make_unique<CFlowField>(SFlowFieldKey{}, 0));
      mFields.back()->LoadExact(archive, tables.ClusterMapForFootprint(footprint));
    }
    std::int32_t active = -1;
    archive->ReadInt(&active);
    if (active >= static_cast<std::int32_t>(mFields.size())) {
      throw scfa::SerializationError("Keyframe: the path search's flow field isn't there");
    }
    mActive = active >= 0 ? mFields[static_cast<std::size_t>(active)].get() : nullptr;
  }

  CFlowFieldCache& FLOW_CacheFor(
    const void* const queueSearch
  )
  {
    std::unique_ptr<CFlowFieldCache>& slot = Caches()[queueSearch];
    if (slot == nullptr) {
      slot = std::make_unique<CFlowFieldCache>();
    }
    return *slot;
  }

  void FLOW_ReleaseCache(
    const void* const queueSearch
  )
  {
    (void)Caches().erase(queueSearch);
  }

  void CFlowFieldCache::DropOverlapping(
    const scfa::Rect2i& rect
  )
  {
    const auto overlaps = [&rect](const scfa::Rect2i& window) {
      return window.x0 < rect.x1 && rect.x0 < window.x1 && window.z0 < rect.z1 && rect.z0 < window.z1;
    };
    std::erase_if(mFields, [this, &overlaps](const std::unique_ptr<CFlowField>& field) {
      scfa::Rect2i window = field->Window();
      if (window.x0 >= window.x1 || window.z0 >= window.z1) {
        const scfa::Rect2i& goal = field->Key().goalOuter;
        window = {
          goal.x0 - CFlowField::kWindowMargin,
          goal.z0 - CFlowField::kWindowMargin,
          goal.x1 + CFlowField::kWindowMargin,
          goal.z1 + CFlowField::kWindowMargin
        };
      }
      if (!overlaps(window)) {
        return false;
      }
      if (field.get() == mActive) {
        mActive = nullptr;
        mJoined = false;
      }
      return true;
    });
  }

  void FLOW_InvalidateRect(
    const scfa::Rect2i& dirtyRect
  )
  {
    // Every cache drops by the same rule, so the order of this walk reaches nothing.
    for (auto& entry : Caches()) {
      entry.second->DropOverlapping(dirtyRect);
    }
  }

  void FLOW_InvalidateAll()
  {
    // Every cache is cleared the same way, so the order of this walk reaches nothing.
    for (auto& entry : Caches()) {
      entry.second->Clear();
    }
  }

  SPathQueueStats& FLOW_Stats() noexcept
  {
    return sStats;
  }

  void FLOW_LogStats(
    const char* const when
  )
  {
    const SPathQueueStats& stats = sStats;
    if (stats.workCalls == 0) {
      return;
    }
    scfa::Logf(
      "PATHSTATS %s: queue ticks %llu, time %.3f ms, search expansions %llu, field expansions %llu, paths %llu "
      "(%llu with a field, %llu from a field), fields %llu, waiting traveler-ticks %llu; paths by expansions "
      "<=50 %llu/%llu, <=500 %llu/%llu, <=5000 %llu/%llu, more %llu/%llu",
      when,
      static_cast<unsigned long long>(stats.workCalls),
      static_cast<double>(stats.workNanoseconds) / 1.0e6,
      static_cast<unsigned long long>(stats.searchExpansions),
      static_cast<unsigned long long>(stats.fieldExpansions),
      static_cast<unsigned long long>(stats.pathsFinished),
      static_cast<unsigned long long>(stats.pathsWithField),
      static_cast<unsigned long long>(stats.pathsFromField),
      static_cast<unsigned long long>(stats.fieldsBuilt),
      static_cast<unsigned long long>(stats.waitingTravelerTicks),
      static_cast<unsigned long long>(stats.pathsByCost[0]),
      static_cast<unsigned long long>(stats.expansionsByCost[0]),
      static_cast<unsigned long long>(stats.pathsByCost[1]),
      static_cast<unsigned long long>(stats.expansionsByCost[1]),
      static_cast<unsigned long long>(stats.pathsByCost[2]),
      static_cast<unsigned long long>(stats.expansionsByCost[2]),
      static_cast<unsigned long long>(stats.pathsByCost[3]),
      static_cast<unsigned long long>(stats.expansionsByCost[3])
    );
    if (stats.shadowPaths > 0) {
      scfa::Logf(
        "PATHSHADOW %s: same %llu requests: queue %.3f ms (%llu A* expansions, %llu field cells), original search "
        "%.3f ms (%llu A* expansions)",
        when,
        static_cast<unsigned long long>(stats.shadowPaths),
        static_cast<double>(stats.workNanoseconds) / 1.0e6,
        static_cast<unsigned long long>(stats.searchExpansions),
        static_cast<unsigned long long>(stats.fieldExpansions),
        static_cast<double>(stats.shadowNanoseconds) / 1.0e6,
        static_cast<unsigned long long>(stats.shadowExpansions)
      );
    }
    sStats = SPathQueueStats{};
  }
} // namespace moho
