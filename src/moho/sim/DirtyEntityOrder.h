// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace moho
{
  class Entity;

  /**
   * Added in our engine implementation: the coordinate pass and the sync walk take the changed entities from
   * `CDirtyEntityOrder` instead of following `Sim::mCoordEntities` link by link (64-bit).
   */
  extern bool sim_DirtyEntityOrder;

  /**
   * Added in our engine implementation (`sim_DirtyEntityOrder`, 64-bit): the entities of `Sim::mCoordEntities` in list
   * order as an array, null where one left it. Entities join only at the end; `Entity::LinkDirty` keeps both.
   */
  class CDirtyEntityOrder
  {
  public:
    /**
     * Puts `entity` at the end. `place` is its own place here plus one, 0 while it has none.
     */
    void Append(
      Entity* const entity,
      std::uint32_t& place
    )
    {
      Remove(place);
      if (mEntries.capacity() == 0u) {
        mEntries.reserve(kFirstRoom);
      }
      mEntries.push_back(entity);
      place = static_cast<std::uint32_t>(mEntries.size());
    }

    void Remove(
      std::uint32_t& place
    ) noexcept
    {
      if (place != 0u) {
        mEntries[place - 1u] = nullptr;
        ++mHoles;
        place = 0u;
      }
    }

    /**
     * Closes the gaps without reading an entity. The caller then sets every entity's place to its index plus one.
     */
    [[nodiscard]] std::span<Entity* const> Compact() noexcept
    {
      if (mHoles != 0u) {
        std::size_t count = 0;
        for (Entity* const entity : mEntries) {
          mEntries[count] = entity;
          count += entity != nullptr ? 1u : 0u;
        }
        mEntries.resize(count);
        mHoles = 0u;
      }
      return mEntries;
    }

    /**
     * The array as it is, with nulls.
     */
    [[nodiscard]] std::span<Entity* const> Entries() const noexcept
    {
      return mEntries;
    }

    /**
     * Whether gaps take most of it (only when nobody closes them, sim_DirtyEntityOrder off).
     */
    [[nodiscard]] bool MostlyGaps() const noexcept
    {
      return mHoles > Count() + kFirstRoom;
    }

    /**
     * How many entities it holds.
     */
    [[nodiscard]] std::size_t Count() const noexcept
    {
      return mEntries.size() - mHoles;
    }

  private:
    static constexpr std::size_t kFirstRoom = 8192u;

    std::vector<Entity*> mEntries;
    std::size_t mHoles = 0u;
  };
} // namespace moho
