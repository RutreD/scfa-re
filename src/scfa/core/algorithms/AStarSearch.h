// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * `gpgcore/algorithms/AStarSearch.h` - the engine's generic A* search, a template
 * shared beyond the pathfinder.
 *
 * The search keeps two structures:
 *
 *   - a node table keyed by cell (`fa::hash_map`), holding the per-cell
 *     search record; and
 *   - an *indexed* binary heap of open nodes. "Indexed" because callers hold a
 *     stable handle rather than a heap position: `mIndexByHandle` maps a handle
 *     to the entry's current slot and is kept in sync by every sift, so an
 *     already-open node can be re-prioritised in O(log n) without a scan.
 *     Released handles are recycled through a freelist threaded in place
 *     (`mFreeHandle` heads a chain stored in the vacated index slots).
 *
 * `moho::PathQueue::ImplBase` derives from this template.
 */

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include "platform/PlatformDefines.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/FlatGenerationMap.h"
#include "legacy/containers/HashMap.h"
#include "legacy/containers/Vector.h"

namespace scfa
{
  /**
   * Added in our engine implementation, `sim_PathFastSearch` (PathTables.cpp): the faster forms of the path
   * search - the open heap moves an entry once instead of swapping it at every step, the unit's edge tests are
   * called directly, and a cluster's edges are walked without a counted handle. Every one of them gives the same
   * paths; off.
   */
  inline bool gAStarFastSearch = true;

  /**
   * Per-cell visitation state.
   */
  enum class AStarNodeState : std::int32_t
  {
    Unvisited = 0,
    Open = 1,
    Closed = 2,
  };

  /**
   * One search record. Stored by value inside the node table, so its address
   * is stable for as long as the entry lives - which is what lets `mParent`
   * and the heap entries hold raw pointers to it.
   */
  template <class TCell>
  struct AStarNode
  {
    TCell mCell;
    AStarNodeState mState;
    AStarNode* mParent;
    float mCost;          // cost from the start cell
    float mEstimate;      // heuristic remainder to the goal
    std::int32_t mHandle; // open-heap handle, valid while Open

    AStarNode()
      : mCell()
      , mState(AStarNodeState::Unvisited)
      , mParent(nullptr)
      , mCost(0.0f)
      , mEstimate(0.0f)
      , mHandle(0)
    {}
  };

  /**
   * Min-heap of open nodes ordered by `mCost + mEstimate`, with stable
   * caller-visible handles.
   */
  template <class TCell>
  class AStarOpenHeap
  {
  public:
    using node_type = AStarNode<TCell>;

    /**
     * One heap slot. `mHandle` is the back-reference used to repair
     * `mIndexByHandle` whenever the entry is moved by a sift.
     */
    struct Entry
    {
      float mPriority;
      node_type* mNode;
      std::int32_t mHandle;
    };

  private:
    fa::vector<Entry> mEntries;
    fa::vector<std::int32_t> mIndexByHandle;
    std::int32_t mFreeHandle;

  public:
    AStarOpenHeap()
      : mFreeHandle(-1)
    {}

    [[nodiscard]] bool empty() const noexcept
    {
      return mEntries.size() == 0;
    }
    [[nodiscard]] std::size_t size() const noexcept
    {
      return mEntries.size();
    }

    /**
     * The lowest-priority open node. Only valid while the heap is non-empty.
     */
    [[nodiscard]] node_type* top() const noexcept
    {
      return mEntries[0].mNode;
    }

    /**
     * Added in our engine implementation (replay keyframes): the heap as it is, entry order
     * and handles included.
     */
    [[nodiscard]] const fa::vector<Entry>& Entries() const noexcept
    {
      return mEntries;
    }
    [[nodiscard]] const fa::vector<std::int32_t>& IndexByHandle() const noexcept
    {
      return mIndexByHandle;
    }
    [[nodiscard]] std::int32_t FreeHandle() const noexcept
    {
      return mFreeHandle;
    }

    void AppendRestored(
      const Entry& entry
    )
    {
      mEntries.push_back(entry);
    }
    void AppendRestoredIndex(
      const std::int32_t index
    )
    {
      mIndexByHandle.push_back(index);
    }
    void SetFreeHandle(
      const std::int32_t handle
    ) noexcept
    {
      mFreeHandle = handle;
    }

    /**
     * Added in our engine implementation: holds `other`'s entries and handles, each node through `nodeOf(node)`.
     */
    template <class TNodeOf>
    void CopyFrom(
      const AStarOpenHeap& other,
      TNodeOf&& nodeOf
    )
    {
      mEntries = other.mEntries;
      for (Entry& entry : mEntries) {
        entry.mNode = nodeOf(*entry.mNode);
      }
      mIndexByHandle = other.mIndexByHandle;
      mFreeHandle = other.mFreeHandle;
    }

    void SwapWith(
      AStarOpenHeap& other
    ) noexcept
    {
      mEntries.swap(other.mEntries);
      mIndexByHandle.swap(other.mIndexByHandle);
      std::swap(mFreeHandle, other.mFreeHandle);
    }

    /**
     * Added in our engine implementation: whether `handle` leads to an entry.
     */
    [[nodiscard]] bool IsLiveHandle(
      const std::int32_t handle
    ) const noexcept
    {
      return handle >= 0 && static_cast<std::size_t>(handle) < mIndexByHandle.size() &&
        mIndexByHandle[static_cast<std::size_t>(handle)] >= 0 &&
        static_cast<std::size_t>(mIndexByHandle[static_cast<std::size_t>(handle)]) < mEntries.size();
    }

    /**
     * Added in our engine implementation: whether a heap put back from a file can be used without leaving its lists.
     */
    [[nodiscard]] bool HasSoundHandles() const
    {
      const auto handles = static_cast<std::int64_t>(mIndexByHandle.size());
      for (const Entry& entry : mEntries) {
        if (!IsLiveHandle(entry.mHandle)) {
          return false;
        }
      }
      // The free handles are a chain through the index list that ends with -1.
      std::int32_t handle = mFreeHandle;
      for (std::int64_t steps = 0; handle != -1; ++steps) {
        if (handle < 0 || handle >= handles || steps >= handles) {
          return false;
        }
        handle = mIndexByHandle[static_cast<std::size_t>(handle)];
      }
      return true;
    }

    /**
     * Drops every open entry and every live handle, returning the heap to
     * its freshly-constructed state.
     */
    void clear()
    {
      mEntries.clear();
      mIndexByHandle.clear();
      mFreeHandle = -1;
    }

    /**
     * Appends one entry at the end of the heap array, allocates a handle pointing at that slot, then restores the heap
     * property by sifting the new entry upward. Returns the handle.
     */
    std::int32_t Push(
      float priority,
      node_type* node
    )
    {
      const std::size_t insertedAt = mEntries.size();
      const std::int32_t handle = AllocateHandle(static_cast<std::int32_t>(insertedAt));

      Entry entry;
      entry.mPriority = priority;
      entry.mNode = node;
      entry.mHandle = handle;
      mEntries.push_back(entry);

      SiftUp(insertedAt);
      return handle;
    }

    /**
     * Removes the root entry by swapping it with the last slot, sifting the displaced entry down over the shortened
     * range, recycling the removed entry's handle onto the freelist, and shrinking the array.
     */
    std::size_t Pop()
    {
      const std::size_t count = mEntries.size();
      if (count == 0) {
        return 0;
      }

      const std::size_t lastIndex = count - 1;
      std::int32_t releasedHandle = mEntries[0].mHandle;
      if (count != 1) {
        if (gAStarFastSearch) {
          SiftDownFrom(0, lastIndex, mEntries[lastIndex]);
        } else {
          SwapEntries(lastIndex, 0);
          SiftDownSwap(0, lastIndex);
          releasedHandle = mEntries[lastIndex].mHandle;
        }
      }

      mIndexByHandle[static_cast<std::size_t>(releasedHandle)] = mFreeHandle;
      mFreeHandle = releasedHandle;

      mEntries.resize(lastIndex);
      return lastIndex;
    }

    /**
     * Re-prioritises the entry behind `handle` in place, then restores the
     * heap property in whichever direction the change moved it.
     */
    void UpdatePriority(
      std::int32_t handle,
      float priority
    )
    {
      const std::size_t index = static_cast<std::size_t>(mIndexByHandle[static_cast<std::size_t>(handle)]);
      const float previous = mEntries[index].mPriority;
      mEntries[index].mPriority = priority;

      if (previous > priority) {
        SiftUp(index);
      } else {
        SiftDown(index, mEntries.size());
      }
    }

  private:
    /**
     * Returns a handle whose index slot now holds `index`, reusing the head of the freelist when one is available and
     * appending a fresh slot otherwise.
     */
    std::int32_t AllocateHandle(
      std::int32_t index
    )
    {
      if (mFreeHandle == -1) {
        const std::int32_t handle = static_cast<std::int32_t>(mIndexByHandle.size());
        mIndexByHandle.push_back(index);
        return handle;
      }

      const std::int32_t handle = mFreeHandle;
      mFreeHandle = mIndexByHandle[static_cast<std::size_t>(handle)];
      mIndexByHandle[static_cast<std::size_t>(handle)] = index;
      return handle;
    }

    /**
     * Exchanges two heap slots and repoints both handles at their new
     * positions, keeping `mIndexByHandle` authoritative.
     */
    void SwapEntries(
      std::size_t firstIndex,
      std::size_t secondIndex
    )
    {
      Entry& first = mEntries[firstIndex];
      Entry& second = mEntries[secondIndex];

      const Entry saved = first;
      first = second;
      second = saved;

      mIndexByHandle[static_cast<std::size_t>(first.mHandle)] = static_cast<std::int32_t>(firstIndex);
      mIndexByHandle[static_cast<std::size_t>(second.mHandle)] = static_cast<std::int32_t>(secondIndex);
    }

    /**
     * Walks one entry toward the root while it outranks its parent,
     * swapping as it goes.
     */
    void SiftUp(
      std::size_t index
    )
    {
      if (!gAStarFastSearch) {
        SiftUpSwap(index);
        return;
      }
      const Entry moving = mEntries[index];
      while (index != 0) {
        const std::size_t parent = (index - 1) / 2;
        if (moving.mPriority > mEntries[parent].mPriority) {
          break;
        }
        Place(index, mEntries[parent]);
        index = parent;
      }
      Place(index, moving);
    }

    /**
     * Walks one entry toward the leaves, repeatedly trading places with its smaller child until neither child outranks
     * it. `count` bounds the live range, which is how `Pop` sifts over the array minus its last slot.
     */
    void SiftDown(
      std::size_t index,
      std::size_t count
    )
    {
      if (!gAStarFastSearch) {
        SiftDownSwap(index, count);
        return;
      }
      SiftDownFrom(index, count, mEntries[index]);
    }

    void SiftUpSwap(
      std::size_t index
    )
    {
      while (index != 0) {
        const std::size_t parent = (index - 1) / 2;
        if (mEntries[index].mPriority > mEntries[parent].mPriority) {
          break;
        }
        SwapEntries(parent, index);
        index = parent;
      }
    }

    void SiftDownSwap(
      std::size_t index,
      std::size_t count
    )
    {
      for (;;) {
        const std::size_t left = 2 * index + 1;
        if (left >= count) {
          break;
        }

        std::size_t smallest = index;
        if (mEntries[index].mPriority > mEntries[left].mPriority) {
          smallest = left;
        }

        const std::size_t right = left + 1;
        if (right < count && mEntries[smallest].mPriority > mEntries[right].mPriority) {
          smallest = right;
        }

        if (smallest == index) {
          break;
        }

        SwapEntries(index, smallest);
        index = smallest;
      }
    }

    /**
     * Added in our engine implementation: `SiftDown` for `moving` starting at `index`, holding it aside as `SiftUp`
     * does: each smaller child moves up one slot and `moving` is written once where it stops.
     */
    void SiftDownFrom(
      std::size_t index,
      const std::size_t count,
      const Entry moving
    )
    {
      for (;;) {
        const std::size_t left = 2 * index + 1;
        if (left >= count) {
          break;
        }

        std::size_t smallest = index;
        float smallestPriority = moving.mPriority;
        if (smallestPriority > mEntries[left].mPriority) {
          smallest = left;
          smallestPriority = mEntries[left].mPriority;
        }

        const std::size_t right = left + 1;
        if (right < count && smallestPriority > mEntries[right].mPriority) {
          smallest = right;
        }

        if (smallest == index) {
          break;
        }

        Place(index, mEntries[smallest]);
        index = smallest;
      }
      Place(index, moving);
    }

    /**
     * Writes `entry` into slot `index` and points its handle there.
     */
    void Place(
      const std::size_t index,
      const Entry entry
    )
    {
      mEntries[index] = entry;
      mIndexByHandle[static_cast<std::size_t>(entry.mHandle)] = static_cast<std::int32_t>(index);
    }
  };

  /**
   * One edge offered by the owner's expansion: where to, and at what cost.
   */
  template <class TCell>
  struct AStarNeighbour
  {
    TCell mCell;
    float mCost;
  };

  /**
   * The A* search state shared by every instantiation.
   *
   * Owners supply:
   *
   *   float GetHeuristicCost(const TCell&) const;
   *   void  NoteCandidateCell(const TCell&, float estimate);
   *   Step  ExpandNode(const TCell&, neighbour_list&);  // Step{} = keep going
   */
  namespace detail
  {
    /**
     * 0 until first asked, then 1 (flat table) or 2; AStarSearch.cpp.
     */
    extern std::atomic<int> gAStarFlatNodeTableState;
    [[nodiscard]] int AStarFlatNodeTableDecide() noexcept;
  } // namespace detail

  /**
   * Decided once; every node-table call asks, so after the first answer this is
   * one load.
   */
  [[nodiscard]] inline bool AStarFlatNodeTableEnabled() noexcept
  {
    int state = detail::gAStarFlatNodeTableState.load(std::memory_order_relaxed);
    if (state == 0) [[unlikely]] {
      state = detail::AStarFlatNodeTableDecide();
    }
    return state == 1;
  }

  /**
   * Added in our engine implementation: the A* node table as a
   * FlatGenerationMap from the cell's 32-bit key to a node in a pool allocated
   * in chunks, so node addresses stay fixed while a query runs, as the parent
   * links and heap entries require. Clearing bumps the map's generation and
   * rewinds the pool instead of freeing every node.
   *
   * The search only finds and inserts by cell and never walks the table, so
   * any table that gives the same answers gives the same paths.
   */
  template <class TCell, class TNode>
  class AStarFlatNodeTable
  {
    static_assert(sizeof(TCell) == sizeof(std::uint32_t), "the cell is its own 32-bit key");

  public:
    [[nodiscard]] TNode* Find(
      const TCell& cell
    ) noexcept
    {
      TNode* const* const found = mIndex.Find(Key(cell));
      return (found != nullptr) ? *found : nullptr;
    }

    /**
     * Asks for what `Find(cell)` reads first.
     */
    void Prefetch(
      const TCell& cell
    ) const noexcept
    {
      mIndex.Prefetch(Key(cell));
    }

    /**
     * Adds an unvisited node for `cell`, which must not be in the table.
     */
    [[nodiscard]] TNode& Insert(
      const TCell& cell
    )
    {
      if (mPoolUsed == mChunks.size() * kChunkNodes) {
        mChunks.push_back(std::make_unique<TNode[]>(kChunkNodes));
      }
      TNode* const node = &mChunks[mPoolUsed / kChunkNodes][mPoolUsed % kChunkNodes];
      ++mPoolUsed;
      *node = TNode();
      node->mCell = cell;
      (void)mIndex.Insert(Key(cell), node);
      return *node;
    }

    void Clear() noexcept
    {
      mPoolUsed = 0;
      mIndex.Clear();
    }

    [[nodiscard]] std::size_t Size() const noexcept
    {
      return mPoolUsed;
    }

    /**
     * The node inserted as number `index` since the last Clear.
     */
    [[nodiscard]] TNode& At(
      const std::size_t index
    ) noexcept
    {
      return mChunks[index / kChunkNodes][index % kChunkNodes];
    }

    /**
     * Takes back every node inserted after the first `count`, the last ones first.
     */
    void Truncate(
      const std::size_t count
    ) noexcept
    {
      while (mPoolUsed > count) {
        --mPoolUsed;
        mIndex.Erase(Key(At(mPoolUsed).mCell));
      }
    }

    /**
     * Holds the nodes of `other`, in its order, each with its parent among them; `other` is only read.
     */
    void CopyFrom(
      const AStarFlatNodeTable& other
    )
    {
      Clear();
      for (std::size_t used = 0; used < other.mPoolUsed; ++used) {
        const TNode& from = other.mChunks[used / kChunkNodes][used % kChunkNodes];
        Insert(from.mCell) = from;
      }
      for (std::size_t used = 0; used < mPoolUsed; ++used) {
        TNode& node = At(used);
        if (node.mParent != nullptr) {
          node.mParent = Find(node.mParent->mCell);
        }
      }
    }

    template <class TFn>
    void ForEach(
      TFn&& fn
    )
    {
      for (std::size_t used = 0; used < mPoolUsed; ++used) {
        fn(mChunks[used / kChunkNodes][used % kChunkNodes]);
      }
    }

  private:
    static constexpr std::size_t kChunkNodes = 1024;

    [[nodiscard]] static std::uint32_t Key(
      const TCell& cell
    ) noexcept
    {
      std::uint32_t key;
      std::memcpy(&key, &cell, sizeof(key));
      return key;
    }

    core::FlatGenerationMap<TNode*> mIndex;
    std::vector<std::unique_ptr<TNode[]>> mChunks;
    std::size_t mPoolUsed = 0;
  };

  /**
   * The choice is made once per process, so every table is read the way it was
   * built.
   */
  template <class TCell, class TNode, class TCellTraits, bool kAllowFlat>
  class AStarNodeTable
  {
    using legacy_type = fa::hash_map<TCell, TNode, TCellTraits>;
    using flat_type = AStarFlatNodeTable<TCell, TNode>;

    [[nodiscard]] static bool UseFlat() noexcept
    {
      if constexpr (kAllowFlat) {
        static_assert(sizeof(flat_type*) <= sizeof(legacy_type), "the flat table's pointer fits the hash_map's bytes");
        return AStarFlatNodeTableEnabled();
      } else {
        return false;
      }
    }

  public:
    AStarNodeTable()
    {
      if constexpr (kAllowFlat) {
        if (UseFlat()) {
          mStorage.flat = new flat_type();
          return;
        }
      }
      ::new (&mStorage.legacy) legacy_type();
    }

    ~AStarNodeTable()
    {
      if constexpr (kAllowFlat) {
        if (UseFlat()) {
          delete Flat();
          return;
        }
      }
      Legacy().~legacy_type();
    }

    AStarNodeTable(const AStarNodeTable&) = delete;
    AStarNodeTable& operator=(const AStarNodeTable&) = delete;

    [[nodiscard]] TNode* Find(
      const TCell& cell
    )
    {
      if constexpr (kAllowFlat) {
        if (UseFlat()) {
          return Flat()->Find(cell);
        }
      }
      const typename legacy_type::iterator found = Legacy().find(cell);
      return (found != Legacy().end()) ? &found->second : nullptr;
    }

    [[nodiscard]] TNode& FindOrCreate(
      const TCell& cell
    )
    {
      if constexpr (kAllowFlat) {
        if (UseFlat()) {
          flat_type* const flat = Flat();
          TNode* const found = flat->Find(cell);
          return (found != nullptr) ? *found : flat->Insert(cell);
        }
      }
      const typename legacy_type::iterator found = Legacy().find(cell);
      if (found != Legacy().end()) {
        return found->second;
      }
      TNode fresh;
      fresh.mCell = cell;
      return Legacy().insert(typename legacy_type::value_type(cell, fresh)).first->second;
    }

    /**
     * Added in our engine implementation: `cell` will be looked up soon.
     */
    void Prefetch(
      const TCell& cell
    ) const noexcept
    {
      if constexpr (kAllowFlat) {
        if (UseFlat()) {
          Flat()->Prefetch(cell);
        }
      }
    }

    void clear()
    {
      if constexpr (kAllowFlat) {
        if (UseFlat()) {
          Flat()->Clear();
          return;
        }
      }
      Legacy().clear();
    }

    /**
     * Added in our engine implementation: the flat table; only while `AStarFlatNodeTableEnabled`.
     */
    [[nodiscard]] flat_type& FlatTable() const noexcept
    {
      return *Flat();
    }

    void SwapFlatWith(
      AStarNodeTable& other
    ) noexcept
    {
      std::swap(mStorage.flat, other.mStorage.flat);
    }

    /**
     * Added in our engine implementation (replay keyframes): every node, in no particular order.
     */
    template <class TFn>
    void ForEach(
      TFn&& fn
    )
    {
      if constexpr (kAllowFlat) {
        if (UseFlat()) {
          Flat()->ForEach(fn);
          return;
        }
      }
      for (auto& entry : Legacy()) {
        fn(entry.second);
      }
    }

  private:
    [[nodiscard]] legacy_type& Legacy() noexcept
    {
      return mStorage.legacy;
    }
    [[nodiscard]] flat_type* Flat() const noexcept
    {
      return mStorage.flat;
    }

    /**
     * One of the two tables, chosen once in the constructor (`UseFlat`).
     */
    union Storage
    {
      Storage() noexcept {}
      ~Storage() {}

      legacy_type legacy;
      flat_type* flat;
    } mStorage;
  };

  /**
   * Added in our engine implementation (`sim_PathFastSearch`, 64-bit builds): the node table of a search that lives
   * for one call and reaches few cells. The nodes and the index from a cell's 16-bit key (`TKeyOf`) to its node are
   * inside the table, so nothing is allocated until a search holds more than `kInlineNodes` cells.
   *
   * `TKeyOf` gives two cells the same key exactly when `TCellTraits` orders neither before the other. The search
   * only finds and inserts by cell, so this table and the `fa::hash_map` give the same answers; the `fa::hash_map`
   * is used when the switch is off while the table is made, and on 32-bit builds.
   */
  template <class TCell, class TNode, class TCellTraits, class TKeyOf, std::size_t kInlineNodes = 128>
  class AStarSmallNodeTable
  {
    static_assert(std::is_trivially_destructible_v<TNode>, "nodes are dropped without being destroyed");
    static_assert(kInlineNodes >= 1 && (kInlineNodes & (kInlineNodes - 1)) == 0, "a power of two");

    using legacy_type = fa::hash_map<TCell, TNode, TCellTraits>;

  public:
    AStarSmallNodeTable()
      : mInline(SCFA_ARCH_64BIT != 0 && gAStarFastSearch)
    {
      if (mInline) {
        std::memset(mInlineSlots, 0, sizeof(mInlineSlots));
      } else {
        mLegacy.emplace();
      }
    }

    AStarSmallNodeTable(const AStarSmallNodeTable&) = delete;
    AStarSmallNodeTable& operator=(const AStarSmallNodeTable&) = delete;

    [[nodiscard]] TNode* Find(
      const TCell& cell
    )
    {
      if (!mInline) {
        const typename legacy_type::iterator found = mLegacy->find(cell);
        return (found != mLegacy->end()) ? &found->second : nullptr;
      }
      return FindKey(TKeyOf{}(cell));
    }

    [[nodiscard]] TNode& FindOrCreate(
      const TCell& cell
    )
    {
      if (!mInline) {
        const typename legacy_type::iterator found = mLegacy->find(cell);
        if (found != mLegacy->end()) {
          return found->second;
        }
        TNode fresh;
        fresh.mCell = cell;
        return mLegacy->insert(typename legacy_type::value_type(cell, fresh)).first->second;
      }

      const std::uint16_t key = TKeyOf{}(cell);
      if (TNode* const found = FindKey(key)) {
        return *found;
      }
      // Never more than half full, so a probe always ends at an empty slot.
      if (2u * (mCount + 1u) > mSlotCount) {
        GrowSlots();
      }
      if (mCount == kInlineNodes * (1u + mChunks.size())) {
        mChunks.push_back(std::make_unique_for_overwrite<TNode[]>(kInlineNodes));
      }
      TNode* const node = ::new (static_cast<void*>(NodeAt(mCount))) TNode();
      node->mCell = cell;
      StoreSlot(key, mCount);
      ++mCount;
      return *node;
    }

    void clear()
    {
      if (!mInline) {
        mLegacy->clear();
        return;
      }
      if (mCount != 0u) {
        std::memset(mSlots, 0, mSlotCount * sizeof(std::uint64_t));
        mCount = 0u;
      }
    }

  private:
    static constexpr std::size_t kInlineSlots = 2u * kInlineNodes;

    [[nodiscard]] TNode* NodeAt(
      const std::size_t number
    ) noexcept
    {
      if (number < kInlineNodes) {
        return reinterpret_cast<TNode*>(mInlineNodes) + number;
      }
      return &mChunks[number / kInlineNodes - 1u][number % kInlineNodes];
    }

    [[nodiscard]] std::size_t FirstSlot(
      const std::uint16_t key
    ) const noexcept
    {
      return (static_cast<std::uint32_t>(key) * 0x9E3779B1u >> 8u) & (mSlotCount - 1u);
    }

    /**
     * A slot is 0 while empty, else the key below the node's number plus one.
     */
    [[nodiscard]] TNode* FindKey(
      const std::uint16_t key
    ) noexcept
    {
      for (std::size_t index = FirstSlot(key);; index = (index + 1u) & (mSlotCount - 1u)) {
        const std::uint64_t slot = mSlots[index];
        if (slot == 0u) {
          return nullptr;
        }
        if (static_cast<std::uint16_t>(slot) == key) {
          return NodeAt(static_cast<std::size_t>(slot >> 16u) - 1u);
        }
      }
    }

    void StoreSlot(
      const std::uint16_t key,
      const std::size_t number
    ) noexcept
    {
      std::size_t index = FirstSlot(key);
      while (mSlots[index] != 0u) {
        index = (index + 1u) & (mSlotCount - 1u);
      }
      mSlots[index] = (static_cast<std::uint64_t>(number + 1u) << 16u) | key;
    }

    void GrowSlots()
    {
      std::vector<std::uint64_t> grown(2u * mSlotCount, 0u);
      const std::vector<std::uint64_t> old(mSlots, mSlots + mSlotCount);
      mHeapSlots.swap(grown);
      mSlots = mHeapSlots.data();
      mSlotCount = mHeapSlots.size();
      for (const std::uint64_t slot : old) {
        if (slot != 0u) {
          StoreSlot(static_cast<std::uint16_t>(slot), static_cast<std::size_t>(slot >> 16u) - 1u);
        }
      }
    }

    const bool mInline; // which of the two tables this one is, decided when it is made
    std::optional<legacy_type> mLegacy;
    std::size_t mCount = 0;
    std::size_t mSlotCount = kInlineSlots;
    std::uint64_t* mSlots = mInlineSlots;
    std::vector<std::uint64_t> mHeapSlots;
    std::vector<std::unique_ptr<TNode[]>> mChunks; // the nodes past the inline ones, kInlineNodes each
    std::uint64_t mInlineSlots[kInlineSlots];
    alignas(TNode) unsigned char mInlineNodes[kInlineNodes * sizeof(TNode)];
  };

  template <
    class TCell,
    class TTraits,
    class TCellTraits = fa::hash_compare<TCell>,
    bool kAllowFlatTable = false,
    class TTable = AStarNodeTable<TCell, AStarNode<TCell>, TCellTraits, kAllowFlatTable>>
  class AStarSearch
  {
  public:
    using node_type = AStarNode<TCell>;
    using table_type = TTable;
    using heap_type = AStarOpenHeap<TCell>;
    using neighbour_type = AStarNeighbour<TCell>;

    // The expansion buffer lives on the search's stack frame: 200 inline
    // entries before it spills to the heap.
    using neighbour_list = core::FastVectorN<neighbour_type, 200>;

    /**
     * Added in our engine implementation (sim_PathAheadAcrossTicks): where a search stood when `NoteUndo` was called,
     * so that `Undo` can put it back there. Only with the flat node table.
     */
    struct SUndo
    {
      std::size_t mNodeCount = 0;
      heap_type mOpen;
      std::vector<std::pair<node_type*, node_type>> mChanged; // each changed node before the change, in order
    };

  protected:
    table_type mNodes;
    heap_type mOpen;
#if SCFA_ARCH_64BIT // sim_PathAheadAcrossTicks
    SUndo* mUndo = nullptr;
#endif

  public:
    AStarSearch() = default;

#if SCFA_ARCH_64BIT // sim_PathAheadAcrossTicks
    void NoteUndo(
      SUndo& undo
    )
    {
      undo.mNodeCount = NodeCount();
      undo.mOpen.CopyFrom(mOpen, [](node_type& node) {
        return &node;
      });
      undo.mChanged.clear();
      mUndo = &undo;
    }

    void EndUndo() noexcept
    {
      mUndo = nullptr;
    }

    void Undo(
      SUndo& undo
    ) noexcept
    {
      for (std::size_t i = undo.mChanged.size(); i > 0; --i) {
        *undo.mChanged[i - 1].first = undo.mChanged[i - 1].second;
      }
      mNodes.FlatTable().Truncate(undo.mNodeCount);
      mOpen.SwapWith(undo.mOpen);
    }
#endif

    [[nodiscard]] table_type& Nodes() noexcept
    {
      return mNodes;
    }
    [[nodiscard]] heap_type& OpenSet() noexcept
    {
      return mOpen;
    }

    /**
     * Returns the search to its initial state so the owner can start a new
     * query without reallocating either structure.
     */
    void ResetSearch()
    {
      mOpen.clear();
      mNodes.clear();
    }

    // Added in our engine implementation (sim_PathAheadAcrossTicks): a search as it stands, copied, compared and
    // exchanged; only with the flat node table.
    [[nodiscard]] std::size_t NodeCount() const noexcept
    {
      return mNodes.FlatTable().Size();
    }

    /**
     * This search stands where `other` stands; `other` is only read.
     */
    void CopyOpenAndNodes(
      const AStarSearch& other
    )
    {
      auto& nodes = mNodes.FlatTable();
      nodes.CopyFrom(other.mNodes.FlatTable());
      mOpen.CopyFrom(other.mOpen, [&nodes](const node_type& node) {
        return nodes.Find(node.mCell);
      });
    }

    void SwapSearchWith(
      AStarSearch& other
    ) noexcept
    {
      mNodes.SwapFlatWith(other.mNodes);
      mOpen.SwapWith(other.mOpen);
    }

    [[nodiscard]] bool SameSearchAs(
      const AStarSearch& other
    ) const
    {
      const auto sameCell = [](const node_type* const a, const node_type* const b) {
        return (a == nullptr) == (b == nullptr) &&
          (a == nullptr || std::memcmp(&a->mCell, &b->mCell, sizeof(TCell)) == 0);
      };
      auto& nodes = mNodes.FlatTable();
      auto& others = other.mNodes.FlatTable();
      const auto& entries = mOpen.Entries();
      const auto& otherEntries = other.mOpen.Entries();
      const auto& handles = mOpen.IndexByHandle();
      const auto& otherHandles = other.mOpen.IndexByHandle();
      if (
        nodes.Size() != others.Size() || entries.size() != otherEntries.size() ||
        handles.size() != otherHandles.size() || mOpen.FreeHandle() != other.mOpen.FreeHandle()
      ) {
        return false;
      }
      for (std::size_t i = 0; i < nodes.Size(); ++i) {
        const node_type& a = nodes.At(i);
        const node_type& b = others.At(i);
        if (
          !sameCell(&a, &b) || a.mState != b.mState || !sameCell(a.mParent, b.mParent) ||
          std::memcmp(&a.mCost, &b.mCost, sizeof(float)) != 0 ||
          std::memcmp(&a.mEstimate, &b.mEstimate, sizeof(float)) != 0 || a.mHandle != b.mHandle
        ) {
          return false;
        }
      }
      for (std::size_t i = 0; i < entries.size(); ++i) {
        if (
          std::memcmp(&entries[i].mPriority, &otherEntries[i].mPriority, sizeof(float)) != 0 ||
          entries[i].mHandle != otherEntries[i].mHandle || !sameCell(entries[i].mNode, otherEntries[i].mNode)
        ) {
          return false;
        }
      }
      for (std::size_t i = 0; i < handles.size(); ++i) {
        if (handles[i] != otherHandles[i]) {
          return false;
        }
      }
      return true;
    }

    /**
     * Returns the search record for `cell`, creating a default (unvisited)
     * record when the cell has not been reached yet.
     */
    [[nodiscard]] node_type& FindOrCreateNode(
      const TCell& cell
    )
    {
      return mNodes.FindOrCreate(cell);
    }

    /**
     * Seeds `cell` as a zero-cost origin. An unvisited cell is opened with its heuristic as priority; an already-open
     * cell that was reached at a non-zero cost is re-rooted to cost zero and re-prioritised.
     */
    void AddStartNode(
      const TCell& cell,
      TTraits& traits
    )
    {
      node_type& node = FindOrCreateNode(cell);

      switch (node.mState) {
      case AStarNodeState::Unvisited: {
        node.mState = AStarNodeState::Open;

        const float estimate = traits.GetHeuristicCost(cell);
        traits.NoteCandidateCell(cell, estimate);

        node.mEstimate = estimate;
        node.mParent = nullptr;
        node.mCell = cell;
        node.mCost = 0.0f;
        node.mHandle = mOpen.Push(estimate, &node);
        break;
      }

      case AStarNodeState::Open: {
        if (node.mCost > 0.0f) {
          node.mParent = nullptr;
          node.mCost = 0.0f;
          node.mCell = cell;
          mOpen.UpdatePriority(node.mHandle, node.mEstimate);
        }
        break;
      }

      case AStarNodeState::Closed:
      default:
        // "node.mState == CLOSED", AStarSearch.h:195
        assert(node.mState == AStarNodeState::Closed);
        break;
      }
    }

    /**
     * Materialises the parent chain ending at `cell` into `outCells`, in start-to-goal order. Reports false when the
     * cell was never reached.
     */
    [[nodiscard]] bool BuildPath(
      const TCell& cell,
      fa::vector<TCell>& outCells
    )
    {
      node_type* const goal = mNodes.Find(cell);
      if (goal == nullptr) {
        return false;
      }

      std::size_t length = 0;
      for (const node_type* step = goal; step != nullptr; step = step->mParent) {
        ++length;
      }

      outCells.resize(length, TCell());

      std::size_t writeIndex = length;
      for (const node_type* step = goal; step != nullptr; step = step->mParent) {
        outCells[--writeIndex] = step->mCell;
      }
      return true;
    }

    /**
     * The A* main loop. Each pass takes the cheapest open node and asks the owner to expand it; a non-default step from
     * the owner ends the pass and is returned (goal reached, budget spent, ...).
     */
    auto WorkOnce(
      TTraits& traits
    )
    {
      using step_type = decltype(traits.ExpandNode(std::declval<const TCell&>(), std::declval<neighbour_list&>()));

      neighbour_list neighbours;

      while (!mOpen.empty()) {
        node_type* const current = mOpen.top();

        neighbours.clear();
        const step_type step = traits.ExpandNode(current->mCell, neighbours);
        if (step != step_type{}) {
          return step;
        }

#if SCFA_ARCH_64BIT // sim_PathAheadAcrossTicks
        if constexpr (kAllowFlatTable) {
          if (mUndo != nullptr) [[unlikely]] {
            mUndo->mChanged.emplace_back(current, *current);
          }
        }
#endif
        if constexpr (kAllowFlatTable) {
          for (const neighbour_type& neighbour : neighbours) {
            mNodes.Prefetch(neighbour.mCell); // lines of a large table: all asked for, then read one after the other
          }
        }
        current->mState = AStarNodeState::Closed;
        (void)mOpen.Pop();

        for (const neighbour_type& neighbour : neighbours) {
          node_type& node = FindOrCreateNode(neighbour.mCell);
          const float reachedCost = current->mCost + neighbour.mCost;

          switch (node.mState) {
          case AStarNodeState::Unvisited: {
            node.mState = AStarNodeState::Open;

            const float estimate = traits.GetHeuristicCost(neighbour.mCell);
            traits.NoteCandidateCell(neighbour.mCell, estimate);

            node.mEstimate = estimate;
            node.mParent = current;
            node.mCell = neighbour.mCell;
            node.mCost = reachedCost;
            node.mHandle = mOpen.Push(reachedCost + estimate, &node);
            break;
          }

          case AStarNodeState::Open: {
            // Only a genuinely cheaper route re-parents; the
            // estimate is unchanged, so this is a decrease-key.
            if (node.mCost > reachedCost) {
#if SCFA_ARCH_64BIT // sim_PathAheadAcrossTicks
              if constexpr (kAllowFlatTable) {
                if (mUndo != nullptr) [[unlikely]] {
                  mUndo->mChanged.emplace_back(&node, node);
                }
              }
#endif
              node.mParent = current;
              node.mCell = neighbour.mCell;
              node.mCost = reachedCost;
              mOpen.UpdatePriority(node.mHandle, node.mEstimate + reachedCost);
            }
            break;
          }

          case AStarNodeState::Closed:
          default:
            // "neib->mState == CLOSED", AStarSearch.h:253
            assert(node.mState == AStarNodeState::Closed);
            break;
          }
        }
      }

      return step_type{};
    }
  };
} // namespace scfa
