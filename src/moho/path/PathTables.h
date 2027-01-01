// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>

#include <memory>
#include "scfa/core/containers/Rect2.h"

namespace scfa
{
  class RRef;
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace scfa::HaStar
{
  class ClusterMap;
  struct OccupationData;
} // namespace scfa::HaStar

namespace moho
{
  class COGrid;
  class IPathTraveler;
  class PathTables;
  struct SNamedFootprint;
  struct SRuleFootprintsBlueprint;

  /**
   * `moho::PathQueue` - one army's path-search queue.
   *
   * Travelers queue up on `Impl::mPendingTravelers`; `Work` serves them one at
   * a time through the A* state in `Impl::mBase`, a slice of CPU budget per
   * sim tick. The queue itself is only the owning pointer: `Impl` is private
   * to PathTables.cpp.
   */
  class PathQueue
  {
  public:
    static scfa::RType* sType;

    struct Impl;
    struct ImplBase;

  private:
    bool WorkOn(int& budget, bool mayLeave);

  public:
    /**
     * An empty queue with no `Impl`: the form reflection builds before a load
     * installs one. Inlined into `PathQueueTypeInfo::NewRef` and `::CtrRef`.
     */
    PathQueue() = default;

    /**
     * Allocates the `Impl` and records the `PathTables` it searches.
     */
    explicit PathQueue(PathTables* owner);

    /**
     * Deletes the owned `Impl` (its implicit destructor releases the search state, then the pending list). Inlined
     * wherever a queue is deleted: `PathQueue::Move`.
     */
    ~PathQueue();

    PathQueue(const PathQueue&) = delete;
    PathQueue& operator=(const PathQueue&) = delete;

    /**
     * Reads the owned `Impl` and installs it, deleting the one it replaces (`scoped_ptr::reset`: the new pointer is
     * stored before the old one is deleted).
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes the `Impl` as an owned tracked pointer. Inlined into
     * `PathQueueSerializer::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Serves queued path travellers until `budget` is spent, decrementing it by
     * the work actually performed.
     */
    void Work(int& budget);

    /**
     * Added in our engine implementation (sim_PathWorkLater): as `Work`, but returns false as soon as the next search
     * still runs ahead on a worker; called again with what is left of `budget` it goes on there.
     */
    [[nodiscard]] bool WorkWhileReady(int& budget);

    /**
     * Runs one path query for `traveller` to completion right now, on scratch
     * search state, without disturbing the queue's own in-flight work.
     */
    void WorkImmediate(int& budget, IPathTraveler& traveller);

    /**
     * Unlinks `traveller`'s path-queue node from wherever it sits and appends it to this queue's pending ring (the
     * `mHeightSentinel` list `Work` drains).
     */
    void QueueTraveler(IPathTraveler& traveller);

    /**
     * Stores `replacement` in the owner's slot, then deletes the queue it
     * replaced.
     */
    static void Move(PathQueue** slot, PathQueue* replacement) noexcept;

  private:
    friend struct PathQueueAhead; // Added in our engine implementation (sim_ParallelPath, PathAhead.h)
    std::unique_ptr<Impl> mImpl;
  };
} // namespace moho

namespace moho
{

  class PathTables
  {
  public:
    struct Impl;

    /**
     * Builds per-footprint occupation-source bindings and cluster-map lanes
     * for one `(width,height)` grid.
     */
    PathTables(const SRuleFootprintsBlueprint& footprints, COGrid* grid, int width, int height);

    /**
     * Releases all per-footprint cluster maps, tears down the impl payload, and frees impl storage.
     */
    ~PathTables();

    /**
     * Updates path occupation sources using the supplied background budget.
     */
    void UpdateBackground(int* budget);

    /**
     * Marks all registered path cluster maps dirty for the supplied rect.
     */
    void DirtyClusters(const scfa::Rect2i& dirtyRect);

    /**
     * Returns the cluster map built for one footprint index. Each distinct footprint gets its own hierarchy, because
     * what counts as passable terrain depends on the unit's size and movement class.
     */
    [[nodiscard]] scfa::HaStar::ClusterMap* ClusterMapForFootprint(std::int32_t footprintIndex) const;

    /**
     * Added in our engine implementation (replay keyframes): the footprint index of one of this
     * table's maps, or -1.
     */
    [[nodiscard]] std::int32_t FootprintOfClusterMap(const scfa::HaStar::ClusterMap* map) const;

    /**
     * Added in our engine implementation: how many footprints `ClusterMapForFootprint` knows.
     */
    [[nodiscard]] std::int32_t FootprintCount() const;

    /**
     * Added in our engine implementation (replay keyframes): every cluster map exactly, see
     * `ClusterMap::SaveExact`.
     */
    void SaveExact(scfa::WriteArchive* archive) const;
    void LoadExact(scfa::ReadArchive* archive);

  private:
    Impl* mImpl;
  };

  extern bool sim_PathOccupancyRows;

  /**
   * Added in our engine implementation: the places of the 9 by 9 from (`worldX`, `worldY`) a footprint can stand on.
   */
  void PATH_ReadOccupancy(
    COGrid& grid,
    SNamedFootprint& footprint,
    int worldX,
    int worldY,
    scfa::HaStar::OccupationData& outData
  );
} // namespace moho
