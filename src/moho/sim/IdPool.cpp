// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/IdPool.h"
#include "moho/sim/SimArchiveMode.h"

#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"

using namespace moho;

scfa::RType* IdPool::sType = nullptr;

namespace
{
  constexpr int kHistoryCapacity = 100;

  [[nodiscard]] const scfa::RRef& NullOwnerRef()
  {
    static const scfa::RRef kNullOwner{nullptr, nullptr};
    return kNullOwner;
  }

  /**
   * Returns `{set, value}` when `value` is currently set; otherwise advances to
   * the next set bit and returns that index pair.
   */
  [[nodiscard]] BVIntSetIndex ResolveExistingOrNextIndex(
    BVIntSet& set,
    unsigned int value
  )
  {
    if (!set.Contains(value)) {
      value = set.GetNext(value);
    }
    return MakeBVIntSetIndex(&set, value);
  }

} // namespace

/**
 * Copies one BVIntSet snapshot into the tail slot and advances `mEnd` modulo 100.
 */
void SimSubRes2::PushSnapshot(
  const BVIntSet& snapshot
)
{
  BVIntSet& destination = mData[mEnd];
  destination.mFirstWordIndex = snapshot.mFirstWordIndex;
  destination.mWords.ResetFrom(snapshot.mWords);
  mEnd = (mEnd + 1) % kHistoryCapacity;
}

/**
 * Releases heap storage from the oldest slot (if any) and advances `mStart` modulo 100.
 */
void SimSubRes2::PopOldest()
{
  mData[mStart].mWords.ResetStorageToInline();
  mStart = (mStart + 1) % kHistoryCapacity;
}

/**
 * Drains all active history slots and resets the ring indices to empty state.
 */
void SimSubRes2::Reset()
{
  while (mStart != mEnd) {
    PopOldest();
  }

  mStart = 0;
  mEnd = 0;
}

SimSubRes2& SimSubRes2::operator=(
  const SimSubRes2& other
)
{
  if (this != &other) {
    Reset();
    for (int index = other.mStart; index != other.mEnd; index = (index + 1) % kHistoryCapacity) {
      PushSnapshot(other.mData[index]);
    }
  }
  return *this;
}

/**
 * Initializes the released-id bitset and seeds the recycle-history ring.
 */
IdPool::IdPool()
  : mNextLowId(0)
  , mReleasedLows()
  , mSubRes2()
{
  const BVIntSet emptySnapshot{};
  mSubRes2.PushSnapshot(emptySnapshot);
}

/**
 * Queues one released low-id bit into the current recycle-history tail bucket.
 */
BVIntSetAddResult IdPool::QueueReleasedLowId(
  const unsigned int lowId
)
{
  const int bucketIndex = (mSubRes2.mEnd + (kHistoryCapacity - 1)) % kHistoryCapacity;
  return mSubRes2.mData[bucketIndex].Add(lowId);
}

/**
 * Advances the 100-slot recycle ring, merges the oldest slot into released ids,
 * and backtracks the next-low-id cursor when necessary.
 */
void IdPool::Update()
{
  // Added in our engine implementation (replay keyframes): the opening sync of a restored sim closes
  // no beat of the game.
  if (gSimKeyframeRestoring.load(std::memory_order_relaxed)) {
    return;
  }

  const int nextEnd = (mSubRes2.mEnd + 1) % kHistoryCapacity;
  if (nextEnd == mSubRes2.mStart) {
    BVIntSet& oldestSet = mSubRes2.mData[mSubRes2.mStart];
    if (!oldestSet.mWords.Empty()) {
      const unsigned int lower = oldestSet.GetNext(std::numeric_limits<unsigned int>::max());
      const unsigned int upper = oldestSet.Max();
      mReleasedLows.AddFrom(&oldestSet, lower, upper);

      unsigned int nextLowId = static_cast<unsigned int>(mNextLowId);
      while (nextLowId > 0u && mReleasedLows.Contains(nextLowId - 1u)) {
        --nextLowId;
      }

      if (nextLowId != static_cast<unsigned int>(mNextLowId)) {
        const BVIntSetIndex lowerIndex = ResolveExistingOrNextIndex(mReleasedLows, nextLowId);
        const BVIntSetIndex upperIndex = MakeBVIntSetIndex(&mReleasedLows, mReleasedLows.Max());
        mReleasedLows.ClearRange(lowerIndex, upperIndex);
        mNextLowId = static_cast<std::int32_t>(nextLowId);
      }
    }

    mSubRes2.PopOldest();
  }

  const BVIntSet emptySnapshot{};
  mSubRes2.PushSnapshot(emptySnapshot);
}

void IdPool::Reserve(
  const unsigned int lowId
)
{
  (void)mReleasedLows.Remove(lowId);
  if (static_cast<std::int32_t>(lowId) >= mNextLowId) {
    mNextLowId = static_cast<std::int32_t>(lowId + 1u);
  }
}

/**
 * Reads the next low-id cursor and released-id set from archive.
 */
void IdPool::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  std::uint32_t nextLowId = 0;
  archive->ReadUInt(&nextLowId);
  mNextLowId = static_cast<std::int32_t>(nextLowId);

  archive->Read(scfa::CachedLookup<BVIntSet>(BVIntSet::sType), &mReleasedLows, NullOwnerRef());

  // Added in our engine implementation (replay keyframes): the recycle ring as it was,
  // see MemberSerialize.
  if (gSimExactArchive.load(std::memory_order_relaxed)) {
    std::uint32_t slots = 0;
    archive->ReadUInt(&slots);
    mSubRes2.Reset();
    for (std::uint32_t slot = 0; slot < slots; ++slot) {
      // Read in its place, as a copy would lose the room of its words.
      archive->Read(scfa::CachedLookup<BVIntSet>(BVIntSet::sType), &mSubRes2.mData[mSubRes2.mEnd], NullOwnerRef());
      mSubRes2.mEnd = (mSubRes2.mEnd + 1) % kHistoryCapacity;
    }
  }
}

/**
 * Compacts the released-id set with the recycle ring and writes it to archive.
 */
void IdPool::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  // Added in our engine implementation (replay keyframes): a retail save hands every id the ring
  // still holds back to the free set, so after a load they are reused up to 100 beats sooner than
  // in the game that saved. A keyframe keeps the cursor, the free set and the ring exactly.
  if (gSimExactArchive.load(std::memory_order_relaxed)) {
    archive->WriteInt(mNextLowId);
    archive->Write(scfa::CachedLookup<BVIntSet>(BVIntSet::sType), &mReleasedLows, NullOwnerRef());

    std::uint32_t slots = 0;
    for (int index = mSubRes2.mStart; index != mSubRes2.mEnd; index = (index + 1) % kHistoryCapacity) {
      ++slots;
    }
    archive->WriteUInt(slots);
    for (int index = mSubRes2.mStart; index != mSubRes2.mEnd; index = (index + 1) % kHistoryCapacity) {
      archive->Write(scfa::CachedLookup<BVIntSet>(BVIntSet::sType), &mSubRes2.mData[index], NullOwnerRef());
    }
    return;
  }

  BVIntSet compactedReleased = mReleasedLows;

  for (int index = mSubRes2.mStart; index != mSubRes2.mEnd; index = (index + 1) % kHistoryCapacity) {
    const BVIntSet& slot = mSubRes2.mData[index];
    const unsigned int slotMax = slot.Max();
    const unsigned int firstReleased = slot.GetNext(std::numeric_limits<unsigned int>::max());
    compactedReleased.AddFrom(&slot, firstReleased, slotMax);
  }

  std::uint32_t nextLowId = static_cast<std::uint32_t>(mNextLowId);
  if (mNextLowId > 0) {
    while (nextLowId > 0 && compactedReleased.Contains(nextLowId - 1u)) {
      --nextLowId;
    }
  }

  const unsigned int clearUpper = compactedReleased.Max();
  const unsigned int clearLower =
    compactedReleased.Contains(nextLowId) ? nextLowId : compactedReleased.GetNext(nextLowId);
  const BVIntSetIndex lower{&compactedReleased, clearLower};
  const BVIntSetIndex upper{&compactedReleased, clearUpper};
  compactedReleased.ClearRange(lower, upper);

  archive->WriteInt(static_cast<int>(nextLowId));
  archive->Write(scfa::CachedLookup<BVIntSet>(BVIntSet::sType), &compactedReleased, NullOwnerRef());
}

namespace moho
{
  struct IdPoolSerializer : scfa::SerSaveLoadHelper<IdPool>
  {};
} // namespace moho

namespace
{
  moho::IdPoolSerializer gIdPoolSerializer;
} // namespace
