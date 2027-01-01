// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/UnitCells.h"

#if SCFA_ARCH_64BIT // sim_GridUnitCells
#include <algorithm>
#include <bit>
#include <cassert>

#include "moho/entity/Entity.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/sim/COGrid.h"

namespace moho
{
  void CUnitCells::Start(
    const std::size_t cellCount
  )
  {
    mBlocks.assign(1u, {}); // an empty cell's row starts there
    mFreeRows.clear();
    mCells.assign(cellCount, {});
  }

  void CUnitCells::Stop() noexcept
  {
    for (const SPlace& place : mPlaces) {
      if (place.mShape != nullptr) {
        place.mShape->SetPlace(kNoPlace);
      }
    }
    *this = CUnitCells{};
  }

  void CUnitCells::ClearCells()
  {
    Start(mCells.size());
  }

  CUnitCells::SUnit CUnitCells::Describe(
    CollisionShapeBase& shape
  )
  {
    std::uint32_t place = shape.Place();
    if (place == kNoPlace) {
      if (mFreePlaces.empty()) {
        place = static_cast<std::uint32_t>(mPlaces.size());
        mPlaces.emplace_back();
      } else {
        place = mFreePlaces.back();
        mFreePlaces.pop_back();
      }
      assert(place < kNoPlace);
      shape.SetPlace(place);
    }
    const Entity& entity = *CollisionShape<Entity>::OwnerOf(&shape);
    mPlaces[place] = {.mBounds = entity.mAABox, .mShape = &shape};

    SUnit unit{.mPlace = place, .mKind = kKindUnknown, .mArmy = kArmyUnknown, .mMarks = 0u};
    unit.mArmy = static_cast<std::uint8_t>(std::countr_zero(EntityOccupationManager::UnitArmyBit(&shape)));
    if (const REntityBlueprint* const blueprint = entity.BluePrint; blueprint != nullptr) {
      unit.mKind = static_cast<std::uint16_t>(
        std::min<std::uint32_t>(static_cast<std::uint32_t>(blueprint->mBlueprintOrdinal), kKindUnknown)
      );
    }
    return unit;
  }

  void CUnitCells::Refresh()
  {
    for (const SCell& row : mCells) {
      SUnit* const units = mBlocks[row.mFirst].mUnits;
      for (std::uint32_t index = 0u; index < row.mCount; ++index) {
        const std::uint8_t marks = units[index].mMarks;
        units[index] = Describe(*mPlaces[units[index].mPlace].mShape);
        units[index].mMarks = marks;
      }
    }
  }

  void CUnitCells::Forget(
    CollisionShapeBase& shape
  ) noexcept
  {
    const std::uint32_t place = shape.Place();
    if (place != kNoPlace) {
      mPlaces[place].mShape = nullptr;
      mFreePlaces.push_back(place);
      shape.SetPlace(kNoPlace);
    }
  }

  std::uint32_t CUnitCells::TakeRow(
    const std::uint8_t size
  )
  {
    if (size < mFreeRows.size() && !mFreeRows[size].empty()) {
      const std::uint32_t first = mFreeRows[size].back();
      mFreeRows[size].pop_back();
      return first;
    }
    const std::size_t first = mBlocks.size();
    mBlocks.resize(first + (std::size_t{1} << size));
    return static_cast<std::uint32_t>(first);
  }

  void CUnitCells::GiveRow(
    const std::uint32_t first,
    const std::uint8_t size
  )
  {
    if (size >= mFreeRows.size()) {
      mFreeRows.resize(static_cast<std::size_t>(size) + 1u);
    }
    mFreeRows[size].push_back(first);
  }

  void CUnitCells::Add(
    const int cell,
    const SUnit& unit
  )
  {
    SCell& row = mCells[static_cast<std::size_t>(cell)];
    if (row.mCount == 0u) {
      row.mSize = 0u;
      row.mFirst = TakeRow(0u);
    } else if (row.mCount == (4u << row.mSize)) {
      const auto size = static_cast<std::uint8_t>(row.mSize + 1u);
      const std::uint32_t first = TakeRow(size);
      std::copy_n(mBlocks[row.mFirst].mUnits, row.mCount, mBlocks[first].mUnits);
      GiveRow(row.mFirst, static_cast<std::uint8_t>(row.mSize));
      row.mFirst = first;
      row.mSize = size;
    }
    mBlocks[row.mFirst].mUnits[row.mCount++] = unit;
  }

  std::uint64_t CUnitCells::Remove(
    const int cell,
    const std::uint32_t place
  ) noexcept
  {
    SCell& row = mCells[static_cast<std::size_t>(cell)];
    SUnit* const units = mBlocks[row.mFirst].mUnits;
    std::uint64_t armies = 0u;
    std::uint32_t kept = 0u;
    for (std::uint32_t index = 0u; index < row.mCount; ++index) {
      const SUnit unit = units[index];
      if (unit.mPlace != place) {
        units[kept++] = unit;
        armies |= std::uint64_t{1} << unit.mArmy;
      }
    }
    assert(kept + 1u == row.mCount);
    row.mCount = kept;
    if (kept == 0u) {
      GiveRow(row.mFirst, static_cast<std::uint8_t>(row.mSize));
      row.mFirst = 0u;
    }
    return armies;
  }
} // namespace moho
#endif
