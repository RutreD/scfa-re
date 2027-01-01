// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "moho/containers/BVIntSet.h"

namespace scfa
{
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  struct SimSubRes2
  {
    BVIntSet mData[100];
    int32_t mStart;
    int32_t mEnd;

    /**
     * Copies one BVIntSet snapshot into the tail slot and advances `mEnd` modulo 100.
     */
    void PushSnapshot(const BVIntSet& snapshot);

    /**
     * Releases heap storage from the oldest slot (if any) and advances `mStart` modulo 100.
     */
    void PopOldest();

    /**
     * Drains all active history slots and resets the ring indices to empty state.
     */
    void Reset();

    /**
     * Copy assignment of the 100-slot history ring: unless `other` is this ring, drains every live slot (`Reset`), then
     * pushes a copy of each of `other`'s live snapshots from `mStart` to `mEnd` in ring order (`PushSnapshot`).
     */
    SimSubRes2& operator=(const SimSubRes2& other);

    /**
     * Spelled out because operator= above is user-provided; both stay what the
     * compiler generated (`IdPool`'s implicit copy relies on this one).
     */
    SimSubRes2() = default;
    SimSubRes2(const SimSubRes2&) = default;
  };

  class IdPool
  {
  public:
    static scfa::RType* sType;

    /**
     * Initializes the released-id bitset and the 100-slot recycle history ring.
     */
    IdPool();

    /**
     * Queues one released low-id bit into the current recycle-history tail bucket.
     */
    BVIntSetAddResult QueueReleasedLowId(unsigned int lowId);

    /**
     * Advances the 100-slot recycle ring, merges the oldest slot into released ids,
     * and backtracks the next-low-id cursor when necessary.
     */
    void Update();
    /**
     * Added in our engine implementation (issue #275, and server games): `lowId` is in use, held by someone else's
     * record of it: it is no longer offered as free, and the next new id is past it.
     */
    void Reserve(unsigned int lowId);

    int32_t mNextLowId;
    BVIntSet mReleasedLows;
    SimSubRes2 mSubRes2;

    /**
     * Reads the next low-id cursor and released-id set from archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Compacts the released-id set with the recycle ring and writes it to archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };
} // namespace moho
