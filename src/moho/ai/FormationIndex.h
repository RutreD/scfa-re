// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (sim_FormationIndex): a flat open-addressing table for the formation
 * membership indexes (`CFormationInstance`). Linear probing over a power-of-two slot array kept at most half
 * full; no erase (the owners rebuild it). Iteration order is never observed: the table only answers "which
 * slot holds this key".
 */

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace moho
{
  template <class Key, class Value>
  class FormationFlatIndex
  {
  public:
    /**
     * Empties the table and sizes it for `expected` keys.
     */
    void Reset(
      const std::size_t expected
    )
    {
      std::size_t capacity = 4u;
      while (capacity < expected * 2u) {
        capacity *= 2u;
      }
      mSlots.assign(capacity, Slot{});
      mCount = 0u;
    }

    /**
     * Drops the storage.
     */
    void Release() noexcept
    {
      std::vector<Slot>().swap(mSlots);
      mCount = 0u;
    }

    /**
     * The value of `key`, inserted value-initialised when absent (`inserted` says which).
     */
    Value& Insert(
      const Key& key,
      bool& inserted
    )
    {
      if ((mCount + 1u) * 2u > mSlots.size()) {
        Grow();
      }
      Slot* const slot = Probe(key);
      inserted = !slot->mUsed;
      if (inserted) {
        slot->mUsed = true;
        slot->mKey = key;
        slot->mValue = Value{};
        ++mCount;
      }
      return slot->mValue;
    }

    /**
     * The value of `key`, or null.
     */
    [[nodiscard]] Value* Find(
      const Key& key
    ) noexcept
    {
      if (mSlots.empty()) {
        return nullptr;
      }
      Slot* const slot = Probe(key);
      return slot->mUsed ? &slot->mValue : nullptr;
    }

    [[nodiscard]] const Value* Find(
      const Key& key
    ) const noexcept
    {
      return const_cast<FormationFlatIndex*>(this)->Find(key);
    }

  private:
    struct Slot
    {
      Key mKey{};
      Value mValue{};
      bool mUsed = false;
    };

    [[nodiscard]] static std::uint64_t Hash(
      const Key& key
    ) noexcept
    {
      std::uint64_t bits = 0u;
      if constexpr (std::is_pointer_v<Key>) {
        bits = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(key));
      } else {
        bits = static_cast<std::uint64_t>(static_cast<std::uint32_t>(key));
      }
      bits ^= bits >> 29u;
      bits *= 0x9E3779B97F4A7C15ull;
      return bits ^ (bits >> 32u);
    }

    [[nodiscard]] Slot* Probe(
      const Key& key
    ) noexcept
    {
      const std::size_t mask = mSlots.size() - 1u;
      std::size_t index = static_cast<std::size_t>(Hash(key)) & mask;
      while (mSlots[index].mUsed && !(mSlots[index].mKey == key)) {
        index = (index + 1u) & mask;
      }
      return &mSlots[index];
    }

    void Grow()
    {
      std::vector<Slot> old;
      old.swap(mSlots);
      Reset(old.size() > 8u ? old.size() : 8u);
      for (const Slot& slot : old) {
        if (slot.mUsed) {
          bool inserted = false;
          Insert(slot.mKey, inserted) = slot.mValue;
        }
      }
    }

    std::vector<Slot> mSlots;
    std::size_t mCount = 0u;
  };
} // namespace moho
