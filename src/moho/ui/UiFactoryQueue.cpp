// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"

/**
 * Language-level default construction of one empty queue row.
 */
moho::FactoryQueueDisplayItem::FactoryQueueDisplayItem() noexcept
  : blueprintId()
  , count(0)
  , commands()
{}

/**
 * Seeds the blueprint-id string to empty SSO state, assigns the source id into it and stores the queued count.
 */
moho::FactoryQueueDisplayItem::FactoryQueueDisplayItem(
  const fa::string& sourceBlueprintId,
  const std::int32_t sourceCount
)
  : blueprintId(sourceBlueprintId)
  , count(sourceCount)
  , commands()
{}

/**
 * Copy-constructs one queue row in place: legacy-string assign of the blueprint id, raw copy of the count lane,
 * then legacy-vector copy assignment of the command-id lane.
 */
moho::FactoryQueueDisplayItem::FactoryQueueDisplayItem(
  const FactoryQueueDisplayItem& other
)
  : blueprintId(other.blueprintId)
  , count(other.count)
  , commands(other.commands)
{}

/**
 * Element assignment the copy loop inlines: `blueprintId.assign(src, 0, npos)`, `count = src.count`, then legacy-vector
 * copy assignment of the command-id lane.
 */
moho::FactoryQueueDisplayItem& moho::FactoryQueueDisplayItem::operator=(
  const FactoryQueueDisplayItem& other
)
{
  blueprintId.assign(other.blueprintId, 0u, fa::string::npos);
  count = other.count;
  commands = other.commands;
  return *this;
}
namespace
{

  constexpr const char* kFactoryQueueChangedModule = "/lua/ui/game/gamemain.lua";
  constexpr const char* kFactoryQueueChangedCallback = "OnQueueChanged";
  /**
   * Preserved verbatim rather than regenerated from the import path.
   */
  constexpr const char* kFactoryQueueChangedWarning =
    "Failure while running '/lua/ui/game/construction.lua:OnQueueChanged': %s";

  constexpr std::uint32_t kFactoryQueueMaxCapacity = 0x5555555u;

  /**
   * Assigns one half-open range of queue rows onto an already-constructed
   * destination range and returns the advanced destination cursor.
   */
  FactoryQueueItem* CopyBuildQueueItems(
    FactoryQueueItem* const destination,
    FactoryQueueItem* const source,
    FactoryQueueItem* const end
  )
  {
    auto* sourceCursor = source;
    auto* destinationCursor = destination;
    while (sourceCursor != end) {
      *destinationCursor = *sourceCursor;
      ++sourceCursor;
      ++destinationCursor;
    }
    return destinationCursor;
  }

  /**
   * Register-shuffling bridge the compiler emitted for the `std::copy` call in the grow-in-place assignment branch:
   * forwards `(destinationBegin, sourceBegin, sourceEnd)` to `CopyBuildQueueItems`.
   */
  FactoryQueueItem* CopyBuildQueueItemsThiscallAdapter(
    FactoryQueueItem* const sourceEnd,
    FactoryQueueItem* const sourceBegin,
    FactoryQueueItem* const destinationBegin
  )
  {
    return CopyBuildQueueItems(destinationBegin, sourceBegin, sourceEnd);
  }

  /**
   * Destroys one half-open range of queue rows in place: frees each row's command-id buffer and clears
   * its triple, then frees the blueprint-id string buffer when heap-backed and restores empty SSO state.
   */
  void DeleteRangeBuildQueueItems(
    FactoryQueueItem* begin,
    FactoryQueueItem* const end
  )
  {
    while (begin != end) {
      // Free the row's command-id buffer and null all three lanes: _Tidy().
      // The element is trivially destructible, so there is no per-element pass.
      begin->commands = decltype(begin->commands){};

      if (begin->blueprintId.myRes >= 0x10u) {
        ::operator delete(begin->blueprintId.bx.ptr);
      }
      begin->blueprintId.myRes = 0x0Fu;
      begin->blueprintId.mySize = 0u;
      begin->blueprintId.bx.buf[0] = '\0';

      ++begin;
    }
  }

  void DeleteRangeBuildQueueItemsThiscallAdapter(
    FactoryQueueItem* const rangeEnd,
    FactoryQueueItem* const rangeBegin
  )
  {
    DeleteRangeBuildQueueItems(rangeBegin, rangeEnd);
  }

  /**
   * Copy-constructs `[first, last)` into raw storage at `destination` and returns
   * the advanced destination cursor. On a throw partway through.
   */
  FactoryQueueItem* UninitializedCopyBuildQueueItems(
    const FactoryQueueItem* const first,
    const FactoryQueueItem* const last,
    FactoryQueueItem* const destination
  )
  {
    FactoryQueueItem* destinationCursor = destination;
    try {
      for (const FactoryQueueItem* cursor = first; cursor != last; ++cursor) {
        if (destinationCursor != nullptr) {
          ::new (static_cast<void*>(destinationCursor)) FactoryQueueItem(*cursor);
        }
        ++destinationCursor;
      }
    } catch (...) {
      for (FactoryQueueItem* rollback = destination; rollback != destinationCursor; ++rollback) {
        rollback->~FactoryQueueItem();
      }
      throw;
    }
    return destinationCursor;
  }

  FactoryQueueItem* UninitializedCopyBuildQueueItemsAdapter(
    const FactoryQueueItem* const first,
    const FactoryQueueItem* const last,
    FactoryQueueItem* const destination
  )
  {
    return UninitializedCopyBuildQueueItems(first, last, destination);
  }

  /**
   * Installs a fresh, empty 0x30-stride buffer of `capacity` rows into the queue lane: rejects lengths past the legacy
   * growth ceiling, allocates through the checked 48-byte lane allocator (or `operator new(0)` for the empty case).
   */
  bool AllocateBuildQueueStorage(
    FactoryQueueLanes& lanes,
    const std::uint32_t capacity
  )
  {
    if (capacity > kFactoryQueueMaxCapacity) {
      throw std::length_error("vector<T> overlong");
    }

    // VC8 _Buy(n): drop to empty, then one exact-size allocation with
    // mLast == mFirst -- reserve() on an empty vector is precisely that.
    lanes = FactoryQueueLanes{};
    lanes.reserve(capacity);
    return true;
  }

  struct FactoryQueueItemMismatch
  {
    const FactoryQueueItem* left;
    const FactoryQueueItem* right;
  };

  /**
   * `std::mismatch` over two queue ranges. Two rows match when their blueprint ids compare equal and their counts
   * are identical; the command-id lane is deliberately not part of the test.
   */
  [[nodiscard]] FactoryQueueItemMismatch FindFirstBuildQueueItemMismatch(
    const FactoryQueueItem* const first1,
    const FactoryQueueItem* const last1,
    const FactoryQueueItem* const first2
  )
  {
    const FactoryQueueItem* leftCursor = first1;
    const FactoryQueueItem* rightCursor = first2;
    while (leftCursor != last1) {
      if (!(leftCursor->blueprintId == rightCursor->blueprintId) || leftCursor->count != rightCursor->count) {
        break;
      }
      ++leftCursor;
      ++rightCursor;
    }
    return FactoryQueueItemMismatch{leftCursor, rightCursor};
  }

  /**
   * Reports whether a freshly-built snapshot already equals the published
   * queue: same row count, and `std::mismatch` reaching the snapshot end.
   */
  [[nodiscard]] bool IsBuildQueueSnapshotUnchanged(
    const moho::FactoryQueueDisplaySnapshot& snapshot
  )
  {
    const FactoryQueueLanes& currentLanes = CurrentBuildQueueLanes();
    if (snapshot.size() != currentLanes.size()) {
      return false;
    }

    auto& mutableSnapshot = const_cast<moho::FactoryQueueDisplaySnapshot&>(snapshot);
    auto& mutableCurrent = const_cast<FactoryQueueLanes&>(currentLanes);
    const FactoryQueueItemMismatch mismatch =
      FindFirstBuildQueueItemMismatch(mutableSnapshot.begin(), mutableSnapshot.end(), mutableCurrent.begin());
    return mismatch.left == mutableSnapshot.end();
  }

  /**
   * Publishes `snapshot` into the global build queue, with `this` folded to `sCurrentBuildQueue`.
   */
  moho::FactoryQueueDisplaySnapshot& AssignCurrentBuildQueueFromSnapshot(
    const moho::FactoryQueueDisplaySnapshot& snapshot
  )
  {
    if (&snapshot == &moho::sCurrentBuildQueue) {
      return moho::sCurrentBuildQueue;
    }

    FactoryQueueLanes& currentLanes = CurrentBuildQueueLanes();

    auto& mutableSnapshot = const_cast<moho::FactoryQueueDisplaySnapshot&>(snapshot);
    const std::size_t sourceCount = mutableSnapshot.size();
    if (sourceCount == 0u) {
      // Erase the whole published queue and keep its buffer.
      FactoryQueueItem* rebasedBegin = nullptr;
      (void)moho::RebaseFactoryQueueRangeAndTrimTail(&rebasedBegin, currentLanes.begin(), currentLanes.end());
      return moho::sCurrentBuildQueue;
    }

    const std::size_t currentCount = currentLanes.size();
    if (sourceCount <= currentCount) {
      // Assign over the live prefix, destroy the surplus tail.
      // DeleteRangeBuildQueueItems is explicit because it frees each row's
      // command-id buffer and blueprint-id string, which the element destructor
      // does not.
      FactoryQueueItem* const newEnd =
        CopyBuildQueueItems(currentLanes.begin(), mutableSnapshot.begin(), mutableSnapshot.end());
      DeleteRangeBuildQueueItems(newEnd, currentLanes.end());
      while (currentLanes.size() > sourceCount) {
        currentLanes.pop_back_no_destroy();
      }
      return moho::sCurrentBuildQueue;
    }

    if (sourceCount <= currentLanes.capacity()) {
      // Assign over the live rows, then build the extra tail rows into the
      // spare capacity.
      FactoryQueueItem* const sourceSplit = mutableSnapshot.begin() + currentCount;
      (void)CopyBuildQueueItemsThiscallAdapter(sourceSplit, mutableSnapshot.begin(), currentLanes.begin());
      (void)UninitializedCopyBuildQueueItemsAdapter(sourceSplit, mutableSnapshot.end(), currentLanes.end());
      while (currentLanes.size() < sourceCount) {
        currentLanes.push_back_no_construct();
      }
      return moho::sCurrentBuildQueue;
    }

    // Capacity is short - destroy, free, rebuy, rebuild.
    if (!currentLanes.empty()) {
      DeleteRangeBuildQueueItemsThiscallAdapter(currentLanes.end(), currentLanes.begin());
    }

    if (AllocateBuildQueueStorage(currentLanes, static_cast<std::uint32_t>(sourceCount))) {
      (void)UninitializedCopyBuildQueueItemsAdapter(
        mutableSnapshot.begin(), mutableSnapshot.end(), currentLanes.begin()
      );
      while (currentLanes.size() < sourceCount) {
        currentLanes.push_back_no_construct();
      }
    }
    return moho::sCurrentBuildQueue;
  }
} // namespace

/**
 * Compacts the published queue window by assigning the half-open tail `[sourceBegin, sCurrentBuildQueue end)` down onto
 * `destinationBegin`, destroying the vacated tail and republishing `_Mylast`.
 */
moho::FactoryQueueDisplayItem** moho::RebaseFactoryQueueRangeAndTrimTail(
  FactoryQueueDisplayItem** const outBegin,
  FactoryQueueDisplayItem* const destinationBegin,
  FactoryQueueDisplayItem* const sourceBegin
)
{
  FactoryQueueLanes& currentLanes = CurrentBuildQueueLanes();
  if (destinationBegin != sourceBegin) {
    // Shift the survivors down over [destinationBegin, sourceBegin), destroy
    // the vacated tail and rebase mLast: erase(first, last). The explicit
    // DeleteRangeBuildQueueItems stays because it also frees each row's
    // command-id buffer and blueprint-id string, which the element destructor
    // does not.
    FactoryQueueDisplayItem* const newEnd = CopyBuildQueueItems(destinationBegin, sourceBegin, currentLanes.end());
    DeleteRangeBuildQueueItems(newEnd, currentLanes.end());
    while (currentLanes.end() != newEnd) {
      currentLanes.pop_back_no_destroy();
    }
  }

  *outBegin = destinationBegin;
  return outBegin;
}

/**
 * Per-beat refresh of the factory build-queue mirror. While a factory is bound, rebuilds a stack-local snapshot of its
 * queue through a temporary weak link and - when the snapshot differs from what is published.
 */
void moho::UI_FactoryCommandQueueHandlerBeat()
{
  LuaPlus::LuaState* const state = ResolveUiManagerLuaState();

  LuaPlus::LuaObject queueTable;
  bool queueChanged = true;

  if (sCurrentBuildFactory.GetObjectPtr() != nullptr) {
    FactoryQueueDisplaySnapshot snapshot;

    WeakPtr<UserUnit> factoryLink(sCurrentBuildFactory);

    RebuildFactoryQueueDisplaySnapshot(snapshot, factoryLink);

    if (IsBuildQueueSnapshotUnchanged(snapshot)) {
      queueChanged = false;
    } else {
      BuildFactoryQueueLuaTable(snapshot, state, &queueTable);
      (void)AssignCurrentBuildQueueFromSnapshot(snapshot);
    }
  } else {
    // No factory bound. Nothing to announce unless a queue is still published.
    FactoryQueueLanes& currentLanes = CurrentBuildQueueLanes();
    if (currentLanes.empty()) {
      return;
    }

    queueTable.AssignNil(state);
    FactoryQueueDisplayItem* rebasedBegin = nullptr;
    (void)RebaseFactoryQueueRangeAndTrimTail(&rebasedBegin, currentLanes.begin(), currentLanes.end());
  }

  if (!queueChanged) {
    return;
  }

  try {
    const LuaPlus::LuaObject moduleObject = SCR_Import(state, kFactoryQueueChangedModule);
    const LuaPlus::LuaObject callbackObject = moduleObject[kFactoryQueueChangedCallback];
    LuaPlus::LuaFunction<void> callbackFunction(callbackObject);
    callbackFunction(queueTable);
  } catch (const std::exception& exception) {
    scfa::Warnf(kFactoryQueueChangedWarning, exception.what() != nullptr ? exception.what() : "");
  }
}
