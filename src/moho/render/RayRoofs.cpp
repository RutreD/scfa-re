// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/RayRoofs.h"

#include <algorithm>
#include <cmath>

namespace moho
{
  namespace
  {
    constexpr std::uint16_t kUnknown = 0xFFFFU; // higher than any ray

    /**
     * Halves of a level of `squares` squares each way: a row and a column more, and an even row.
     */
    [[nodiscard]] constexpr std::uint32_t HalvesOf(
      const int squares
    ) noexcept
    {
      return static_cast<std::uint32_t>(((squares + 2) & ~1) * (squares + 1));
    }

    constexpr std::uint32_t kMeshElements =
      (HalvesOf(RayRoofs::kMeshCells) + HalvesOf(RayRoofs::kMeshCells / 2) + HalvesOf(RayRoofs::kMeshCells / 4)) / 2U;

    /**
     * How much narrower than a cell the shader's squares stay: its own margin on both sides, and the rounding.
     */
    constexpr float kNarrower = 0.03f;

    /**
     * The most parts the shader cuts a ray into; it traces one that needs more.
     */
    constexpr float kMostParts = 12.0f;

    /**
     * `height` in 1/128 units, never less than it is.
     */
    [[nodiscard]] std::uint16_t RoundedUp(
      const float height
    ) noexcept
    {
      const float raw = std::ceil(height * 128.0f);
      return raw <= 0.0f ? std::uint16_t{0U} : raw < 65535.0f ? static_cast<std::uint16_t>(raw) : kUnknown;
    }
  } // namespace

  void RayRoofs::Map::Shape(
    const int across,
    const int down,
    const std::uint16_t height
  )
  {
    count = side < 1.0f ? 3U : 2U;
    std::size_t first = 0U;
    for (std::size_t which = 0U; which < count; ++which) {
      Level& level = levels[which];
      level.across = which == 0U ? across : (levels[which - 1U].across + 1) / 2;
      level.down = which == 0U ? down : (levels[which - 1U].down + 1) / 2;
      level.stride = (level.across + 2) & ~1;
      level.rows = level.down + 1;
      level.first = first;
      level.highest.assign(static_cast<std::size_t>(level.across) * static_cast<std::size_t>(level.down), height);
      first += static_cast<std::size_t>(level.stride) * static_cast<std::size_t>(level.rows);
    }
    halves.assign(first, 0U);
  }

  void RayRoofs::Map::Refresh(
    const int from,
    const int to
  )
  {
    for (std::size_t which = 1U; which < count; ++which) {
      const Level& fine = levels[which - 1U];
      Level& wide = levels[which];
      const int shift = static_cast<int>(which);
      for (int z = from >> shift; z <= to >> shift; ++z) {
        const std::uint16_t* const upper = fine.highest.data() + static_cast<std::size_t>(z * 2) * fine.across;
        const std::uint16_t* const lower = z * 2 + 1 < fine.down ? upper + fine.across : upper;
        std::uint16_t* const out = wide.highest.data() + static_cast<std::size_t>(z) * wide.across;
        const int pairs = fine.across / 2;
        for (int x = 0; x < pairs; ++x) {
          out[x] = std::max(std::max(upper[x * 2], upper[x * 2 + 1]), std::max(lower[x * 2], lower[x * 2 + 1]));
        }
        if (pairs < wide.across) { // an odd last square stands alone
          out[pairs] = std::max(upper[pairs * 2], lower[pairs * 2]);
        }
      }
    }
    for (std::size_t which = 0U; which < count; ++which) {
      const Level& level = levels[which];
      const int shift = static_cast<int>(which);
      // Cell n holds the squares n - 1 and n each way, so a changed row shows in its own cells and the next ones.
      for (int row = from >> shift; row <= (to >> shift) + 1; ++row) {
        std::uint16_t* const out = halves.data() + level.first + static_cast<std::size_t>(row) * level.stride;
        const auto squares = [&level](const int z) {
          return level.highest.data() + static_cast<std::size_t>(z) * static_cast<std::size_t>(level.across);
        };
        const std::uint16_t* const above = squares(std::max(row - 1, 0));
        const std::uint16_t* const below = squares(std::min(row, level.down - 1));
        const int last = level.across - 1;
        out[0] = std::max(above[0], below[0]);
        for (int x = 1; x <= last; ++x) {
          out[x] = std::max(std::max(above[x - 1], above[x]), std::max(below[x - 1], below[x]));
        }
        out[last + 1] = std::max(above[last], below[last]);
        std::fill(out + last + 2, out + level.stride, std::uint16_t{0U});
      }
    }
  }

  RayRoofGrid RayRoofs::Map::Grid(
    const float reach,
    const std::uint32_t firstElement,
    const bool closer
  ) const noexcept
  {
    RayRoofGrid grid{};
    if (halves.empty()) {
      grid.size[3] = 1.0f;
      return grid; // nothing there: no cell to look up
    }
    // Of the levels a unit and more wide, the second for rays longer than four cells of the first.
    std::size_t which = side < 1.0f ? 1U : 0U;
    float cell = side < 1.0f ? 2.0f * side : side;
    if (reach > 4.0f * cell) {
      ++which;
      cell *= 2.0f;
    }
    if (closer) {
      cell *= 0.5f;
      if (which == 0U || reach > kMostParts * (cell - kNarrower)) {
        return grid; // no such cells, or more of them on a ray than the shader looks at
      }
      --which;
    }
    const Level& level = levels[which];
    grid.size[3] = 1.0f;
    grid.place[0] = corner[0] - cell;
    grid.place[1] = corner[1] - cell;
    grid.place[2] = 1.0f / cell;
    grid.place[3] = static_cast<float>(firstElement + static_cast<std::uint32_t>(level.first / 2U));
    grid.size[0] = static_cast<float>(level.stride);
    grid.size[1] = static_cast<float>(level.rows);
    grid.size[2] = 1.0f / (cell - kNarrower);
    return grid;
  }

  void RayRoofs::StartGround(
    const int across,
    const int down,
    const float side
  )
  {
    mGroundKnown = across > 0 && down > 0 && across <= kGroundCells && down <= kGroundCells && side >= 1.0f;
    mGround.side = side;
    if (mGroundKnown) {
      mGround.Shape(across, down, kUnknown);
    } else {
      mGround.halves.clear();
    }
    mChangedFrom = 0;
    mChangedTo = mGroundKnown ? down - 1 : -1;
  }

  void RayRoofs::SetGround(
    const int firstX,
    const int firstZ,
    const int across,
    const int down,
    const std::uint16_t* const corners
  )
  {
    Level& level = mGround.levels[0];
    if (!mGroundKnown || firstX < 0 || firstZ < 0 || firstX + across > level.across || firstZ + down > level.down) {
      return;
    }
    const int row = across + 1;
    for (int z = 0; z < down; ++z) {
      std::uint16_t* const out =
        level.highest.data() + static_cast<std::size_t>(firstZ + z) * static_cast<std::size_t>(level.across) + firstX;
      for (int x = 0; x < across; ++x) {
        const std::uint16_t* const corner = corners + static_cast<std::size_t>(z * row + x);
        out[x] = std::max(std::max(corner[0], corner[1]), std::max(corner[row], corner[row + 1]));
      }
    }
    if (mChangedFrom > mChangedTo) {
      mChangedFrom = firstZ;
      mChangedTo = firstZ + down - 1;
    } else {
      mChangedFrom = std::min(mChangedFrom, firstZ);
      mChangedTo = std::max(mChangedTo, firstZ + down - 1);
    }
  }

  void RayRoofs::ClearMeshes() noexcept
  {
    mBoxes.clear();
    mMeshesKnown = true;
  }

  void RayRoofs::AddMesh(
    const float (&transform)[3][4],
    const RayPieceBounds& bounds
  )
  {
    float middle[3];
    float half[3];
    for (int axis = 0; axis < 3; ++axis) {
      const float (&row)[4] = transform[axis];
      middle[axis] = row[3];
      half[axis] = 0.0f;
      for (int k = 0; k < 3; ++k) {
        middle[axis] += row[k] * 0.5f * (bounds.low[k] + bounds.high[k]);
        half[axis] += std::fabs(row[k]) * 0.5f * (bounds.high[k] - bounds.low[k]);
      }
      if (!std::isfinite(middle[axis]) || !std::isfinite(half[axis])) {
        mMeshesKnown = false;
        return;
      }
    }
    Box box;
    box.low[0] = middle[0] - half[0];
    box.low[1] = middle[2] - half[2];
    box.high[0] = middle[0] + half[0];
    box.high[1] = middle[2] + half[2];
    box.height = RoundedUp(middle[1] + half[1]);
    mBoxes.push_back(box);
  }

  void RayRoofs::FinishMeshes(
    const float narrowest
  )
  {
    mMeshes.halves.clear();
    if (!mMeshesKnown || mBoxes.empty()) {
      return;
    }
    Box all = mBoxes.front();
    for (const Box& box : mBoxes) {
      for (int axis = 0; axis < 2; ++axis) {
        all.low[axis] = std::min(all.low[axis], box.low[axis]);
        all.high[axis] = std::max(all.high[axis], box.high[axis]);
      }
    }
    // The narrowest cells that cover them all, a power of two wide so that their edges are exact.
    float side = narrowest;
    int squares[2]{};
    for (;; side *= 2.0f) {
      if (side > 4096.0f) {
        mMeshesKnown = false; // something far outside any map
        return;
      }
      for (int axis = 0; axis < 2; ++axis) {
        mMeshes.corner[axis] = std::floor(all.low[axis] / side) * side;
        const float across = std::floor((all.high[axis] - mMeshes.corner[axis]) / side) + 1.0f;
        squares[axis] = across > static_cast<float>(kMeshCells) ? kMeshCells + 1 : static_cast<int>(across);
      }
      if (squares[0] <= kMeshCells && squares[1] <= kMeshCells) {
        break;
      }
    }
    mMeshes.side = side;
    mMeshes.Shape(squares[0], squares[1], 0U);
    Level& level = mMeshes.levels[0];
    const auto square = [this, side, &squares](const float at, const int axis) {
      return std::clamp(static_cast<int>(std::floor((at - mMeshes.corner[axis]) / side)), 0, squares[axis] - 1);
    };
    for (const Box& box : mBoxes) {
      const int left = square(box.low[0], 0);
      const int right = square(box.high[0], 0);
      const int bottom = square(box.high[1], 1);
      for (int z = square(box.low[1], 1); z <= bottom; ++z) {
        std::uint16_t* const row = level.highest.data() + static_cast<std::size_t>(z) * level.across;
        for (int x = left; x <= right; ++x) {
          row[x] = std::max(row[x], box.height);
        }
      }
    }
    mMeshes.Refresh(0, squares[1] - 1);
  }

  std::uint32_t RayRoofs::Capacity() const noexcept
  {
    return kMeshElements + static_cast<std::uint32_t>(mGround.halves.size() / 2U);
  }

  std::array<RayRoofs::Run, 2> RayRoofs::TakeGround(
    const bool all
  )
  {
    std::array<Run, 2> runs{};
    if (!mGroundKnown) {
      return runs;
    }
    const int from = mChangedFrom;
    const int to = mChangedTo;
    if (from <= to) {
      mGround.Refresh(from, to);
    }
    mChangedFrom = 0;
    mChangedTo = -1;
    for (std::size_t which = 0U; which < runs.size(); ++which) {
      const Level& level = mGround.levels[which];
      const int shift = static_cast<int>(which);
      const int firstRow = all ? 0 : from >> shift;
      const int lastRow = all ? level.rows - 1 : from <= to ? (to >> shift) + 1 : firstRow - 1;
      if (lastRow < firstRow) {
        continue;
      }
      const std::size_t first = level.first + static_cast<std::size_t>(firstRow) * level.stride;
      runs[which].first = kMeshElements + static_cast<std::uint32_t>(first / 2U);
      runs[which].count = static_cast<std::uint32_t>((lastRow - firstRow + 1) * level.stride) / 2U;
      runs[which].data = mGround.halves.data() + first;
    }
    return runs;
  }

  RayRoofGrids RayRoofs::Grids(
    const float reach,
    const bool closer
  ) const noexcept
  {
    RayRoofGrids grids{};
    if (!mGroundTraced) {
      grids.ground.size[3] = 1.0f; // no ground is traced: nothing to meet
    } else if (mGroundKnown) {
      grids.ground = mGround.Grid(reach, kMeshElements, closer);
    }
    if (mMeshesKnown) {
      grids.meshes = mMeshes.Grid(reach, 0U, closer);
    }
    return grids;
  }

  RayRoofGrids RayRoofs::For(
    const float reach
  ) const noexcept
  {
    return Grids(reach, false);
  }

  RayRoofGrids RayRoofs::Closer(
    const float reach
  ) const noexcept
  {
    return Grids(reach, true);
  }
} // namespace moho
