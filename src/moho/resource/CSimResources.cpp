// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CSimResources.h"

#include "legacy/math/X87Math.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <vector>
#include "legacy/thread/Mutex.h"
#include "moho/console/CConCommand.h"

namespace
{
  /**
   * A Mass marker at x = 875.4999 lands its 1x1 deposit on cell 875, which truncation put on cell 874 -- and an
   * extractor on cell 875 then failed DepositIsInArea.
   */
  [[nodiscard]] std::int16_t DepositCornerCell(
    const float centre,
    const int extent
  ) noexcept
  {
    return static_cast<std::int16_t>(fa::RoundToInt(centre - static_cast<float>(extent) * 0.5f));
  }

  [[nodiscard]] scfa::Rect2i BuildRectFromPointAndSize(
    const moho::math::Vector3f& point,
    const moho::math::Vector2i& size
  ) noexcept
  {
    const int x0 = DepositCornerCell(point.x, size.x);
    const int z0 = DepositCornerCell(point.z, size.y);
    return {x0, z0, x0 + size.x, z0 + size.y};
  }

  [[nodiscard]] bool HasPositiveArea(
    const scfa::Rect2i& rect
  ) noexcept
  {
    return rect.x0 < rect.x1 && rect.z0 < rect.z1;
  }

  [[nodiscard]] bool HasPositiveArea(
    const scfa::Rect2f& rect
  ) noexcept
  {
    return rect.x0 < rect.x1 && rect.z0 < rect.z1;
  }

  [[nodiscard]] bool RectsOverlapStrict(
    const scfa::Rect2i& lhs,
    const scfa::Rect2i& rhs
  ) noexcept
  {
    return lhs.x0 < rhs.x1 && rhs.x0 < lhs.x1 && lhs.z0 < rhs.z1 && rhs.z0 < lhs.z1 && HasPositiveArea(lhs) &&
      HasPositiveArea(rhs);
  }

  /**
   * DepositIsInArea's test of one deposit.
   */
  [[nodiscard]] bool DepositContainsOrIsContained(
    const scfa::Rect2i& rect,
    const scfa::Rect2i& area
  ) noexcept
  {
    if (area.x0 <= rect.x0) {
      if (area.x1 >= rect.x1 && rect.z0 >= area.z0 && area.z1 >= rect.z1) {
        return true;
      }
      if (area.x0 < rect.x0) {
        return false;
      }
    }
    return rect.x1 >= area.x1 && area.z0 >= rect.z0 && rect.z1 >= area.z1;
  }

  /**
   * AreaHasDeposit's test of one deposit of `type`.
   */
  [[nodiscard]] bool DepositOverlapsArea(
    const scfa::Rect2i& footprintRect,
    const moho::EDepositType type,
    const scfa::Rect2f& area
  ) noexcept
  {
    float minX = 0.0f;
    float minZ = 0.0f;
    float maxX = 0.0f;
    float maxZ = 0.0f;
    if (type == moho::kMass) {
      minX = static_cast<float>(footprintRect.x0) - 0.5f;
      minZ = static_cast<float>(footprintRect.z0) - 0.5f;
      maxX = static_cast<float>(footprintRect.x1) + 0.5f;
      maxZ = static_cast<float>(footprintRect.z1) + 0.5f;
    } else if (type == moho::kHydrocarbon) {
      minX = static_cast<float>(footprintRect.x0) - 1.5f;
      minZ = static_cast<float>(footprintRect.z0) - 1.5f;
      maxX = static_cast<float>(footprintRect.x1) + 1.5f;
      maxZ = static_cast<float>(footprintRect.z1) + 1.5f;
    }

    const bool overlaps = maxX > area.x0 && area.x1 > minX && maxZ > area.z0 && area.z1 > minZ;
    return overlaps && HasPositiveArea(area) && maxX > minX && minZ < maxZ;
  }

  /**
   * Added in our engine implementation (sim_DepositIndex): each thread's index of one deposit list,
   * the deposits of each type sorted by `x0`. Both queries only ask whether any deposit passes their
   * test, so testing every deposit whose `x0` could pass, in any order, gives the scan's answer.
   * Rebuilt when the list's owner, buffer or length differs, or `gDepositEpoch` moved (a deposit
   * added, a resources object made or freed).
   */
  std::atomic<std::uint32_t> gDepositEpoch{1u};

  struct DepositTypeIndex
  {
    /**
     * Fixed storage: building the index allocates nothing and cannot throw, so it moves no other data
     * and never leaves a half-built index (review of fb95ab1b0). A list with more deposits of one type
     * than this takes the scan.
     */
    static constexpr std::size_t kCapacity = 512;
    std::uint32_t count = 0;
    bool usable = false;
    std::int64_t minWidth = 0;
    std::int64_t maxWidth = 0;
    int x0[kCapacity];            // footprintRect.x0, ascending
    scfa::Rect2i rects[kCapacity]; // the same deposits' rectangles, side by side in that order
  };

  struct DepositIndex
  {
    const void* owner = nullptr;
    const moho::ResourceDeposit* data = nullptr;
    std::size_t size = 0;
    std::uint32_t epoch = 0;
    DepositTypeIndex types[2]; // kMass, kHydrocarbon
  };

  thread_local DepositIndex tDepositIndex;

  [[nodiscard]] const DepositTypeIndex* FindDepositTypeIndex(
    const void* const owner,
    const fa::vector<moho::ResourceDeposit>& deposits,
    const moho::EDepositType type
  ) noexcept
  {
    if (type != moho::kMass && type != moho::kHydrocarbon) {
      return nullptr;
    }
    DepositIndex& index = tDepositIndex;
    const std::uint32_t epoch = gDepositEpoch.load(std::memory_order_acquire);
    if (
      index.owner != owner || index.data != deposits.data() || index.size != deposits.size() || index.epoch != epoch
    ) {
      index.owner = nullptr; // no index until the rebuild below has finished
      for (int slot = 0; slot < 2; ++slot) {
        DepositTypeIndex& typeIndex = index.types[slot];
        const moho::EDepositType slotType = slot == 0 ? moho::kMass : moho::kHydrocarbon;
        typeIndex.count = 0;
        typeIndex.usable = true;
        typeIndex.minWidth = 0;
        typeIndex.maxWidth = 0;
        for (std::size_t i = 0; i < deposits.size(); ++i) {
          const moho::ResourceDeposit& deposit = deposits.data()[i];
          if (deposit.depositType != slotType) {
            continue;
          }
          if (typeIndex.count == DepositTypeIndex::kCapacity) {
            typeIndex.usable = false;
            break;
          }
          const scfa::Rect2i& rect = deposit.footprintRect;
          const std::int64_t width = static_cast<std::int64_t>(rect.x1) - static_cast<std::int64_t>(rect.x0);
          typeIndex.minWidth = typeIndex.count == 0 ? width : (std::min)(typeIndex.minWidth, width);
          typeIndex.maxWidth = typeIndex.count == 0 ? width : (std::max)(typeIndex.maxWidth, width);
          // Insertion in x0 order: lists are a few hundred long and built once per game.
          std::uint32_t at = typeIndex.count;
          while (at > 0 && typeIndex.x0[at - 1] > rect.x0) {
            typeIndex.x0[at] = typeIndex.x0[at - 1];
            typeIndex.rects[at] = typeIndex.rects[at - 1];
            --at;
          }
          typeIndex.x0[at] = rect.x0;
          typeIndex.rects[at] = rect;
          ++typeIndex.count;
        }
      }
      index.data = deposits.data();
      index.size = deposits.size();
      index.epoch = epoch;
      index.owner = owner;
    }
    const DepositTypeIndex& typeIndex = index.types[type == moho::kMass ? 0 : 1];
    return typeIndex.usable ? &typeIndex : nullptr;
  }

  /**
   * Calls `test(rect)` for each indexed deposit whose x0 lies in [lo, hi]; true at the first pass.
   */
  template <typename Test>
  [[nodiscard]] bool AnyIndexedDepositInX0Range(
    const DepositTypeIndex& typeIndex,
    const std::int64_t lo,
    const std::int64_t hi,
    Test test
  ) noexcept
  {
    if (lo > hi) {
      return false;
    }
    const int* const begin = typeIndex.x0;
    const int* const end = typeIndex.x0 + typeIndex.count;
    const int* it = std::lower_bound(begin, end, lo, [](const int value, const std::int64_t bound) {
      return static_cast<std::int64_t>(value) < bound;
    });
    for (; it != end && static_cast<std::int64_t>(*it) <= hi; ++it) {
      if (test(typeIndex.rects[it - begin])) {
        return true;
      }
    }
    return false;
  }
} // namespace

namespace moho
{
  scfa::RType* CSimResources::sType = nullptr;

  void RES_NoteDepositsChanged() noexcept
  {
    gDepositEpoch.fetch_add(1u, std::memory_order_acq_rel);
  }

  std::uint32_t RES_DepositEpoch() noexcept
  {
    return gDepositEpoch.load(std::memory_order_acquire);
  }

  /**
   * Added in our engine implementation: `DepositIsInArea` and `AreaHasDeposit` test only the
   * deposits whose position could pass, found in a per-thread index sorted by x (see
   * `FindDepositTypeIndex`). Live; both answer whether any deposit passes, so the answer is the
   * full scan's.
   */
  bool sim_DepositIndex = true;
  TConVar<bool> gTConVar_sim_DepositIndex(
    "sim_DepositIndex",
    "Find the deposits a build-site check can touch through an index instead of testing every deposit (same results).",
    &sim_DepositIndex
  );

  /**
   * Constructs mutex/vector members for resource deposit bookkeeping.
   */
  CSimResources::CSimResources()
  {
    gDepositEpoch.fetch_add(1u, std::memory_order_acq_rel); // sim_DepositIndex
  }

  /**
   * Allocates and constructs one `CSimResources` instance.
   */
  CSimResources* CSimResources::Create()
  {
    return new CSimResources();
  }

  /**
   * Destructs mutex/vector members (deleting-thunk behavior is compiler
   * generated).
   */
  CSimResources::~CSimResources()
  {
    gDepositEpoch.fetch_add(1u, std::memory_order_acq_rel); // sim_DepositIndex
  }

  /**
   * Adds one deposit rectangle and type under the resource lock.
   */
  void CSimResources::AddDeposit(
    const EDepositType type,
    scfa::Rect2i* const pos
  )
  {
    fa::mutex::scoped_lock lock(lock_);

    ResourceDeposit deposit{};
    deposit.footprintRect = *pos;
    deposit.depositType = type;
    deposits_.push_back(deposit);
    gDepositEpoch.fetch_add(1u, std::memory_order_acq_rel); // sim_DepositIndex
  }

  /**
   * Converts center+size to grid rect and forwards to AddDeposit.
   */
  void CSimResources::AddDepositPoint(
    EDepositType type,
    moho::math::Vector3f* pos,
    moho::math::Vector2i* size
  )
  {
    scfa::Rect2i rect = BuildRectFromPointAndSize(*pos, *size);
    AddDeposit(type, &rect);
  }

  const fa::vector<ResourceDeposit>& CSimResources::GetDeposits() const
  {
    return deposits_;
  }

  fa::vector<ResourceDeposit>& CSimResources::GetDeposits()
  {
    return deposits_;
  }

  /**
   * Tests strict rectangle overlap against deposits of the requested type.
   */
  bool CSimResources::IsDepositAt(
    scfa::Rect2i* pos,
    EDepositType type
  )
  {
    fa::mutex::scoped_lock lock(lock_);
    for (const ResourceDeposit& deposit : deposits_) {
      if (deposit.depositType == type && RectsOverlapStrict(*pos, deposit.footprintRect)) {
        return true;
      }
    }
    return false;
  }

  /**
   * Converts center+size to grid rect and reuses IsDepositAt.
   */
  bool CSimResources::IsDepositAtPoint(
    moho::math::Vector3f* pos,
    moho::math::Vector2i* size,
    EDepositType type
  )
  {
    scfa::Rect2i rect = BuildRectFromPointAndSize(*pos, *size);
    return IsDepositAt(&rect, type);
  }

  /**
   * Emits deposits whose terrain AABB intersects the provided solid, optionally
   * filtering by deposit type.
   */
  void CSimResources::DepositCollides(
    CGeomSolid3* solid,
    CHeightField* field,
    scfa::fastvector<ResourceDeposit>* outDeposits,
    EDepositType type
  )
  {
    for (const ResourceDeposit& deposit : deposits_) {
      if (type != kNone && deposit.depositType != type) {
        continue;
      }
      if (deposit.Intersects(*solid, *field)) {
        outDeposits->PushBack(deposit);
      }
    }
  }

  /**
   * Returns true when the query area and one deposit of the requested type are in a containment relation - either the
   * area encloses the deposit or the deposit encloses the area.
   */
  bool CSimResources::DepositIsInArea(
    EDepositType type,
    scfa::Rect2i* area
  )
  {
    fa::mutex::scoped_lock lock(lock_);
    if (sim_DepositIndex) {
      if (const DepositTypeIndex* const index = FindDepositTypeIndex(this, deposits_, type)) {
        // A pass needs x0 in [area.x0, area.x1 - width] (the area encloses the deposit) or
        // [area.x1 - width, area.x0] (the deposit encloses the area), for the deposit's own width.
        const std::int64_t ax0 = area->x0;
        const std::int64_t ax1 = area->x1;
        const std::int64_t lo = (std::min)(ax0, ax1 - index->maxWidth);
        const std::int64_t hi = (std::max)(ax1 - index->minWidth, ax0);
        const scfa::Rect2i query = *area;
        return AnyIndexedDepositInX0Range(*index, lo, hi, [&query](const scfa::Rect2i& rect) {
          return DepositContainsOrIsContained(rect, query);
        });
      }
    }
    for (const ResourceDeposit& deposit : deposits_) {
      if (deposit.depositType != type) {
        continue;
      }
      if (DepositContainsOrIsContained(deposit.footprintRect, *area)) {
        return true;
      }
    }

    return false;
  }

  /**
   * Converts center+size to grid rect and reuses DepositIsInArea.
   */
  bool CSimResources::DepositIsInAreaPoint(
    EDepositType type,
    moho::math::Vector3f* pos,
    moho::math::Vector2i* size
  )
  {
    scfa::Rect2i rect = BuildRectFromPointAndSize(*pos, *size);
    return DepositIsInArea(type, &rect);
  }

  /**
   * Finds the closest deposit center of matching type within radius.
   */
  bool CSimResources::FindClosestDeposit(
    GridPos* from,
    GridPos* outPos,
    float radius,
    EDepositType type
  )
  {
    float closestDistance = (std::numeric_limits<float>::max)();
    int closestX = 0;
    int closestZ = 0;
    bool found = false;

    for (const ResourceDeposit& deposit : deposits_) {
      if (deposit.depositType != type) {
        continue;
      }

      const int centerX = deposit.footprintRect.x0 + ((deposit.footprintRect.x1 - deposit.footprintRect.x0) >> 1);
      const int centerZ = deposit.footprintRect.z0 + (deposit.footprintRect.z1 - deposit.footprintRect.z0) / 2;

      const float dx = static_cast<float>(from->x - centerX);
      const float dz = static_cast<float>(from->z - centerZ);
      const float distance = std::sqrt(dx * dx + dz * dz);

      if (distance < closestDistance && distance <= radius) {
        closestDistance = distance;
        closestX = centerX;
        closestZ = centerZ;
        found = true;
      }
    }

    if (found) {
      outPos->x = closestX;
      outPos->z = closestZ;
    }
    return found;
  }

  /**
   * Checks area/deposit overlap with type-specific footprint expansion.
   */
  bool CSimResources::AreaHasDeposit(
    EDepositType type,
    scfa::Rect2f* area
  )
  {
    fa::mutex::scoped_lock lock(lock_);
    // NaN and huge coordinates take the scan: the bounds below need them as 64-bit integers.
    if (sim_DepositIndex && area->x0 > -1.0e9f && area->x0 < 1.0e9f && area->x1 > -1.0e9f && area->x1 < 1.0e9f) {
      if (const DepositTypeIndex* const index = FindDepositTypeIndex(this, deposits_, type)) {
        // A pass needs x1 + margin > area.x0 and area.x1 > x0 - margin (margin 0.5 or 1.5), so x0 lies
        // within these bounds, widened by a cell against float rounding.
        const double margin = type == kMass ? 0.5 : 1.5;
        const std::int64_t lo =
          static_cast<std::int64_t>(std::floor(static_cast<double>(area->x0) - margin)) - index->maxWidth - 1;
        const std::int64_t hi = static_cast<std::int64_t>(std::floor(static_cast<double>(area->x1) + margin)) + 1;
        const scfa::Rect2f query = *area;
        return AnyIndexedDepositInX0Range(*index, lo, hi, [&query, type](const scfa::Rect2i& rect) {
          return DepositOverlapsArea(rect, type, query);
        });
      }
    }
    for (const ResourceDeposit& deposit : deposits_) {
      if (deposit.depositType != type) {
        continue;
      }
      if (DepositOverlapsArea(deposit.footprintRect, type, *area)) {
        return true;
      }
    }
    return false;
  }

  /**
   * Source parity: FAF binary patch helper `SimGetDepositsAroundPoint`. Enumerates deposit centers around a query point
   * and emits matching deposits with Euclidean center distance.
   */
  void CSimResources::GetDepositsAroundPoint(
    const float x,
    const float z,
    float radius,
    const EDepositType type,
    scfa::fastvector<ResourceDepositDistance>* const outDeposits
  ) const
  {
    if (!outDeposits) {
      return;
    }

    outDeposits->Clear();

    // FAF patch parity (`SimGetDepositsAroundPoint`): early-out only for NaN.
    const float nanGuard = x + z + radius;
    if (nanGuard != nanGuard) {
      return;
    }

    radius *= radius;

    for (const ResourceDeposit& deposit : deposits_) {
      if (type != kNone && type != deposit.depositType) {
        continue;
      }

      const float centerX =
        (static_cast<float>(deposit.footprintRect.x0) + static_cast<float>(deposit.footprintRect.x1)) * 0.5f;
      const float centerZ =
        (static_cast<float>(deposit.footprintRect.z0) + static_cast<float>(deposit.footprintRect.z1)) * 0.5f;
      const float dx = centerX - x;
      const float dz = centerZ - z;
      const float distanceSquared = dx * dx + dz * dz;
      if (distanceSquared > radius) {
        continue;
      }

      ResourceDepositDistance hit{};
      hit.deposit = deposit;
      hit.centerDistance = std::sqrt(distanceSquared);
      outDeposits->PushBack(hit);
    }
  }
} // namespace moho
