// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"

namespace scfa
{
  /**
   * Added in our engine implementation: a hash index over a write archive's tracked pointers. A keyframe saves
   * hundreds of thousands of pointers, and looking each one up in the tree took 46% of a save on replay 26915859. The
   * tree's order only picks which unclaimed pointer `EndSection` reports first, and a pointer's number comes from the
   * count of pointers before it, so an archive writes the same values.
   *
   * An entry stays where it is once inserted, as `WriteRawPointer` keeps its record across the nested writes. A slot
   * holds part of its key's hash beside the entry's position, so that a lookup reads the entries it is not after only
   * by accident: most lookups are cache misses, and each entry read is another.
   */
  class TrackedPointerIndex
  {
  public:
    struct Entry
    {
      RRef key;
      WriteArchive::TrackedPointerRecord record;
    };

    TrackedPointerIndex()
      : mSlots(kInitialSlots)
    {}

    [[nodiscard]] Entry* Find(
      const RRef& key
    ) noexcept
    {
      const std::uint64_t hash = Hash(key);
      const std::size_t mask = mSlots.size() - 1u;
      for (std::size_t slot = FirstSlot(hash) & mask;; slot = (slot + 1u) & mask) {
        const Slot& found = mSlots[slot];
        if (found.stored == 0u) {
          return nullptr;
        }
        if (found.tag != Tag(hash)) {
          continue;
        }
        Entry& entry = At(found.stored - 1u);
        if (entry.key.mObj == key.mObj && entry.key.mType == key.mType) {
          return &entry;
        }
      }
    }

    /**
     * `key` must not be in the index.
     */
    Entry& Insert(
      const RRef& key,
      const WriteArchive::TrackedPointerRecord& record
    )
    {
      if ((mCount + 1u) * 2u > mSlots.size()) {
        Grow();
      }
      if ((mCount >> kChunkBits) == mChunks.size()) {
        mChunks.push_back(std::make_unique<Entry[]>(1uz << kChunkBits));
      }
      Entry& entry = At(mCount);
      entry.key = key;
      entry.record = record;
      ++mCount;
      Place(key, mCount);
      return entry;
    }

    [[nodiscard]] std::size_t Size() const noexcept
    {
      return mCount;
    }

    [[nodiscard]] Entry& At(
      const std::uint32_t index
    ) noexcept
    {
      return mChunks[index >> kChunkBits][index & ((1u << kChunkBits) - 1u)];
    }

    void Clear()
    {
      mChunks.clear();
      mSlots.assign(kInitialSlots, Slot{});
      mCount = 0u;
    }

  private:
    static constexpr std::size_t kInitialSlots = 1uz << 16;
    static constexpr std::uint32_t kChunkBits = 14u;

    struct Slot
    {
      std::uint32_t stored = 0u; // the entry's position plus one, as 0 marks an empty slot
      std::uint32_t tag = 0u;
    };

    /**
     * The addresses themselves, not `std::hash`: Microsoft's goes over them byte by byte.
     */
    [[nodiscard]] static std::uint64_t Hash(
      const RRef& key
    ) noexcept
    {
      const std::uint64_t object = reinterpret_cast<std::uintptr_t>(key.mObj);
      const std::uint64_t type = reinterpret_cast<std::uintptr_t>(key.mType);
      return (object ^ (type << 21u)) * 0x9E3779B97F4A7C15ull;
    }

    [[nodiscard]] static std::size_t FirstSlot(
      const std::uint64_t hash
    ) noexcept
    {
      return static_cast<std::size_t>(hash >> 20u);
    }

    [[nodiscard]] static std::uint32_t Tag(
      const std::uint64_t hash
    ) noexcept
    {
      return static_cast<std::uint32_t>(hash >> 32u);
    }

    void Place(
      const RRef& key,
      const std::uint32_t stored
    ) noexcept
    {
      const std::uint64_t hash = Hash(key);
      const std::size_t mask = mSlots.size() - 1u;
      std::size_t slot = FirstSlot(hash) & mask;
      while (mSlots[slot].stored != 0u) {
        slot = (slot + 1u) & mask;
      }
      mSlots[slot] = Slot{stored, Tag(hash)};
    }

    void Grow()
    {
      mSlots.assign(mSlots.size() * 2u, Slot{});
      for (std::uint32_t index = 0u; index < mCount; ++index) {
        Place(At(index).key, index + 1u);
      }
    }

    std::vector<std::unique_ptr<Entry[]>> mChunks;
    std::vector<Slot> mSlots;
    std::uint32_t mCount = 0u;
  };
} // namespace scfa
