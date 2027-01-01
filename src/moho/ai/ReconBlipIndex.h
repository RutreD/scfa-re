// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace moho
{
  class ReconBlip;

  /**
   * Added in our engine implementation (`sim_ReconBlipIndex`): one army's blips by the id of their unit, each in one
   * slot of one table, so that a lookup reads one line of memory. An id without a slot has no blip.
   */
  class ReconBlipIndex
  {
  public:
    /**
     * Whether the table holds the army's blips; `Drop` takes that back until the next `Start`.
     */
    [[nodiscard]] bool IsBuilt() const noexcept
    {
      return mBuilt;
    }

    void Start(
      const std::size_t blips
    )
    {
      mCount = 0u;
      std::size_t slots = kFirstSlots;
      while (slots < blips * 2u) {
        slots *= 2u;
      }
      Resize(slots);
      mBuilt = true;
    }

    void Drop() noexcept
    {
      mSlots.clear();
      mCount = 0u;
      mBuilt = false;
    }

    [[nodiscard]] ReconBlip* Find(
      const std::uint32_t id
    ) const noexcept
    {
      for (std::size_t at = PlaceOf(id);; at = (at + 1u) & mMask) {
        const SSlot& slot = mSlots[at];
        if (slot.mBlip == nullptr || slot.mId == id) {
          return slot.mBlip;
        }
      }
    }

    /**
     * `blip` is from now on what `id` finds; null takes the id out.
     */
    void Set(
      const std::uint32_t id,
      ReconBlip* const blip
    )
    {
      std::size_t at = PlaceOf(id);
      while (mSlots[at].mBlip != nullptr && mSlots[at].mId != id) {
        at = (at + 1u) & mMask;
      }
      if (blip == nullptr) {
        if (mSlots[at].mBlip != nullptr) {
          Empty(at);
        }
        return;
      }
      if (mSlots[at].mBlip == nullptr && ++mCount * 2u > mSlots.size()) {
        std::vector<SSlot> old;
        old.swap(mSlots);
        Resize(old.size() * 2u);
        for (const SSlot& slot : old) {
          if (slot.mBlip != nullptr) {
            Place(slot);
          }
        }
        Place(SSlot{id, blip});
        return;
      }
      mSlots[at] = SSlot{id, blip};
    }

    [[nodiscard]] std::size_t Count() const noexcept
    {
      return mCount;
    }

  private:
    struct SSlot
    {
      std::uint32_t mId = 0u;
      ReconBlip* mBlip = nullptr;
    };

    static constexpr std::size_t kFirstSlots = 256u;

    [[nodiscard]] std::size_t PlaceOf(
      const std::uint32_t id
    ) const noexcept
    {
      // Army and family sit in the id's high bits, the serial in its low ones.
      const std::uint32_t mixed = id * 0x9E3779B1u;
      return static_cast<std::size_t>(mixed ^ (mixed >> 15u)) & mMask;
    }

    void Resize(
      const std::size_t slots
    )
    {
      mSlots.assign(slots, SSlot{});
      mMask = slots - 1u;
    }

    void Place(
      const SSlot& entry
    ) noexcept
    {
      std::size_t at = PlaceOf(entry.mId);
      while (mSlots[at].mBlip != nullptr) {
        at = (at + 1u) & mMask;
      }
      mSlots[at] = entry;
    }

    /**
     * Empties slot `at` and moves the later ones of its run up, so no lookup stops short of its id.
     */
    void Empty(
      std::size_t at
    ) noexcept
    {
      --mCount;
      for (std::size_t next = (at + 1u) & mMask; mSlots[next].mBlip != nullptr; next = (next + 1u) & mMask) {
        const std::size_t home = PlaceOf(mSlots[next].mId);
        if (((next - home) & mMask) >= ((next - at) & mMask)) {
          mSlots[at] = mSlots[next];
          at = next;
        }
      }
      mSlots[at] = SSlot{};
    }

    std::vector<SSlot> mSlots;
    std::size_t mMask = 0u;
    std::size_t mCount = 0u;
    bool mBuilt = false;
  };
} // namespace moho
