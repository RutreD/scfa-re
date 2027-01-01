// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/Vector.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace scfa::HaStar
{
  class ClusterMap;
} // namespace scfa::HaStar

namespace moho
{
  class IPathTraveler;
  class PathTables;

  /**
   * Added in our engine implementation (experimental, `EScfaSimFix::FlowFieldPathing`): flow-field pathing.
   *
   * Units given one move order all search to the same goal. The original path queue runs one A* per unit, and each
   * of them pays again for the part of the search near the goal and on the cluster graph between. A flow field is
   * the search turned around: one Dijkstra from the goal over the same graph the A* walks (cells near the goal,
   * cluster nodes further out), giving every node it reaches its distance to the goal and the next node towards it.
   * A unit's own search then only has to reach the nearest node of that field; the rest of its path is read off.
   *
   * Everything here runs inside the sim, so it is deterministic: costs are the float sums the A* makes, ties in the
   * open set are broken by the cell's packed key, and nothing depends on time, threads or addresses.
   */

  /**
   * How a field is shared and read (`path_FlowFieldMode`, for measuring the two; a game uses one value).
   * Exact: travelers with the same goal share a field, and a search ends at the first field cell it takes.
   * Block: travelers whose goals lie in one `kBlockSize` square share a field from that square; each search still
   * runs to its own goal, with the field's distance as its estimate where that is larger.
   */
  enum class EFlowFieldMode : std::uint8_t
  {
    None = 0, // no fields: every search is the original A* (the feature's other changes stay on)
    Exact = 1,
    Block = 2,
  };

  /**
   * The side of a Block-mode field's square, in cells: a level-2 cluster.
   */
  inline constexpr int kFlowFieldBlockSize = 32;

  /**
   * The mode the queues use; read each queue tick (`path_FlowFieldMode`).
   */
  [[nodiscard]] EFlowFieldMode FLOW_Mode() noexcept;

  /**
   * What makes two travelers' fields one field: the same graph, the same goal, the same answers about cells.
   */
  struct SFlowFieldKey
  {
    const scfa::HaStar::ClusterMap* map{nullptr};
    std::int32_t footprintIndex{-1};
    std::uint8_t mode{0};    // EFlowFieldMode
    scfa::Rect2i goalOuter{}; // the goal (Exact mode)
    scfa::Rect2i goalInner{};
    scfa::Rect2i block{}; // the goal's block (Block mode)
    SFootprint footprint{};
    std::uint8_t waterLayer{0};
    std::uint8_t useWholeMap{0};
    std::uint8_t insidePlayableRect{0};
    std::uint32_t maxFootprintSpan{0};
    std::int32_t mapWidth{0}; // the map's size in cells, the window's limits (`map`'s, when there is one)
    std::int32_t mapHeight{0};

    [[nodiscard]] bool operator==(const SFlowFieldKey& other) const noexcept;
  };

  /**
   * One goal's field: the distance to the goal of every cell in a square window around it, made once and shared by
   * every unit of the army that walks there with the same footprint and bounds.
   *
   * A Dijkstra from the goal cells over the window's cells, with whole-number step costs (10 straight, 14 diagonal),
   * so its open set is a ring of buckets indexed by distance (Dial's algorithm): every push and pop is constant time,
   * cells leave a bucket in the order they entered it, and integer sums are the same on every platform. The cells'
   * answers (terrain and structures, not other units) are asked once per cell, when the wave first reaches it, and kept
   * in the window's arrays. A unit whose search reaches a settled cell, its start included, takes the rest of its path
   * from the field by walking downhill.
   */
  class CFlowField
  {
  public:
    /**
     * The most cells around the goal rect, on each side, that a window holds.
     */
    static constexpr int kWindowMargin = 40;
    /**
     * The fewest: a window always reaches this far, so units pushed about near the goal stay inside it.
     */
    static constexpr int kMinWindowMargin = 12;

    /**
     * `margin`: cells around the goal rect on each side, clamped to [kMinWindowMargin, kWindowMargin].
     */
    CFlowField(const SFlowFieldKey& key, int margin);

    [[nodiscard]] const SFlowFieldKey& Key() const noexcept
    {
      return mKey;
    }

    [[nodiscard]] bool Complete() const noexcept
    {
      return mComplete;
    }

    /**
     * The cells this field covers; a change to the map inside it makes the field stale.
     */
    [[nodiscard]] const scfa::Rect2i& Window() const noexcept
    {
      return mWindow;
    }

    /**
     * Settles cells until the window is done or `budget` cells are settled (each settled cell takes one). `traveler`
     * answers the cell questions; any traveler whose key equals this field's gives the same answers.
     */
    bool Build(int& budget, IPathTraveler& traveler, std::uint64_t& settledCount);

    /**
     * Whether the field has settled `cell`, and its distance to the goal (in the A*'s units) when it has.
     */
    [[nodiscard]] bool SettledCost(const SOCellPos& cell, float& outCost) const;

    /**
     * Appends the cells after `cell` down to a goal cell, following the field. `cell` must be settled.
     */
    void AppendPathFrom(const SOCellPos& cell, fa::vector<SOCellPos>& out) const;

    /**
     * The field as it is, half built or complete, for an exact save. The key's `map` is an address, so the reader
     * gives it again. A save whose numbers don't fit each other throws.
     */
    void SaveExact(scfa::WriteArchive* archive) const;
    void LoadExact(scfa::ReadArchive* archive, const scfa::HaStar::ClusterMap* map);

    std::uint32_t mLastUsedTick{0};

  private:
    static constexpr std::uint32_t kUnreached = 0xFFFFFFFFu;
    static constexpr std::uint8_t kCellUnknown = 0;
    static constexpr std::uint8_t kCellOpen = 1;
    static constexpr std::uint8_t kCellBlocked = 2;
    static constexpr std::uint8_t kCellSettled = 4;
    static constexpr std::size_t kBucketCount = 16; // more than the largest step cost

    void SetWindow();
    void Seed(IPathTraveler& traveler);
    [[nodiscard]] bool IsOpen(int index, IPathTraveler& traveler);
    [[nodiscard]] bool WasOpen(int index) const noexcept;
    [[nodiscard]] int IndexOf(int x, int z) const noexcept;
    void Push(int index, std::uint32_t dist);

    SFlowFieldKey mKey;
    int mMargin{kWindowMargin};
    scfa::Rect2i mWindow{};
    int mWidth{0};
    int mHeight{0};
    std::vector<std::uint32_t> mDist; // per window cell; kUnreached until the wave reaches it
    std::vector<std::uint8_t> mCell;  // per window cell: kCell* bits
    std::vector<std::uint32_t> mBuckets[kBucketCount];
    std::size_t mBucketRead[kBucketCount]{};
    std::uint32_t mCurrentDist{0};
    std::size_t mPending{0};
    bool mSeeded{false};
    bool mComplete{false};
  };

  /**
   * What the path queues did, for measuring: totals over every queue since the last report.
   */
  struct SPathQueueStats
  {
    std::uint64_t workCalls{0};
    std::uint64_t workNanoseconds{0};
    std::uint64_t searchExpansions{0}; // A* expansions, the original search's unit of work
    std::uint64_t fieldExpansions{0};  // nodes the flow fields settled
    std::uint64_t pathsFinished{0};
    /**
     * Paths by the A* expansions they took: up to 50, 500, 5000, more.
     */
    std::uint64_t pathsByCost[4]{};
    std::uint64_t expansionsByCost[4]{};
    std::uint64_t pathsWithField{0};
    std::uint64_t pathsFromField{0}; // finished by joining a field
    std::uint64_t fieldsBuilt{0};
    std::uint64_t waitingTravelerTicks{0}; // travelers still queued when a queue's tick ended, summed
    // path_ShadowAStar: the original search run again on every finished request, timed apart from the rest.
    std::uint64_t shadowPaths{0};
    std::uint64_t shadowExpansions{0};
    std::uint64_t shadowNanoseconds{0};
  };

  /**
   * One army path queue's fields, and the field of the query it has in flight.
   */
  class CFlowFieldCache
  {
  public:
    /**
     * A field nobody asked for in this many ticks is dropped.
     */
    static constexpr std::uint32_t kIdleTicks = 100;
    /**
     * At most this many fields per army; the one used longest ago goes first.
     */
    static constexpr std::size_t kMaxFields = 16;
    /**
     * A goal gets a field once this many queued travelers (the one starting included) share its key and start within
     * `CFlowField::kWindowMargin` of it: a field cell costs about a third of an A* expansion.
     */
    [[nodiscard]] static int MinGroup() noexcept;

    /**
     * Field cells an army's queue may settle per tick, apart from the search budget: building a field never
     * holds a search up (about 1 ms at most per army and tick).
     */
    static constexpr std::int32_t kFieldCellsPerTick = 6000;

    /**
     * The field for `key`, made with `margin` when there is none (the oldest one dropped when full).
     */
    CFlowField* Acquire(const SFlowFieldKey& key, bool create, int margin = CFlowField::kWindowMargin);

    /**
     * One army tick: drops idle fields.
     */
    void Tick();

    /**
     * Drops every field (the cluster graph or the cells changed).
     */
    void Clear();

    /**
     * Drops the fields whose window (or, not yet seeded, whose goal and margin) overlaps `rect`.
     */
    void DropOverlapping(const scfa::Rect2i& rect);

    /**
     * The fields and the one in use, for an exact save (replay keyframes, a rejoin, multiplayer saves): a unit sent to
     * a goal that has a field takes its path from it, and without one it searches for itself.
     */
    void SaveExact(scfa::WriteArchive* archive) const;
    void LoadExact(scfa::ReadArchive* archive, const PathTables& tables);

    std::uint32_t mTick{0};
    std::int32_t mFieldAllowance{0}; // field cells left this tick
    CFlowField* mActive{nullptr};    // the in-flight query's field
    bool mJoined{false};             // the in-flight query reached a settled cell of mActive

  private:
    std::vector<std::unique_ptr<CFlowField>> mFields;
  };

  /**
   * The cache of the path queue whose search state lives at `queueSearch`; made on first use.
   */
  [[nodiscard]] CFlowFieldCache& FLOW_CacheFor(const void* queueSearch);

  /**
   * Forgets the cache of `queueSearch` (its queue is going away).
   */
  void FLOW_ReleaseCache(const void* queueSearch);

  /**
   * The cluster graph changed somewhere: every field of every queue is dropped.
   */
  void FLOW_InvalidateAll();

  /**
   * The cells of `dirtyRect` changed: the fields whose window overlaps it are dropped.
   */
  void FLOW_InvalidateRect(const scfa::Rect2i& dirtyRect);

  /**
   * `path_LogLongSearches`: searches that took more A* expansions than this are logged (0 = none). For measuring.
   */
  [[nodiscard]] int FLOW_LogLongSearches() noexcept;

  /**
   * `path_ShadowAStar`, for measuring only (it costs the time it measures): with flow-field pathing on.
   */
  [[nodiscard]] bool FLOW_ShadowAStar() noexcept;

  /**
   * Set while the shadow search runs: the feature's own rules (the near-goal cap) stay out of it.
   */
  extern thread_local bool tShadowSearch;

  /**
   * `path_PathStats`: keep the path-queue totals (PATHSTATS) with the feature off too. For measuring.
   */
  [[nodiscard]] bool FLOW_PathStatsWanted() noexcept;

  /**
   * Set by the path queue for its own passes: whether the totals are being kept (counted per expansion).
   */
  extern thread_local bool tPathStatsOn;

  /**
   * The running totals; `FLOW_LogStats` reports and clears them.
   */
  [[nodiscard]] SPathQueueStats& FLOW_Stats() noexcept;
  void FLOW_LogStats(const char* when);

  /**
   * The field the running A* pass consults, or null. Set by the path queue around its own passes only, so the
   * scratch searches (`WorkImmediate`) never see one.
   */
  extern thread_local CFlowField* tFlowPassField;

  /**
   * Set by the A* pass when it stopped on a cell of `tFlowPassField`.
   */
  extern thread_local bool tFlowPassJoined;
} // namespace moho
