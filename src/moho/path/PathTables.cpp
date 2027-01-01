// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "PathTables.h"
#include "scfa/core/utils/Logging.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <climits>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <new>
#include <optional>
#include <span>
#include <type_traits>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scfa/core/algorithms/AStarSearch.h"
#include "scfa/core/reflection/SerializationError.h"
#include "legacy/algorithms/Sort.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/containers/DList.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/containers/TDatList.h"
#include "moho/path/ClusterMap.h"
#include "moho/path/FlowField.h"
#include "moho/sim/FafGameVersion.h"
#include <chrono>
#include <unordered_set>
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/FlatGenerationMap.h"
#include "moho/ai/CAiPathFinder.h"
#include "moho/ai/CAiPathNavigator.h"
#include "moho/unit/core/Unit.h"
#include <atomic>
#include <memory>
#include "lua/LuaCallGate.h"
#include "moho/path/PathAhead.h"
#include "moho/path/PathCapProof.h"
#include "moho/path/PathReachedNodes.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SimJobStream.h"
#include "moho/sim/SimSharedField.h"
#include "moho/sim/SimWorkerOrder.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/task/CLuaTask.h"
#include "platform/SpinPause.h"
#include "moho/ai/CAiPathFinderSearch.h"
#include "moho/console/CConCommand.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/path/IPathTraveler.h"
#include "moho/path/SNamedFootprint.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/HarmlessCalls.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/SRuleFootprintsBlueprint.h"
#include "moho/sim/STIMap.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#endif
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  constexpr const char* kSerializationHeaderPath = __FILE__;

  /**
   * Orders cell keys by their packed 32-bit representation, compared as one
   * unsigned dword.
   */
  struct PathQueueCellLess
  {
    [[nodiscard]] static bool operator()(
      const moho::SOCellPos& lhs,
      const moho::SOCellPos& rhs
    ) noexcept
    {
      return PackCellKey(lhs) < PackCellKey(rhs);
    }
  };

  using PathQueueCellTraits = fa::hash_compare<moho::SOCellPos, PathQueueCellLess>;

  /**
   * The 8-way step table. Cardinals come first so the diagonals can gate on
   * them: `kStepGate[i]` is a mask of the cardinal indices that must already
   * have succeeded before diagonal `i` is allowed, which is what stops a unit
   * cutting the corner between two blocked cells.
   */
  constexpr std::int8_t kStepOffsetX[8] = {0, -1, 0, 1, -1, -1, 1, 1};
  constexpr std::int8_t kStepOffsetZ[8] = {-1, 0, 1, 0, -1, 1, 1, -1};
  constexpr std::uint8_t kStepGate[8] = {0u, 0u, 0u, 0u, 3u, 6u, 12u, 9u};
  constexpr float kStepCost[8] = {1.0f, 1.0f, 1.0f, 1.0f, 1.414f, 1.414f, 1.414f, 1.414f};

  /**
   * Added in our engine implementation (`sim_PathTraverseCache`): the
   * traveler's `CanTraverseCell` answers within one A* pass (`WorkOnce`). A
   * cell is a neighbour of up to eight expanded cells, and each expansion asked
   * the traveler about it again, which for a unit is an occupation-grid gather
   * (`COGrid::UnitIsBlocked`) every time. Nothing moves during a pass and the
   * traveler is the same one throughout, so a remembered answer is the answer
   * it would give again.
   *
   * The cache is emptied when a pass starts and when it ends (a generation
   * bump), so no answer outlives the pass it was given in, and it is only
   * consulted inside a pass.
   */
  struct TraverseMemory
  {
    /**
     * 4096 slots: room for 2048 cells before the first growth; the map keeps what it grew to.
     */
    static constexpr unsigned kCapacityLog2 = 12;

    scfa::core::FlatGenerationMap<bool> answers{kCapacityLog2};

    /**
     * Added in our engine implementation (`sim_PathSkipReached`): the cluster nodes the pass has reached.
     */
    moho::PathReachedNodes reached;

    /**
     * Added in our engine implementation (`sim_PathCapEarly`): the memory of its tests.
     */
    moho::PathCapProof capProof;
  };

  /**
   * What one thread's passes know besides; nothing here asks for memory, so that a thread can start without any.
   */
  struct TraverseCache
  {
    TraverseMemory* mMemory = nullptr; // from the thread's first pass on
    int mPassDepth = 0;                // > 0 while a WorkOnce pass runs

    /**
     * Added in our engine implementation: the pass's traveler when it is a unit's `CAiPathFinder`, else null. The
     * search then calls its edge tests directly (CAiPathFinderSearch.h) instead of through the vtable: the same
     * functions, so the same answers. The traveler can't change within a pass, as above.
     */
    const moho::CAiPathFinder* mFinder = nullptr;

    /**
     * Added in our engine implementation (`sim_PathCapEarly`): in check mode how the pass's search is to end, while
     * that is open.
     */
    bool mCapPromised = false;
    moho::SOCellPos mPromisedCell{};
    float mPromisedDistance = 0.0f;
    std::uint64_t mPromisedWay = 0;
  };

  /**
   * Path queues run on the sim thread; thread_local keeps any other caller apart.
   */
  constinit thread_local TraverseCache tTraverseCache;

  /**
   * Made at a thread's first search: on Windows one outside a function is made at the start of every thread, also of
   * those that never search, and a thread that is refused memory at its start ends the game.
   */
  [[nodiscard]] TraverseMemory& MemoryOfThisThread()
  {
    thread_local TraverseMemory tMemory;
    return tMemory;
  }

  /**
   * sim_PathCapEarly: what the searches of all threads did; the tries and their clusters in check mode only.
   */
  std::atomic<std::uint64_t> sCapSearches{0};
  std::atomic<std::uint64_t> sCapExpansions{0};
  std::atomic<std::uint64_t> sCapTries{0};
  std::atomic<std::uint64_t> sCapClusters{0};
  std::atomic<std::uint64_t> sCapMismatches{0};

  /**
   * sim_PathCapEarlyCheck: the cells and costs from a node back to the start, as one number.
   */
  template <class TNode>
  [[nodiscard]] std::uint64_t WayBack(
    const TNode* node
  ) noexcept
  {
    std::uint64_t way = 0;
    for (; node != nullptr; node = node->mParent) {
      way ^= moho::PackCellKey(node->mCell) | (std::uint64_t{std::bit_cast<std::uint32_t>(node->mCost)} << 32);
      way = std::rotl(way * 0x9E3779B97F4A7C15ull, 29);
    }
    return way;
  }

  /**
   * sim_PathCapEarlyCheck: the search that was to run to its cap ended, as it should (`same`) or not.
   */
  void EndCapPromise(
    const bool same
  )
  {
    if (!std::exchange(tTraverseCache.mCapPromised, false) || same) {
      return;
    }
    sCapMismatches.fetch_add(1u, std::memory_order_relaxed);
    scfa::Warnf(
      "PATHCAP mismatch: a search was to run to its cap with (%d,%d) as its closest cell",
      static_cast<int>(tTraverseCache.mPromisedCell.x),
      static_cast<int>(tTraverseCache.mPromisedCell.z)
    );
  }

  /**
   * Brackets one WorkOnce pass for the traverse cache and the direct path-finder calls.
   */
  class TraversePassScope
  {
  public:
    explicit TraversePassScope(
      const moho::IPathTraveler* const traveler
    )
      : mOuterFinder(tTraverseCache.mFinder)
    {
      if (tTraverseCache.mMemory == nullptr) {
        tTraverseCache.mMemory = &MemoryOfThisThread(); // may be refused: nothing has changed yet
      }
      tTraverseCache.mMemory->answers.Clear();
      tTraverseCache.mMemory->reached.Clear();
      ++tTraverseCache.mPassDepth;
      tTraverseCache.mFinder = scfa::gAStarFastSearch ? dynamic_cast<const moho::CAiPathFinder*>(traveler) : nullptr;
    }

    ~TraversePassScope()
    {
      if (tTraverseCache.mCapPromised) [[unlikely]] {
        EndCapPromise(std::uncaught_exceptions() > 0);
      }
      tTraverseCache.mFinder = mOuterFinder;
      --tTraverseCache.mPassDepth;
      tTraverseCache.mMemory->answers.Clear();
      tTraverseCache.mMemory->reached.Clear();
    }

    TraversePassScope(const TraversePassScope&) = delete;
    TraversePassScope& operator=(const TraversePassScope&) = delete;

  private:
    const moho::CAiPathFinder* mOuterFinder;
  };

  /**
   * The cell `(x, z)` with each coordinate cut to 16 bits, as `SOCellPos{int16(x), int16(z)}` gives it, but built from
   * one 32-bit word (`PackCellKey`'s packing: x low, z high).
   */
  [[nodiscard]] moho::SOCellPos MakeCell(
    const int x,
    const int z
  ) noexcept
  {
    static_assert(std::endian::native == std::endian::little, "x is the low half of the packed cell");
    const std::uint32_t packed = static_cast<std::uint32_t>(static_cast<std::uint16_t>(x)) |
      (static_cast<std::uint32_t>(static_cast<std::uint16_t>(z)) << 16);
    return std::bit_cast<moho::SOCellPos>(packed);
  }

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_PathReplay, PathQueueReplay below): while a recorded search's
   * pass runs, where its traversability answers and cluster reads are noted; and where FinishQuery copies the
   * cells it hands over.
   */
  thread_local std::vector<std::uint64_t>* tReplayProbes = nullptr;
  thread_local std::vector<std::uint32_t>* tReplayClusters = nullptr;
  thread_local std::vector<moho::SOCellPos>* tReplayCellsOut = nullptr;

  /**
   * A traversability answer: the packed cell (PackCellKey order: x low, z high) and the answer in bit 32.
   */
  [[nodiscard]] constexpr std::uint64_t PackProbe(
    const std::uint32_t cellKey,
    const bool traversable
  ) noexcept
  {
    return static_cast<std::uint64_t>(cellKey) | (traversable ? (1ull << 32) : 0ull);
  }
#endif

  /**
   * The running pass's `CAiPathFinder`, or null outside a pass or for any other traveler.
   */
  [[nodiscard]] const moho::CAiPathFinder* PassFinder() noexcept
  {
    return tTraverseCache.mFinder;
  }

  /**
   * Added in our engine implementation (sim_ParallelPath, PathAhead.h): on a sim worker running a search ahead, the
   * traveler it serves (the queue's in-flight list is not touched) and where every traversability answer the search
   * asks for is kept.
   */
  thread_local moho::IPathTraveler* tAheadTraveler = nullptr;
  thread_local std::vector<std::pair<std::uint32_t, bool>>* tAheadProbes = nullptr;
#if SCFA_ARCH_64BIT // sim_PathAheadDirtyClusters
  /**
   * Where the search stood before the expansion it is in.
   */
  struct SAheadMark
  {
    std::int32_t mBudget = 0;
    std::size_t mBuilt = 0;
    std::size_t mAsked = 0;
  };
  thread_local SAheadMark* tAheadMark = nullptr;
#endif
  /**
   * sim_ParallelPathCancel: on a sim worker, the running job's cancel flag (its result will never be taken).
   */
  thread_local const std::atomic<bool>* tAheadCancel = nullptr;
} // namespace

namespace moho
{
  TConVar<bool> gTConVar_sim_PathFastSearch(
    "sim_PathFastSearch",
    "Unit pathfinding calls the unit's edge tests directly and moves open-list entries once instead of swapping them, "
    "and on 64-bit builds the search that joins path clusters keeps its records inside itself (same paths). 0 runs "
    "the searches the original way.",
    &scfa::gAStarFastSearch
  );

  bool sim_PathTraverseCache = true;
  TConVar<bool> gTConVar_sim_PathTraverseCache(
    "sim_PathTraverseCache",
    "Remember a cell's traversability for the rest of one pathfinding pass instead of asking the unit again (same "
    "paths).",
    &sim_PathTraverseCache
  );

  bool sim_PathSkipReached = true;
  TConVar<bool> gTConVar_sim_PathSkipReached(
    "sim_PathSkipReached",
    "A path search leaves out the cluster edges that cannot change it: to nodes it has closed, or already reached at "
    "no higher cost (same paths). Does nothing while sim_PathFastSearch is 0.",
    &sim_PathSkipReached
  );

  bool sim_PathSkipReachedCheck = false;
  TConVar<bool> gTConVar_sim_PathSkipReachedCheck(
    "sim_PathSkipReachedCheck",
    "Check mode for sim_PathSkipReached: every edge left out is looked up in the search and logged as PATHSKIP "
    "mismatch when the search would have used it.",
    &sim_PathSkipReachedCheck
  );

  bool sim_PathCapEarly = true;
  TConVar<bool> gTConVar_sim_PathCapEarly(
    "sim_PathCapEarly",
    "A path search that can only run to its cap ends there at once: nothing closer to the goal can be reached and the "
    "cells it is sure to open outnumber the steps left (same paths, same budget). Does nothing while "
    "sim_PathFastSearch is 0.",
    &sim_PathCapEarly
  );

  bool sim_PathCapEarlyCheck = false;
  TConVar<bool> gTConVar_sim_PathCapEarlyCheck(
    "sim_PathCapEarlyCheck",
    "Check mode for sim_PathCapEarly: the search runs on and is logged as PATHCAP mismatch when it ends in another "
    "way; PATHCAP lines give the counts.",
    &sim_PathCapEarlyCheck
  );

  /**
   * `moho::PathQueue::ImplBase` - one in-flight path query.
   *
   * The generic A* search state (node table + open heap) comes first, as the
   * `scfa::AStarSearch` base; then this class's own per-query state, starting
   * with `mTraveler`, the in-flight traveler (a list; at most one entry).
   */
  struct PathQueue::ImplBase : scfa::AStarSearch<SOCellPos, PathQueue::ImplBase, PathQueueCellTraits, true>
  {
    /**
     * How one expansion ends: `ExpandNode`'s answer, which `WorkOnce` returns.
     */
    enum class Step : std::int32_t
    {
      Continue = 0,
      GoalReached = 1,
      BudgetExhausted = 2,
      PathCapExceeded = 3,
    };

    /**
     * Empty traveler list, zero closest cell, empty result path; the search
     * structures arm themselves in the base constructor.
     */
    ImplBase()
      : mClosestCell()
      , mClosestDistance(0.0f)
      , mClusterMap(nullptr)
      , mBudget(0)
      , mExpandCount(0)
      , mPathCap(0)
    {}

    /**
     * Nothing of its own: `mResultCells` is freed, then the traveler list unlinks, then the search base releases its
     * tables -- reverse member order.
     */
    ~ImplBase() = default;

    /**
     * The traveler currently being served, or null when the ring is empty.
     */
    [[nodiscard]] IPathTraveler* CurrentTraveler() const noexcept;

    /**
     * A* traits hook: distance estimate from `cell` to this traveler's goal.
     */
    [[nodiscard]] float GetHeuristicCost(const SOCellPos& cell) const;

    /**
     * A* traits hook: tracks the closest cell reached, for fallback paths.
     */
    void NoteCandidateCell(const SOCellPos& cell, float estimate) noexcept;

    /**
     * A* traits hook: charges one expansion and offers the edges out of `cell`.
     */
    [[nodiscard]] Step ExpandNode(const SOCellPos& cell, neighbour_list& outNeighbours);

    /**
     * Starts the query for `traveler` on the cluster map its footprint uses.
     */
    void BeginQuery(IPathTraveler& traveler, PathTables& owner);

    /**
     * Added in our engine implementation (sim_ParallelPath): `BeginQuery` for a search running ahead on a sim
     * worker, which leaves the traveler where it is linked (`CurrentTraveler` answers `tAheadTraveler`).
     */
    void BeginQueryAhead(IPathTraveler& traveler, PathTables& owner);

    /**
     * Added in our engine implementation (sim_PathAheadAcrossTicks): this search goes on where `serial` stands.
     */
    void CopySearchFrom(
      const ImplBase& serial
    )
    {
      CopyOpenAndNodes(serial);
      mClosestCell = serial.mClosestCell;
      mClosestDistance = serial.mClosestDistance;
      mClusterMap = serial.mClusterMap;
      mExpandCount = serial.mExpandCount;
      mPathCap = serial.mPathCap;
      mCapTryAt = serial.mCapTryAt;
    }

    /**
     * Added in our engine implementation (sim_ParallelPath, sim_PathReplay): the end of `FinishQuery` with the path a
     * search running ahead built or a recorded search holds: the same cells handed to the traveler through the same.
     */
    void FinishQueryWithCells(bool reachedGoal, const std::vector<SOCellPos>& cells);

    /**
     * Hands the path to the best cell reached back to the traveler. With `joinedField` (flow-field pathing) that
     * cell is one the field settled, and the field's way from it to the goal follows.
     */
    void FinishQuery(bool reachedGoal, const CFlowField* joinedField = nullptr);

    /**
     * Added in our engine implementation (replay keyframes): the search as it stands. A saved game restarts the
     * in-flight query, which changes when its path arrives; a keyframe continues it.
     */
    void SaveExact(scfa::WriteArchive* archive, const PathTables& owner);
    void LoadExact(scfa::ReadArchive* archive, const PathTables& owner);

    scfa::DList<IPathTraveler> mTraveler;
    SOCellPos mClosestCell;
    float mClosestDistance;
    scfa::HaStar::ClusterMap* mClusterMap;
    std::int32_t mBudget;
    fa::vector<SOCellPos> mResultCells;
    std::int32_t mExpandCount;
    std::int32_t mPathCap;
    std::int32_t mCapTryAt = 0; // sim_PathCapEarly: the expansion to look at the cap again; any value, same paths

  private:
    void BeginQueryState(IPathTraveler& traveler, PathTables& owner, bool linkTraveler);
    [[nodiscard]] bool CollectNeighbours(const SOCellPos& cell, neighbour_list& outNeighbours);
    [[nodiscard]] bool AddNeighbours(const SOCellPos& cell, int level, neighbour_list& outNeighbours);
    [[nodiscard]] bool AddAdjacentCells(const SOCellPos& cell, neighbour_list& outNeighbours);
    [[nodiscard]] bool AddClusterEdges(const SOCellPos& cell, int level, neighbour_list& outNeighbours);

    /**
     * Added in our engine implementation (`sim_PathCapEarly`): whether the search, in the middle of an expansion, will
     * run to its cap within this pass and keep the closest cell it has. Sets when to ask again.
     */
    [[nodiscard]] bool RunsToCap(const CAiPathFinder& finder);

    /**
     * Added in our engine implementation (`sim_PathCapEarlyCheck`): counts an answer of `RunsToCap`; after a `certain`
     * one the search runs on and its end is compared.
     */
    void NoteCapTry(bool certain);

    /**
     * Added in our engine implementation (`sim_PathSkipReached`): the edges of one cluster as `AddClusterEdges` offers
     * them to a `CAiPathFinder`, without those `PathReachedNodes` shows the search would ignore.
     */
    void AddUnreachedClusterEdges(
      const CAiPathFinder& finder,
      const CAiPathFinder::SSearchBounds& bounds,
      const scfa::HaStar::Cluster::Data& data,
      std::uint32_t fromIndex,
      int level,
      int clusterX,
      int clusterZ,
      neighbour_list& outNeighbours
    );

    /**
     * Added in our engine implementation (`sim_PathSkipReachedCheck`): the edges of the walk above that are not in
     * `outNeighbours` from `firstOffer` on must be ones the search ignores.
     */
    void CheckEdgesLeftOut(
      const scfa::HaStar::Cluster::Data& data,
      std::uint32_t fromIndex,
      SOCellPos origin,
      const std::vector<bool>& wanted,
      const neighbour_list& outNeighbours,
      std::size_t firstOffer
    );
  };

  /**
   * The traveler being served: the list's front; null when empty.
   */
  IPathTraveler* PathQueue::ImplBase::CurrentTraveler() const noexcept
  {
    // Added in our engine implementation (sim_ParallelPath): a search running ahead serves its traveler
    // without linking it.
    if (IPathTraveler* const ahead = tAheadTraveler; ahead != nullptr) [[unlikely]] {
      return ahead;
    }
    // The A* traits hooks are const; the traveler they call is not.
    return const_cast<IPathTraveler*>(mTraveler.front());
  }

  /**
   * A* traits hook - defers the distance estimate to the traveler being served.
   */
  float PathQueue::ImplBase::GetHeuristicCost(
    const SOCellPos& cell
  ) const
  {
    if (const CAiPathFinder* const finder = PassFinder()) {
      return finder->SearchHeuristic(cell);
    }
    const IPathTraveler* const traveler = CurrentTraveler();
    if (traveler == nullptr) {
      return 0.0f;
    }
    // Added in our engine implementation (flow-field pathing): a cell the goal's field has settled knows
    // its exact distance.
    const float ownCost = traveler->GetHeuristicCost(cell);
    if (tFlowPassField != nullptr) {
      if (float fieldCost = 0.0f; tFlowPassField->SettledCost(cell, fieldCost)) {
        return fieldCost;
      }
    }
    return ownCost;
  }

  /**
   * A* traits hook - remembers the cell with the smallest heuristic seen during this query, so a search that runs out
   * of budget can still hand back the closest approach instead of failing outright.
   */
  void PathQueue::ImplBase::NoteCandidateCell(
    const SOCellPos& cell,
    const float estimate
  ) noexcept
  {
    if (mClosestDistance > estimate) {
      mClosestCell = cell;
      mClosestDistance = estimate;
    }
  }

  /**
   * `traveler.CanTraverseCell(cell)`, through the pass cache when
   * `sim_PathTraverseCache` is on and a pass is running.
   */
  [[nodiscard]] bool CanTraverseCellCached(
    IPathTraveler& traveler,
    const SOCellPos& cell
  )
  {
    TraverseCache& cache = tTraverseCache;
    static_assert(sizeof(SOCellPos) == sizeof(std::uint32_t), "the cell is its own 32-bit key");
    if (!sim_PathTraverseCache || cache.mPassDepth <= 0) {
      const bool traversable = traveler.CanTraverseCell(cell);
#if SCFA_ARCH_64BIT
      if (tReplayProbes != nullptr) [[unlikely]] { // sim_PathReplay: the answer this search was given
        std::uint32_t key;
        std::memcpy(&key, &cell, sizeof(key));
        tReplayProbes->push_back(PackProbe(key, traversable));
      }
#endif
      if (tAheadProbes != nullptr) [[unlikely]] { // sim_ParallelPath: kept to be asked again on the search's turn
        std::uint32_t key;
        std::memcpy(&key, &cell, sizeof(key));
        tAheadProbes->emplace_back(key, traversable);
      }
      return traversable;
    }
    std::uint32_t key;
    std::memcpy(&key, &cell, sizeof(key));
    if (const bool* const known = cache.mMemory->answers.Find(key)) {
      return *known;
    }
    const bool traversable = traveler.CanTraverseCell(cell);
    (void)cache.mMemory->answers.Insert(key, traversable);
#if SCFA_ARCH_64BIT
    if (tReplayProbes != nullptr) [[unlikely]] { // sim_PathReplay: the answer this search was given
      tReplayProbes->push_back(PackProbe(key, traversable));
    }
#endif
    if (tAheadProbes != nullptr) [[unlikely]] {
      tAheadProbes->emplace_back(key, traversable);
    }
    return traversable;
  }

  /**
   * The level-0 arm of `AddNeighbours`: the walkable subset of the eight cells adjacent to `cell`. Each candidate must
   * clear three gates in order: the traveler must want to search the cluster the candidate falls in.
   */
  bool PathQueue::ImplBase::AddAdjacentCells(
    const SOCellPos& cell,
    neighbour_list& outNeighbours
  )
  {
    IPathTraveler* const traveler = CurrentTraveler();
    if (traveler == nullptr) {
      return true;
    }

    const CAiPathFinder* const finder = PassFinder();
    const CAiPathFinder::SSearchBounds bounds =
      finder != nullptr ? finder->SearchBounds() : CAiPathFinder::SSearchBounds{};
    std::uint32_t acceptedMask = 0u;
    for (std::size_t step = 0; step < 8; ++step) {
      if ((acceptedMask & kStepGate[step]) != kStepGate[step]) {
        continue;
      }

      const int candidateX = static_cast<std::uint16_t>(cell.x) + kStepOffsetX[step];
      const int candidateZ = static_cast<std::uint16_t>(cell.z) + kStepOffsetZ[step];

      const scfa::Rect2i candidateRect = mClusterMap->ClusterRect(candidateX, candidateZ, 1u);
      if (!(finder != nullptr ? finder->SearchWantsRect(candidateRect) : traveler->ShouldSearchRect(candidateRect))) {
        continue;
      }

      const SOCellPos candidate = MakeCell(candidateX, candidateZ);

      if (!CanTraverseCellCached(*traveler, candidate)) {
        continue;
      }

      float cost = kStepCost[step];
      if (!(finder != nullptr ? bounds.Admits(candidate) : traveler->IsInBounds(cell, candidate, &cost))) {
        continue;
      }

      outNeighbours.emplace_back(candidate, cost);
      acceptedMask |= 1u << step;
    }
    return true;
  }

  /**
   * The level>0 arm of `AddNeighbours`: the cluster-graph edges leaving `cell` at `level`. At a coarse level the map is
   * precomputed into clusters, each holding a handful of boundary nodes and a triangular matrix of costs between them.
   */
  bool PathQueue::ImplBase::AddClusterEdges(
    const SOCellPos& cell,
    const int level,
    neighbour_list& outNeighbours
  )
  {
    IPathTraveler* const traveler = CurrentTraveler();
    if (traveler == nullptr) {
      return true;
    }

    const CAiPathFinder* const finder = PassFinder();
    const CAiPathFinder::SSearchBounds bounds =
      finder != nullptr ? finder->SearchBounds() : CAiPathFinder::SSearchBounds{};
    scfa::HaStar::ClusterMap& clusterMap = *mClusterMap;
    const std::uint32_t topLevel = clusterMap.mNumLevels;
    const int originShift = scfa::HaStar::sClusterSizeLog2[level];
    const int cellX = static_cast<std::uint16_t>(cell.x);
    const int cellZ = static_cast<std::uint16_t>(cell.z);

    const scfa::Rect2i clusterBounds = clusterMap.ClusterIndexRect(cellX, cellZ, static_cast<std::uint8_t>(level));

    for (int clusterX = clusterBounds.x0; clusterX < clusterBounds.x1; ++clusterX) {
      const int originX = clusterX << originShift;

      for (int clusterZ = clusterBounds.z0; clusterZ < clusterBounds.z1; ++clusterZ) {
        const int originZ = clusterZ << originShift;

        if (!clusterMap.WorkOnCluster(clusterX, clusterZ, level, mBudget)) {
          return false;
        }

        const scfa::HaStar::Subcluster& subcluster = clusterMap.mLevels[level];
#if SCFA_ARCH_64BIT
        const scfa::HaStar::SPrivateCluster* own = nullptr; // sim_PathAheadDirtyClusters: only ever with the list below
        if (tReplayClusters != nullptr && scfa::HaStar::tPrivateClusters != nullptr) [[unlikely]] {
          own = scfa::HaStar::tPrivateClusters->Find(level, clusterX, clusterZ);
        }
        if (tReplayClusters != nullptr && own == nullptr) [[unlikely]] { // sim_PathReplay: a cluster this search read
          const std::uint32_t read = PackClusterRead(level, clusterX + clusterZ * subcluster.mWidth);
          // Neighbouring expansions read the same clusters: a repeat of the last few is not noted again.
          const std::size_t size = tReplayClusters->size();
          const std::uint32_t* const last = tReplayClusters->data() + size;
          if (
            (size < 1 || last[-1] != read) && (size < 2 || last[-2] != read) && (size < 3 || last[-3] != read) &&
            (size < 4 || last[-4] != read)
          ) {
            tReplayClusters->push_back(read);
          }
        }
#endif

        // That call only comes on the next turn of this loop, and nothing in the walk below builds, fetches or
        // releases a cluster, so the slot's own reference keeps it alive until then; the handle's add and release
        // leave the count as it was before every WorkOnCluster either way.
        const scfa::HaStar::Cluster& slot = subcluster.mArray[clusterX + clusterZ * subcluster.mWidth];
        const std::optional<scfa::HaStar::Cluster> heldHandle =
          scfa::gAStarFastSearch ? std::nullopt : std::optional<scfa::HaStar::Cluster>(slot);
        const scfa::HaStar::Cluster::Data* data = heldHandle.has_value() ? heldHandle->mData : slot.mData;
#if SCFA_ARCH_64BIT // sim_PathAheadDirtyClusters
        if (own != nullptr) [[unlikely]] {
          data = own->Data();
        }
#endif

        const std::uint32_t nodeCount = (data != nullptr) ? data->mNodeCount : 0u;
        const scfa::HaStar::Cluster::Node* const nodes = (data != nullptr) ? data->mNodes : nullptr;
        const auto* const edges = (data != nullptr) ? reinterpret_cast<const std::int8_t*>(nodes + nodeCount) : nullptr;

        std::uint32_t fromIndex = 0u;
        for (; fromIndex < nodeCount; ++fromIndex) {
          if (
            nodes[fromIndex].x == static_cast<std::uint8_t>(cellX - originX) &&
            nodes[fromIndex].z == static_cast<std::uint8_t>(cellZ - originZ)
          ) {
            break;
          }
        }
        // Added in our engine implementation (sim_PathSkipReached)
        if (sim_PathSkipReached && finder != nullptr && fromIndex < nodeCount) {
          AddUnreachedClusterEdges(*finder, bounds, *data, fromIndex, level, clusterX, clusterZ, outNeighbours);
          continue;
        }
        if (fromIndex < nodeCount) {
          for (std::uint32_t toIndex = 0u; toIndex < nodeCount; ++toIndex) {
            if (toIndex == fromIndex) {
              continue;
            }

            const std::uint32_t edgeIndex = (fromIndex >= toIndex) ? toIndex + ((fromIndex * (fromIndex - 1u)) >> 1)
                                                                   : fromIndex + ((toIndex * (toIndex - 1u)) >> 1);

            // A negative bucket means the pair is unreachable inside the cluster.
            if (edges[edgeIndex] < 0) {
              continue;
            }

            const SOCellPos candidate = MakeCell(originX + nodes[toIndex].x, originZ + nodes[toIndex].z);

            // At the coarsest level there is no parent cluster left to consult.
            if (static_cast<std::uint32_t>(level) != topLevel) {
              const scfa::Rect2i parentRect =
                clusterMap.ClusterRect(candidate.x, candidate.z, static_cast<std::uint8_t>(level + 1));
              if (!(finder != nullptr ? finder->SearchWantsRect(parentRect) : traveler->ShouldSearchRect(parentRect))) {
                continue;
              }
            }

            if (finder != nullptr) {
              // A path finder's bounds test reads neither the cost nor the source cell, so it can go first and the
              // cost is only worked out for an edge that is kept.
              if (!bounds.Admits(candidate)) {
                continue;
              }
              const float cost = scfa::HaStar::Cluster::DequantizeEdgeCost(
                edges[edgeIndex], scfa::HaStar::Cluster::NodeOctileDistance(*data, fromIndex, toIndex)
              );
              outNeighbours.emplace_back(candidate, cost);
              continue;
            }

            float cost = scfa::HaStar::Cluster::DequantizeEdgeCost(
              edges[edgeIndex], scfa::HaStar::Cluster::NodeOctileDistance(*data, fromIndex, toIndex)
            );

            if (!traveler->IsInBounds(cell, candidate, &cost)) {
              continue;
            }

            outNeighbours.emplace_back(candidate, cost);
          }
        }
      }
    }
    return true;
  }

  void PathQueue::ImplBase::AddUnreachedClusterEdges(
    const CAiPathFinder& finder,
    const CAiPathFinder::SSearchBounds& bounds,
    const scfa::HaStar::Cluster::Data& data,
    const std::uint32_t fromIndex,
    const int level,
    const int clusterX,
    const int clusterZ,
    neighbour_list& outNeighbours
  )
  {
    const scfa::HaStar::ClusterMap& clusterMap = *mClusterMap;
    const int originShift = scfa::HaStar::sClusterSizeLog2[level];
    const int originX = clusterX << originShift;
    const int originZ = clusterZ << originShift;
    const bool topLevel = static_cast<std::uint32_t>(level) == clusterMap.mNumLevels;

    const auto cellOf = [&](const std::uint32_t node) {
      return MakeCell(originX + data.mNodes[node].x, originZ + data.mNodes[node].z);
    };
    const auto wanted = [&](const std::uint32_t node) {
      const SOCellPos candidate = cellOf(node);
      return (topLevel ||
              finder.SearchWantsRect(
                clusterMap.ClusterRect(candidate.x, candidate.z, static_cast<std::uint8_t>(level + 1))
              )) &&
        bounds.Admits(candidate);
    };

    const std::size_t firstOffer = outNeighbours.size();
    const std::uint32_t key = (static_cast<std::uint32_t>(level) << 24) |
      static_cast<std::uint32_t>(clusterX + clusterZ * clusterMap.mLevels[level].mWidth);
    // The cell being expanded is the open list's first until its expansion ends.
    const float cost = mOpen.top()->mCost;
    PathReachedNodes::WalkEdges(
      data,
      tTraverseCache.mMemory->reached.NodesOf(key, data),
      fromIndex,
      cost,
      wanted,
      [&](const std::uint32_t node, const float edgeCost) {
      outNeighbours.emplace_back(cellOf(node), edgeCost);
    }
    );

    if (sim_PathSkipReachedCheck) [[unlikely]] {
      std::vector<bool> wantedNodes(data.mNodeCount);
      for (std::uint32_t node = 0; node < data.mNodeCount; ++node) {
        wantedNodes[node] = wanted(node);
      }
      CheckEdgesLeftOut(data, fromIndex, MakeCell(originX, originZ), wantedNodes, outNeighbours, firstOffer);
    }
  }

  void PathQueue::ImplBase::CheckEdgesLeftOut(
    const scfa::HaStar::Cluster::Data& data,
    const std::uint32_t fromIndex,
    const SOCellPos origin,
    const std::vector<bool>& wanted,
    const neighbour_list& outNeighbours,
    const std::size_t firstOffer
  )
  {
    using scfa::HaStar::Cluster;
    thread_local std::uint64_t tEdges = 0;
    thread_local std::uint64_t tLeftOut = 0;
    thread_local std::uint64_t tMismatches = 0;
    thread_local std::uint64_t tNextReport = 1;

    const float cost = mOpen.top()->mCost;
    std::size_t offer = firstOffer;
    for (std::uint32_t node = 0; node < data.mNodeCount; ++node) {
      if (node == fromIndex) {
        continue;
      }
      const int bucket = data.Edges()[Cluster::EdgeIndex(fromIndex, node)].cost;
      if (bucket < 0 || !wanted[node]) {
        continue;
      }
      ++tEdges;
      const SOCellPos cell = MakeCell(
        static_cast<std::uint16_t>(origin.x) + data.mNodes[node].x,
        static_cast<std::uint16_t>(origin.z) + data.mNodes[node].z
      );
      const float edgeCost = Cluster::DequantizeEdgeCost(bucket, Cluster::NodeOctileDistance(data, fromIndex, node));
      if (offer < outNeighbours.size() && PackCellKey(outNeighbours[offer].mCell) == PackCellKey(cell)) {
        // Offered, in the order the plain walk offers it and at its cost.
        if (std::bit_cast<std::uint32_t>(outNeighbours[offer].mCost) != std::bit_cast<std::uint32_t>(edgeCost)) {
          ++tMismatches;
          scfa::Logf("PATHSKIP mismatch: cell (%d,%d) offered at another cost", cell.x, cell.z);
        }
        ++offer;
        continue;
      }
      ++tLeftOut;
      const node_type* const known = mNodes.Find(cell);
      if (
        known == nullptr || known->mState == scfa::AStarNodeState::Unvisited ||
        (known->mState == scfa::AStarNodeState::Open && known->mCost > cost + edgeCost)
      ) {
        ++tMismatches;
        scfa::Logf("PATHSKIP mismatch: the search would have used the edge to cell (%d,%d)", cell.x, cell.z);
      }
    }
    if (offer != outNeighbours.size()) {
      ++tMismatches;
      scfa::Logf("PATHSKIP mismatch: an edge was offered that the plain walk doesn't have");
    }
    if (tEdges >= tNextReport) {
      tNextReport = tEdges * 2;
      scfa::Logf(
        "PATHSKIP edges %llu left out %llu mismatches %llu values %llu",
        static_cast<unsigned long long>(tEdges),
        static_cast<unsigned long long>(tLeftOut),
        static_cast<unsigned long long>(tMismatches),
        static_cast<unsigned long long>(tTraverseCache.mMemory->reached.RoomForValues())
      );
    }
  }

  /**
   * Offers the edges leaving `cell` at one level of the hierarchy: the walkable neighbour cells at level 0, the
   * cluster-graph edges above it. False when a cluster build ran out of budget.
   */
  bool PathQueue::ImplBase::AddNeighbours(
    const SOCellPos& cell,
    const int level,
    neighbour_list& outNeighbours
  )
  {
    return (level == 0) ? AddAdjacentCells(cell, outNeighbours) : AddClusterEdges(cell, level, outNeighbours);
  }

  /**
   * Produces the candidate steps out of `cell`, coarse levels first. The traveler decides how coarse to start: if it
   * still wants to search the immediate neighbourhood the walk begins at level 0.
   */
  bool PathQueue::ImplBase::CollectNeighbours(
    const SOCellPos& cell,
    neighbour_list& outNeighbours
  )
  {
    IPathTraveler* const traveler = CurrentTraveler();
    if (traveler == nullptr) {
      return true;
    }

    const CAiPathFinder* const finder = PassFinder();
    const auto wantsRect = [finder, traveler](const scfa::Rect2i& rect) {
      return finder != nullptr ? finder->SearchWantsRect(rect) : traveler->ShouldSearchRect(rect);
    };
    scfa::HaStar::ClusterMap& clusterMap = *mClusterMap;
    const int cellX = static_cast<std::uint16_t>(cell.x);
    const int cellZ = static_cast<std::uint16_t>(cell.z);

    int level = wantsRect(clusterMap.ClusterRect(cellX, cellZ, 0u)) ? 0 : static_cast<int>(clusterMap.mNumLevels);

    for (; level >= 0; --level) {
      const int clusterMask = scfa::HaStar::sClusterSize[level] - 1;
      if ((cellX & clusterMask) != 0 && (cellZ & clusterMask) != 0) {
        continue;
      }

      if (!AddNeighbours(cell, level, outNeighbours)) {
        return false;
      }

      if (level > 0 && !wantsRect(clusterMap.ClusterRect(cellX, cellZ, static_cast<std::uint8_t>(level)))) {
        return true;
      }
    }
    return true;
  }

  SPathCapCounts PATH_CapCounts() noexcept
  {
    return {
      .mSearches = sCapSearches.load(std::memory_order_relaxed),
      .mExpansions = sCapExpansions.load(std::memory_order_relaxed),
      .mMismatches = sCapMismatches.load(std::memory_order_relaxed),
    };
  }

  bool PathQueue::ImplBase::RunsToCap(
    const CAiPathFinder& finder
  )
  {
    constexpr std::int32_t kAgain = 32;
    const std::int32_t left = mPathCap - mExpandCount + 1;
    if (left < kAgain || tFlowPassField != nullptr || tPathStatsOn) {
      mCapTryAt = std::numeric_limits<std::int32_t>::max(); // little to gain, or the steps themselves are wanted
      return false;
    }
    mCapTryAt = mExpandCount + kAgain;
    if (left >= mBudget) {
      return false; // the pass ends first
    }
    // The way to a closed cell is settled; the way to an open one may still get cheaper.
    const node_type* const closest = mNodes.Find(mClosestCell);
    if (closest == nullptr || closest->mState != scfa::AStarNodeState::Closed) {
      return false;
    }
    mCapTryAt = mExpandCount + std::max(kAgain, mExpandCount / 2);
    // The clusters a pass rebuilt for itself still wait in the map, so it never gets past the first question.
    PathCapProof& proof = tTraverseCache.mMemory->capProof;
    proof.Begin();
    const CAiPathFinder::SSearchBounds bounds = finder.SearchBounds();
    const scfa::Rect2i goal{finder.mGoal.minX, finder.mGoal.minZ, finder.mGoal.maxX, finder.mGoal.maxZ};
    if (
      !PathCapProof::IsWholeMapClean(*mClusterMap) ||
      !proof.NothingCloser(*mClusterMap, finder, bounds, goal, mClosestDistance)
    ) {
      return false;
    }
    for (const auto& entry : mOpen.Entries()) {
      if (!proof.StartFrom(finder, entry.mNode->mCell)) {
        return false;
      }
    }
    // Every open cell but the one being expanded gets an expansion of its own, and every cell not met yet.
    const std::int32_t missing = left - (static_cast<std::int32_t>(mOpen.size()) - 1);
    if (missing > 0) {
      const int found = proof.OpensAnother(*mClusterMap, finder, bounds, missing, [this](const SOCellPos& cell) {
        return mNodes.Find(cell) != nullptr;
      });
      if (found < missing) {
        mCapTryAt = mExpandCount + std::max(kAgain, (missing - found) / 4);
        return false;
      }
    }

    // What this rests on, for the record of the search or its turn: asked again through the pass's cache, which keeps
    // the answers.
    IPathTraveler& traveler = *CurrentTraveler();
    for (const SOCellPos& cell : proof.Shut()) {
      (void)CanTraverseCellCached(traveler, cell);
    }
#if SCFA_ARCH_64BIT // sim_PathCapEarly
    if (tReplayClusters != nullptr) {
      tReplayClusters->insert(tReplayClusters->end(), proof.Reads().begin(), proof.Reads().end());
      tReplayClusters->push_back(kWholeMapCleanRead);
    }
#endif
    return true;
  }

  void PathQueue::ImplBase::NoteCapTry(
    const bool certain
  )
  {
    TraverseCache& cache = tTraverseCache;
    sCapTries.fetch_add(1u, std::memory_order_relaxed);
    sCapClusters.fetch_add(cache.mMemory->capProof.Reads().size(), std::memory_order_relaxed);
    cache.mMemory->capProof.Begin();
    if (!certain) {
      return;
    }
    cache.mCapPromised = true;
    cache.mPromisedCell = mClosestCell;
    cache.mPromisedDistance = mClosestDistance;
    cache.mPromisedWay = WayBack(mNodes.Find(mClosestCell));
    mCapTryAt = std::numeric_limits<std::int32_t>::max();
    const auto left = static_cast<std::uint64_t>(mPathCap - mExpandCount + 1);
    const std::uint64_t expansions = sCapExpansions.fetch_add(left, std::memory_order_relaxed) + left;
    const std::uint64_t searches = sCapSearches.fetch_add(1u, std::memory_order_relaxed) + 1u;
    if (std::has_single_bit(searches)) {
      scfa::Logf(
        "PATHCAP searches %llu with %llu expansions to leave out, tries %llu, clusters read %llu, mismatches %llu",
        static_cast<unsigned long long>(searches),
        static_cast<unsigned long long>(expansions),
        static_cast<unsigned long long>(sCapTries.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(sCapClusters.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(sCapMismatches.load(std::memory_order_relaxed))
      );
    }
  }

  /**
   * Charges one expansion against the query's budgets and decides whether the search should continue, stop at the goal,
   * or give up.
   */
  PathQueue::ImplBase::Step PathQueue::ImplBase::ExpandNode(
    const SOCellPos& cell,
    neighbour_list& outNeighbours
  )
  {
    // Added in our engine implementation (sim_ParallelPathCancel): a search run ahead whose result will never
    // be taken stops here, before anything is charged (only on a sim worker; the sim thread's searches never
    // see a flag).
    if (const std::atomic<bool>* const cancel = tAheadCancel; cancel != nullptr) [[unlikely]] {
      if (cancel->load(std::memory_order_relaxed)) {
        EndCapPromise(true); // sim_PathCapEarlyCheck: nobody will know how it ends
        return Step::BudgetExhausted;
      }
#if SCFA_ARCH_64BIT // sim_PathAheadDirtyClusters
      if (tAheadMark != nullptr) {
        tAheadMark->mBudget = mBudget;
        tAheadMark->mBuilt = scfa::HaStar::tPrivateClusters->mCount;
        tAheadMark->mAsked = scfa::HaStar::tPrivateClusters->mAsked.size();
      }
#endif
    }
    --mBudget;
    ++mExpandCount;
    if (tPathStatsOn) {
      ++FLOW_Stats().searchExpansions;
    }

    if (mBudget <= 0) {
      return Step::BudgetExhausted;
    }

    const CAiPathFinder* const finder = PassFinder();
    IPathTraveler* const traveler = CurrentTraveler();
    if (
      finder != nullptr ? finder->SearchIsGoalCell(cell) : (traveler != nullptr && traveler->IsGoalCandidateCell(cell))
    ) {
      mClosestCell = cell;
      return Step::GoalReached;
    }

    // Added in our engine implementation (flow-field pathing): the cheapest open cell is one the goal's field has
    // settled, so the rest of the way is the field's; `FinishQuery` appends it.
    if (float fieldCost = 0.0f; tFlowPassField != nullptr && tFlowPassField->SettledCost(cell, fieldCost)) {
      mClosestCell = cell;
      tFlowPassJoined = true;
      return Step::GoalReached;
    }

    if (mExpandCount > mPathCap) {
      if (tTraverseCache.mCapPromised) [[unlikely]] {
        EndCapPromise(
          PackCellKey(mClosestCell) == PackCellKey(tTraverseCache.mPromisedCell) &&
          std::bit_cast<std::uint32_t>(mClosestDistance) ==
            std::bit_cast<std::uint32_t>(tTraverseCache.mPromisedDistance) &&
          WayBack(mNodes.Find(mClosestCell)) == tTraverseCache.mPromisedWay
        );
      }
      return Step::PathCapExceeded;
    }

    // Added in our engine implementation (sim_PathCapEarly)
    if (mExpandCount >= mCapTryAt && finder != nullptr && sim_PathCapEarly) [[unlikely]] {
      const bool certain = RunsToCap(*finder);
      if (sim_PathCapEarlyCheck) {
        NoteCapTry(certain);
      } else if (certain) {
        const std::int32_t left = mPathCap - mExpandCount + 1;
        sCapSearches.fetch_add(1u, std::memory_order_relaxed);
        sCapExpansions.fetch_add(static_cast<std::uint64_t>(left), std::memory_order_relaxed);
        mBudget -= left;
        mExpandCount = mPathCap + 1;
        return Step::PathCapExceeded;
      }
    }

    return CollectNeighbours(cell, outNeighbours) ? Step::Continue : Step::BudgetExhausted;
  }

  struct PathQueue::Impl
  {
    /**
     * Null owner, empty pending list (self-linked), then the
     * `ImplBase`.
     */
    Impl();

    /**
     * Loads the owner, the pending travelers and the in-flight one, then puts
     * the in-flight traveler back at the front of the pending list.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the owner as an unowned pointer, then both traveler lists.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * The `PathTables` this queue searches: `BeginQuery` picks each
     * traveler's cluster map out of it.
     */
    PathTables* mOwner;
    scfa::DList<IPathTraveler> mPendingTravelers;
    ImplBase mBase;
  };

  namespace
  {
    /**
     * Reflection load callback: `PathQueue::MemberDeserialize`.
     */
    void PathQueueSerializerDeserialize(
      scfa::ReadArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const
    )
    {
      static_cast<PathQueue*>(objectPtr)->MemberDeserialize(archive);
    }

    /**
     * Reflection save callback: `PathQueue::MemberSerialize`, inlined.
     */
    void PathQueueSerializerSerialize(
      scfa::WriteArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const
    )
    {
      static_cast<const PathQueue*>(objectPtr)->MemberSerialize(archive);
    }

    /**
     * A `scfa::SerHelperBase`, like every sibling serializer in this codebase
     * (`CUnitCarrierRetrieveSerializerHelper`, `SPathNeighborSerializer`, ...),
     * so it splices into the real `sNewHelpers` pending list.
     */
    class PathQueueSerializerHelper : public scfa::SerHelperBase
    {
    public:
      /**
       * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
       * `sNewHelpers` pending list).
       */
      PathQueueSerializerHelper();

      /**
       * Unlinks this helper node from the serializer-helper list (the `TDatListItem` base destructor). The compiler
       * registers it with `atexit` from the global's dynamic initializer.
       */
      ~PathQueueSerializerHelper() = default;

      /**
       * Resolves `PathQueue` RTTI and installs this helper's load/save
       * callbacks into the reflected type descriptor.
       */
      void Init() override;

    public:
      scfa::RType::load_func_t mLoadCallback;
      scfa::RType::save_func_t mSaveCallback;
    };

    PathQueueSerializerHelper gPathQueueSerializerHelper;

    PathQueueSerializerHelper::PathQueueSerializerHelper()
      : mLoadCallback(&PathQueueSerializerDeserialize)
      , mSaveCallback(&PathQueueSerializerSerialize)
    {}

    /**
     * Resolves `PathQueue` RTTI (via the cached `PathQueue::sType`, falling back to
     * `scfa::LookupRType(typeid(PathQueue))` on a cache miss) and binds this helper's load/save callbacks into the.
     */
    void PathQueueSerializerHelper::Init()
    {
      scfa::RType* type = moho::PathQueue::sType;
      if (type == nullptr) {
        type = scfa::LookupRType(typeid(moho::PathQueue));
        moho::PathQueue::sType = type;
      }

      SCFA_ASSERT(type->serLoadFunc_ == nullptr);
      type->serLoadFunc_ = mLoadCallback;
      SCFA_ASSERT(type->serSaveFunc_ == nullptr);
      type->serSaveFunc_ = mSaveCallback;
    }

    /**
     * `delete` of a reflected `PathQueue`, its destructor inlined.
     */
    void DeletePathQueueRefCallback(
      void* const objectStorage
    )
    {
      delete static_cast<PathQueue*>(objectStorage);
    }

    /**
     * Destroys a `PathQueue` in place: its `Impl` is deleted and the pointer
     * left as it was.
     */
    void DestructPathQueueRefCallback(
      void* const objectStorage
    )
    {
      static_cast<PathQueue*>(objectStorage)->~PathQueue();
    }

    /**
     * `new PathQueue` - empty, no `Impl` - as a reflected reference.
     */
    [[nodiscard]] scfa::RRef NewPathQueueRefCallback()
    {
      scfa::RRef objectRef{};
      objectRef = scfa::MakeRRef<moho::PathQueue>(new PathQueue());
      return objectRef;
    }

    /**
     * Constructs an empty `PathQueue` in caller storage, as a reflected
     * reference.
     */
    [[nodiscard]] scfa::RRef ConstructPathQueueRefCallback(
      void* const objectStorage
    )
    {
      scfa::RRef objectRef{};
      objectRef = scfa::MakeRRef<moho::PathQueue>(::new (objectStorage) PathQueue());
      return objectRef;
    }

    /**
     * `delete` of a reflected `PathQueue::Impl`.
     */
    void DeletePathQueueImplRefCallback(
      void* const objectStorage
    )
    {
      delete static_cast<PathQueue::Impl*>(objectStorage);
    }

    /**
     * Destroys a `PathQueue::Impl` in place, leaving its storage.
     */
    void DestructPathQueueImplRefCallback(
      void* const objectStorage
    )
    {
      static_cast<PathQueue::Impl*>(objectStorage)->~Impl();
    }

    /**
     * `new PathQueue::Impl` as a reflected reference.
     */
    [[nodiscard]] scfa::RRef NewPathQueueImplRefCallback()
    {
      return scfa::MakeRRef(new PathQueue::Impl());
    }

    /**
     * Constructs a `PathQueue::Impl` in caller storage, as a reflected
     * reference.
     */
    [[nodiscard]] scfa::RRef ConstructPathQueueImplRefCallback(
      void* const objectStorage
    )
    {
      return scfa::MakeRRef(::new (objectStorage) PathQueue::Impl());
    }

    /**
     * Binds `PathQueue` reflection lifecycle callbacks (`new/ctor/delete/dtr`)
     * into one destination `scfa::RType` lane.
     */
    [[nodiscard]] scfa::RType* BindPathQueueTypeInfoLifecycleCallbacks(
      scfa::RType* const typeInfo
    ) noexcept
    {
      return scfa::BindRTypeLifecycleCallbacks(
        typeInfo,
        &NewPathQueueRefCallback,
        &ConstructPathQueueRefCallback,
        &DeletePathQueueRefCallback,
        &DestructPathQueueRefCallback
      );
    }

    /**
     * Binds `PathQueue::Impl` reflection lifecycle callbacks
     * (`new/ctor/delete/dtr`) into one destination `scfa::RType` lane.
     */
    [[nodiscard]] scfa::RType* BindPathQueueImplTypeInfoLifecycleCallbacks(
      scfa::RType* const typeInfo
    ) noexcept
    {
      return scfa::BindRTypeLifecycleCallbacks(
        typeInfo,
        &NewPathQueueImplRefCallback,
        &ConstructPathQueueImplRefCallback,
        &DeletePathQueueImplRefCallback,
        &DestructPathQueueImplRefCallback
      );
    }

    /**
     * Reflection load callback: `PathQueue::Impl::MemberDeserialize`.
     */
    void PathQueueImplSerializerDeserialize(
      scfa::ReadArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const
    )
    {
      static_cast<PathQueue::Impl*>(objectPtr)->MemberDeserialize(archive);
    }

    /**
     * Reflection save callback: `PathQueue::Impl::MemberSerialize`.
     */
    void PathQueueImplSerializerSerialize(
      scfa::WriteArchive* const archive,
      void* const objectPtr,
      const int,
      scfa::RRef* const
    )
    {
      static_cast<const PathQueue::Impl*>(objectPtr)->MemberSerialize(archive);
    }

    /**
     * A `scfa::SerHelperBase`, like every sibling serializer in this codebase.
     * Taking the address of both callbacks in the constructor below keeps them
     * linked in.
     */
    class PathQueueImplSerializerHelper : public scfa::SerHelperBase
    {
    public:
      /**
       * Default-constructs the `scfa::SerHelperBase` base (self-links `this` and splices it into the process-global
       * `sNewHelpers` pending list).
       */
      PathQueueImplSerializerHelper();

      /**
       * Unlinks this helper node from the serializer-helper list (the `TDatListItem` base destructor). The compiler
       * registers it with `atexit` from the global's dynamic initializer.
       */
      ~PathQueueImplSerializerHelper() = default;

      /**
       * Resolves `PathQueue::Impl` RTTI and installs this helper's load/save
       * callbacks into the reflected type descriptor.
       */
      void Init() override;

    public:
      scfa::RType::load_func_t mLoadCallback;
      scfa::RType::save_func_t mSaveCallback;
    };

    PathQueueImplSerializerHelper gPathQueueImplSerializerHelper;

    PathQueueImplSerializerHelper::PathQueueImplSerializerHelper()
      : mLoadCallback(&PathQueueImplSerializerDeserialize)
      , mSaveCallback(&PathQueueImplSerializerSerialize)
    {}

    /**
     * Resolves reflected type metadata for `PathQueue::Impl` (via a cached `sType` singleton, lazy
     * `scfa::LookupRType(typeid(PathQueue::Impl))`) and installs this helper's load/save callbacks into it.
     */
    void PathQueueImplSerializerHelper::Init()
    {
      static scfa::RType* type = nullptr;
      if (type == nullptr) {
        type = scfa::LookupRType(typeid(PathQueue::Impl));
      }

      if (type->serLoadFunc_ != nullptr) {
        scfa::HandleAssertFailure("invariant broken: !type->mSerLoadFunc", 84, kSerializationHeaderPath);
      }

      const bool saveWasNull = type->serSaveFunc_ == nullptr;
      type->serLoadFunc_ = mLoadCallback;

      if (!saveWasNull) {
        scfa::HandleAssertFailure("invariant broken: !type->mSerSaveFunc", 87, kSerializationHeaderPath);
      }

      type->serSaveFunc_ = mSaveCallback;
    }

    class PathQueueTypeInfo final : public scfa::RType
    {
    public:
      [[nodiscard]] const char* GetName() const override
      {
        return "PathQueue";
      }

      void Init() override
      {
        size_ = sizeof(PathQueue);
        (void)BindPathQueueTypeInfoLifecycleCallbacks(this);
        scfa::RType::Init();
        Finish();
      }
    };

    class PathQueueImplTypeInfo final : public scfa::RType
    {
    public:
      [[nodiscard]] const char* GetName() const override
      {
        return "PathQueueImpl";
      }

      void Init() override
      {
        size_ = sizeof(PathQueue::Impl);
        (void)BindPathQueueImplTypeInfoLifecycleCallbacks(this);
        scfa::RType::Init();
        Finish();
      }
    };
  } // namespace

  /**
   * The inverse of `MemberSerialize`: 1) the tracked `PathTables*` owner; 2) the pending travelers
   * (`mPendingTravelers`) as a `scfa::DList<moho::IPathTraveler,void>`.
   */
  void PathQueue::Impl::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    scfa::RRef ownerRef{};
    archive->ReadPointer(&mOwner, &ownerRef);

    static scfa::RType* dlistType = nullptr;
    if (dlistType == nullptr) {
      dlistType = scfa::LookupRType(typeid(scfa::DList<IPathTraveler, void>));
    }

    scfa::RRef pendingOwner{};
    archive->Read(dlistType, &mPendingTravelers, pendingOwner);

    if (dlistType == nullptr) {
      dlistType = scfa::LookupRType(typeid(scfa::DList<IPathTraveler, void>));
    }

    scfa::RRef travelerOwner{};
    archive->Read(dlistType, &mBase.mTraveler, travelerOwner);

    if (moho::gSimExactArchive.load(std::memory_order_relaxed)) {
      mBase.LoadExact(archive, *mOwner);
      return;
    }

    // The in-flight traveler goes back to the front of the pending list, so the
    // query restarts first.
    mPendingTravelers.splice_front(mBase.mTraveler);
  }

  /**
   * Saves the owning `PathTables*` as an unowned tracked pointer, then the pending travelers and the in-flight
   * traveler (`mBase.mTraveler`) as `scfa::DList<moho::IPathTraveler,void>` values.
   */
  void PathQueue::Impl::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    scfa::RRef ownerRef{};
    archive->WritePointer<moho::PathTables>(mOwner, scfa::TrackedPointerState::Unowned, ownerRef);

    static scfa::RType* dlistType = nullptr;
    if (dlistType == nullptr) {
      dlistType = scfa::LookupRType(typeid(scfa::DList<IPathTraveler, void>));
    }

    scfa::RRef pendingOwner{};
    archive->Write(dlistType, &mPendingTravelers, pendingOwner);

    if (dlistType == nullptr) {
      dlistType = scfa::LookupRType(typeid(scfa::DList<IPathTraveler, void>));
    }

    scfa::RRef travelerOwner{};
    archive->Write(dlistType, &mBase.mTraveler, travelerOwner);

    if (moho::gSimExactArchive.load(std::memory_order_relaxed)) {
      const_cast<ImplBase&>(mBase).SaveExact(archive, *mOwner);
    }
  }

  void PathQueue::ImplBase::SaveExact(
    scfa::WriteArchive* const archive,
    const PathTables& owner
  )
  {
    archive->WriteInt(owner.FootprintOfClusterMap(mClusterMap));
    archive->WriteShort(mClosestCell.x);
    archive->WriteShort(mClosestCell.z);
    archive->WriteFloat(mClosestDistance);
    archive->WriteInt(mBudget);
    archive->WriteInt(mExpandCount);
    archive->WriteInt(mPathCap);

    // Nothing is in flight between queries, and BeginQuery starts the next one clean.
    const bool inFlight = !mTraveler.empty();
    archive->WriteBool(inFlight);
    if (!inFlight) {
      return;
    }

    std::uint32_t nodeCount = 0;
    mNodes.ForEach([&nodeCount](const node_type&) {
      ++nodeCount;
    });
    archive->WriteUInt(nodeCount);
    mNodes.ForEach([archive](const node_type& node) {
      archive->WriteShort(node.mCell.x);
      archive->WriteShort(node.mCell.z);
      archive->WriteInt(std::to_underlying(node.mState));
      archive->WriteBool(node.mParent != nullptr);
      if (node.mParent != nullptr) {
        archive->WriteShort(node.mParent->mCell.x);
        archive->WriteShort(node.mParent->mCell.z);
      }
      archive->WriteFloat(node.mCost);
      archive->WriteFloat(node.mEstimate);
      archive->WriteInt(node.mHandle);
    });

    const auto& entries = mOpen.Entries();
    archive->WriteUInt(static_cast<std::uint32_t>(entries.size()));
    for (const auto& entry : entries) {
      archive->WriteFloat(entry.mPriority);
      archive->WriteShort(entry.mNode->mCell.x);
      archive->WriteShort(entry.mNode->mCell.z);
      archive->WriteInt(entry.mHandle);
    }

    const auto& indexByHandle = mOpen.IndexByHandle();
    archive->WriteUInt(static_cast<std::uint32_t>(indexByHandle.size()));
    for (const std::int32_t index : indexByHandle) {
      archive->WriteInt(index);
    }
    archive->WriteInt(mOpen.FreeHandle());
  }

  void PathQueue::ImplBase::LoadExact(
    scfa::ReadArchive* const archive,
    const PathTables& owner
  )
  {
    std::int32_t footprint = -1;
    archive->ReadInt(&footprint);
    if (footprint >= owner.FootprintCount()) {
      throw scfa::SerializationError("Keyframe: a path search names a footprint that isn't there");
    }
    mClusterMap = footprint >= 0 ? owner.ClusterMapForFootprint(footprint) : nullptr;
    archive->ReadShort(&mClosestCell.x);
    archive->ReadShort(&mClosestCell.z);
    archive->ReadFloat(&mClosestDistance);
    archive->ReadInt(&mBudget);
    archive->ReadInt(&mExpandCount);
    archive->ReadInt(&mPathCap);
    mCapTryAt = 0;

    bool inFlight = false;
    archive->ReadBool(&inFlight);
    if (!inFlight) {
      return;
    }

    struct SParentLink
    {
      node_type* mNode;
      SOCellPos mParent;
    };
    std::vector<SParentLink> parents;

    std::uint32_t nodeCount = 0;
    archive->ReadCount(&nodeCount);
    for (std::uint32_t index = 0; index < nodeCount; ++index) {
      SOCellPos cell{};
      archive->ReadShort(&cell.x);
      archive->ReadShort(&cell.z);

      node_type& node = FindOrCreateNode(cell);
      std::int32_t state = 0;
      archive->ReadInt(&state);
      node.mState = static_cast<scfa::AStarNodeState>(state);

      bool hasParent = false;
      archive->ReadBool(&hasParent);
      if (hasParent) {
        SParentLink link{&node, SOCellPos{}};
        archive->ReadShort(&link.mParent.x);
        archive->ReadShort(&link.mParent.z);
        parents.push_back(link);
      }
      archive->ReadFloat(&node.mCost);
      archive->ReadFloat(&node.mEstimate);
      archive->ReadInt(&node.mHandle);
    }
    for (const SParentLink& link : parents) {
      link.mNode->mParent = &FindOrCreateNode(link.mParent);
    }

    std::uint32_t entryCount = 0;
    archive->ReadCount(&entryCount);
    for (std::uint32_t index = 0; index < entryCount; ++index) {
      heap_type::Entry entry{};
      archive->ReadFloat(&entry.mPriority);
      SOCellPos cell{};
      archive->ReadShort(&cell.x);
      archive->ReadShort(&cell.z);
      entry.mNode = &FindOrCreateNode(cell);
      archive->ReadInt(&entry.mHandle);
      mOpen.AppendRestored(entry);
    }

    std::uint32_t indexCount = 0;
    archive->ReadCount(&indexCount);
    for (std::uint32_t index = 0; index < indexCount; ++index) {
      std::int32_t value = 0;
      archive->ReadInt(&value);
      mOpen.AppendRestoredIndex(value);
    }
    std::int32_t freeHandle = -1;
    archive->ReadInt(&freeHandle);
    mOpen.SetFreeHandle(freeHandle);
    bool sound = mOpen.HasSoundHandles();
    mNodes.ForEach([this, &sound](const node_type& node) {
      sound = sound && (node.mState != scfa::AStarNodeState::Open || mOpen.IsLiveHandle(node.mHandle));
    });
    if (!sound) {
      throw scfa::SerializationError("Keyframe: a path search's open cells don't match its queue");
    }
  }

  /**
   * Constructs and preregisters the reflected type-info object for
   * `moho::PathQueue`.
   */
  [[nodiscard]] scfa::RType* RegisterPathQueueTypeInfo()
  {
    static PathQueueTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(PathQueue), &typeInfo);
    return &typeInfo;
  }

  /**
   * Constructs and preregisters the reflected type-info object for
   * `moho::PathQueue::Impl`.
   */
  [[nodiscard]] scfa::RType* RegisterPathQueueImplTypeInfo()
  {
    static PathQueueImplTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(PathQueue::Impl), &typeInfo);
    return &typeInfo;
  }

  namespace
  {
    struct PathQueueTypeInfoBootstrap
    {
      PathQueueTypeInfoBootstrap()
      {
        (void)RegisterPathQueueTypeInfo();
        (void)RegisterPathQueueImplTypeInfo();
      }
    };

    [[maybe_unused]] PathQueueTypeInfoBootstrap gPathQueueTypeInfoBootstrap;
  } // namespace

  struct OccupySourceBinding final : public scfa::HaStar::IOccupationSource
  {
    COGrid* mGrid;
    SNamedFootprint* mFootprint;

    /**
     * Initializes one path occupation-source binding with null grid and
     * null footprint owners.
     */
    OccupySourceBinding();

    /**
     * Initializes one path occupation-source binding with explicit grid and
     * footprint owners.
     */
    OccupySourceBinding(COGrid* grid, SNamedFootprint* footprint);

    /**
     * Copy-constructs one path occupation-source binding owner pair.
     */
    OccupySourceBinding(const OccupySourceBinding& other);
    OccupySourceBinding& operator=(const OccupySourceBinding&) = default;

    /**
     * Builds one 9-lane HaStar occupation mask neighborhood for the supplied
     * world cell using footprint occupancy filtering.
     */
    void GetOccupationData(int worldX, int worldY, scfa::HaStar::OccupationData& outData) override;
  };

  /**
   * `moho::PathTables::Impl`: one occupancy source and one cluster map per
   * footprint, every map sharing one cluster cache.
   */
  struct PathTables::Impl
  {
    /**
     * Empty source and map vectors, then a fresh cluster cache.
     */
    Impl();

    /**
     * Releases the cluster cache, then the map and source vectors' storage.
     */
    ~Impl();

    std::int32_t mWidth;
    std::int32_t mHeight;
    fa::vector<OccupySourceBinding> mSources;
    fa::vector<ClusterMap*> mMaps;
    scfa::HaStar::ClusterCache mClusterCache;
  };
} // namespace moho

namespace
{
  bool gGenPathWarmupPending = true;

  [[nodiscard]] bool IsGenPathEnabled()
  {
    const char* const commandLine = ::GetCommandLineA();
    return commandLine && std::strstr(commandLine, "/genpath");
  }
} // namespace

namespace moho
{
  /**
   * Null owner, empty pending list (self-linked), then the
   * `ImplBase`.
   */
  PathQueue::Impl::Impl()
    : mOwner(nullptr)
  {}

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_PathReplay): a queue's search state goes away; what was recorded of its
   * search in flight too.
   */
  void PATH_ReplayForgetQueue(const void* impl);
#endif

  /**
   * Allocates the `Impl`, then records the `PathTables` it searches.
   */
  PathQueue::PathQueue(
    PathTables* const owner
  )
    : mImpl(new Impl())
  {
    mImpl->mOwner = owner;
  }

  PathQueue::~PathQueue()
  {
#if SCFA_ARCH_64BIT
    PATH_ReplayForgetQueue(mImpl.get()); // Added in our engine implementation (sim_PathReplay)
#endif
    FLOW_ReleaseCache(this);
    // The first queue to go (its army's, as the session ends) reports every queue's totals; the rest have none.
    FLOW_LogStats("session end");
  }

  /**
   * Reads the owned `Impl` and installs it; the `Impl` it replaces is deleted
   * after the store, which is `scoped_ptr::reset`.
   */
  void PathQueue::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    Impl* loaded = nullptr;
    const scfa::RRef owner{};
    (void)archive->ReadPointerOwned(&loaded, &owner);
#if SCFA_ARCH_64BIT
    PATH_ReplayForgetQueue(mImpl.get()); // Added in our engine implementation (sim_PathReplay)
#endif
    mImpl.reset(loaded);
    // Added in our engine implementation (flow-field pathing): the fields belonged to
    // the queue as it was.
    FLOW_ReleaseCache(this);
  }

  /**
   * Writes the `Impl` as an owned tracked pointer. Inlined into `PathQueueSerializer::Serialize`, which builds the
   * reference through `scfa::MakeRRef<Impl>`.
   */
  void PathQueue::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef owner{};
    archive->WritePointer(mImpl.get(), scfa::TrackedPointerState::Owned, owner);
  }

  /**
   * Starts a query for `traveler`: clears the previous search, picks the
   * cluster map matching the traveler's footprint, moves the traveler out of
   * the pending ring into the active slot, and seeds the search at its anchor
   * cell.
   */
  namespace
  {
    /**
     * Added in our engine implementation, flow-field pathing: the near-goal search cap, 200 + 32 *
     * distance^2 expansions.
     */
    constexpr std::int32_t kNearGoalCapBase = 200;
    constexpr std::int32_t kNearGoalCapPerCellSq = 32;

    /**
     * sim_PathCapEarly: a search of fewer expansions isn't looked at.
     */
    constexpr std::int32_t kFirstCapTry = 64;
  } // namespace

  void PathQueue::ImplBase::BeginQuery(
    IPathTraveler& traveler,
    PathTables& owner
  )
  {
    BeginQueryState(traveler, owner, true);
  }

  void PathQueue::ImplBase::BeginQueryAhead(
    IPathTraveler& traveler,
    PathTables& owner
  )
  {
    BeginQueryState(traveler, owner, false);
  }

  void PathQueue::ImplBase::BeginQueryState(
    IPathTraveler& traveler,
    PathTables& owner,
    const bool linkTraveler
  )
  {
    // "mTraveler.empty()", PathQueue.cpp:148
    assert(!linkTraveler || mTraveler.empty());

    const SFootprint* const footprint = traveler.GetFootprint();

    mExpandCount = 0;
    mPathCap = traveler.GetPathcap();
    mCapTryAt = kFirstCapTry;

    HPathCell anchor{};
    traveler.GetAnchorCell(&anchor);
    mClosestCell.x = static_cast<std::int16_t>(anchor.x);
    mClosestCell.z = static_cast<std::int16_t>(anchor.z);

    // Added in our engine implementation, flow-field pathing: a search for a goal a few cells away whose every cell
    // another unit stands on gets a cap that grows with the distance. In a crowd the goal cell next to a unit is often
    // taken, and the search then floods the army's whole cap (2000 expansions) to learn it. A free goal keeps the full
    // cap: it may be near in a straight line and far by path (across a cliff or a wall).
    if (SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing) && !tShadowSearch) {
      const auto* const finder = dynamic_cast<const CAiPathFinder*>(&traveler);
      const scfa::Rect2i goalRect = finder != nullptr
        ? scfa::Rect2i{finder->mGoal.minX, finder->mGoal.minZ, finder->mGoal.maxX, finder->mGoal.maxZ}
        : scfa::Rect2i{};
      const auto goalTaken = [finder, &goalRect]() {
        constexpr int kMaxGoalCells = 16;
        if ((goalRect.x1 - goalRect.x0) * (goalRect.z1 - goalRect.z0) > kMaxGoalCells) {
          return false;
        }
        bool anyGoalCell = false;
        for (int z = goalRect.z0; z < goalRect.z1; ++z) {
          for (int x = goalRect.x0; x < goalRect.x1; ++x) {
            const SOCellPos cell{static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
            if (!finder->SearchIsGoalCell(cell)) {
              continue;
            }
            anyGoalCell = true;
            if (finder->CanTraverseCell(cell)) {
              return false;
            }
          }
        }
        return anyGoalCell;
      };
      if (finder != nullptr && goalTaken()) {
        const scfa::Rect2i goal = goalRect;
        const int dx = std::max({goal.x0 - anchor.x, anchor.x - (goal.x1 - 1), 0});
        const int dz = std::max({goal.z0 - anchor.z, anchor.z - (goal.z1 - 1), 0});
        const int distance = std::min(std::max(dx, dz), 64);
        mPathCap = std::min(mPathCap, kNearGoalCapBase + kNearGoalCapPerCellSq * distance * distance);
      }
    }
    mClosestDistance = std::numeric_limits<float>::max();

    // The traveller hands back its named footprint, which only exists on
    // SNamedFootprint. The declared return type is the base, so the concrete
    // type has to be here.
    const auto* const namedFootprint = static_cast<const SNamedFootprint*>(footprint);
    mClusterMap = owner.ClusterMapForFootprint(namedFootprint->mIndex);

    ResetSearch();
    mResultCells.clear();

    // Move the traveler from the pending list to the in-flight one.
    if (linkTraveler) {
      mTraveler.push_back(&traveler);
    }

    AddStartNode(mClosestCell, *this);
  }

  /**
   * Ends the current query: materialises the path to the best cell reached, detaches the traveler, and notifies it of
   * the outcome.
   */
  void PathQueue::ImplBase::FinishQuery(
    const bool reachedGoal,
    const CFlowField* const joinedField
  )
  {
    IPathTraveler* const traveler = CurrentTraveler();

    mResultCells.clear();
    (void)BuildPath(mClosestCell, mResultCells);
    if (joinedField != nullptr) {
      joinedField->AppendPathFrom(mClosestCell, mResultCells);
    }
#if SCFA_ARCH_64BIT
    if (tReplayCellsOut != nullptr) { // sim_PathReplay: the cells this search hands over, before the traveler sees them
      tReplayCellsOut->assign(mResultCells.begin(), mResultCells.end());
    }
#endif

    // The traveler's own node leaves the in-flight list.
    if (traveler == nullptr) {
      return;
    }
    traveler->ListUnlink();

    // The traveler reads the cells through an `SNavPath`, without owning them.
    SNavPath path{};
    path.start = mResultCells.begin();
    path.finish = mResultCells.end();
    path.capacity = mResultCells.begin() + mResultCells.capacity();
    if (reachedGoal) {
      traveler->OnPathAccepted(path);
    } else {
      traveler->OnPathRejected(path);
    }
  }

  void PathQueue::ImplBase::FinishQueryWithCells(
    const bool reachedGoal,
    const std::vector<SOCellPos>& cells
  )
  {
    IPathTraveler* const traveler = CurrentTraveler();

    // BuildPath's result: cleared, then resized and written, as FinishQuery leaves it.
    mResultCells.clear();
    mResultCells.resize(cells.size(), SOCellPos());
    for (std::size_t index = 0; index < cells.size(); ++index) {
      mResultCells[index] = cells[index];
    }

    if (traveler == nullptr) {
      return;
    }
    traveler->ListUnlink();

    SNavPath path{};
    path.start = mResultCells.begin();
    path.finish = mResultCells.end();
    path.capacity = mResultCells.begin() + mResultCells.capacity();
    if (reachedGoal) {
      traveler->OnPathAccepted(path);
    } else {
      traveler->OnPathRejected(path);
    }
  }

  scfa::HaStar::ClusterMap* PathTables::ClusterMapForFootprint(
    const std::int32_t footprintIndex
  ) const
  {
    return mImpl->mMaps[footprintIndex];
  }

  std::int32_t PathTables::FootprintCount() const
  {
    return static_cast<std::int32_t>(mImpl->mMaps.size());
  }

  std::int32_t PathTables::FootprintOfClusterMap(
    const scfa::HaStar::ClusterMap* const map
  ) const
  {
    for (std::size_t index = 0; index < mImpl->mMaps.size(); ++index) {
      if (mImpl->mMaps[index] == map) {
        return static_cast<std::int32_t>(index);
      }
    }
    return -1;
  }

  void PathTables::SaveExact(
    scfa::WriteArchive* const archive
  ) const
  {
    for (const ClusterMap* const map : mImpl->mMaps) {
      if (map != nullptr) {
        map->SaveExact(archive);
      }
    }
  }

  void PathTables::LoadExact(
    scfa::ReadArchive* const archive
  )
  {
    std::unordered_map<std::string, scfa::HaStar::Cluster> shared;
    for (ClusterMap* const map : mImpl->mMaps) {
      if (map != nullptr) {
        map->LoadExact(archive, shared);
      }
    }
  }

  /**
   * Drains the traveller queue while budget remains.
   *
   * Each turn of the loop either continues the query already in flight or, if
   * none is, promotes the next traveller off the pending ring. `WorkOnce` then
   * runs until it either finishes the query or reports the budget spent - the
   * one outcome that leaves the query in flight, to be resumed on a later tick.
   * That is what makes pathfinding here incremental across frames rather than a
   * single blocking search.
   */
  namespace
  {
    /**
     * Added in our engine implementation (flow-field pathing): picks the field of the query that just began. A goal
     * that already has one uses it.
     */
    void BeginFlowQuery(
      CFlowFieldCache& cache,
      IPathTraveler& traveler,
      const scfa::DList<IPathTraveler>& pending,
      const PathTables& owner
    )
    {
      cache.mActive = nullptr;
      const EFlowFieldMode mode = FLOW_Mode();
      if (mode == EFlowFieldMode::None) {
        return;
      }
      // Only what this mode shares on stays in the key.
      const auto keyFor = [mode, &owner](const IPathTraveler& who, SFlowFieldKey& out) {
        if (!who.GetFlowFieldKey(out)) {
          return false;
        }
        out.mode = static_cast<std::uint8_t>(mode);
        if (mode == EFlowFieldMode::Block) {
          out.goalOuter = {};
          out.goalInner = {};
        } else {
          out.block = {};
        }
        out.map = owner.ClusterMapForFootprint(out.footprintIndex);
        if (out.map != nullptr) {
          out.mapWidth = out.map->mWidth;
          out.mapHeight = out.map->mHeight;
        }
        return true;
      };
      SFlowFieldKey key{};
      if (!keyFor(traveler, key)) {
        return;
      }
      if (key.map == nullptr) {
        return;
      }
      CFlowField* field = cache.Acquire(key, false);
      if (field == nullptr) {
        // The window reaches the farthest start of the travelers that share the goal, a few cells past it.
        const auto distanceToGoal = [&key](const IPathTraveler& who) {
          HPathCell anchor{};
          who.GetAnchorCell(&anchor);
          const int dx = std::max({key.goalOuter.x0 - anchor.x, anchor.x - (key.goalOuter.x1 - 1), 0});
          const int dz = std::max({key.goalOuter.z0 - anchor.z, anchor.z - (key.goalOuter.z1 - 1), 0});
          return std::max(dx, dz);
        };
        constexpr int kScanLimit = 16; // a crowd queues together: 16 waiting units find a group of 3
        constexpr int kWindowSlack = 6;
        // Only travelers starting within the largest window count: the field is for a crowd near its goal.
        const int own = distanceToGoal(traveler);
        int sharing = own <= CFlowField::kWindowMargin ? 1 : 0;
        int farthest = sharing != 0 ? own : 0;
        int scanned = 0;
        for (const IPathTraveler* const other : pending) {
          if (++scanned > kScanLimit) {
            break;
          }
          SFlowFieldKey otherKey{};
          if (!keyFor(*other, otherKey)) {
            continue;
          }
          if (otherKey == key) {
            const int distance = distanceToGoal(*other);
            if (distance <= CFlowField::kWindowMargin) {
              ++sharing;
              farthest = std::max(farthest, distance);
            }
          }
        }
        if (sharing >= CFlowFieldCache::MinGroup()) {
          field = cache.Acquire(key, true, farthest + kWindowSlack);
        }
      }
      cache.mActive = field;
    }

    /**
     * Added in our engine implementation, for measuring (`path_ShadowAStar`): answers the request `base` just finished
     * once more with the original search, in a scratch search with an unlimited budget, and hands the traveler back.
     */
    std::uint64_t RunShadowSearch(
      PathQueue::ImplBase& base,
      PathTables& owner,
      SPathQueueStats& stats
    )
    {
      IPathTraveler* const traveler = base.CurrentTraveler();
      if (traveler == nullptr) {
        return 0;
      }
      const auto started = std::chrono::steady_clock::now();
      tShadowSearch = true;
      {
        PathQueue::ImplBase scratch;
        scratch.BeginQuery(*traveler, owner);
        scratch.mBudget = 1 << 30;
        {
          const TraversePassScope traversePass(scratch.CurrentTraveler());
          (void)scratch.WorkOnce(scratch);
        }
        stats.shadowExpansions += static_cast<std::uint64_t>(scratch.mExpandCount);
        ++stats.shadowPaths;
        base.mTraveler.push_back(traveler); // back to the real query, which delivers its own answer
      }
      tShadowSearch = false;
      return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - started).count()
      );
    }

    /**
     * path_ShadowAStar: the in-flight requests whose shadow ran before their own search (looked up only).
     */
    std::unordered_set<const IPathTraveler*>& ShadowedFirst()
    {
      static std::unordered_set<const IPathTraveler*> travelers;
      return travelers;
    }

    /**
     * Brackets one A* pass with the field it may join.
     */
    class FlowPassScope
    {
    public:
      explicit FlowPassScope(
        CFlowField* const field
      ) noexcept
      {
        tFlowPassField = field;
        tFlowPassJoined = false;
      }

      ~FlowPassScope()
      {
        tFlowPassField = nullptr;
        tFlowPassJoined = false;
      }

      FlowPassScope(const FlowPassScope&) = delete;
      FlowPassScope& operator=(const FlowPassScope&) = delete;
    };
  } // namespace

#if SCFA_ARCH_64BIT
  bool sim_PathReplay = true;
  TConVar<bool> gTConVar_sim_PathReplay(
    "sim_PathReplay",
    "64-bit: an army's path search that repeats a recorded one (same finder inputs, every cluster it read unchanged, "
    "every traversability answer the same when asked again now, and the budget left covers it) hands over the "
    "recorded path instead of searching again: same paths, same budget, same tick.",
    &sim_PathReplay
  );

  bool sim_PathReplayCheck = false;
  TConVar<bool> gTConVar_sim_PathReplayCheck(
    "sim_PathReplayCheck",
    "With sim_PathReplay: a search that would be handed over runs anyway and is compared with the recording "
    "(PATHREPLAY mismatch lines).",
    &sim_PathReplayCheck
  );

  bool sim_PathReplayStats = false;
  TConVar<bool> gTConVar_sim_PathReplayStats(
    "sim_PathReplayStats",
    "With sim_PathReplay: a PATHREPLAY line with the counts every 1024 finished searches.",
    &sim_PathReplayStats
  );

  /**
   * Added in our engine implementation (`sim_PathReplay`, 64-bit): path searches of the armies' queues that repeat an
   * earlier one hand over its recorded result.
   *
   * Units ask for the same path again and again (a navigator re-plans to a goal it can't reach, a unit stuck behind
   * others asks every few ticks, the units of a group start from the same cell): on the 12-player 26885749 and the AI
   * 26943656 replays, searches that repeat an earlier one with the same outcome carry 41 % and 53 % of all A*
   * expansions.
   *
   * A search reads (1) its `CAiPathFinder`'s inputs (goal, anchor, search type, rect history, bounds flags,
   * footprints, path cap, playable rect), (2) the cluster data of the clusters its coarse levels visit, and (3) the
   * traveler's answer for each cell it asks about (`CanTraverseCell`: terrain occupancy and unit blocking, specific to
   * the unit). Nothing else: the heuristic, the goal test and the edge filters are functions of (1). So two searches
   * with equal reads take the same steps and end with the same expansions, closest cell, distance and path.
   *
   * Recording: every search of a queue (one or several passes) keeps its inputs, the clusters it read and every
   * answer it was given; when it ends, the record keeps them with its result. A search that ran out of budget in a
   * pass expanded its top node twice (once in each pass), so its single-pass count is the total less the number of
   * passes it was cut in; one that hit its path cap after being cut is not kept (the cut counts reached the cap
   * early). A record is only kept while the finder's inputs stayed the same through all its passes.
   *
   * Handing over, where `Work` would begin the front traveler's search with nothing in flight: the finder's inputs
   * equal a record's, the record's map epoch is current, every cluster it read is clean and was not covered by a dirty
   * rect since the record's search began (`ClusterDirtyStamps`), every answer it was given is the answer the traveler
   * gives when asked again now, and the budget left is larger than its expansions, so the search on its turn would
   * end in this pass (each expansion charges one, and a clean cluster charges nothing). Then `Work` does what it does
   * around a search that ends: the query begins (same links, resets and start node), the budget and counters end as
   * the search would leave them, and the recorded cells go to the traveler through the same call. Anything else runs
   * the search. The answers asked again change nothing (`CanTraverseCell` only reads).
   *
   * Records are a cache: never saved; a refused or missing record only means the search runs.
   */
  namespace
  {
    constexpr std::size_t kReplayMaxRects = 4;
    constexpr std::size_t kReplaySlots = 4096;
    /**
     * The records' read lists and paths together stay under this many bytes (oldest records go first).
     */
    constexpr std::size_t kReplayMaxBytes = std::size_t{8} << 20;

    /**
     * Everything a search reads from its finder besides the traversability answers (see above), compared as bytes.
     */
    struct SReplayInputs
    {
      const void* mClusterMap;
      const void* mFootprint;
      const void* mAltFootprint;
      const void* mTravelerFootprint;
      const void* mGrid;
      const void* mSim;
      SNavGoal mGoal;
      HPathCell mAnchor;
      HPathCell mTravelerAnchor;
      scfa::Rect2i mPlayable;
      scfa::Rect2i mRects[kReplayMaxRects];
      std::int32_t mSearchType;
      std::int32_t mPathLayerSelector;
      std::int32_t mPathCap;
      std::int32_t mLayer;
      std::uint32_t mMaxFootprintSpan;
      std::uint32_t mRectCount;
      std::uint8_t mGoalBoundaryFits;
      std::uint8_t mUseGoalBoundaryProbe;
      std::uint8_t mHasOccupancyMask;
      std::uint8_t mUseWholeMap;
      std::uint8_t mInsidePlayableRect;
      std::uint8_t mFastSearch;
      std::uint8_t mTraverseCache;
      std::uint8_t mPad;
    };
    static_assert(std::is_trivially_copyable_v<SReplayInputs>);

    /**
     * Fills `out` (zeroed first, so equal inputs are equal bytes); false when the search can't be recorded.
     */
    [[nodiscard]] bool CaptureReplayInputs(
      const CAiPathFinder& finder,
      PathTables& owner,
      SReplayInputs& out
    )
    {
      std::memset(&out, 0, sizeof(out));
      const SFootprint* const footprint = finder.GetFootprint();
      if (footprint == nullptr || finder.mUnit == nullptr) {
        return false;
      }
      std::size_t rects = 0;
      for (const scfa::Rect2i& rect : finder.mRecentSearchRects) {
        if (rects == kReplayMaxRects) {
          return false;
        }
        out.mRects[rects++] = rect;
      }
      out.mRectCount = static_cast<std::uint32_t>(rects);
      out.mClusterMap = owner.ClusterMapForFootprint(static_cast<const SNamedFootprint*>(footprint)->mIndex);
      out.mFootprint = finder.mFootprint;
      out.mAltFootprint = finder.mAltFootprint;
      out.mTravelerFootprint = footprint;
      out.mGrid = finder.mOGrid;
      out.mSim = finder.mSim;
      out.mGoal = finder.mGoal;
      std::memcpy(&out.mAnchor, &finder.mAnchorCell, sizeof(HPathCell));
      finder.GetAnchorCell(&out.mTravelerAnchor);
      if (finder.mSim != nullptr && finder.mSim->mMapData != nullptr) {
        out.mPlayable = finder.mSim->mMapData->mPlayableRect;
      }
      out.mSearchType = static_cast<std::int32_t>(finder.mSearchType);
      out.mPathLayerSelector = finder.mPathLayerSelector;
      out.mPathCap = finder.GetPathcap();
      out.mLayer = static_cast<std::int32_t>(finder.mUnit->mVarDat.mLayerMask);
      out.mMaxFootprintSpan = finder.mMaxFootprintSpan;
      out.mGoalBoundaryFits = finder.mGoalBoundaryFits;
      out.mUseGoalBoundaryProbe = finder.mUseGoalBoundaryProbe;
      out.mHasOccupancyMask = finder.mHasOccupancyMask;
      out.mUseWholeMap = finder.mUseWholeMap;
      out.mInsidePlayableRect = finder.mInsidePlayableRect;
      out.mFastSearch = scfa::gAStarFastSearch ? 1u : 0u;
      out.mTraverseCache = sim_PathTraverseCache ? 1u : 0u;
      return out.mClusterMap != nullptr;
    }

    [[nodiscard]] std::uint64_t HashReplayInputs(
      const SReplayInputs& inputs
    ) noexcept
    {
      std::uint64_t hash = 0xcbf29ce484222325ull;
      const auto* const bytes = reinterpret_cast<const std::uint8_t*>(&inputs);
      for (std::size_t i = 0; i < sizeof(inputs); ++i) {
        hash = (hash ^ bytes[i]) * 0x100000001b3ull;
      }
      return hash;
    }

    struct SReplayRecord
    {
      SReplayInputs mInputs{};
      std::uint64_t mHash = 0;
      std::uint32_t mEpoch = 0;
      std::uint32_t mStartSerial = 0;
      std::int32_t mExpansions = 0;
      SOCellPos mClosestCell{};
      float mClosestDistance = 0.0f;
      bool mReachedGoal = false;
      bool mUsed = false;
      bool mFromPass = false;               // reads of a pass run ahead are in it (counts)
      std::vector<std::uint64_t> mProbes;   // sorted by cell, one per cell
      std::vector<std::uint32_t> mClusters; // sorted, unique
      std::vector<SOCellPos> mCells;        // BuildPath's result
      // The data of each read cluster, held (one handle each, in mClusters' order) so it can't be freed: a cluster
      // dirtied since and rebuilt to the very same data (the cluster cache hands out the one it holds) still verifies.
      // Empty when a cluster was dirtied while the search ran.
      std::vector<scfa::HaStar::Cluster> mHeld;
    };

    /**
     * The search in flight on one queue, while it is recorded.
     */
    struct SReplayRecorder
    {
      bool mActive = false;
      bool mValid = false;
      bool mFound = false; // a record with these inputs was there when the search began (stats)
      bool mFromPass = false;
      const CAiPathFinder* mFinder = nullptr;
      SReplayInputs mInputs{};
      std::uint32_t mEpoch = 0;
      std::uint32_t mStartSerial = 0;
      std::int32_t mCuts = 0; // passes it ran out of budget in
      std::vector<std::uint64_t> mProbes;
      std::vector<std::uint32_t> mClusters;
      /**
       * sim_PathReplayCheck: the record this search would have been handed, to compare when it ends.
       */
      bool mExpect = false;
      SReplayRecord mExpected;
    };

    struct SReplayStats
    {
      std::uint64_t mFinished = 0;
      std::uint64_t mFinishedExpansions = 0;
      std::uint64_t mRecorded = 0;
      std::uint64_t mNotRecorded = 0;
      std::uint64_t mLookups = 0;
      std::uint64_t mHits = 0;
      std::uint64_t mTaken = 0;
      std::uint64_t mTakenExpansions = 0;
      std::uint64_t mRefusedEpoch = 0;
      std::uint64_t mRefusedCluster = 0;
      std::uint64_t mRefusedProbe = 0;
      std::uint64_t mRefusedBudget = 0;
      std::uint64_t mRefusedBudgetExp = 0;
      std::uint64_t mRefusedClusterExp = 0;
      std::uint64_t mRefusedProbeExp = 0;
      std::uint64_t mNoRecordExp = 0;
      std::uint64_t mNotRecordedCapCutExp = 0;
      std::uint64_t mNotRecordedOtherExp = 0;
      std::uint64_t mEvicted = 0;
      std::uint64_t mFirstSeen = 0;
      std::uint64_t mHeldMatched = 0;
      std::uint64_t mProbesAsked = 0;
      std::uint64_t mChecked = 0;
      std::uint64_t mCheckedExpansions = 0;
      std::uint64_t mMismatches = 0;
      std::uint64_t mPassRecorded = 0; // of the ones above, those with reads of a pass run ahead
      std::uint64_t mPassTaken = 0;
      std::uint64_t mPassChecked = 0;
    };

    struct SReplayTable
    {
      std::vector<SReplayRecord> mSlots;
      std::unordered_map<std::uint64_t, std::uint32_t> mByHash;
      std::uint32_t mNext = 0;
      std::size_t mBytes = 0; // the records' list storage
      // Input hashes of recent searches that found no record: a search is recorded only when its inputs were seen
      // before (most searches never repeat, and recording costs about what a hand-over saves on the 12-player game).
      std::vector<std::uint64_t> mSeen = std::vector<std::uint64_t>(std::size_t{1} << 15, 0u);
      std::unordered_map<const void*, SReplayRecorder> mRecorders; // by PathQueue::Impl
      SReplayStats mStats;
      std::uint64_t mNextReport = 1024;
    };

    SReplayTable& ReplayTable()
    {
      static SReplayTable table = [] {
        // A cluster map goes: the kept cluster handles go first (their cache may go with the map's owner).
        scfa::HaStar::gClusterMapGoneHook = [] {
          SReplayTable& replay = ReplayTable();
          for (SReplayRecord& record : replay.mSlots) {
            replay.mBytes -= record.mHeld.capacity() * sizeof(scfa::HaStar::Cluster);
            std::vector<scfa::HaStar::Cluster>().swap(record.mHeld);
          }
        };
        return SReplayTable{};
      }();
      return table;
    }

    [[nodiscard]] const SReplayRecord* FindReplayRecord(
      const SReplayInputs& inputs,
      const std::uint64_t hash
    )
    {
      SReplayTable& table = ReplayTable();
      const auto found = table.mByHash.find(hash);
      if (found == table.mByHash.end()) {
        return nullptr;
      }
      const SReplayRecord& record = table.mSlots[found->second];
      if (record.mHash != hash || std::memcmp(&record.mInputs, &inputs, sizeof(inputs)) != 0) {
        return nullptr;
      }
      return &record;
    }

    /**
     * Whether everything `record`'s search read is the same now for `finder` (see the block above).
     */
    [[nodiscard]] bool ReplayRecordHolds(
      const SReplayRecord& record,
      const CAiPathFinder& finder,
      SReplayStats& stats
    )
    {
      if (record.mEpoch != scfa::HaStar::gClusterMapEpoch) {
        ++stats.mRefusedEpoch;
        return false;
      }
      const auto& map = *static_cast<const scfa::HaStar::ClusterMap*>(record.mInputs.mClusterMap);
      const scfa::HaStar::ClusterDirtyStamps& stamps = scfa::HaStar::ClusterDirtyStampsFor(map);
      for (std::size_t at = 0; at < record.mClusters.size(); ++at) {
        const std::uint32_t read = record.mClusters[at];
        if (read == kWholeMapCleanRead) { // sim_PathCapEarly
          if (!PathCapProof::IsWholeMapClean(map)) {
            ++stats.mRefusedCluster;
            stats.mRefusedClusterExp += static_cast<std::uint64_t>(record.mExpansions);
            return false;
          }
          continue;
        }
        const int level = static_cast<int>(read >> 24);
        const std::uint32_t index = read & 0x00FFFFFFu;
        const std::vector<std::uint32_t>& row = stamps.mLevels[level];
        const int width = map.mLevels[level].mWidth;
        if (index >= row.size() || width <= 0) {
          ++stats.mRefusedCluster;
          stats.mRefusedClusterExp += static_cast<std::uint64_t>(record.mExpansions);
          return false;
        }
        const int x = static_cast<int>(index % static_cast<std::uint32_t>(width));
        const int z = static_cast<int>(index / static_cast<std::uint32_t>(width));
        if (!scfa::HaStar::ClusterIsClean(map, level, x, z)) {
          ++stats.mRefusedCluster;
          stats.mRefusedClusterExp += static_cast<std::uint64_t>(record.mExpansions);
          return false;
        }
        if (row[index] > record.mStartSerial) {
          // Dirtied since and rebuilt: it holds what the search read only if it holds the very data object kept.
          if (at >= record.mHeld.size() || map.mLevels[level].mArray[index].mData != record.mHeld[at].mData) {
            ++stats.mRefusedCluster;
            stats.mRefusedClusterExp += static_cast<std::uint64_t>(record.mExpansions);
            return false;
          }
          ++stats.mHeldMatched;
        }
      }
      for (const std::uint64_t probe : record.mProbes) {
        const auto key = static_cast<std::uint32_t>(probe);
        SOCellPos cell;
        std::memcpy(&cell, &key, sizeof(cell));
        ++stats.mProbesAsked;
        if (finder.CanTraverseCell(cell) != ((probe >> 32) != 0u)) {
          ++stats.mRefusedProbe;
          stats.mRefusedProbeExp += static_cast<std::uint64_t>(record.mExpansions);
          return false;
        }
      }
      return true;
    }

    void ReportReplayStats(
      const char* const when
    )
    {
      const SReplayStats& s = ReplayTable().mStats;
      scfa::Logf(
        "PATHREPLAY %s finished=%llu finishedExp=%llu recorded=%llu notRecorded=%llu lookups=%llu hits=%llu "
        "taken=%llu takenExp=%llu refusedEpoch=%llu refusedCluster=%llu refusedProbe=%llu refusedBudget=%llu "
        "probesAsked=%llu checked=%llu checkedExp=%llu mismatches=%llu refusedBudgetExp=%llu refusedClusterExp=%llu "
        "refusedProbeExp=%llu noRecordExp=%llu notRecordedCapCutExp=%llu notRecordedOtherExp=%llu evicted=%llu "
        "bytes=%llu firstSeen=%llu heldMatched=%llu, of a pass run ahead: recorded=%llu taken=%llu checked=%llu",
        when,
        static_cast<unsigned long long>(s.mFinished),
        static_cast<unsigned long long>(s.mFinishedExpansions),
        static_cast<unsigned long long>(s.mRecorded),
        static_cast<unsigned long long>(s.mNotRecorded),
        static_cast<unsigned long long>(s.mLookups),
        static_cast<unsigned long long>(s.mHits),
        static_cast<unsigned long long>(s.mTaken),
        static_cast<unsigned long long>(s.mTakenExpansions),
        static_cast<unsigned long long>(s.mRefusedEpoch),
        static_cast<unsigned long long>(s.mRefusedCluster),
        static_cast<unsigned long long>(s.mRefusedProbe),
        static_cast<unsigned long long>(s.mRefusedBudget),
        static_cast<unsigned long long>(s.mProbesAsked),
        static_cast<unsigned long long>(s.mChecked),
        static_cast<unsigned long long>(s.mCheckedExpansions),
        static_cast<unsigned long long>(s.mMismatches),
        static_cast<unsigned long long>(s.mRefusedBudgetExp),
        static_cast<unsigned long long>(s.mRefusedClusterExp),
        static_cast<unsigned long long>(s.mRefusedProbeExp),
        static_cast<unsigned long long>(s.mNoRecordExp),
        static_cast<unsigned long long>(s.mNotRecordedCapCutExp),
        static_cast<unsigned long long>(s.mNotRecordedOtherExp),
        static_cast<unsigned long long>(s.mEvicted),
        static_cast<unsigned long long>(ReplayTable().mBytes),
        static_cast<unsigned long long>(s.mFirstSeen),
        static_cast<unsigned long long>(s.mHeldMatched),
        static_cast<unsigned long long>(s.mPassRecorded),
        static_cast<unsigned long long>(s.mPassTaken),
        static_cast<unsigned long long>(s.mPassChecked)
      );
    }

    /**
     * Keeps a finished search's record (`recorder` holds its reads).
     */
    void StoreReplayRecord(
      SReplayRecorder& recorder,
      const PathQueue::ImplBase& base,
      const bool reachedGoal,
      const bool pathCapExceeded,
      std::vector<SOCellPos>& cells
    )
    {
      SReplayTable& table = ReplayTable();
      if (pathCapExceeded && recorder.mCuts > 0) {
        ++table.mStats.mNotRecorded;
        table.mStats.mNotRecordedCapCutExp += static_cast<std::uint64_t>(base.mExpandCount);
        return;
      }
      if (!recorder.mValid || recorder.mEpoch != scfa::HaStar::gClusterMapEpoch) {
        ++table.mStats.mNotRecorded;
        table.mStats.mNotRecordedOtherExp += static_cast<std::uint64_t>(base.mExpandCount);
        return;
      }
      // One answer per cell: a cell asked in several passes must have had the same answer in each.
      std::sort(recorder.mProbes.begin(), recorder.mProbes.end());
      recorder.mProbes.erase(std::unique(recorder.mProbes.begin(), recorder.mProbes.end()), recorder.mProbes.end());
      for (std::size_t i = 1; i < recorder.mProbes.size(); ++i) {
        if (static_cast<std::uint32_t>(recorder.mProbes[i]) == static_cast<std::uint32_t>(recorder.mProbes[i - 1])) {
          ++table.mStats.mNotRecorded;
          table.mStats.mNotRecordedOtherExp += static_cast<std::uint64_t>(base.mExpandCount);
          return;
        }
      }
      std::sort(recorder.mClusters.begin(), recorder.mClusters.end());
      recorder.mClusters.erase(
        std::unique(recorder.mClusters.begin(), recorder.mClusters.end()), recorder.mClusters.end()
      );

      const std::uint64_t hash = HashReplayInputs(recorder.mInputs);
      std::uint32_t slot;
      if (const auto found = table.mByHash.find(hash); found != table.mByHash.end()) {
        slot = found->second; // the same inputs (or a hash twin): the newer search replaces it
      } else {
        if (table.mSlots.size() < kReplaySlots) {
          table.mSlots.emplace_back();
          slot = static_cast<std::uint32_t>(table.mSlots.size() - 1);
        } else {
          slot = table.mNext;
          table.mNext = (table.mNext + 1u) % static_cast<std::uint32_t>(kReplaySlots);
          const auto at = table.mByHash.find(table.mSlots[slot].mHash);
          if (at != table.mByHash.end() && at->second == slot) {
            table.mByHash.erase(at);
          }
        }
        table.mByHash[hash] = slot;
      }
      SReplayRecord& record = table.mSlots[slot];
      const auto listBytes = [](const SReplayRecord& r) {
        return r.mProbes.capacity() * sizeof(std::uint64_t) + r.mClusters.capacity() * sizeof(std::uint32_t) +
          r.mCells.capacity() * sizeof(SOCellPos) + r.mHeld.capacity() * sizeof(scfa::HaStar::Cluster);
      };
      table.mBytes -= listBytes(record);
      record.mInputs = recorder.mInputs;
      record.mHash = hash;
      record.mEpoch = recorder.mEpoch;
      record.mStartSerial = recorder.mStartSerial;
      record.mExpansions = base.mExpandCount - recorder.mCuts;
      record.mClosestCell = base.mClosestCell;
      record.mClosestDistance = base.mClosestDistance;
      record.mReachedGoal = reachedGoal;
      record.mUsed = false;
      record.mFromPass = recorder.mFromPass;
      // Exact-size copies: the recorder keeps its buffers, so no record holds the largest lists any search needed.
      record.mProbes = std::vector<std::uint64_t>(recorder.mProbes.begin(), recorder.mProbes.end());
      record.mClusters = std::vector<std::uint32_t>(recorder.mClusters.begin(), recorder.mClusters.end());
      record.mCells = std::vector<SOCellPos>(cells.begin(), cells.end());
      // Hold each read cluster's data, unless one was dirtied while the search ran (the slot may then hold data the
      // search never read).
      record.mHeld.clear();
      {
        const auto& map = *static_cast<const scfa::HaStar::ClusterMap*>(record.mInputs.mClusterMap);
        const scfa::HaStar::ClusterDirtyStamps& stamps = scfa::HaStar::ClusterDirtyStampsFor(map);
        bool unchanged = true;
        // Sorts last: the other reads and mHeld stay in step.
        const bool wholeMap = !record.mClusters.empty() && record.mClusters.back() == kWholeMapCleanRead;
        const std::span<const std::uint32_t> reads(
          record.mClusters.data(), record.mClusters.size() - (wholeMap ? 1 : 0)
        );
        for (const std::uint32_t read : reads) {
          const std::vector<std::uint32_t>& row = stamps.mLevels[read >> 24];
          const std::uint32_t index = read & 0x00FFFFFFu;
          if (index >= row.size() || row[index] > record.mStartSerial) {
            unchanged = false;
            break;
          }
        }
        if (unchanged) {
          std::vector<scfa::HaStar::Cluster> held;
          held.reserve(reads.size());
          for (const std::uint32_t read : reads) {
            held.push_back(map.mLevels[read >> 24].mArray[read & 0x00FFFFFFu]);
          }
          record.mHeld.swap(held);
        }
      }
      table.mBytes += listBytes(record);
      ++table.mStats.mRecorded;
      table.mStats.mPassRecorded += record.mFromPass ? 1u : 0u;

      // Over the byte budget: the oldest other records give their storage back.
      for (std::size_t tries = 0; table.mBytes > kReplayMaxBytes && tries < table.mSlots.size(); ++tries) {
        const std::uint32_t victim = table.mNext;
        table.mNext = (table.mNext + 1u) % static_cast<std::uint32_t>(table.mSlots.size());
        SReplayRecord& old = table.mSlots[victim];
        if (victim == slot || (old.mProbes.empty() && old.mClusters.empty() && old.mCells.empty())) {
          continue;
        }
        if (const auto at = table.mByHash.find(old.mHash); at != table.mByHash.end() && at->second == victim) {
          table.mByHash.erase(at);
        }
        table.mBytes -= listBytes(old);
        old = SReplayRecord{};
        ++table.mStats.mEvicted;
      }
    }

    [[nodiscard]] bool ReplayUsable(
      const CFlowFieldCache* const flowCache
    ) noexcept
    {
      return sim_PathReplay && flowCache == nullptr && FLOW_LogLongSearches() <= 0;
    }
  } // namespace

  /**
   * `Work`'s replay hooks (sim_PathReplay); `PathQueue::Impl` is only complete here, so they are members of a struct
   * the queue's code names.
   */
  struct PathQueueReplay
  {
    /**
     * Before `Work` begins the front traveler's search with nothing in flight: hands over a record when one holds.
     * Whether the last TryTake found a record (for the counts of the search that begins next).
     */
    static inline thread_local bool tReplayLookupFound = false;
    /**
     * Whether the search that begins next is worth recording: a record was found, or its inputs were seen before.
     */
    static inline thread_local bool tReplayRecordIt = false;

    [[nodiscard]] static bool TryTake(
      PathQueue::Impl& impl,
      int& budget,
      const SReplayRecord*& expected
    )
    {
      expected = nullptr;
      tReplayLookupFound = false;
      tReplayRecordIt = false;
      IPathTraveler* const traveler = impl.mPendingTravelers.front();
      const auto* const finder = dynamic_cast<const CAiPathFinder*>(traveler);
      if (finder == nullptr) {
        return false;
      }
      SReplayTable& table = ReplayTable();
      SReplayStats& stats = table.mStats;
      SReplayInputs inputs;
      if (!CaptureReplayInputs(*finder, *impl.mOwner, inputs)) {
        return false;
      }
      ++stats.mLookups;
      const std::uint64_t hash = HashReplayInputs(inputs);
      const SReplayRecord* const record = FindReplayRecord(inputs, hash);
      tReplayLookupFound = record != nullptr;
      if (record == nullptr) {
        std::uint64_t& seen = table.mSeen[static_cast<std::size_t>(hash >> 49)];
        tReplayRecordIt = seen == hash;
        if (!tReplayRecordIt) {
          ++stats.mFirstSeen;
          seen = hash;
        }
        return false;
      }
      tReplayRecordIt = true;
      ++stats.mHits;
      if (budget <= record->mExpansions) {
        ++stats.mRefusedBudget;
        stats.mRefusedBudgetExp += static_cast<std::uint64_t>(record->mExpansions);
        return false;
      }
      if (!ReplayRecordHolds(*record, *finder, stats)) {
        return false;
      }

      if (sim_PathReplayCheck) {
        // The search runs; when it ends it is compared with the record.
        expected = record;
        return false;
      }

      PathQueue::ImplBase& base = impl.mBase;
      base.BeginQuery(*traveler, *impl.mOwner);
      base.mBudget = budget - record->mExpansions;
      base.mExpandCount = record->mExpansions;
      base.mClosestCell = record->mClosestCell;
      base.mClosestDistance = record->mClosestDistance;
      budget = base.mBudget;
      ++stats.mTaken;
      stats.mPassTaken += record->mFromPass ? 1u : 0u;
      stats.mTakenExpansions += static_cast<std::uint64_t>(record->mExpansions);
      const_cast<SReplayRecord*>(record)->mUsed = true;
      // FinishQueryWithCells copies the cells into the queue's result before the traveler's callback runs.
      base.FinishQueryWithCells(record->mReachedGoal, record->mCells);
      return true;
    }

    /**
     * `Work` just began the front traveler's search: start recording it.
     */
    static void Begin(
      PathQueue::Impl& impl,
      const SReplayRecord* const expected
    )
    {
      SReplayTable& table = ReplayTable();
      SReplayRecorder& recorder = table.mRecorders[&impl];
      recorder.mExpect = false;
      recorder.mActive = false;
      recorder.mValid = false;
      recorder.mFound = tReplayLookupFound;
      recorder.mFromPass = false;
      tReplayLookupFound = false;
      const bool recordIt = tReplayRecordIt;
      tReplayRecordIt = false;
      recorder.mProbes.clear();
      recorder.mClusters.clear();
      recorder.mCuts = 0;
      const auto* const finder = dynamic_cast<const CAiPathFinder*>(impl.mBase.CurrentTraveler());
      if (!recordIt || finder == nullptr || !CaptureReplayInputs(*finder, *impl.mOwner, recorder.mInputs)) {
        return;
      }
      (void)scfa::HaStar::ClusterDirtyStampsFor(
        *static_cast<const scfa::HaStar::ClusterMap*>(recorder.mInputs.mClusterMap)
      );
      recorder.mActive = true;
      recorder.mValid = true;
      recorder.mFinder = finder;
      recorder.mEpoch = scfa::HaStar::gClusterMapEpoch;
      recorder.mStartSerial = scfa::HaStar::gClusterDirtySerial;
      if (expected != nullptr) {
        recorder.mExpect = true;
        recorder.mExpected = *expected;
      }
    }

    /**
     * Before a pass of the search in flight: the recorder (if it records this search) and the read sinks for it.
     */
    [[nodiscard]] static SReplayRecorder* BeginPass(
      PathQueue::Impl& impl,
      const bool usable
    )
    {
      SReplayTable& table = ReplayTable();
      if (table.mRecorders.empty()) {
        return nullptr;
      }
      const auto found = table.mRecorders.find(&impl);
      if (found == table.mRecorders.end() || !found->second.mActive) {
        return nullptr;
      }
      SReplayRecorder& recorder = found->second;
      const auto* const finder = dynamic_cast<const CAiPathFinder*>(impl.mBase.CurrentTraveler());
      SReplayInputs now;
      if (
        !usable || finder != recorder.mFinder || finder == nullptr ||
        !CaptureReplayInputs(*finder, *impl.mOwner, now) || std::memcmp(&now, &recorder.mInputs, sizeof(now)) != 0
      ) {
        recorder.mValid = false;
      }
      if (!recorder.mValid) {
        recorder.mActive = false;
        recorder.mExpect = false;
        return nullptr;
      }
      tReplayProbes = &recorder.mProbes;
      tReplayClusters = &recorder.mClusters;
      return &recorder;
    }

    static void EndPass() noexcept
    {
      tReplayProbes = nullptr;
      tReplayClusters = nullptr;
    }

    /**
     * The pass ran out of budget: the search goes on next tick.
     */
    static void Cut(
      SReplayRecorder* const recorder
    )
    {
      if (recorder == nullptr) {
        return;
      }
      ++recorder->mCuts;
      if (recorder->mExpect) {
        // A record held, so this search should have ended within this pass.
        recorder->mExpect = false;
        ++ReplayTable().mStats.mMismatches;
        scfa::Logf("PATHREPLAY mismatch: the search ran out of budget, the record ended within it");
      }
    }

    /**
     * Around `FinishQuery` of a search that ended: where the handed-over cells are copied.
     */
    struct SFinishScope
    {
      std::vector<SOCellPos> mCells;
      explicit SFinishScope(
        const SReplayRecorder* const recorder
      ) noexcept
      {
        tReplayCellsOut = recorder != nullptr ? &mCells : nullptr;
      }
      ~SFinishScope()
      {
        tReplayCellsOut = nullptr;
      }
      SFinishScope(const SFinishScope&) = delete;
      SFinishScope& operator=(const SFinishScope&) = delete;
    };

    /**
     * The search ended (after `FinishQuery`): compare (check mode) and keep its record.
     */
    static void Finish(
      SReplayRecorder* const recorder,
      const PathQueue::ImplBase& base,
      const PathQueue::ImplBase::Step step,
      std::vector<SOCellPos>& cells
    )
    {
      SReplayTable& table = ReplayTable();
      ++table.mStats.mFinished;
      table.mStats.mFinishedExpansions += static_cast<std::uint64_t>(base.mExpandCount);
      if (recorder != nullptr) {
        if (!recorder->mFound) {
          table.mStats.mNoRecordExp += static_cast<std::uint64_t>(base.mExpandCount);
        }
        const bool reached = step == PathQueue::ImplBase::Step::GoalReached;
        if (recorder->mExpect) {
          recorder->mExpect = false;
          ++table.mStats.mChecked;
          table.mStats.mPassChecked += recorder->mExpected.mFromPass ? 1u : 0u;
          table.mStats.mCheckedExpansions += static_cast<std::uint64_t>(base.mExpandCount);
          const SReplayRecord& expected = recorder->mExpected;
          const bool same = expected.mExpansions == base.mExpandCount - recorder->mCuts && recorder->mCuts == 0 &&
            expected.mReachedGoal == reached &&
            std::memcmp(&expected.mClosestCell, &base.mClosestCell, sizeof(SOCellPos)) == 0 &&
            std::bit_cast<std::uint32_t>(expected.mClosestDistance) ==
              std::bit_cast<std::uint32_t>(base.mClosestDistance) &&
            expected.mCells.size() == cells.size() &&
            (cells.empty() || std::memcmp(expected.mCells.data(), cells.data(), cells.size() * sizeof(SOCellPos)) == 0);
          if (!same) {
            ++table.mStats.mMismatches;
            scfa::Logf(
              "PATHREPLAY mismatch: expansions %d/%d reached %d/%d closest (%d,%d)/(%d,%d) cells %zu/%zu",
              static_cast<int>(expected.mExpansions),
              static_cast<int>(base.mExpandCount),
              expected.mReachedGoal ? 1 : 0,
              reached ? 1 : 0,
              static_cast<int>(expected.mClosestCell.x),
              static_cast<int>(expected.mClosestCell.z),
              static_cast<int>(base.mClosestCell.x),
              static_cast<int>(base.mClosestCell.z),
              expected.mCells.size(),
              cells.size()
            );
          }
        }
        recorder->mActive = false;
        StoreReplayRecord(*recorder, base, reached, step == PathQueue::ImplBase::Step::PathCapExceeded, cells);
      }
      if ((sim_PathReplayStats || sim_PathReplayCheck) && table.mStats.mFinished >= table.mNextReport) {
        table.mNextReport += 1024;
        ReportReplayStats("stats");
      }
    }
  };

  void PATH_ReplayForgetQueue(
    const void* const impl
  )
  {
    if (impl != nullptr) {
      SReplayTable& table = ReplayTable();
      (void)table.mRecorders.erase(impl);
      // The first queue to go (as the session ends) reports the session's counts.
      if ((sim_PathReplayStats || sim_PathReplayCheck) && table.mStats.mFinished + table.mStats.mTaken != 0u) {
        ReportReplayStats("stats session end");
        table.mStats = SReplayStats{};
        table.mNextReport = 1024;
      }
    }
  }
#endif

#if SCFA_ARCH_64BIT
  bool sim_ParallelPath = true;
  TConVar<bool> gTConVar_sim_ParallelPath(
    "sim_ParallelPath",
    "64-bit, with sim workers: the armies' path searches run ahead of their turn on the sim workers, and a search is "
    "taken on its turn only when everything it read is unchanged (same paths, same tick).",
    &sim_ParallelPath
  );

  bool sim_ParallelPathCheck = false;
  TConVar<bool> gTConVar_sim_ParallelPathCheck(
    "sim_ParallelPathCheck",
    "With sim_ParallelPath: every search also runs on its turn, and a search run ahead that would have been taken is "
    "compared with it (PATHAHEAD mismatch lines; counts every 500 armies phases).",
    &sim_ParallelPathCheck
  );

  bool sim_PathAheadAcrossTicks = true;
  TConVar<bool> gTConVar_sim_PathAheadAcrossTicks(
    "sim_PathAheadAcrossTicks",
    "With sim_ParallelPath: as the armies start to tick, each path queue's whole next turn (the search in flight and "
    "the queued ones, up to its budget) runs ahead on the workers, and is taken on the turn while everything it read "
    "is unchanged (same paths, same tick).",
    &sim_PathAheadAcrossTicks
  );

  bool sim_PathAheadDirtyClusters = true;
  TConVar<bool> gTConVar_sim_PathAheadDirtyClusters(
    "sim_PathAheadDirtyClusters",
    "With sim_PathAheadAcrossTicks: a pass run ahead that meets a cluster to rebuild builds it for itself and goes on; "
    "on the turn the map's own rebuild takes what was computed (same paths, same tick).",
    &sim_PathAheadDirtyClusters
  );

  bool sim_PathAheadExpected = false;
  TConVar<bool> gTConVar_sim_PathAheadExpected(
    "sim_PathAheadExpected",
    "With sim_PathAheadAcrossTicks: as the armies start to tick, the searches their navigators will ask for on this "
    "tick or the next, when a countdown ends, run ahead on the workers too; each is taken on the turn when it is the "
    "one asked for and everything it read is unchanged (same paths, same tick).",
    &sim_PathAheadExpected
  );

  bool sim_PathAheadQueued = false;
  TConVar<bool> gTConVar_sim_PathAheadQueued(
    "sim_PathAheadQueued",
    "With sim_PathAheadAcrossTicks: a search queued while the armies tick runs ahead on a copy of its finder, rebuilds "
    "clusters for itself, and is waited for when a worker still runs it on its turn (same paths, same tick).",
    &sim_PathAheadQueued
  );

  bool sim_PathWorkLater = false;
  TConVar<bool> gTConVar_sim_PathWorkLater(
    "sim_PathWorkLater",
    "With sim_PathAheadAcrossTicks: while a worker still runs the search an army's path queue needs next, the armies "
    "after it tick; the queues are served in the same order as their searches end (same paths, same tick).",
    &sim_PathWorkLater
  );

  bool sim_PathWorkLaterCheck = false;
  TConVar<bool> gTConVar_sim_PathWorkLaterCheck(
    "sim_PathWorkLaterCheck",
    "With sim_PathWorkLater: every queue waits until something needs it served, so a use that forgets to changes every "
    "run; what its searches read around their units is compared before and after (PATHLATER mismatch lines).",
    &sim_PathWorkLaterCheck
  );

  bool sim_PathAheadAcrossTicksCheck = false;
  TConVar<bool> gTConVar_sim_PathAheadAcrossTicksCheck(
    "sim_PathAheadAcrossTicksCheck",
    "With sim_PathAheadAcrossTicks: each search that would be taken runs on its turn as well and is compared, path or "
    "whole search state (PATHPASS mismatch lines; counts every 500 armies phases).",
    &sim_PathAheadAcrossTicksCheck
  );

  bool sim_PathAheadReadingCalls = true;
  TConVar<bool> gTConVar_sim_PathAheadReadingCalls(
    "sim_PathAheadReadingCalls",
    "With sim_PathAheadAcrossTicks: a script that calls an engine function which only reads (a weapon's target, a "
    "platoon's brain, whether an object is gone) does not wait for the path searches that run beside it (same paths, "
    "same tick).",
    &sim_PathAheadReadingCalls
  );

  std::atomic<bool> gPathAheadActive{false};

  bool sim_ParallelPathNoWait = true;
  TConVar<bool> gTConVar_sim_ParallelPathNoWait(
    "sim_ParallelPathNoWait",
    "With sim_ParallelPath: a search not finished by its queue's turn is served by the queue itself, as with the "
    "switch "
    "off, instead of the sim thread waiting for it (same paths).",
    &sim_ParallelPathNoWait
  );

  bool sim_ParallelPathCancel = true;
  TConVar<bool> gTConVar_sim_ParallelPathCancel(
    "sim_ParallelPathCancel",
    "With sim_ParallelPath: a search running ahead whose result will never be taken (its turn passed, its finder was "
    "written, its phase ended) stops at its next expansion instead of running to its end (same paths).",
    &sim_ParallelPathCancel
  );

  bool sim_ParallelPathBarrierCancel = true;
  TConVar<bool> gTConVar_sim_ParallelPathBarrierCancel(
    "sim_ParallelPathBarrierCancel",
    "With sim_ParallelPath and sim_ParallelPathCancel: before the sim thread writes what a search running ahead may "
    "read (a cluster map, the unit grid, an engine call from Lua), the running searches stop at their next expansion "
    "and are never taken, instead of the sim thread waiting for them to end; the queues serve them (same paths).",
    &sim_ParallelPathBarrierCancel
  );

  bool sim_ParallelPathSkipRecorded = true;
  TConVar<bool> gTConVar_sim_ParallelPathSkipRecorded(
    "sim_ParallelPathSkipRecorded",
    "With sim_ParallelPath and sim_PathReplay: a queued search whose inputs equal a recorded search's gets no worker "
    "job; its queue hands over the record when everything it read holds, or runs the search, as with "
    "sim_ParallelPath off (same paths).",
    &sim_ParallelPathSkipRecorded
  );

  bool sim_ParallelPathJobLinks = true;
  TConVar<bool> gTConVar_sim_ParallelPathJobLinks(
    "sim_ParallelPathJobLinks",
    "With sim_ParallelPath: a path finder knows its own searches run ahead, instead of looking for them among all of "
    "the phase at every write (same paths; sim_ParallelPathCheck compares both).",
    &sim_ParallelPathJobLinks
  );

  bool sim_ParallelPathWarm = true;
  TConVar<bool> gTConVar_sim_ParallelPathWarm(
    "sim_ParallelPathWarm",
    "With sim_ParallelPath: the sim job stream opens when the armies start to tick, so its workers wait for the first "
    "search instead of being woken by it (same paths).",
    &sim_ParallelPathWarm
  );

  /**
   * Added in our engine implementation (sim_ParallelPath, PathAhead.h): the searches of the armies' path queues
   * run ahead on the sim workers, kept beside the queues, and taken on each army's turn when nothing they read
   * has changed.
   */
  struct PathQueueAhead
  {
    /**
     * Everything a search reads from its path finder, its unit and the map besides the cluster maps and the
     * traversability answers (CAiPathFinderSearch.h, BeginQuery, CanTraverseCell's own fields).
     */
    struct SFinderInputs
    {
      std::uint8_t mGoalBoundaryFits = 0;
      std::uint8_t mUseGoalBoundaryProbe = 0;
      std::uint8_t mHasOccupancyMask = 0;
      std::uint8_t mUseWholeMap = 0;
      std::uint8_t mInsidePlayableRect = 0;
      std::int32_t mSearchType = 0;
      std::int32_t mPathLayerSelector = 0;
      std::uint32_t mMaxFootprintSpan = 0;
      std::int32_t mPathCap = 0;
      const void* mUnit = nullptr;
      const void* mFootprint = nullptr;
      const void* mAltFootprint = nullptr;
      const void* mTravelerFootprint = nullptr;
      const void* mGrid = nullptr;
      std::int32_t mLayer = 0;
      std::array<std::uint8_t, sizeof(HPathCell)> mAnchor{};
      std::array<std::uint8_t, sizeof(HPathCell)> mTravelerAnchor{};
      std::array<std::uint8_t, sizeof(SNavGoal)> mGoal{};
      scfa::Rect2i mPlayable{};
      std::vector<scfa::Rect2i> mRecentRects;

      [[nodiscard]] static SFinderInputs Capture(
        const CAiPathFinder& finder
      )
      {
        SFinderInputs out{};
        out.mGoalBoundaryFits = finder.mGoalBoundaryFits;
        out.mUseGoalBoundaryProbe = finder.mUseGoalBoundaryProbe;
        out.mHasOccupancyMask = finder.mHasOccupancyMask;
        out.mUseWholeMap = finder.mUseWholeMap;
        out.mInsidePlayableRect = finder.mInsidePlayableRect;
        out.mSearchType = static_cast<std::int32_t>(finder.mSearchType);
        out.mPathLayerSelector = finder.mPathLayerSelector;
        out.mMaxFootprintSpan = finder.mMaxFootprintSpan;
        out.mPathCap = finder.GetPathcap();
        out.mUnit = finder.mUnit;
        out.mFootprint = finder.mFootprint;
        out.mAltFootprint = finder.mAltFootprint;
        out.mTravelerFootprint = finder.GetFootprint();
        out.mGrid = finder.mOGrid;
        out.mLayer = finder.mUnit != nullptr ? static_cast<std::int32_t>(finder.mUnit->mVarDat.mLayerMask) : -1;
        std::memcpy(out.mAnchor.data(), &finder.mAnchorCell, sizeof(HPathCell));
        HPathCell anchor{};
        finder.GetAnchorCell(&anchor);
        std::memcpy(out.mTravelerAnchor.data(), &anchor, sizeof(HPathCell));
        std::memcpy(out.mGoal.data(), &finder.mGoal, sizeof(SNavGoal));
        if (finder.mSim != nullptr && finder.mSim->mMapData != nullptr) {
          out.mPlayable = finder.mSim->mMapData->mPlayableRect;
        }
        for (const scfa::Rect2i& rect : finder.mRecentSearchRects) {
          out.mRecentRects.push_back(rect);
        }
        return out;
      }

      [[nodiscard]] bool SameAs(
        const SFinderInputs& other
      ) const
      {
        const auto sameRect = [](const scfa::Rect2i& a, const scfa::Rect2i& b) {
          return a.x0 == b.x0 && a.z0 == b.z0 && a.x1 == b.x1 && a.z1 == b.z1;
        };
        if (
          mGoalBoundaryFits != other.mGoalBoundaryFits || mUseGoalBoundaryProbe != other.mUseGoalBoundaryProbe ||
          mHasOccupancyMask != other.mHasOccupancyMask || mUseWholeMap != other.mUseWholeMap ||
          mInsidePlayableRect != other.mInsidePlayableRect || mSearchType != other.mSearchType ||
          mPathLayerSelector != other.mPathLayerSelector || mMaxFootprintSpan != other.mMaxFootprintSpan ||
          mPathCap != other.mPathCap || mUnit != other.mUnit || mFootprint != other.mFootprint ||
          mAltFootprint != other.mAltFootprint || mTravelerFootprint != other.mTravelerFootprint ||
          mGrid != other.mGrid || mLayer != other.mLayer || mAnchor != other.mAnchor ||
          mTravelerAnchor != other.mTravelerAnchor || mGoal != other.mGoal || !sameRect(mPlayable, other.mPlayable) ||
          mRecentRects.size() != other.mRecentRects.size()
        ) {
          return false;
        }
        for (std::size_t i = 0; i < mRecentRects.size(); ++i) {
          if (!sameRect(mRecentRects[i], other.mRecentRects[i])) {
            return false;
          }
        }
        return true;
      }
    };

    /**
     * One search run ahead, to its end.
     */
    struct SQuery
    {
      CAiPathFinder* mFinder = nullptr;
      SFinderInputs mInputs;
      std::vector<std::pair<std::uint32_t, bool>> mProbes; // every traversability answer, in the order asked
      std::vector<SOCellPos> mCells;                       // BuildPath's result
      SOCellPos mClosestCell{};
      float mClosestDistance = 0.0f;
      std::int32_t mExpandCount = 0; // the budget it spends: one per ExpandNode call
      std::int32_t mPathCap = 0;
      scfa::HaStar::ClusterMap* mClusterMap = nullptr;
      bool mReachedGoal = false;
    };

    /**
     * One search run ahead: queued when its finder is queued, run by a sim stream worker.
     */
    struct SJob
    {
      CAiPathFinder* mFinder = nullptr;
      PathQueue* mQueue = nullptr;
      PathTables* mOwner = nullptr;
      SQuery mQuery;
      std::uint32_t mDirtyVersion = 0;
      bool mFastSearch = false;
      bool mTraverseCache = false;
      bool mStopped = false; // a dirty cluster (or an error) stopped it: nothing kept
      bool mStale = false;   // its finder was written after it was queued: refused
      std::int32_t mTicket = CSimJobStream::kRanInline;
      std::atomic<bool> mCancel{false}; // sim_ParallelPathCancel: set by the sim thread, read by the worker's search
    };

    struct SPhase
    {
      bool mActive = false;                     // the armies tick, jobs may be queued
      std::vector<std::unique_ptr<SJob>> mJobs; // stable addresses; reused across phases
      std::size_t mUsed = 0;
      /**
       * counts, sim thread
       */
      std::uint64_t mPhases = 0;
      std::uint64_t mQueued = 0;
      std::uint64_t mSkippedRecorded = 0; // sim_ParallelPathSkipRecorded: a record with the same inputs was there
      std::uint64_t mStopped = 0;
      std::uint64_t mStale = 0;
      std::uint64_t mBarriers[3] = {}; // that found searches to finish: cluster write, Lua call, unit grid
      std::uint64_t mTaken = 0;
      std::uint64_t mTakenExpansions = 0;
      std::uint64_t mDroppedAtTurn = 0; // sim_ParallelPathNoWait: not started when its turn came
      std::uint64_t mRunningAtTurn = 0; // sim_ParallelPathNoWait: still running when its turn came
      std::uint64_t mRefusedInputs = 0;
      std::uint64_t mRefusedProbes = 0;
      std::uint64_t mRefusedDirty = 0;
      std::uint64_t mRefusedBudget = 0;
      std::uint64_t mChecked = 0;
      std::uint64_t mLinksChecked = 0;
      std::uint64_t mMismatches = 0;
    };

    static SPhase& Phase()
    {
      static SPhase phase;
      return phase;
    }

    static void ClusterWriteHook()
    {
      PATH_AheadBarrier(EPathAheadWrite::ClusterMap);
    }

    static void LuaGate(
      const LuaCFunctionPtr function
    )
    {
      NAV_AheadScriptCall(function);
      if (sim_PathAheadAcrossTicks && (function == &cfunc_ForkThread || function == &cfunc_KillThread)) {
        return; // they only make or end a Lua thread and its task, which no search reads
      }
      if (sim_PathAheadAcrossTicks && sim_PathAheadReadingCalls && SIM_IsHarmlessCall(function)) {
        PassStats().mReadingCalls += AnySearchRuns() ? 1u : 0u;
        return;
      }
      if (function == nullptr || !LUA_IsLibraryCFunction(function)) {
        PATH_AheadBarrier(EPathAheadWrite::LuaCall);
      }
    }

    /**
     * Runs one job's search to its end on this thread's own search state (a sim worker, or the sim thread when the
     * stream runs it inline).
     */
    static void RunJob(
      void* const context
    )
    {
      SJob& job = *static_cast<SJob*>(context);
      if (job.mCancel.load(std::memory_order_relaxed)) {
        job.mStopped = true; // sim_ParallelPathCancel: cancelled before it started (a barrier or the phase end ran it)
#if defined(SCFA_WORKER_ORDER_CHECK)
        worker_order::NoteCancelled(reinterpret_cast<const void*>(&RunJob));
#endif
        return;
      }
      thread_local std::unique_ptr<PathQueue::ImplBase> tScratch;
      SQuery& query = job.mQuery;
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::WorkAhead);
        if (!tScratch) {
          tScratch = std::make_unique<PathQueue::ImplBase>();
        }
        PathQueue::ImplBase& search = *tScratch;
        query.mInputs = SFinderInputs::Capture(*job.mFinder);
        tAheadTraveler = job.mFinder;
        tAheadProbes = &query.mProbes;
        tAheadCancel = IsSimWorkerThread() ? &job.mCancel : nullptr;
        scfa::HaStar::tClusterAhead = true;
        scfa::HaStar::tClusterAheadStopped = false;
        PathQueue::ImplBase::Step step = PathQueue::ImplBase::Step::Continue;
        search.BeginQueryAhead(*job.mFinder, *job.mOwner);
        search.mBudget = std::numeric_limits<std::int32_t>::max() / 2;
        {
          const TraversePassScope traversePass(job.mFinder);
          step = search.WorkOnce(search);
        }
        const bool stopped = scfa::HaStar::tClusterAheadStopped;
        scfa::HaStar::tClusterAhead = false;
        scfa::HaStar::tClusterAheadStopped = false;
        tAheadProbes = nullptr;
        if (stopped || step == PathQueue::ImplBase::Step::BudgetExhausted) {
          job.mStopped = true;
        } else {
          query.mExpandCount = search.mExpandCount;
          query.mPathCap = search.mPathCap;
          query.mClosestCell = search.mClosestCell;
          query.mClosestDistance = search.mClosestDistance;
          query.mClusterMap = search.mClusterMap;
          query.mReachedGoal = step == PathQueue::ImplBase::Step::GoalReached;
          fa::vector<SOCellPos> cells;
          (void)search.BuildPath(search.mClosestCell, cells);
          query.mCells.assign(cells.begin(), cells.end());
        }
        tAheadTraveler = nullptr;
        tAheadCancel = nullptr;
      } catch (...) {
        tAheadTraveler = nullptr;
        tAheadProbes = nullptr;
        tAheadCancel = nullptr;
        scfa::HaStar::tClusterAhead = false;
        scfa::HaStar::tClusterAheadStopped = false;
        job.mStopped = true;
      }
      if (tScratch) {
        tScratch->ResetSearch();
      }
    }

    /**
     * The newest job of `finder` in this phase, or null. With sim_ParallelPathJobLinks the finder has its number: one
     * left from an earlier phase, or from a slot that another finder has now, is of a job that isn't this finder's.
     */
    [[nodiscard]] static SJob* FindJob(
      const CAiPathFinder& finder
    )
    {
      SPhase& phase = Phase();
      if (sim_ParallelPathJobLinks) {
        const std::size_t number = finder.mAheadJob;
        SJob* const job = number != 0 && number <= phase.mUsed ? phase.mJobs[number - 1].get() : nullptr;
        SJob* const own = job != nullptr && job->mFinder == &finder ? job : nullptr;
        if (sim_ParallelPathCheck) [[unlikely]] {
          CompareJobs(finder, own);
        }
        return own;
      }
      for (std::size_t i = phase.mUsed; i > 0; --i) {
        SJob* const job = phase.mJobs[i - 1].get();
        if (job->mFinder == &finder) {
          return job;
        }
      }
      return nullptr;
    }

    /**
     * sim_ParallelPathCheck: every other job that names `finder` must have ended and be refused: a finder is written
     * before it is queued again, and before another one gets its memory.
     */
    static void CompareJobs(
      const CAiPathFinder& finder,
      const SJob* const own
    )
    {
      SPhase& phase = Phase();
      const CSimJobStream& stream = CSimJobStream::Get();
      ++phase.mLinksChecked;
      for (std::size_t i = 0; i < phase.mUsed; ++i) {
        const SJob& job = *phase.mJobs[i];
        if (job.mFinder != &finder || &job == own || (job.mStale && stream.IsDone(job.mTicket))) {
          continue;
        }
        if (++phase.mMismatches <= 50u) {
          scfa::Warnf("PATHAHEAD mismatch: a finder doesn't know its search %zu of %zu", i + 1, phase.mUsed);
        }
      }
    }

    /**
     * One search of a pass run ahead (sim_PathAheadAcrossTicks): the one in flight, or one a queued finder starts.
     */
    struct SPassPiece
    {
      CAiPathFinder* mFinder = nullptr;
      SReplayInputs mInputs;       // what it reads from its finder, taken as the job was queued
      std::int32_t mRecorded = -1; // >= 0: a record will probably serve it, with this many expansions; nothing runs
      bool mBegins = false;        // it starts here (else: the search in flight goes on)
      /**
       * Written by the job.
       */
      std::int32_t mBudgetBefore = 0;
      std::int32_t mBudgetAfter = 0;
      std::int32_t mExpandCount = 0;
      std::int32_t mPathCap = 0;
      SOCellPos mClosestCell{};
      float mClosestDistance = 0.0f;
      scfa::HaStar::ClusterMap* mClusterMap = nullptr;
      PathQueue::ImplBase::Step mStep = PathQueue::ImplBase::Step::Continue;
      bool mAtCluster = false; // it stands before an expansion that meets a cluster to rebuild
      std::size_t mFirstProbe = 0;
      std::size_t mFirstCluster = 0;
      std::size_t mPrivate = 0; // which of the pass's private cluster lists, one per map
      std::size_t mBuiltFrom = 0, mBuiltTo = 0;
      std::size_t mAskedFrom = 0, mAskedTo = 0;
      std::size_t mUsedFrom = 0, mUsedTo = 0; // earlier pieces' clusters
      std::vector<SOCellPos> mCells;          // BuildPath's result, of a search that ended
    };

    /**
     * A queue's whole next `Work`, run ahead (sim_PathAheadAcrossTicks): the search in flight in the queue's own
     * state, the ones it starts in the pass's.
     */
    struct SPass
    {
      const PathQueue* mQueue = nullptr;
      PathTables* mOwner = nullptr;
      PathQueue::ImplBase* mSerial = nullptr; // the queue's own search
      std::unique_ptr<PathQueue::ImplBase> mSearch =
        std::make_unique<PathQueue::ImplBase>(); // of the searches it starts
      std::unique_ptr<PathQueue::ImplBase> mCheckSearch = std::make_unique<PathQueue::ImplBase>(); // check mode
      std::vector<SPassPiece> mPieces; // reused: the first mCount count
      std::size_t mCount = 0;
      std::size_t mRan = 0; // the job: how many pieces it finished or stopped in
      std::vector<std::uint64_t> mProbes;
      std::vector<std::uint32_t> mClusters;
      std::vector<std::unique_ptr<scfa::HaStar::SPrivateClusters>> mPrivate; // sim_PathAheadDirtyClusters
      std::size_t mPrivateUsed = 0;
      bool mBuildClusters = false;
      std::int32_t mBudget = 0;
      std::int32_t mTicket = CSimJobStream::kRanInline;
      std::uint32_t mDirtySerial = 0;
      std::uint32_t mMapEpoch = 0;
      std::size_t mTakeLimit = 0; // sim thread: pieces from here on had their finder written
      bool mLaunched = false;
      bool mContinues = false; // its first piece is a search in flight
      // sim_PathAheadExpected: one search a navigator is about to ask for, on a copy of its finder (never freed, as the
      // passes are not).
      bool mExpected = false;
      bool mNext = false;        // it is expected on the next tick
      bool mKept = false;        // ended in the last armies phase, for this one
      bool mRecordAsked = false; // on this turn no record served it
      CAiPathFinder* mAsked = nullptr;
      /**
       * The search in flight goes on in the queue's own state, and is put back when it isn't taken.
       */
      PathQueue::ImplBase::SUndo mUndo;
      std::int32_t mUndoBudget = 0;
      std::int32_t mUndoExpandCount = 0;
      SOCellPos mUndoClosestCell{};
      float mUndoClosestDistance = 0.0f;
      std::int32_t mUndoCapTryAt = 0;
      bool mTouched = false;                // the queue's own state is ahead of its turn
      bool mSettledHere = false;            // the sim thread ran it at a barrier
      std::atomic<std::size_t> mCurrent{0}; // 1 + the piece the job reads now, 0 before the first
      std::atomic<std::size_t> mStopAt{0};  // the job starts no piece from here on
      std::atomic<bool> mCancel{false};
    };

    /**
     * Counts of the sim thread, for the line every 500 armies phases.
     */
    struct SPassStats
    {
      std::uint64_t mLaunched = 0, mWaited = 0, mDropped = 0;
      std::uint64_t mTaken = 0, mTakenExpansions = 0, mTakenAtCluster = 0, mContinued = 0, mRecordsServed = 0;
      std::uint64_t mNotFront = 0, mBudget = 0, mInputs = 0, mClusters = 0, mProbes = 0, mStale = 0, mRecordGone = 0;
      std::uint64_t mPutBack = 0;
      std::uint64_t mBarrierWaits = 0, mBarrierDrops = 0, mSettles = 0, mSettledHere = 0, mSettledRefused = 0;
      std::uint64_t mReadingCalls = 0; // sim_PathAheadReadingCalls: let through while a pass ran
      std::uint64_t mBuilt = 0, mCheaper = 0, mBehind = 0;
      std::uint64_t mChecked = 0, mMismatches = 0;
      /**
       * sim_PathAheadExpected
       */
      std::uint64_t mAsked = 0, mExpectedNext = 0, mExpectedKept = 0, mExpectedOld = 0, mExpectedMoved = 0;
      std::uint64_t mLater = 0, mLaterBarriers = 0, mLaterMismatches = 0; // sim_PathWorkLater
      std::uint64_t mWatched = 0, mExpected = 0, mExpectedAsked = 0, mExpectedOther = 0, mExpectedDropped = 0;
      std::uint64_t mExpectedWaited = 0, mExpectedWaitNs = 0, mExpectedTaken = 0, mExpectedTakenExpansions = 0;
    };
    static SPassStats& PassStats()
    {
      static SPassStats stats;
      return stats;
    }
    static inline std::vector<std::unique_ptr<SPass>> sPasses;   // reused each phase, stable addresses
    static inline std::vector<std::unique_ptr<SPass>> sExpected; // the same, of sim_PathAheadExpected

    template <class Visit>
    static void ForEachPass(
      Visit&& visit
    )
    {
      for (const std::unique_ptr<SPass>& pass : sPasses) {
        visit(*pass);
      }
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        visit(*pass);
      }
    }

    [[nodiscard]] static SPass* LaunchedPass(
      const void* const queue
    )
    {
      for (const std::unique_ptr<SPass>& pass : sPasses) {
        if (pass->mLaunched && pass->mQueue == queue) {
          return pass.get();
        }
      }
      return nullptr;
    }

    /**
     * Whether a pass or a search run ahead as it was queued has not ended yet.
     */
    [[nodiscard]] static bool AnySearchRuns()
    {
      const CSimJobStream& stream = CSimJobStream::Get();
      const SPhase& phase = Phase();
      for (std::size_t i = phase.mUsed; i > 0; --i) {
        if (!stream.IsDone(phase.mJobs[i - 1]->mTicket)) {
          return true;
        }
      }
      return std::ranges::any_of(sPasses, [&](const std::unique_ptr<SPass>& pass) {
        return pass->mLaunched && !stream.IsDone(pass->mTicket);
      });
    }

    /**
     * The launched search `finder` was expected to ask for, or null.
     */
    [[nodiscard]] static SPass* ExpectedPass(
      const IPathTraveler* const finder
    )
    {
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        if (pass->mLaunched && !pass->mNext && static_cast<const IPathTraveler*>(pass->mPieces[0].mFinder) == finder) {
          return pass.get();
        }
      }
      return nullptr;
    }

    /**
     * A navigator that will most likely ask for a path soon.
     */
    struct SWatched
    {
      CAiPathNavigator* mNavigator = nullptr;
      std::uint64_t mUntil = 0; // the last armies phase it is looked at in
    };
    static inline std::vector<SWatched> sWatched;

    static void Watch(
      CAiPathNavigator& navigator,
      const std::int32_t steps
    )
    {
      if (!sim_PathAheadExpected || !sim_ParallelPath || !CSimWorkerPool::ParallelEnabled() || IsSimWorkerThread()) {
        return;
      }
      const std::uint64_t until = Phase().mPhases + static_cast<std::uint64_t>(std::max(steps, 0));
      if (navigator.mAheadWatched) {
        for (SWatched& watched : sWatched) {
          if (watched.mNavigator == &navigator) {
            watched.mUntil = std::max(watched.mUntil, until);
            return;
          }
        }
      }
      navigator.mAheadWatched = true;
      sWatched.push_back({&navigator, until});
    }

    static void Unwatch(
      CAiPathNavigator& navigator
    )
    {
      PATH_BeforeNavigatorUse(navigator);
      if (navigator.mAheadWatched) {
        navigator.mAheadWatched = false;
        std::erase_if(sWatched, [&](const SWatched& watched) {
          return watched.mNavigator == &navigator;
        });
      }
    }

    static void FinderGone(
      const CAiPathFinder& finder
    )
    {
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        if ((pass->mLaunched || pass->mKept) && pass->mPieces[0].mFinder == &finder) {
          Forget(*pass);
        }
      }
    }

    /**
     * An expected search is of no use: when this returns no thread reads what it reads.
     */
    static void Forget(
      SPass& pass
    )
    {
      pass.mCancel.store(true, std::memory_order_relaxed);
      pass.mLaunched = pass.mKept = false;
      CSimJobStream& stream = CSimJobStream::Get();
      if (!stream.IsDone(pass.mTicket) && !stream.TryDrop(pass.mTicket)) {
        stream.Finish(pass.mTicket);
      }
    }

    /**
     * The job: the pass as `Work` would run it; every read noted.
     */
    static void RunPass(
      void* const context
    )
    {
      SPass& pass = *static_cast<SPass*>(context);
      if (pass.mCancel.load(std::memory_order_relaxed)) {
#if defined(SCFA_WORKER_ORDER_CHECK)
        worker_order::NoteCancelled(reinterpret_cast<const void*>(&RunPass));
#endif
        return;
      }
      std::int32_t budget = pass.mBudget;
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::WorkAhead);
        for (std::size_t at = 0; at < pass.mCount && budget > 0; ++at) {
          SPassPiece& piece = pass.mPieces[at];
          pass.mCurrent.store(at + 1, std::memory_order_seq_cst);
          if (pass.mStopAt.load(std::memory_order_seq_cst) <= at) {
            break;
          }
          piece.mBudgetBefore = budget;
          piece.mFirstProbe = pass.mProbes.size();
          piece.mFirstCluster = pass.mClusters.size();
          piece.mAtCluster = false;
          if (piece.mRecorded >= 0) {
            if (budget <= piece.mRecorded) {
              break;
            }
            budget -= piece.mRecorded;
            piece.mBudgetAfter = budget;
            ++pass.mRan;
            continue;
          }
          CAiPathFinder& finder = pass.mExpected ? *pass.mAsked : *piece.mFinder;
          tAheadTraveler = &finder;
          tReplayProbes = &pass.mProbes;
          tReplayClusters = &pass.mClusters;
          tAheadCancel = &pass.mCancel;
          scfa::HaStar::tClusterAhead = true;
          scfa::HaStar::tClusterAheadStopped = false;
          PathQueue::ImplBase& search = piece.mBegins ? *pass.mSearch : *pass.mSerial;
          if (piece.mBegins) {
            search.BeginQueryAhead(finder, *pass.mOwner);
          } else {
            pass.mUndoBudget = search.mBudget;
            pass.mUndoExpandCount = search.mExpandCount;
            pass.mUndoClosestCell = search.mClosestCell;
            pass.mUndoClosestDistance = search.mClosestDistance;
            pass.mUndoCapTryAt = search.mCapTryAt;
            search.NoteUndo(pass.mUndo);
            pass.mTouched = true;
          }
          search.mBudget = budget;
          scfa::HaStar::SPrivateClusters* own = nullptr;
          SAheadMark mark;
          if (pass.mBuildClusters) {
            piece.mPrivate = 0;
            while (piece.mPrivate < pass.mPrivateUsed && pass.mPrivate[piece.mPrivate]->mMap != search.mClusterMap) {
              ++piece.mPrivate;
            }
            if (piece.mPrivate == pass.mPrivateUsed) {
              if (pass.mPrivateUsed == pass.mPrivate.size()) {
                pass.mPrivate.push_back(std::make_unique<scfa::HaStar::SPrivateClusters>());
              }
              pass.mPrivate[pass.mPrivateUsed++]->mMap = nullptr;
            }
            own = pass.mPrivate[piece.mPrivate].get();
            own->Begin(*search.mClusterMap, pass.mClusters);
            piece.mBuiltFrom = piece.mBuiltTo = own->mCount;
            piece.mAskedFrom = piece.mAskedTo = own->mAsked.size();
            piece.mUsedFrom = piece.mUsedTo = own->mUsed.size();
            scfa::HaStar::tPrivateClusters = own;
            tAheadMark = &mark;
          }
          PathQueue::ImplBase::Step step;
          {
            const TraversePassScope traversePass(&finder);
            step = search.WorkOnce(search);
          }
          const bool atCluster = scfa::HaStar::tClusterAheadStopped;
          LeaveSearch();
          if (pass.mCancel.load(std::memory_order_relaxed)) {
            break;
          }
          if (atCluster) {
            // The expansion that met the cluster is given back: the search on its turn starts there.
            search.mBudget = own != nullptr ? mark.mBudget : search.mBudget + 1;
            --search.mExpandCount;
            if (own != nullptr) {
              own->mCount = mark.mBuilt;
              own->mAsked.resize(mark.mAsked);
            }
          }
          if (own != nullptr) {
            piece.mBuiltTo = own->mCount;
            piece.mAskedTo = own->mAsked.size();
            piece.mUsedTo = own->mUsed.size();
          }
          {
            std::uint32_t* const reads = pass.mClusters.data();
            fa::sort(reads + piece.mFirstCluster, reads + pass.mClusters.size(), std::less<>{});
            const auto first = pass.mClusters.begin() + static_cast<std::ptrdiff_t>(piece.mFirstCluster);
            pass.mClusters.erase(std::unique(first, pass.mClusters.end()), pass.mClusters.end());
          }
          budget = search.mBudget;
          piece.mBudgetAfter = budget;
          piece.mExpandCount = search.mExpandCount;
          piece.mPathCap = search.mPathCap;
          piece.mClosestCell = search.mClosestCell;
          piece.mClosestDistance = search.mClosestDistance;
          piece.mClusterMap = search.mClusterMap;
          piece.mStep = step;
          piece.mAtCluster = atCluster;
          ++pass.mRan;
          if (step == PathQueue::ImplBase::Step::BudgetExhausted) {
            break;
          }
          fa::vector<SOCellPos> cells;
          (void)search.BuildPath(search.mClosestCell, cells);
          piece.mCells.assign(cells.begin(), cells.end());
        }
      } catch (...) {
        LeaveSearch(); // the pieces before the one that failed stand
      }
      if (pass.mSerial != nullptr) {
        pass.mSerial->EndUndo();
      }
    }

    /**
     * The search in flight stands again where the queue left it.
     */
    static void PutBack(
      SPass& pass
    ) noexcept
    {
      if (!pass.mTouched) {
        return;
      }
      pass.mTouched = false;
      PathQueue::ImplBase& search = *pass.mSerial;
      search.Undo(pass.mUndo);
      search.mBudget = pass.mUndoBudget;
      search.mExpandCount = pass.mUndoExpandCount;
      search.mClosestCell = pass.mUndoClosestCell;
      search.mClosestDistance = pass.mUndoClosestDistance;
      search.mCapTryAt = pass.mUndoCapTryAt;
      ++PassStats().mPutBack;
    }

    static void LeaveSearch() noexcept
    {
      tAheadTraveler = nullptr;
      tReplayProbes = nullptr;
      tReplayClusters = nullptr;
      tAheadCancel = nullptr;
      tAheadMark = nullptr;
      scfa::HaStar::tPrivateClusters = nullptr;
      scfa::HaStar::tClusterAhead = false;
      scfa::HaStar::tClusterAheadStopped = false;
    }

    /**
     * Queues one job per queue that has work, in the armies' order.
     */
    static void LaunchPasses(
      Sim& sim
    )
    {
      constexpr std::size_t kMaxPieces = 32;
      if (!sim_PathAheadAcrossTicks || !scfa::AStarFlatNodeTableEnabled() || FLOW_LogLongSearches() > 0) {
        return;
      }
      std::int32_t budget = 2500;
      (void)ReadSimConVarValue<int>(&sim, "path_ArmyBudget", budget);
      if (budget <= 0) {
        return;
      }
      CSimJobStream& stream = CSimJobStream::Get();
      const bool records = sim_PathReplay;
      std::size_t used = 0;
      for (CArmyImpl* const army : sim.mArmiesList) {
        PathQueue* const queue = army != nullptr ? army->PathFinder : nullptr;
        if (queue == nullptr || !queue->mImpl || queue->mImpl->mOwner == nullptr) {
          continue;
        }
        PathQueue::Impl& impl = *queue->mImpl;
        const bool continues = !impl.mBase.mTraveler.empty();
        if (!continues && impl.mPendingTravelers.empty()) {
          continue;
        }
        if (used == sPasses.size()) {
          sPasses.push_back(std::make_unique<SPass>());
        }
        SPass* const pass = sPasses[used].get();
        pass->mQueue = queue;
        pass->mCount = 0;
        pass->mContinues = continues;
        const auto add = [&](IPathTraveler* const traveler, const bool begins) {
          auto* const finder = dynamic_cast<CAiPathFinder*>(traveler);
          if (finder == nullptr) {
            return false;
          }
          if (pass->mCount == pass->mPieces.size()) {
            pass->mPieces.emplace_back();
          }
          SPassPiece& piece = pass->mPieces[pass->mCount];
          if (!CaptureReplayInputs(*finder, *impl.mOwner, piece.mInputs)) {
            return false;
          }
          piece.mFinder = finder;
          piece.mBegins = begins;
          piece.mRecorded = -1;
          if (begins && records) {
            const SReplayRecord* const record = FindReplayRecord(piece.mInputs, HashReplayInputs(piece.mInputs));
            piece.mRecorded = record != nullptr ? record->mExpansions : -1;
          }
          (void)scfa::HaStar::ClusterDirtyStampsFor(
            *static_cast<const scfa::HaStar::ClusterMap*>(piece.mInputs.mClusterMap)
          );
          ++pass->mCount;
          return true;
        };
        if (continues && !add(impl.mBase.mTraveler.front(), false)) {
          continue;
        }
        for (IPathTraveler* const traveler : impl.mPendingTravelers) {
          if (pass->mCount == kMaxPieces || !add(traveler, true)) {
            break;
          }
        }
        if (pass->mCount == 0) {
          continue;
        }
        pass->mSerial = &impl.mBase;
        Launch(*pass, *impl.mOwner, budget);
        ++PassStats().mLaunched;
        ++used;
      }
      stream.Publish();
      if (sim_PathAheadExpected) {
        LaunchExpected(sim, budget);
      }
    }

    /**
     * Hands a pass whose pieces are set up to the workers.
     */
    static void Launch(
      SPass& pass,
      PathTables& owner,
      const std::int32_t budget
    )
    {
      pass.mOwner = &owner;
      pass.mRan = 0;
      pass.mProbes.clear();
      pass.mClusters.clear();
      pass.mPrivateUsed = 0;
      pass.mBuildClusters = sim_PathAheadDirtyClusters;
      pass.mBudget = budget;
      pass.mDirtySerial = scfa::HaStar::gClusterDirtySerial;
      pass.mMapEpoch = scfa::HaStar::gClusterMapEpoch;
      pass.mSettledHere = false;
      pass.mTakeLimit = pass.mCount;
      pass.mCurrent.store(0, std::memory_order_relaxed);
      pass.mStopAt.store(pass.mCount, std::memory_order_relaxed);
      pass.mCancel.store(false, std::memory_order_relaxed);
      pass.mTouched = false;
      pass.mRecordAsked = false;
      pass.mLaunched = true;
      pass.mTicket = CSimJobStream::Get().Enqueue(&RunPass, &pass);
    }

    /**
     * Whether `inputs`' search needs no job: a short one that a record will most likely serve. The long ones get one,
     * for the case that the record doesn't hold.
     */
    [[nodiscard]] static bool LeftToARecord(
      const SReplayInputs& inputs
    )
    {
      constexpr std::int32_t kShort = 200;
      if (!sim_PathReplay) {
        return false;
      }
      const SReplayRecord* const record = FindReplayRecord(inputs, HashReplayInputs(inputs));
      return record != nullptr && record->mExpansions < kShort;
    }

    /**
     * A finder that copies what a search reads from another one; `LaunchLone` takes it and leaves another one here.
     */
    static CAiPathFinder*& Copied()
    {
      static CAiPathFinder* finder = new CAiPathFinder(); // never freed, as the passes are not
      return finder;
    }

    /**
     * A pass of `sExpected` that is not in use, or null.
     */
    [[nodiscard]] static SPass* FreeLone()
    {
      constexpr std::size_t kMaxLone = 64;
      const CSimJobStream& stream = CSimJobStream::Get();
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        if (!pass->mKept && !pass->mLaunched && stream.IsDone(pass->mTicket)) {
          return pass.get();
        }
      }
      if (sExpected.size() == kMaxLone) {
        return nullptr;
      }
      SPass* const pass = sExpected.emplace_back(std::make_unique<SPass>()).get();
      pass->mPieces.emplace_back();
      pass->mAsked = new CAiPathFinder();
      pass->mExpected = true;
      pass->mCount = 1;
      return pass;
    }

    /**
     * Hands the search of `Copied()`, a copy of `finder` with these inputs, to the workers.
     */
    static void LaunchLone(
      SPass& pass,
      CAiPathFinder& finder,
      const PathQueue& queue,
      const SReplayInputs& inputs,
      const std::int32_t budget,
      const bool next
    )
    {
      (void)scfa::HaStar::ClusterDirtyStampsFor(*static_cast<const scfa::HaStar::ClusterMap*>(inputs.mClusterMap));
      std::swap(pass.mAsked, Copied());
      SPassPiece& piece = pass.mPieces[0];
      piece.mInputs = inputs;
      piece.mFinder = &finder;
      piece.mBegins = true;
      piece.mRecorded = -1;
      pass.mQueue = &queue;
      pass.mNext = next;
      Launch(pass, *queue.mImpl->mOwner, budget);
      CSimJobStream::Get().Publish(); // one search is a large job: a worker takes it now
    }

    /**
     * sim_PathAheadExpected: the search `navigator` will ask for in `stepsLeft` ticks, this one counted, gets a job.
     */
    static void Expect(
      const CAiPathNavigator& navigator,
      const std::int32_t budget,
      const std::int32_t stepsLeft
    )
    {
      const bool next = stepsLeft > 1;
      static CAiPathNavigator* const copy = new CAiPathNavigator(); // never freed, as the passes are not
      SPass* kept = nullptr;
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        if (pass->mKept && pass->mPieces[0].mFinder == navigator.mPathFinder) {
          kept = pass.get();
          kept->mKept = false;
        }
      }
      const auto* const queue = static_cast<const PathQueue*>(navigator.mPathFinder->mPathQueueProxy);
      if (queue == nullptr || !queue->mImpl || queue->mImpl->mOwner == nullptr) {
        return;
      }
      SReplayInputs inputs;
      if (
        !navigator.WouldAsk(*copy, *Copied(), stepsLeft) ||
        !CaptureReplayInputs(*Copied(), *queue->mImpl->mOwner, inputs) || LeftToARecord(inputs)
      ) {
        return;
      }
      SPassStats& stats = PassStats();
      if (kept != nullptr) {
        if (std::memcmp(&inputs, &kept->mPieces[0].mInputs, sizeof(inputs)) != 0) {
          ++stats.mExpectedMoved;
        } else if (ReadsHold(*kept, 0, *Copied())) {
          kept->mLaunched = true;
          kept->mNext = next;
          ++stats.mExpectedKept;
          return;
        } else {
          ++stats.mExpectedOld;
        }
      }
      if (SPass* const pass = FreeLone(); pass != nullptr) {
        LaunchLone(*pass, *navigator.mPathFinder, *queue, inputs, budget, next);
        ++(next ? stats.mExpectedNext : stats.mExpected);
      }
    }

    /**
     * sim_PathAheadQueued: `finder` was just queued: its search gets a job, unless a record will serve it.
     */
    static void Ask(
      CAiPathFinder& finder,
      const PathQueue& queue
    )
    {
      SReplayInputs inputs;
      if (!CaptureReplayInputs(finder, *queue.mImpl->mOwner, inputs)) {
        return;
      }
      if (LeftToARecord(inputs)) {
        ++Phase().mSkippedRecorded;
        return;
      }
      SPass* const pass = FreeLone();
      if (pass == nullptr) {
        return;
      }
      std::int32_t budget = 2500;
      (void)ReadSimConVarValue<int>(finder.mSim, "path_ArmyBudget", budget);
      Copied()->CopySearchInputs(finder);
      LaunchLone(*pass, finder, queue, inputs, budget, false);
      ++PassStats().mAsked;
    }

    /**
     * sim_PathAheadExpected: the searches that watched navigators will ask for on this tick and on the next.
     */
    static void LaunchExpected(
      const Sim& sim,
      const std::int32_t budget
    )
    {
      const std::uint64_t phase = Phase().mPhases;
      std::erase_if(sWatched, [&](const SWatched& watched) {
        if (watched.mUntil >= phase) {
          return false;
        }
        watched.mNavigator->mAheadWatched = false;
        return true;
      });
      PassStats().mWatched += sWatched.size();
      // Those of this tick first, in the armies' order; then those of the next one, for the end of this phase.
      for (std::int32_t stepsLeft = 1; stepsLeft <= 2; ++stepsLeft) {
        for (const CArmyImpl* const army : sim.mArmiesList) {
          for (const SWatched& watched : sWatched) {
            const CAiPathFinder* const finder = watched.mNavigator->mPathFinder;
            if (finder != nullptr && finder->mUnit != nullptr && finder->mUnit->ArmyRef == army) {
              Expect(*watched.mNavigator, budget, stepsLeft);
            }
          }
        }
      }
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        pass->mKept = false;
      }
    }

    /**
     * `finder` was just queued: whether the search expected of it is the one it asks for (else that one is dropped).
     */
    [[nodiscard]] static bool AskedAsExpected(
      const CAiPathFinder& finder
    )
    {
      SPass* const pass = ExpectedPass(&finder);
      if (pass == nullptr) {
        return false;
      }
      SReplayInputs now;
      if (
        CaptureReplayInputs(finder, *pass->mOwner, now) &&
        std::memcmp(&now, &pass->mPieces[0].mInputs, sizeof(now)) == 0
      ) {
        ++PassStats().mExpectedAsked;
        return true;
      }
      ++PassStats().mExpectedOther;
      Forget(*pass);
      return false;
    }

    enum class ETake
    {
      No,
      Taken,
      Later, // it still runs, and the queue may be left
    };

    /**
     * On the army's turn: takes the search expected of the queue's next finder, waiting for its end when it runs.
     */
    [[nodiscard]] static ETake TakeExpected(
      PathQueue& queue,
      int& budget,
      const bool records,
      const bool mayLeave
    )
    {
      PathQueue::Impl& impl = *queue.mImpl;
      if (!Phase().mActive || !impl.mBase.mTraveler.empty() || impl.mPendingTravelers.empty()) {
        return ETake::No;
      }
      SPass* const pass = ExpectedPass(impl.mPendingTravelers.front());
      if (pass == nullptr) {
        return ETake::No;
      }
      CSimJobStream& stream = CSimJobStream::Get();
      SPassStats& stats = PassStats();
      if (!stream.IsDone(pass->mTicket)) {
        const SReplayRecord* expected = nullptr;
        if (records && !pass->mRecordAsked && PathQueueReplay::TryTake(impl, budget, expected)) {
          Forget(*pass);
          return ETake::Taken;
        }
        pass->mRecordAsked = true;
        if (mayLeave) {
          return ETake::Later;
        }
        if (stream.TryDrop(pass->mTicket)) {
          pass->mLaunched = false;
          ++stats.mExpectedDropped;
          return ETake::No;
        }
        // GUARDED(platform):
        // https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-of-the-engine
        {
          const auto before = std::chrono::steady_clock::now();
          stream.Finish(pass->mTicket);
          ++stats.mExpectedWaited;
          stats.mExpectedWaitNs += static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - before).count()
          );
        }
      }
      pass->mLaunched = false; // taken or refused once
      const std::uint64_t taken = stats.mTaken;
      const std::uint64_t recorded = stats.mRecordsServed;
      const std::int32_t before = budget;
      TakePieces(*pass, impl, budget, records);
      if (stats.mTaken != taken) {
        ++stats.mExpectedTaken;
        stats.mExpectedTakenExpansions += static_cast<std::uint64_t>(before - budget);
        return ETake::Taken;
      }
      return stats.mRecordsServed != recorded ? ETake::Taken : ETake::No;
    }

    /**
     * sim_PathWorkLater: a queue whose turn has passed.
     */
    struct SWaiting
    {
      PathQueue* mQueue = nullptr;
      int mBudget = 0;
      std::vector<std::uint8_t> mBytes;    // fed to the checksum after this turn and before the next queue's
      std::vector<std::uint64_t> mAnswers; // sim_PathWorkLaterCheck
    };
    static inline std::vector<SWaiting> sWaiting; // reused: the first sWaitingCount count
    static inline std::size_t sWaitingCount = 0;
    static inline bool sServingWaiting = false;
    static inline scfa::MD5Context* sChecksum = nullptr;

    [[nodiscard]] static bool WorkWaits(
      const void* const queue
    )
    {
      for (std::size_t i = 0; i < sWaitingCount; ++i) {
        if (sWaiting[i].mQueue == queue) {
          return true;
        }
      }
      return false;
    }

    /**
     * sim_PathWorkLaterCheck: the cells around the queued finders and their goals, with their traversability now.
     */
    static void AskAnswers(
      const PathQueue& queue,
      std::vector<std::uint64_t>& answers
    )
    {
      answers.clear();
      constexpr int kReach = 12;
      constexpr std::size_t kFinders = 4;
      std::size_t finders = 0;
      const auto ask = [&](const IPathTraveler* const traveler) {
        const auto* const finder = dynamic_cast<const CAiPathFinder*>(traveler);
        if (finder == nullptr || finder->mUnit == nullptr || finders++ == kFinders) {
          return finder != nullptr;
        }
        answers.push_back(reinterpret_cast<std::uintptr_t>(finder) | (std::uint64_t{1} << 63));
        const auto around = [&](const int x, const int z) {
          for (int dz = -kReach; dz <= kReach; ++dz) {
            for (int dx = -kReach; dx <= kReach; ++dx) {
              const SOCellPos cell{static_cast<std::int16_t>(x + dx), static_cast<std::int16_t>(z + dz)};
              if (finder->SearchInBounds(cell)) {
                answers.push_back(
                  std::bit_cast<std::uint32_t>(cell) | (finder->CanTraverseCell(cell) ? std::uint64_t{1} << 32 : 0u)
                );
              }
            }
          }
        };
        around(finder->mAnchorCell.x, finder->mAnchorCell.z);
        around(finder->mGoal.minX, finder->mGoal.minZ);
        return true;
      };
      const PathQueue::ImplBase& base = queue.mImpl->mBase;
      if (!base.mTraveler.empty()) {
        (void)ask(base.mTraveler.front());
      }
      for (const IPathTraveler* const traveler : queue.mImpl->mPendingTravelers) {
        if (finders > kFinders || !ask(traveler)) {
          break;
        }
      }
    }

    static void CompareAnswers(
      SWaiting& waiting
    )
    {
      static std::vector<std::uint64_t> now;
      AskAnswers(*waiting.mQueue, now);
      if (now != waiting.mAnswers && ++PassStats().mLaterMismatches <= 50u) {
        std::size_t at = 0;
        while (at < now.size() && at < waiting.mAnswers.size() && now[at] == waiting.mAnswers[at]) {
          ++at;
        }
        const SOCellPos cell =
          std::bit_cast<SOCellPos>(static_cast<std::uint32_t>(at < now.size() ? now[at] : std::uint64_t{0}));
        scfa::Warnf(
          "PATHLATER mismatch: answer %zu of %zu/%zu, cell %d,%d",
          at,
          now.size(),
          waiting.mAnswers.size(),
          cell.x,
          cell.z
        );
      }
    }

    /**
     * The queues whose turn has passed are served in order; without `all` until one's next search still runs.
     */
    static void ServeWaiting(
      const bool all
    )
    {
      if (sWaitingCount == 0u || sServingWaiting || (!all && sim_PathWorkLaterCheck)) {
        return;
      }
      sServingWaiting = true;
      gPathWorkWaits.store(false, std::memory_order_relaxed);
      scfa::MD5Context::sHeld.store(nullptr, std::memory_order_relaxed);
      std::size_t served = 0;
      for (; served < sWaitingCount; ++served) {
        SWaiting& waiting = sWaiting[served];
        if (sim_PathWorkLaterCheck) {
          CompareAnswers(waiting);
        }
        if (all) {
          waiting.mQueue->Work(waiting.mBudget);
        } else if (!waiting.mQueue->WorkWhileReady(waiting.mBudget)) {
          if (sim_PathWorkLaterCheck) {
            AskAnswers(*waiting.mQueue, waiting.mAnswers);
          }
          break;
        }
        sChecksum->Update(static_cast<const void*>(waiting.mBytes.data()), waiting.mBytes.size());
      }
      std::rotate(
        sWaiting.begin(),
        sWaiting.begin() + static_cast<std::ptrdiff_t>(served),
        sWaiting.begin() + static_cast<std::ptrdiff_t>(sWaitingCount)
      );
      sWaitingCount -= served;
      Hold();
      sServingWaiting = false;
    }

    /**
     * What is fed to the checksum from here on belongs behind the last waiting queue.
     */
    static void Hold()
    {
      gPathWorkWaits.store(sWaitingCount != 0u, std::memory_order_relaxed);
      scfa::MD5Context::sHeld.store(sWaitingCount != 0u ? sChecksum : nullptr, std::memory_order_relaxed);
      scfa::MD5Context::sHeldBytes = sWaitingCount != 0u ? &sWaiting[sWaitingCount - 1].mBytes : nullptr;
    }

    static void FinishArmyWork()
    {
      if (!IsSimWorkerThread() && sWaitingCount != 0u && !sServingWaiting) {
        ++PassStats().mLaterBarriers;
        ServeWaiting(true);
      }
    }

    [[nodiscard]] static bool HasNoWork(
      const PathQueue& queue
    )
    {
      return queue.mImpl->mBase.mTraveler.empty() && queue.mImpl->mPendingTravelers.empty();
    }

    /**
     * A search that fails may choose the other footprint for a unit that favours water, and the steering of a later
     * army's units reads that footprint as often as it meets the unit: a queue with such a unit doesn't wait.
     */
    [[nodiscard]] static bool MayWait(
      const PathQueue& queue
    )
    {
      const auto plain = [](const IPathTraveler* const traveler) {
        const auto* const finder = dynamic_cast<const CAiPathFinder*>(traveler);
        return finder != nullptr && (finder->mUnit == nullptr || !finder->mUnit->IsInCategory("FAVORSWATER"));
      };
      const PathQueue::ImplBase& base = queue.mImpl->mBase;
      if (!base.mTraveler.empty() && !plain(base.mTraveler.front())) {
        return false;
      }
      for (const IPathTraveler* const traveler : queue.mImpl->mPendingTravelers) {
        if (!plain(traveler)) {
          return false;
        }
      }
      return true;
    }

    static void ArmyWork(
      Sim& sim,
      PathQueue& queue,
      int budget
    )
    {
      if (
        !Phase().mActive || !sim_PathWorkLater || !sim_PathAheadAcrossTicks || sim.IsSyncLogOn() ||
        queue.mImpl == nullptr
      ) {
        FinishArmyWork();
        queue.Work(budget);
        return;
      }
      ServeWaiting(false);
      if (
        sim_PathWorkLaterCheck ? HasNoWork(queue) && sWaitingCount == 0u
                               : sWaitingCount == 0u && queue.WorkWhileReady(budget)
      ) {
        return;
      }
      if (!MayWait(queue)) {
        FinishArmyWork();
        queue.Work(budget);
        return;
      }
      if (sWaitingCount == sWaiting.size()) {
        sWaiting.emplace_back();
      }
      SWaiting& waiting = sWaiting[sWaitingCount++];
      waiting.mQueue = &queue;
      waiting.mBudget = budget;
      waiting.mBytes.clear();
      if (sim_PathWorkLaterCheck) {
        AskAnswers(queue, waiting.mAnswers);
      }
      sChecksum = &sim.mContext;
      Hold();
      ++PassStats().mLater;
    }

    /**
     * The sim thread is about to write `finder`: no job reads it any more, and no search of it is taken.
     */
    static void PassFinderWrite(
      const CAiPathFinder& finder
    )
    {
      SPass* const pass = LaunchedPass(static_cast<const PathQueue*>(finder.mPathQueueProxy));
      if (pass == nullptr) {
        return;
      }
      for (std::size_t at = 0; at < pass->mTakeLimit; ++at) {
        if (pass->mPieces[at].mFinder != &finder) {
          continue;
        }
        pass->mTakeLimit = at;
        pass->mStopAt.store(at, std::memory_order_seq_cst);
        if (pass->mCurrent.load(std::memory_order_seq_cst) > at) {
          pass->mCancel.store(true, std::memory_order_relaxed); // in this search or a later one: of no use any more
          CSimJobStream& stream = CSimJobStream::Get();
          if (!stream.IsDone(pass->mTicket)) {
            stream.Finish(pass->mTicket);
          }
        }
        return;
      }
    }

    /**
     * Every launched pass ends now: those no worker has started run here, the last ones first.
     */
    static void SettlePasses()
    {
      CSimJobStream& stream = CSimJobStream::Get();
      bool any = false;
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        // Here such a search would cost what it costs its queue: it is left to it.
        if (pass->mLaunched && !stream.IsDone(pass->mTicket) && stream.TryDrop(pass->mTicket)) {
          pass->mLaunched = false;
          ++PassStats().mBarrierDrops;
        }
      }
      for (std::size_t i = sPasses.size(); i > 0; --i) {
        SPass& pass = *sPasses[i - 1];
        if (pass.mLaunched && !stream.IsDone(pass.mTicket)) {
          any = true;
          const std::uint64_t before = stream.Stats().mStolen;
          stream.Finish(pass.mTicket);
          pass.mSettledHere = stream.Stats().mStolen != before;
          PassStats().mSettledHere += pass.mSettledHere ? 1u : 0u;
        }
      }
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        if (pass->mLaunched && !stream.IsDone(pass->mTicket)) {
          any = true;
          if (pass->mNext) {
            Forget(*pass); // not waited for: there is time for it on the next tick
          } else {
            stream.Finish(pass->mTicket);
          }
        }
      }
      PassStats().mSettles += any ? 1u : 0u;
    }

    /**
     * The sim thread is about to write what searches read: the running passes end first.
     */
    static void PassBarrier(
      const EPathAheadWrite cause
    )
    {
      if (cause != EPathAheadWrite::ClusterMap) {
        SettlePasses();
        return;
      }
      // Inside a search of this thread: a pass no worker has started can't run here.
      CSimJobStream& stream = CSimJobStream::Get();
      ForEachPass([&](SPass& pass) {
        if (!pass.mLaunched || stream.IsDone(pass.mTicket)) {
          return;
        }
        if (stream.TryDrop(pass.mTicket)) {
          pass.mLaunched = false;
          ++PassStats().mBarrierDrops;
          return;
        }
        if (pass.mNext) {
          Forget(pass);
          return;
        }
        stream.Finish(pass.mTicket);
        ++PassStats().mBarrierWaits;
      });
    }

    /**
     * Whether everything `piece` read is the same now.
     */
    [[nodiscard]] static bool PieceHolds(
      const SPass& pass,
      const std::size_t at
    )
    {
      const SPassPiece& piece = pass.mPieces[at];
      SReplayInputs now;
      if (
        !CaptureReplayInputs(*piece.mFinder, *pass.mOwner, now) || std::memcmp(&now, &piece.mInputs, sizeof(now)) != 0
      ) {
        ++PassStats().mInputs;
        return false;
      }
      return ReadsHold(pass, at, *piece.mFinder);
    }

    /**
     * Whether every cluster and every answer `piece` read is the same now, asked of `finder`.
     */
    [[nodiscard]] static bool ReadsHold(
      const SPass& pass,
      const std::size_t at,
      const CAiPathFinder& finder
    )
    {
      const SPassPiece& piece = pass.mPieces[at];
      if (pass.mMapEpoch != scfa::HaStar::gClusterMapEpoch) {
        ++PassStats().mClusters;
        return false;
      }
      // Always asked, whatever was written since: the answers hang on the states, orders and layers of the units near a
      // cell as well, and those change without a call of PATH_AheadBarrier.
      const bool last = at + 1 == pass.mRan;
      const auto& map = *static_cast<const scfa::HaStar::ClusterMap*>(piece.mInputs.mClusterMap);
      const scfa::HaStar::ClusterDirtyStamps& stamps = scfa::HaStar::ClusterDirtyStampsFor(map);
      const std::size_t clusters = last ? pass.mClusters.size() : pass.mPieces[at + 1].mFirstCluster;
      for (std::size_t i = piece.mFirstCluster; i < clusters; ++i) {
        const std::uint32_t read = pass.mClusters[i];
        if (read == kWholeMapCleanRead) { // sim_PathCapEarly
          if (!PathCapProof::IsWholeMapClean(map)) {
            ++PassStats().mClusters;
            return false;
          }
          continue;
        }
        const int level = static_cast<int>(read >> 24);
        const std::uint32_t index = read & 0x00FFFFFFu;
        const std::vector<std::uint32_t>& row = stamps.mLevels[level];
        const auto width = static_cast<std::uint32_t>(map.mLevels[level].mWidth);
        if (
          index >= row.size() || row[index] > pass.mDirtySerial ||
          !scfa::HaStar::ClusterIsClean(map, level, static_cast<int>(index % width), static_cast<int>(index / width))
        ) {
          ++PassStats().mClusters;
          return false;
        }
      }
      const std::size_t probes = last ? pass.mProbes.size() : pass.mPieces[at + 1].mFirstProbe;
      for (std::size_t i = piece.mFirstProbe; i < probes; ++i) {
        const std::uint64_t probe = pass.mProbes[i];
        const auto key = static_cast<std::uint32_t>(probe);
        SOCellPos cell;
        std::memcpy(&cell, &key, sizeof(cell));
        if (finder.CanTraverseCell(cell) != ((probe >> 32) != 0u)) {
          ++PassStats().mProbes;
          return false;
        }
      }
      if (pass.mBuildClusters) {
        const scfa::HaStar::SPrivateClusters& own = *pass.mPrivate[piece.mPrivate];
        if (!own.UsedAreThere(piece.mUsedFrom, piece.mUsedTo) || !own.Holds(piece.mBuiltFrom, piece.mBuiltTo)) {
          ++PassStats().mClusters;
          return false;
        }
      }
      return true;
    }

    /**
     * sim_PathAheadAcrossTicksCheck: runs the piece's `expansions` on the queue's own state and compares; its clusters
     * are in the map by now.
     */
    static void CheckPiece(
      const SPass& pass,
      const std::size_t at,
      PathQueue::ImplBase& base,
      const std::int32_t expansions
    )
    {
      const SPassPiece& piece = pass.mPieces[at];
      const bool cut = piece.mStep == PathQueue::ImplBase::Step::BudgetExhausted;
      // A search that ends, or stands before a cluster, needs one more than it spends to come that far.
      base.mBudget = expansions + (cut && !piece.mAtCluster ? 0 : 1);
      PathQueue::ImplBase::Step step;
      {
        const TraversePassScope traversePass(base.CurrentTraveler());
        step = base.WorkOnce(base);
      }
      const std::int32_t left = base.mBudget;
      if (piece.mAtCluster) {
        --base.mExpandCount;
      }
      bool same = step == piece.mStep && left == (cut ? 0 : 1) && base.mExpandCount == piece.mExpandCount &&
        base.mPathCap == piece.mPathCap && base.mClusterMap == piece.mClusterMap &&
        std::memcmp(&base.mClosestCell, &piece.mClosestCell, sizeof(SOCellPos)) == 0 &&
        std::memcmp(&base.mClosestDistance, &piece.mClosestDistance, sizeof(float)) == 0;
      if (step == PathQueue::ImplBase::Step::BudgetExhausted) {
        same = same && base.SameSearchAs(piece.mBegins ? *pass.mSearch : *pass.mCheckSearch);
      } else {
        fa::vector<SOCellPos> cells;
        (void)base.BuildPath(base.mClosestCell, cells);
        same = same && cells.size() == piece.mCells.size() &&
          (cells.empty() || std::memcmp(&cells[0], piece.mCells.data(), cells.size() * sizeof(SOCellPos)) == 0);
      }
      ++PassStats().mChecked;
      if (!same && ++PassStats().mMismatches <= 50u) {
        scfa::Warnf(
          "PATHPASS mismatch: piece %zu begins %d step %d/%d left %d of %d expansions %d/%d at cluster %d built %zu",
          at,
          piece.mBegins ? 1 : 0,
          static_cast<int>(step),
          static_cast<int>(piece.mStep),
          static_cast<int>(left),
          static_cast<int>(expansions),
          static_cast<int>(base.mExpandCount),
          static_cast<int>(piece.mExpandCount),
          piece.mAtCluster ? 1 : 0,
          piece.mBuiltTo - piece.mBuiltFrom
        );
      }
    }

    /**
     * On the army's turn, before `Work`'s loop: takes the pass run ahead, search by search, while everything each read
     * is the same now. Returns with `budget` and the queue as the loop would have left them there.
     */
    [[nodiscard]] static ETake TakePass(
      PathQueue& queue,
      int& budget,
      const bool records,
      const bool mayLeave
    )
    {
      if (!Phase().mActive) {
        return ETake::No;
      }
      SPass* const launched = LaunchedPass(&queue);
      if (launched == nullptr) {
        return ETake::No;
      }
      SPass& pass = *launched;
      CSimJobStream& stream = CSimJobStream::Get();
      if (mayLeave && !stream.IsDone(pass.mTicket)) {
        return ETake::Later;
      }
      pass.mLaunched = false; // taken or refused once
      if (!stream.IsDone(pass.mTicket)) {
        if (stream.TryDrop(pass.mTicket)) {
          ++PassStats().mDropped;
          return ETake::No;
        }
        stream.Finish(pass.mTicket);
        ++PassStats().mWaited;
      }
      const auto handedOver = [] {
        return PassStats().mTaken + PassStats().mRecordsServed;
      };
      const std::uint64_t before = handedOver();
      TakePieces(pass, *queue.mImpl, budget, records);
      PassStats().mSettledRefused += pass.mSettledHere && handedOver() - before < pass.mRan ? 1u : 0u;
      PutBack(pass);
      return ETake::Taken;
    }

    static void TakePieces(
      SPass& pass,
      PathQueue::Impl& impl,
      int& budget,
      const bool records
    )
    {
      PathQueue::ImplBase& base = impl.mBase;
      for (std::size_t at = 0; at < pass.mRan; ++at) {
        if (at >= pass.mTakeLimit) {
          ++PassStats().mStale;
          return;
        }
        const SPassPiece& piece = pass.mPieces[at];
        const IPathTraveler* const next = !base.mTraveler.empty() ? base.mTraveler.front()
          : !impl.mPendingTravelers.empty()                       ? impl.mPendingTravelers.front()
                                                                  : nullptr;
        if (piece.mBegins != base.mTraveler.empty() || next != static_cast<const IPathTraveler*>(piece.mFinder)) {
          ++PassStats().mNotFront;
          return;
        }
        // More is fine: a cluster the pass rebuilt may be there already. Less is when the search ends within it.
        if (
          budget < piece.mBudgetBefore &&
          (piece.mStep == PathQueue::ImplBase::Step::BudgetExhausted || piece.mRecorded >= 0 ||
           budget <= piece.mBudgetBefore - piece.mBudgetAfter)
        ) {
          ++PassStats().mBudget;
          return;
        }
        const SReplayRecord* expected = nullptr;
        if (piece.mBegins && records && PathQueueReplay::TryTake(impl, budget, expected)) {
          ++PassStats().mRecordsServed;
          continue; // the budgets are compared before the next one
        }
        if (piece.mRecorded >= 0) {
          ++PassStats().mRecordGone;
          return;
        }
        if (!PieceHolds(pass, at)) {
          return;
        }
        const bool ended = piece.mStep != PathQueue::ImplBase::Step::BudgetExhausted;
        const bool reached = piece.mStep == PathQueue::ImplBase::Step::GoalReached;
        const bool check = sim_PathAheadAcrossTicksCheck;
        if (piece.mBegins) {
          if (check) {
            base.BeginQuery(*piece.mFinder, *impl.mOwner);
          } else {
            base.mResultCells.clear();
            base.mTraveler.push_back(static_cast<IPathTraveler*>(piece.mFinder));
          }
          if (records) {
            PathQueueReplay::Begin(impl, expected);
          }
        }
        // The clusters it rebuilt for itself: the map rebuilds them now, each for its usual charge unless it is there.
        const std::size_t built = pass.mBuildClusters ? piece.mBuiltTo - piece.mBuiltFrom : 0u;
        const std::int32_t expansions =
          piece.mBudgetBefore - piece.mBudgetAfter - scfa::HaStar::kClusterCharge * static_cast<std::int32_t>(built);
        std::int32_t left = budget - expansions;
        if (built != 0u) {
          SettlePasses();
          left -= pass.mPrivate[piece.mPrivate]->Install(
            piece.mAskedFrom, piece.mAskedTo, piece.mBuiltFrom, piece.mBuiltTo, check
          );
          PassStats().mBuilt += built;
        }
        SReplayRecorder* const recorder = PathQueueReplay::BeginPass(impl, records);
        PathQueueReplay::EndPass();
        if (recorder != nullptr) {
          recorder->mFromPass = true;
          const bool last = at + 1 == pass.mRan;
          const auto probes = pass.mProbes.begin();
          const auto clusters = pass.mClusters.begin();
          recorder->mProbes.insert(
            recorder->mProbes.end(),
            probes + static_cast<std::ptrdiff_t>(piece.mFirstProbe),
            last ? pass.mProbes.end() : probes + static_cast<std::ptrdiff_t>(pass.mPieces[at + 1].mFirstProbe)
          );
          recorder->mClusters.insert(
            recorder->mClusters.end(),
            clusters + static_cast<std::ptrdiff_t>(piece.mFirstCluster),
            last ? pass.mClusters.end() : clusters + static_cast<std::ptrdiff_t>(pass.mPieces[at + 1].mFirstCluster)
          );
          for (std::size_t i = piece.mAskedFrom; pass.mBuildClusters && i < piece.mAskedTo; ++i) {
            const auto& asked = pass.mPrivate[piece.mPrivate]->mAsked[i];
            recorder->mClusters.push_back(
              PackClusterRead(asked.mLevel, asked.mX + asked.mY * piece.mClusterMap->mLevels[asked.mLevel].mWidth)
            );
          }
        }
        if (!piece.mBegins) {
          if (check) {
            pass.mCheckSearch->CopySearchFrom(base);
            PutBack(pass);
          }
          pass.mTouched = false; // the queue's own state is the one taken
        }
        if (check) {
          CheckPiece(pass, at, base, expansions);
        } else {
          base.mExpandCount = piece.mExpandCount;
          base.mPathCap = piece.mPathCap;
          base.mClosestCell = piece.mClosestCell;
          base.mClosestDistance = piece.mClosestDistance;
          base.mClusterMap = piece.mClusterMap;
        }
        bool goesOn = piece.mAtCluster;
        if (!ended && !goesOn && left > 0) {
          // The clusters cost less than planned: the expansion that found the budget spent is given back.
          ++left;
          --base.mExpandCount;
          goesOn = true;
          ++PassStats().mCheaper;
        }
        base.mBudget = left;
        budget = base.mBudget;
        ++PassStats().mTaken;
        PassStats().mContinued += piece.mBegins ? 0u : 1u;
        PassStats().mTakenExpansions += static_cast<std::uint64_t>(piece.mBudgetBefore - piece.mBudgetAfter);
        if (!ended) {
          if (!check && piece.mBegins) {
            base.SwapSearchWith(*pass.mSearch);
            base.mCapTryAt = pass.mSearch->mCapTryAt;
          }
          if (goesOn) {
            ++PassStats().mTakenAtCluster;
          } else {
            PathQueueReplay::Cut(recorder);
          }
          return;
        }
        if (check) {
          base.FinishQuery(reached);
        } else {
          base.FinishQueryWithCells(reached, piece.mCells);
        }
        std::vector<SOCellPos> cells(recorder != nullptr ? piece.mCells : std::vector<SOCellPos>());
        PathQueueReplay::Finish(recorder, base, piece.mStep, cells);
      }
    }

    static void ReportPasses()
    {
      const SPassStats& s = PassStats();
      const auto n = [](const std::uint64_t value) {
        return static_cast<unsigned long long>(value);
      };
      scfa::Logf(
        "sim_PathAheadAcrossTicks: %llu passes run ahead, on the turn %llu not started, %llu waited for; %llu searches "
        "taken (%llu expansions, %llu stand at a cluster), %llu left to a record; refused: finder written %llu, not "
        "the next %llu, budget %llu, inputs %llu, clusters %llu, answers %llu, record gone %llu; %llu passes put back; "
        "barriers: %llu ended every pass (%llu run here, %llu of them not all taken), %llu waited, %llu dropped, %llu "
        "script calls that only read let through; %llu clusters built, %llu passes with budget left; %llu queued "
        "behind; checked %llu, mismatches %llu",
        n(s.mLaunched),
        n(s.mDropped),
        n(s.mWaited),
        n(s.mTaken),
        n(s.mTakenExpansions),
        n(s.mTakenAtCluster),
        n(s.mRecordsServed),
        n(s.mStale),
        n(s.mNotFront),
        n(s.mBudget),
        n(s.mInputs),
        n(s.mClusters),
        n(s.mProbes),
        n(s.mRecordGone),
        n(s.mPutBack),
        n(s.mSettles),
        n(s.mSettledHere),
        n(s.mSettledRefused),
        n(s.mBarrierWaits),
        n(s.mBarrierDrops),
        n(s.mReadingCalls),
        n(s.mBuilt),
        n(s.mCheaper),
        n(s.mBehind),
        n(s.mChecked),
        n(s.mMismatches)
      );
    }

    static void ReportExpected()
    {
      const SPassStats& s = PassStats();
      const auto n = [](const std::uint64_t value) {
        return static_cast<unsigned long long>(value);
      };
      scfa::Logf(
        "sim_PathAheadExpected: %llu navigators watched, %llu searches run ahead, %llu a tick ahead (%llu of them "
        "kept, %llu not the same any more, %llu for another search), %llu as they were queued; %llu asked for as "
        "expected, %llu asked for otherwise; on the turn %llu not started, %llu waited for (%.1f ms); %llu taken "
        "(%llu expansions)",
        n(s.mWatched),
        n(s.mExpected),
        n(s.mExpectedNext),
        n(s.mExpectedKept),
        n(s.mExpectedOld),
        n(s.mExpectedMoved),
        n(s.mAsked),
        n(s.mExpectedAsked),
        n(s.mExpectedOther),
        n(s.mExpectedDropped),
        n(s.mExpectedWaited),
        static_cast<double>(s.mExpectedWaitNs) / 1e6,
        n(s.mExpectedTaken),
        n(s.mExpectedTakenExpansions)
      );
    }

    static void Begin(
      Sim& sim
    )
    {
      // CAiPathFinder::GetPathcap reads this setting on the workers: a sim makes a setting when it is first read, in a
      // list every thread reads. Made with the switches off too, or a save would tell them apart.
      std::int32_t unreachableSteps = 0;
      (void)ReadSimConVarValue<int>(&sim, "path_UnreachableTimeoutSearchSteps", unreachableSteps);
      SPhase& phase = Phase();
      phase.mActive = false;
      phase.mUsed = 0;
      if (
        !sim_ParallelPath || !CSimWorkerPool::ParallelEnabled() || IsSimWorkerThread() ||
        SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing) || FLOW_PathStatsWanted() || FLOW_ShadowAStar() ||
        !scfa::gAStarFastSearch || sim.mArmiesList.size() < 2u
      ) {
        return;
      }
      scfa::HaStar::gClusterWriteHook = &ClusterWriteHook;
      gPathAheadActive.store(true, std::memory_order_relaxed);
      LUA_SetCallGate(&LuaGate);
      phase.mActive = true;
      ++phase.mPhases;
      if (sim_ParallelPathWarm) {
        CSimJobStream::Get().Warm(); // the workers are awake before the first navigator queues its finder
      }
      LaunchPasses(sim);
    }

    /**
     * `finder` was just queued (CAiPathFinder::QueueSearch): its search goes to the workers.
     */
    static void Queued(
      CAiPathFinder& finder
    )
    {
      SPhase& phase = Phase();
      if (!phase.mActive || IsSimWorkerThread()) {
        return;
      }
      PathQueue* const queue = static_cast<PathQueue*>(finder.mPathQueueProxy);
      if (queue == nullptr || !queue->mImpl || queue->mImpl->mOwner == nullptr) {
        return;
      }
      if (AskedAsExpected(finder)) {
        return;
      }
      // sim_PathAheadAcrossTicks: the queue's budget most likely goes to the searches before this one.
      if (const SPass* const pass = LaunchedPass(queue); pass != nullptr) {
        const bool done = CSimJobStream::Get().IsDone(pass->mTicket);
        if (done ? pass->mRan != 0 && pass->mPieces[pass->mRan - 1].mBudgetAfter <= 0 : pass->mContinues) {
          ++PassStats().mBehind;
          return;
        }
      }
      if (sim_PathAheadQueued && sim_PathAheadAcrossTicks && scfa::AStarFlatNodeTableEnabled()) {
        if (FLOW_LogLongSearches() <= 0) {
          Ask(finder, *queue);
        }
        return;
      }
      // sim_PathReplay hands a recorded search over on its turn (or runs it there when a read changed): no job.
      if (
        sim_ParallelPathSkipRecorded && sim_PathReplay && !SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing) &&
        FLOW_LogLongSearches() <= 0
      ) {
        SReplayInputs inputs;
        if (
          CaptureReplayInputs(finder, *queue->mImpl->mOwner, inputs) &&
          FindReplayRecord(inputs, HashReplayInputs(inputs)) != nullptr
        ) {
          ++phase.mSkippedRecorded;
          return;
        }
      }
      if (phase.mUsed == phase.mJobs.size()) {
        phase.mJobs.push_back(std::make_unique<SJob>());
      }
      SJob& job = *phase.mJobs[phase.mUsed];
      ++phase.mUsed;
      finder.mAheadJob = static_cast<std::uint32_t>(phase.mUsed);
      job.mFinder = &finder;
      job.mQueue = queue;
      job.mOwner = queue->mImpl->mOwner;
      job.mQuery = SQuery{};
      job.mQuery.mFinder = &finder;
      job.mDirtyVersion = scfa::HaStar::gClusterDirtyVersion.load(std::memory_order_relaxed);
      job.mFastSearch = scfa::gAStarFastSearch;
      job.mTraverseCache = sim_PathTraverseCache;
      job.mStopped = false;
      job.mStale = false;
      job.mCancel.store(false, std::memory_order_relaxed);
      job.mTicket = CSimJobStream::Get().Enqueue(&RunJob, &job);
      CSimJobStream::Get().Publish(); // one search is a large job: a worker takes it now
      ++phase.mQueued;
    }

    /**
     * The sim thread is about to write `finder`: its job (if any) finishes first and is not taken.
     */
    static void FinderWrite(
      const CAiPathFinder& finder,
      const bool structural
    )
    {
      SPhase& phase = Phase();
      if (!phase.mActive || IsSimWorkerThread()) {
        return;
      }
      // A search reads its finder for as long as it runs (its inputs, the traveler of every traversability probe), so
      // any write to the finder waits until every search of it has ended: a job not yet started ends at once, a running
      // one at its next expansion (sim_ParallelPathCancel), and the stream's finish orders its last read before this
      // write. `structural` (the rect history, the unit) once was the only case that waited; a plain field written
      // while a search still read it was a data race even though that result was never taken.
      (void)structural;
      if (PATH_WorkWaits() && WorkWaits(finder.mPathQueueProxy)) {
        FinishArmyWork(); // another army's step: the search belongs before it
      }
      PassFinderWrite(finder);
      const auto endJob = [&phase](SJob& job) {
        if (sim_ParallelPathCancel) {
          job.mCancel.store(true, std::memory_order_relaxed);
        }
        CSimJobStream::Get().Finish(job.mTicket);
        if (!job.mStale) {
          job.mStale = true; // never taken: its finder changed after it was queued
          ++phase.mStale;
        }
      };
      if (sim_ParallelPathJobLinks) {
        if (SJob* const job = FindJob(finder); job != nullptr) {
          endJob(*job); // the ones before it ended at the write before it was queued
        }
        return;
      }
      for (std::size_t i = phase.mUsed; i > 0; --i) {
        if (SJob& job = *phase.mJobs[i - 1]; job.mFinder == &finder) {
          endJob(job);
        }
      }
    }

    /**
     * sim_ParallelPathCancel: jobs whose result will never be taken stop at their next expansion (`all`: the phase
     * ends, so every job).
     */
    static void CancelStale(
      SPhase& phase,
      const bool all
    )
    {
      if (!sim_ParallelPathCancel) {
        return;
      }
      for (std::size_t i = 0; i < phase.mUsed; ++i) {
        SJob& job = *phase.mJobs[i];
        if (all || job.mStale) {
          job.mCancel.store(true, std::memory_order_relaxed);
        }
      }
    }

    static void Barrier(
      const EPathAheadWrite cause
    ) noexcept
    {
      SPhase& phase = Phase();
      if (!phase.mActive || IsSimWorkerThread()) {
        return;
      }
      FinishArmyWork(); // sim_PathWorkLater: the queues whose turn has passed read what was there
      PassBarrier(cause);
      CSimJobStream& stream = CSimJobStream::Get();
      if (sim_ParallelPathBarrierCancel && sim_ParallelPathCancel) {
        // Not waited for: every job not yet ended is dropped or stopped, and none is taken afterwards.
        for (std::size_t i = 0; i < phase.mUsed; ++i) {
          SJob& job = *phase.mJobs[i];
          if (!stream.IsDone(job.mTicket)) {
            job.mStale = true;
            job.mCancel.store(true, std::memory_order_relaxed);
          }
        }
      }
      CancelStale(phase, false);
      const std::uint64_t before = stream.Stats().mStolen + stream.Stats().mWaited;
      try {
        stream.FinishAll();
      } catch (...) {} // each search says itself what it goes on without
      if (stream.Stats().mStolen + stream.Stats().mWaited != before) {
        ++phase.mBarriers[static_cast<int>(cause)]; // it had searches to finish
      }
    }

    static void End()
    {
      SPhase& phase = Phase();
      if (!phase.mActive) {
        return;
      }
      CancelStale(phase, true);
      ForEachPass([](SPass& pass) {
        pass.mCancel.store(true, std::memory_order_relaxed);
        pass.mKept = pass.mLaunched && pass.mNext;
        pass.mLaunched = false;
      });
      CSimJobStream::Get().Close();
      for (const std::unique_ptr<SPass>& pass : sExpected) {
        pass->mKept = pass->mKept && pass->mRan == 1u;
      }
      for (const std::unique_ptr<SPass>& pass : sPasses) {
        PutBack(*pass); // its army never came to its queue
      }
      for (std::size_t i = 0; i < phase.mUsed; ++i) {
        SJob& job = *phase.mJobs[i];
        if (job.mStopped) {
          ++phase.mStopped;
        }
        job.mFinder = nullptr;
        job.mQuery = SQuery{};
      }
      phase.mUsed = 0;
      phase.mActive = false;
      gPathAheadActive.store(false, std::memory_order_relaxed);
      scfa::HaStar::gClusterWriteHook = nullptr;
      LUA_SetCallGate(nullptr);
      if ((phase.mPhases % 500u) == 0u) {
        ReportPasses();
        ReportExpected();
        scfa::Logf(
          "sim_ParallelPath: %llu phases, %llu searches run ahead, %llu left to a record (%llu stopped at a dirty "
          "cluster, %llu finders "
          "written "
          "after), barriers that waited: cluster %llu, Lua %llu, unit grid %llu; %llu taken (%llu expansions), at the "
          "turn not started %llu, still running %llu; "
          "refused: inputs %llu, answers %llu, dirty %llu, budget "
          "%llu; checked %llu, finders' own %llu, mismatches %llu",
          static_cast<unsigned long long>(phase.mPhases),
          static_cast<unsigned long long>(phase.mQueued),
          static_cast<unsigned long long>(phase.mSkippedRecorded),
          static_cast<unsigned long long>(phase.mStopped),
          static_cast<unsigned long long>(phase.mStale),
          static_cast<unsigned long long>(phase.mBarriers[0]),
          static_cast<unsigned long long>(phase.mBarriers[1]),
          static_cast<unsigned long long>(phase.mBarriers[2]),
          static_cast<unsigned long long>(phase.mTaken),
          static_cast<unsigned long long>(phase.mTakenExpansions),
          static_cast<unsigned long long>(phase.mDroppedAtTurn),
          static_cast<unsigned long long>(phase.mRunningAtTurn),
          static_cast<unsigned long long>(phase.mRefusedInputs),
          static_cast<unsigned long long>(phase.mRefusedProbes),
          static_cast<unsigned long long>(phase.mRefusedDirty),
          static_cast<unsigned long long>(phase.mRefusedBudget),
          static_cast<unsigned long long>(phase.mChecked),
          static_cast<unsigned long long>(phase.mLinksChecked),
          static_cast<unsigned long long>(phase.mMismatches)
        );
      }
    }

    /**
     * Whether `job`'s search is the one the serial loop would run now, with the same result.
     */
    static bool Valid(
      SPhase& phase,
      const SJob& job
    )
    {
      if (scfa::HaStar::gClusterDirtyVersion.load(std::memory_order_relaxed) != job.mDirtyVersion) {
        ++phase.mRefusedDirty;
        return false;
      }
      if (scfa::gAStarFastSearch != job.mFastSearch || sim_PathTraverseCache != job.mTraverseCache) {
        ++phase.mRefusedInputs;
        return false;
      }
      const SQuery& query = job.mQuery;
      if (!SFinderInputs::Capture(*job.mFinder).SameAs(query.mInputs)) {
        ++phase.mRefusedInputs;
        return false;
      }
      for (const auto& [key, answer] : query.mProbes) {
        const SOCellPos cell = std::bit_cast<SOCellPos>(key);
        if (job.mFinder->CanTraverseCell(cell) != answer) {
          ++phase.mRefusedProbes;
          return false;
        }
      }
      return true;
    }

    /**
     * On the army's turn, between two searches: takes the searches run ahead while each is the one the loop would
     * start next and would end within `budget`; `budget` is then as the loop would have left it. Whether it took any.
     */
    static bool Take(
      PathQueue& queue,
      int& budget
    )
    {
      SPhase& phase = Phase();
      if (!phase.mActive || phase.mUsed == 0u) {
        return false;
      }
      PathQueue::Impl& impl = *queue.mImpl;
      const bool check = sim_ParallelPathCheck;
      const std::uint64_t before = phase.mTaken + phase.mChecked;
      while (budget > 0 && impl.mBase.mTraveler.empty() && !impl.mPendingTravelers.empty()) {
        CAiPathFinder* const finder = dynamic_cast<CAiPathFinder*>(impl.mPendingTravelers.front());
        SJob* const job = finder != nullptr ? FindJob(*finder) : nullptr;
        if (job == nullptr || job->mQueue != &queue || job->mStale) {
          break;
        }
        // sim_ParallelPathNoWait: a search no worker started is dropped and one still running is left to finish
        // unused; the loop below runs it, as with the switch off, instead of this thread waiting for it.
        CSimJobStream& stream = CSimJobStream::Get();
        if (sim_ParallelPathNoWait && !stream.IsDone(job->mTicket)) {
          if (stream.TryDrop(job->mTicket)) {
            ++phase.mDroppedAtTurn;
          } else {
            ++phase.mRunningAtTurn;
            if (sim_ParallelPathCancel) {
              job->mCancel.store(true, std::memory_order_relaxed); // left unused: it stops at its next expansion
            }
          }
          job->mStale = true;
          break;
        }
        stream.Finish(job->mTicket); // runs here if no worker has taken it yet
        job->mStale = true;          // taken or refused once
        const SQuery& query = job->mQuery;
        if (job->mStopped) {
          break;
        }
        if (!(budget > query.mExpandCount)) {
          ++phase.mRefusedBudget; // the serial search would still be in flight at the end of this tick
          break;
        }
        if (!Valid(phase, *job)) {
          break;
        }
        if (check) {
          // The search on its turn, as the loop runs it, compared with the one run ahead.
          impl.mBase.BeginQuery(*finder, *impl.mOwner);
          impl.mBase.mBudget = budget;
          PathQueue::ImplBase::Step step;
          {
            const TraversePassScope traversePass(impl.mBase.CurrentTraveler());
            step = impl.mBase.WorkOnce(impl.mBase);
          }
          budget = impl.mBase.mBudget;
          fa::vector<SOCellPos> cells;
          (void)impl.mBase.BuildPath(impl.mBase.mClosestCell, cells);
          const bool reached = step == PathQueue::ImplBase::Step::GoalReached;
          const bool same = step != PathQueue::ImplBase::Step::BudgetExhausted && reached == query.mReachedGoal &&
            impl.mBase.mExpandCount == query.mExpandCount && impl.mBase.mPathCap == query.mPathCap &&
            impl.mBase.mClusterMap == query.mClusterMap &&
            std::memcmp(&impl.mBase.mClosestCell, &query.mClosestCell, sizeof(SOCellPos)) == 0 &&
            std::memcmp(&impl.mBase.mClosestDistance, &query.mClosestDistance, sizeof(float)) == 0 &&
            cells.size() == query.mCells.size() &&
            (cells.empty() || std::memcmp(&cells[0], query.mCells.data(), cells.size() * sizeof(SOCellPos)) == 0);
          ++phase.mChecked;
          if (!same && ++phase.mMismatches <= 50u) {
            scfa::Warnf(
              "PATHAHEAD mismatch: step %d reached %d/%d expansions %d/%d cells %zu/%zu",
              static_cast<int>(step),
              reached ? 1 : 0,
              query.mReachedGoal ? 1 : 0,
              static_cast<int>(impl.mBase.mExpandCount),
              static_cast<int>(query.mExpandCount),
              static_cast<std::size_t>(cells.size()),
              query.mCells.size()
            );
          }
          if (step == PathQueue::ImplBase::Step::BudgetExhausted) {
            break; // in flight: the loop continues it
          }
          impl.mBase.FinishQuery(reached);
          continue;
        }
        // Taken: what the serial loop does around this search, with its result.
        impl.mBase.BeginQuery(*finder, *impl.mOwner);
        impl.mBase.mBudget = budget - query.mExpandCount;
        impl.mBase.mExpandCount = query.mExpandCount;
        impl.mBase.mClosestCell = query.mClosestCell;
        impl.mBase.mClosestDistance = query.mClosestDistance;
        budget = impl.mBase.mBudget;
        impl.mBase.FinishQueryWithCells(query.mReachedGoal, query.mCells);
        ++phase.mTaken;
        phase.mTakenExpansions += static_cast<std::uint64_t>(query.mExpandCount);
      }
      return phase.mTaken + phase.mChecked != before;
    }
  };

  SPathPassCounts PATH_PassCounts() noexcept
  {
    const auto& stats = PathQueueAhead::PassStats();
    const auto& phase = PathQueueAhead::Phase();
    return {
      .mTaken = stats.mTaken,
      .mContinued = stats.mContinued,
      .mBuilt = stats.mBuilt,
      .mPutBack = stats.mPutBack,
      .mFinderWritten = stats.mStale,
      .mBudget = stats.mBudget,
      .mClusters = stats.mClusters,
      .mAnswers = stats.mProbes,
      .mRecorded = ReplayTable().mStats.mPassRecorded,
      .mRecordsTaken = ReplayTable().mStats.mPassTaken,
      .mRecordsChecked = ReplayTable().mStats.mPassChecked,
      .mRecordMismatches = ReplayTable().mStats.mMismatches,
      .mExpected = stats.mExpected + stats.mExpectedNext,
      .mExpectedTaken = stats.mExpectedTaken,
      .mExpectedOther = stats.mExpectedOther,
      .mExpectedKept = stats.mExpectedKept,
      .mMismatches = stats.mMismatches,
      .mSettles = stats.mSettles,
      .mReadingCalls = stats.mReadingCalls,
      .mLater = stats.mLater,
      .mLaterMismatches = stats.mLaterMismatches,
      .mJobs = phase.mQueued,
      .mJobsTaken = phase.mTaken,
      .mJobsWritten = phase.mStale,
      .mJobsFound = phase.mLinksChecked,
      .mJobMismatches = phase.mMismatches,
    };
  }

  void PATH_BeginArmiesPhase(
    Sim& sim
  )
  {
    PathQueueAhead::Begin(sim);
  }

  void PATH_BeforeArmyTick(
    std::size_t
  )
  {}

  void PATH_EndArmiesPhase()
  {
    PathQueueAhead::ServeWaiting(true);
    PathQueueAhead::End();
  }

  void PATH_ArmyWork(
    Sim& sim,
    PathQueue& queue,
    const int budget
  )
  {
    PathQueueAhead::ArmyWork(sim, queue, budget);
  }

  void PATH_FinishArmyWork()
  {
    PathQueueAhead::FinishArmyWork();
  }

  void PATH_BeforeNavigatorUse(
    const CAiPathNavigator& navigator
  )
  {
    if (
      PATH_WorkWaits() && !IsSimWorkerThread() && navigator.mPathFinder != nullptr &&
      PathQueueAhead::WorkWaits(navigator.mPathFinder->mPathQueueProxy)
    ) {
      PathQueueAhead::FinishArmyWork();
    }
  }

  void PATH_AheadBarrierSlow(
    const EPathAheadWrite cause
  ) noexcept
  {
    PathQueueAhead::Barrier(cause);
  }

  void PATH_AheadQueued(
    CAiPathFinder& finder
  )
  {
    PathQueueAhead::Queued(finder);
  }

  void PATH_AheadFinderWrite(
    const CAiPathFinder& finder,
    const bool structural
  )
  {
    PathQueueAhead::FinderWrite(finder, structural);
  }

  void PATH_AheadWatch(
    CAiPathNavigator& navigator,
    const std::int32_t steps
  )
  {
    PathQueueAhead::Watch(navigator, steps);
  }

  void PATH_AheadUnwatch(
    CAiPathNavigator& navigator
  )
  {
    PathQueueAhead::Unwatch(navigator);
  }

  void PATH_AheadFinderGone(
    const CAiPathFinder& finder
  )
  {
    PathQueueAhead::FinderGone(finder);
  }
#else
  bool sim_ParallelPath = false;
  bool sim_ParallelPathCheck = false;
  std::atomic<bool> gPathAheadActive{false};
  struct PathQueueAhead
  {};

  SPathPassCounts PATH_PassCounts() noexcept
  {
    return {};
  }

  void PATH_BeginArmiesPhase(
    Sim&
  )
  {}

  void PATH_BeforeArmyTick(
    std::size_t
  )
  {}

  void PATH_EndArmiesPhase() {}

  void PATH_ArmyWork(
    Sim&,
    PathQueue& queue,
    int budget
  )
  {
    queue.Work(budget);
  }

  void PATH_FinishArmyWork() {}

  void PATH_BeforeNavigatorUse(
    const CAiPathNavigator&
  )
  {}

  void PATH_AheadBarrierSlow(
    EPathAheadWrite
  ) noexcept
  {}

  void PATH_AheadQueued(
    CAiPathFinder&
  )
  {}

  void PATH_AheadFinderWrite(
    const CAiPathFinder&,
    bool
  )
  {}

  void PATH_AheadWatch(
    CAiPathNavigator&,
    std::int32_t
  )
  {}

  void PATH_AheadUnwatch(
    CAiPathNavigator&
  )
  {}

  void PATH_AheadFinderGone(
    const CAiPathFinder&
  )
  {}
#endif

  void PathQueue::Work(
    int& budget
  )
  {
    (void)WorkOn(budget, false);
  }

  bool PathQueue::WorkWhileReady(
    int& budget
  )
  {
    return WorkOn(budget, true);
  }

  bool PathQueue::WorkOn(
    int& budget,
    [[maybe_unused]] const bool mayLeave
  )
  {
    // Added in our engine implementation (flow-field pathing): what the queue did, for PATHSTATS (FlowField.h),
    // kept only with the feature on or `path_PathStats` set, so a normal game pays nothing for it. Nothing in
    // the sim reads it.
    const bool statsOn = SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing) || FLOW_PathStatsWanted();
    tPathStatsOn = statsOn;
    const auto workStarted = statsOn ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    std::uint64_t shadowNanoseconds = 0; // path_ShadowAStar: kept out of this queue's own time
    SPathQueueStats& stats = FLOW_Stats();
    ++stats.workCalls;

    // Added in our engine implementation (flow-field pathing): only a session that has it on
    // ever makes a cache.
    CFlowFieldCache* const flowCache =
      SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing) ? &FLOW_CacheFor(this) : nullptr;
    if (flowCache != nullptr) {
      flowCache->Tick();
    }

#if SCFA_ARCH_64BIT // sim_PathReplay
    const bool replayUsable = ReplayUsable(flowCache);
#endif
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_ParallelPath, PathAhead.h): the searches run ahead for this queue,
    // while each is the one the loop below would run and would end within the budget.
    if (PathQueueAhead::TakePass(*this, budget, replayUsable, mayLeave) == PathQueueAhead::ETake::Later) {
      return false;
    }
#endif

    while (budget > 0) {
      Impl& impl = *mImpl;

      if (impl.mBase.mTraveler.empty()) {
        if (impl.mPendingTravelers.empty()) {
          // Nothing queued; the remaining budget goes unspent.
          break;
        }

#if SCFA_ARCH_64BIT
        // Added in our engine implementation (sim_PathAheadExpected, sim_ParallelPath): the search run ahead for this
        // finder, before it was queued or since.
        const PathQueueAhead::ETake taken = PathQueueAhead::TakeExpected(*this, budget, replayUsable, mayLeave);
        if (taken == PathQueueAhead::ETake::Later) {
          return false;
        }
        if (taken == PathQueueAhead::ETake::Taken || PathQueueAhead::Take(*this, budget)) {
          continue;
        }
        // Added in our engine implementation (sim_PathReplay): a repeat of a recorded search whose reads all
        // hold is handed over.
        const SReplayRecord* replayExpected = nullptr;
        if (replayUsable && PathQueueReplay::TryTake(impl, budget, replayExpected)) {
          continue;
        }
#endif
        impl.mBase.BeginQuery(*impl.mPendingTravelers.front(), *impl.mOwner);
#if SCFA_ARCH_64BIT // sim_PathReplay
        if (replayUsable) {
          PathQueueReplay::Begin(impl, replayExpected);
        }
#endif
        if (flowCache != nullptr) {
          BeginFlowQuery(*flowCache, *impl.mBase.CurrentTraveler(), impl.mPendingTravelers, *impl.mOwner);
        }
        // path_ShadowAStar: every other request runs the original search before the queue's own, the rest after,
        // so the cluster data whichever runs first builds (and pays for) favours neither side.
        if (flowCache != nullptr && FLOW_ShadowAStar() && (stats.shadowPaths & 1u) == 0u) {
          shadowNanoseconds += RunShadowSearch(impl.mBase, *impl.mOwner, stats);
          ShadowedFirst().insert(impl.mBase.CurrentTraveler());
        }
      }

      // "!mTraveler.empty()", PathQueue.cpp:169
      assert(!impl.mBase.mTraveler.empty());

      // Added in our engine implementation (flow-field pathing): the field grows within its own allowance for the
      // tick, and the unit's search runs at once, joining whatever the field has settled (settled cells are final).
      CFlowField* const field = (flowCache != nullptr) ? flowCache->mActive : nullptr;
      if (field != nullptr) {
        field->mLastUsedTick = flowCache->mTick;
        if (!field->Complete() && flowCache->mFieldAllowance > 0) {
          (void)field->Build(flowCache->mFieldAllowance, *impl.mBase.CurrentTraveler(), stats.fieldExpansions);
        }
      }

      impl.mBase.mBudget = budget;
      ImplBase::Step step;
      bool joinedField = false;
#if SCFA_ARCH_64BIT // sim_PathReplay
      SReplayRecorder* const replayRecorder = PathQueueReplay::BeginPass(impl, replayUsable);
#endif
      {
        const TraversePassScope traversePass(impl.mBase.CurrentTraveler());
        const FlowPassScope flowPass(field);
        step = impl.mBase.WorkOnce(impl.mBase);
        joinedField = tFlowPassJoined;
      }
#if SCFA_ARCH_64BIT // sim_PathReplay
      PathQueueReplay::EndPass();
#endif
      budget = impl.mBase.mBudget;

      if (step == ImplBase::Step::BudgetExhausted) {
        // "cpuBudget <= 0", PathQueue.cpp:179
        assert(budget <= 0);
#if SCFA_ARCH_64BIT // sim_PathReplay
        PathQueueReplay::Cut(replayRecorder);
#endif
      } else {
        const CFlowField* const joined = joinedField ? field : nullptr;
        if (const int logAbove = FLOW_LogLongSearches(); logAbove > 0 && impl.mBase.mExpandCount > logAbove) {
          const auto* const finder = dynamic_cast<const CAiPathFinder*>(impl.mBase.CurrentTraveler());
          if (finder != nullptr && finder->mUnit != nullptr) {
            const moho::math::Vector3f& pos = finder->mUnit->GetPosition();
            scfa::Logf(
              "LONGPATH unit %d at (%.0f,%.0f) goal [%d,%d,%d,%d] inner [%d,%d,%d,%d] fits %u expansions %d reached %d "
              "closest (%d,%d) field %d",
              static_cast<int>(finder->mUnit->GetEntityId()),
              static_cast<double>(pos.x),
              static_cast<double>(pos.z),
              finder->mGoal.minX,
              finder->mGoal.minZ,
              finder->mGoal.maxX,
              finder->mGoal.maxZ,
              finder->mGoal.aux0,
              finder->mGoal.aux1,
              finder->mGoal.aux2,
              finder->mGoal.aux3,
              static_cast<unsigned>(finder->mGoalBoundaryFits),
              static_cast<int>(impl.mBase.mExpandCount),
              step == ImplBase::Step::GoalReached ? 1 : 0,
              static_cast<int>(impl.mBase.mClosestCell.x),
              static_cast<int>(impl.mBase.mClosestCell.z),
              field != nullptr ? 1 : 0
            );
          }
        }
        if (flowCache != nullptr && FLOW_ShadowAStar() && ShadowedFirst().erase(impl.mBase.CurrentTraveler()) == 0u) {
          shadowNanoseconds += RunShadowSearch(impl.mBase, *impl.mOwner, stats);
        }
#if SCFA_ARCH_64BIT // sim_PathReplay
        PathQueueReplay::SFinishScope replayFinish(replayRecorder);
#endif
        impl.mBase.FinishQuery(step == ImplBase::Step::GoalReached, joined);
#if SCFA_ARCH_64BIT // sim_PathReplay
        PathQueueReplay::Finish(replayRecorder, impl.mBase, step, replayFinish.mCells);
#endif
        ++stats.pathsFinished;
        {
          const std::int32_t spent = impl.mBase.mExpandCount;
          const int bucket = spent <= 50 ? 0 : spent <= 500 ? 1 : spent <= 5000 ? 2 : 3;
          ++stats.pathsByCost[bucket];
          stats.expansionsByCost[bucket] += static_cast<std::uint64_t>(spent);
        }
        if (field != nullptr) {
          ++stats.pathsWithField;
        }
        if (joined != nullptr) {
          ++stats.pathsFromField;
        }
        if (flowCache != nullptr) {
          flowCache->mActive = nullptr;
        }
      }
    }

    if (!statsOn) {
      return true;
    }
    const Impl& impl = *mImpl;
    for (const IPathTraveler* const waiting : impl.mPendingTravelers) {
      (void)waiting;
      ++stats.waitingTravelerTicks;
    }
    if (!impl.mBase.mTraveler.empty()) {
      ++stats.waitingTravelerTicks;
    }
    stats.workNanoseconds +=
      static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - workStarted).count()
      ) -
      shadowNanoseconds;
    stats.shadowNanoseconds += shadowNanoseconds;
    return true;
  }

  /**
   * Answers one path query synchronously instead of queueing it. The search state is a local `ImplBase` rather than the
   * queue's own.
   */
  void PathQueue::WorkImmediate(
    int& budget,
    IPathTraveler& traveller
  )
  {
    PATH_FinishArmyWork(); // sim_PathWorkLater: a cluster both rebuild is paid for by the earlier one
    ImplBase scratch;

    scratch.BeginQuery(traveller, *mImpl->mOwner);

    // "!mTraveler.empty()", PathQueue.cpp:169
    assert(!scratch.mTraveler.empty());

    scratch.mBudget = budget;
    ImplBase::Step step;
    {
      const TraversePassScope traversePass(scratch.CurrentTraveler());
      step = scratch.WorkOnce(scratch);
    }
    budget = scratch.mBudget;

    scratch.FinishQuery(step == ImplBase::Step::GoalReached);
  }

  void PathQueue::QueueTraveler(
    IPathTraveler& traveller
  )
  {
    mImpl->mPendingTravelers.push_back(&traveller);
  }

  /**
   * Stores the new queue in the owner's slot, then deletes the previous one
   * (`~PathQueue` deletes its `Impl`) -- `scoped_ptr::reset` inlined.
   */
  void PathQueue::Move(
    PathQueue** const slot,
    PathQueue* const replacement
  ) noexcept
  {
    PathQueue* const previous = *slot;
    *slot = replacement;
    delete previous;
  }

  /**
   * Initializes one path occupation-source binding with null grid and
   * null footprint owners.
   */
  OccupySourceBinding::OccupySourceBinding()
    : mGrid(nullptr)
    , mFootprint(nullptr)
  {}

  /**
   * Initializes one path occupation-source binding with explicit grid and
   * footprint owners.
   */
  OccupySourceBinding::OccupySourceBinding(
    COGrid* const grid,
    SNamedFootprint* const footprint
  )
    : mGrid(grid)
    , mFootprint(footprint)
  {}

  /**
   * Copy-constructs one path occupation-source binding owner pair.
   */
  OccupySourceBinding::OccupySourceBinding(
    const OccupySourceBinding& other
  )
    : mGrid(other.mGrid)
    , mFootprint(other.mFootprint)
  {}

  TConVar<bool> gTConVar_sim_PathMergeByIndex(
    "sim_PathMergeByIndex",
    "A path cluster of 4 by 4 smaller ones is worked out over numbered nodes with their costs laid out once; 0 "
    "searches with a table of nodes (same path tables).",
    &scfa::HaStar::gMergeByIndex
  );

  bool sim_PathOccupancyRows = true;
  TConVar<bool> gTConVar_sim_PathOccupancyRows(
    "sim_PathOccupancyRows",
    "Which cells of a path cluster a footprint can't stand on is read a row of cells at a time; 0 asks cell by cell "
    "(same path tables).",
    &sim_PathOccupancyRows
  );

  /**
   * Builds one 9-lane HaStar occupation mask neighborhood for the supplied
   * world cell using footprint occupancy filtering.
   */
  void OccupySourceBinding::GetOccupationData(
    const int worldX,
    const int worldY,
    scfa::HaStar::OccupationData& outData
  )
  {
    constexpr std::size_t kOccupationResultColumnCount = 9u;
    constexpr std::size_t kMaxFootprintRows = 32u;
    constexpr std::size_t kMaxRowMaskCount = kOccupationResultColumnCount + kMaxFootprintRows;

    if (mFootprint == nullptr || mGrid == nullptr) {
      outData = {};
      return;
    }

    const std::uint32_t footprintWidth = static_cast<std::uint32_t>(mFootprint->mSizeX);
    const std::uint32_t footprintHeight = static_cast<std::uint32_t>(mFootprint->mSizeZ);
    const std::uint32_t activeRowCount =
      footprintHeight + static_cast<std::uint32_t>(kOccupationResultColumnCount - 1u);
    const std::uint32_t widthMask = (1u << footprintWidth) - 1u;

    std::array<std::uint32_t, kMaxRowMaskCount> rowMasks{};
    const std::uint32_t cells = footprintWidth + static_cast<std::uint32_t>(kOccupationResultColumnCount - 1u);
    const bool asRows =
      sim_PathOccupancyRows && footprintWidth != 0u && cells <= 32u && activeRowCount <= rowMasks.size();
    if (asRows) {
      std::array<std::uint32_t, kMaxRowMaskCount> closed;
      OCCUPY_ClosedCells(*mFootprint, *mGrid, worldX, worldY, cells, activeRowCount, closed.data());
      for (std::uint32_t row = 0; row < activeRowCount; ++row) {
        // A closed cell shuts every place whose footprint would stand on it: itself and the ones before it.
        std::uint64_t shut = closed[row];
        for (std::uint32_t width = 1u; width < footprintWidth; ++width) {
          shut |= std::uint64_t{closed[row]} >> width;
        }
        rowMasks[row] = 0x1FFu & ~static_cast<std::uint32_t>(shut);
      }
    }
    for (std::uint32_t row = 0; !asRows && row < activeRowCount && row < rowMasks.size(); ++row) {
      rowMasks[row] = 0x1FFu;
      for (std::uint32_t x = 0; x < (footprintWidth + static_cast<std::uint32_t>(kOccupationResultColumnCount - 1u));
           ++x) {
        SOCellPos cellPos{};
        cellPos.x = static_cast<std::int16_t>(worldX + static_cast<int>(x));
        cellPos.z = static_cast<std::int16_t>(worldY + static_cast<int>(row));

        const EOccupancyCaps filteredCaps = OCCUPY_Filter(*mFootprint, *mGrid, cellPos, EOccupancyCaps::OC_ANY);
        if (filteredCaps == static_cast<EOccupancyCaps>(0u)) {
          const std::uint32_t shiftedMask = (widthMask << x) >> (footprintWidth - 1u);
          rowMasks[row] &= ~shiftedMask;
        }
      }
    }

    if (footprintHeight > 1u) {
      for (std::size_t column = 0; column < kOccupationResultColumnCount; ++column) {
        for (std::uint32_t y = 1u; y < footprintHeight; ++y) {
          rowMasks[column] &= rowMasks[column + y];
        }
      }
    }

    for (std::size_t i = 0; i < kOccupationResultColumnCount; ++i) {
      outData.mRows[i] = static_cast<std::uint16_t>(rowMasks[i]);
    }
  }

  void PATH_ReadOccupancy(
    COGrid& grid,
    SNamedFootprint& footprint,
    const int worldX,
    const int worldY,
    scfa::HaStar::OccupationData& outData
  )
  {
    OccupySourceBinding(&grid, &footprint).GetOccupationData(worldX, worldY, outData);
  }

  /**
   * Empty source and map vectors, then a fresh cluster cache: one
   * `ClusterCacheImpl` under a new shared count.
   */
  PathTables::Impl::Impl()
  {
    scfa::HaStar::InitializeClusterCache(mClusterCache);
  }

  /**
   * Member teardown in reverse order: the cluster cache's reference, then the
   * map and source vectors' storage. The maps themselves are `~PathTables`'.
   */
  PathTables::Impl::~Impl() = default;

  /**
   * One occupancy source and one cluster map per footprint, in footprint index order. Each map spans the whole grid
   * with two hierarchy levels and pads its cluster area by one cell around the footprint.
   */
  PathTables::PathTables(
    const SRuleFootprintsBlueprint& footprints,
    COGrid* const grid,
    const int width,
    const int height
  )
    : mImpl(new Impl())
  {
    mImpl->mWidth = width;
    mImpl->mHeight = height;

    const std::size_t footprintCount = footprints.mFootprints.size();
    mImpl->mSources.resize(footprintCount);
    mImpl->mMaps.resize(footprintCount);

    std::int32_t index = 0;
    for (const SNamedFootprint& entry : footprints.mFootprints) {
      SNamedFootprint& footprint = const_cast<SNamedFootprint&>(entry);
      if (index != footprint.mIndex) {
        scfa::HandleAssertFailure("invariant broken: i == fp.mIndex", 113, __FILE__);
      }

      OccupySourceBinding& source = mImpl->mSources[index];
      source.mGrid = grid;
      source.mFootprint = &footprint;

      scfa::Rect2i area{};
      area.x0 = -1;
      area.z0 = -1;
      area.x1 = static_cast<int>(footprint.mSizeX) + 1;
      area.z1 = static_cast<int>(footprint.mSizeZ) + 1;
      mImpl->mMaps[index] = new ClusterMap(
        &source, static_cast<unsigned int>(width), static_cast<unsigned int>(height), mImpl->mClusterCache, 2u, area
      );
      ++index;
    }
  }

  /**
   * Deletes every cluster map, then the `Impl`.
   */
  PathTables::~PathTables()
  {
    for (ClusterMap* const map : mImpl->mMaps) {
      delete map;
    }
    delete mImpl;
  }

  bool sim_PathBackgroundAhead = true;
  TConVar<bool> gTConVar_sim_PathBackgroundAhead(
    "sim_PathBackgroundAhead",
    "With sim workers: the occupancy of the clusters the beat's background path-table work will rebuild is read on the "
    "sim workers first; the rebuild runs in its own order with those answers (same path tables).",
    &sim_PathBackgroundAhead
  );

  bool sim_PathBackgroundAheadCheck = false;
  TConVar<bool> gTConVar_sim_PathBackgroundAheadCheck(
    "sim_PathBackgroundAheadCheck",
    "With sim_PathBackgroundAhead: every planned answer is read again on its turn and compared (PATHBG mismatch lines; "
    "a count every 500 plans).",
    &sim_PathBackgroundAheadCheck
  );

  void PathTables::UpdateBackground(
    int* budget
  )
  {
    if (!budget || !mImpl) {
      return;
    }

    // /genpath one-shot pass forces "unlimited" budget through every cluster once.
    if (IsGenPathEnabled() && gGenPathWarmupPending) {
      for (ClusterMap* const cluster : mImpl->mMaps) {
        if (cluster != nullptr) {
          *budget = INT_MAX;
          cluster->BackgroundWork(*budget);
        }
      }
      gGenPathWarmupPending = false;
    }

    // Added in our engine implementation (sim_PathBackgroundAhead): which lowest-level clusters the loop below
    // rebuilds follows from the check bits and the budget alone, and their occupancy reads write nothing, so they run
    // first on the sim workers, with the nodes and edges of each cluster the cache lacks; the loop then rebuilds in its
    // own order with those answers, allocating and caching on this thread as before.
    static std::vector<scfa::HaStar::SPlannedCluster> sPlanned;
    static std::vector<scfa::HaStar::OccupationData> sPlannedData;
    static std::vector<scfa::HaStar::SPrebuiltCluster> sPlannedBuilds; // kept between ticks: their vectors are reused
    static scfa::HaStar::SPlannedOccupancy sPlan;
    bool planned = false;
    if (sim_PathBackgroundAhead && *budget > 0 && *budget != INT_MAX && CSimWorkerPool::ParallelEnabled()) {
      sPlanned.clear();
      int planBudget = *budget;
      for (ClusterMap* const cluster : mImpl->mMaps) {
        if (cluster != nullptr) {
          cluster->PlanBackgroundWork(planBudget, sPlanned);
        }
      }
      constexpr std::size_t kMinPlannedClusters = 4u;
      if (sPlanned.size() >= kMinPlannedClusters) {
        sPlannedData.resize(sPlanned.size());
        if (sPlannedBuilds.size() < sPlanned.size()) {
          sPlannedBuilds.resize(sPlanned.size());
        }
        CSimWorkerPool::Get().ParallelFor(sPlanned.size(), 2u, [](const std::size_t begin, const std::size_t end) {
          for (std::size_t index = begin; index < end; ++index) {
            sPlanned[index].mMap->ReadPlannedOccupancy(sPlanned[index], sPlannedData[index], sPlannedBuilds[index]);
          }
        });
        sPlan.mClusters = sPlanned.data();
        sPlan.mData = sPlannedData.data();
        sPlan.mBuilds = sPlannedBuilds.data();
        sPlan.mCount = sPlanned.size();
        sPlan.mNext = 0u;
        sPlan.mCheck = sim_PathBackgroundAheadCheck;
        scfa::HaStar::tPlannedOccupancy = &sPlan;
        planned = true;
      }
    }

    for (ClusterMap* const cluster : mImpl->mMaps) {
      if (cluster != nullptr) {
        cluster->BackgroundWork(*budget);
      }
    }

    if (planned) {
      scfa::HaStar::tPlannedOccupancy = nullptr;
      if (sim_PathBackgroundAheadCheck) {
        // Every planned answer is taken, none is unforeseen and none differs from a fresh read.
        const bool exact = sPlan.mNext == sPlan.mCount && sPlan.mMissed == 0u && sPlan.mMismatched == 0u;
        static std::uint64_t sPlans = 0u;
        if (!exact || (++sPlans % 500u) == 0u) {
          scfa::Logf(
            "PATHBG %s: plans %llu, this one %zu planned, %zu taken, %llu unforeseen, %llu differed",
            exact ? "check" : "mismatch",
            static_cast<unsigned long long>(sPlans),
            sPlan.mCount,
            sPlan.mNext,
            static_cast<unsigned long long>(sPlan.mMissed),
            static_cast<unsigned long long>(sPlan.mMismatched)
          );
        }
      }
      sPlan.mMissed = 0u;
      sPlan.mMismatched = 0u;
      sPlan.mTaken = 0u;
    }
  }

  // ---------------------------------------------------------------------

  /**
   * True when `cluster` points at committed, writable private heap memory, which every live `ClusterMap` does
   * (`::operator new(sizeof(ClusterMap))` in the `PathTables` constructor).
   */
  [[nodiscard]] bool ClusterMapPointerLooksLive(
    const ClusterMap* const cluster
  ) noexcept
  {
    MEMORY_BASIC_INFORMATION info{};
    if (::VirtualQuery(cluster, &info, sizeof(info)) != sizeof(info)) {
      return false;
    }
    if (info.State != MEM_COMMIT || info.Type != MEM_PRIVATE) {
      return false;
    }

    constexpr DWORD kWritableMask = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((info.Protect & kWritableMask) == 0u || (info.Protect & PAGE_GUARD) != 0u) {
      return false;
    }

    // The object must fit inside the region it starts in; a pointer landing in
    // the last few bytes of a block is the signature of a mid-block overwrite.
    const auto address = reinterpret_cast<std::uintptr_t>(cluster);
    const auto regionEnd = reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
    return (address + sizeof(ClusterMap)) <= regionEnd;
  }

  /**
   * Says once in the log that an entry of the path finder's tables is damaged, with what the memory there looks like.
   */
  void ReportCorruptClusterMapLane(
    const PathTables::Impl* const impl,
    ClusterMap** const slot,
    const ClusterMap* const cluster
  ) noexcept
  {
    static std::atomic<bool> sReported{false};
    if (sReported.exchange(true)) {
      return;
    }
    MEMORY_BASIC_INFORMATION info{};
    const bool queried = ::VirtualQuery(cluster, &info, sizeof(info)) == sizeof(info);
    scfa::Warnf(
      "Path finder: entry %d of its %d tables is damaged (%p, memory state %08lX, type %08lX, protection %08lX); it's "
      "left out, and units may take wrong ways",
      static_cast<int>(slot - impl->mMaps.begin()),
      static_cast<int>(impl->mMaps.size()),
      static_cast<const void*>(cluster),
      queried ? static_cast<unsigned long>(info.State) : 0ul,
      queried ? static_cast<unsigned long>(info.Type) : 0ul,
      queried ? static_cast<unsigned long>(info.Protect) : 0ul
    );
  }

  void PathTables::DirtyClusters(
    const scfa::Rect2i& dirtyRect
  )
  {
    if (!mImpl) {
      return;
    }

    for (ClusterMap** it = mImpl->mMaps.begin(); it != mImpl->mMaps.end(); ++it) {
      ClusterMap* const cluster = *it;
      if (!cluster) {
        continue;
      }

      static const ClusterMap* sVerifiedLanes[32]{};
      const std::ptrdiff_t lane = it - mImpl->mMaps.begin();
      const bool cached = lane < std::ssize(sVerifiedLanes) && sVerifiedLanes[lane] == cluster;
      if (!cached) {
        if (!ClusterMapPointerLooksLive(cluster)) {
          ReportCorruptClusterMapLane(mImpl, it, cluster);
          continue;
        }
        if (lane < std::ssize(sVerifiedLanes)) {
          sVerifiedLanes[lane] = cluster;
        }
      }

      cluster->DirtyRect(dirtyRect);
    }

    // Added in our engine implementation (flow-field pathing): a field over the changed cells read
    // them as they were.
    FLOW_InvalidateRect(dirtyRect);
  }

  /**
   * Static cached RType slot for the placeholder `PathQueue` type;
   * populated lazily by `scfa::RRef_PathQueue` via cached lookup.
   */
  scfa::RType* PathQueue::sType = nullptr;
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  RegisterPathQueueTypeInfo_96e1d0,
  moho::RegisterPathQueueTypeInfo
)
SCFA_PREREGISTER_INIT(
  RegisterPathQueueImplTypeInfo_96e1d0,
  moho::RegisterPathQueueImplTypeInfo
)
