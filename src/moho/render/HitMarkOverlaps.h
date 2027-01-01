// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace moho
{
  /**
   * A mark for the search below: its middle, its radius and how far its ground goes (0: it takes no part).
   */
  struct HitMarkDisc
  {
    float x;
    float z;
    float radius;
    float reach;
    bool wide = false; // the burnt ground around a large blast shares soot with other patches, never with a crater
  };

  /**
   * Added in our engine implementation: for every disc the discs whose ground overlaps its own, at most `most` each,
   * nearest in the other's radii first; a disc's own run in `listed` goes from its entry of `starts` to the next one.
   */
  inline void HitMarkOverlaps(
    const std::vector<HitMarkDisc>& discs,
    const std::size_t most,
    std::vector<std::uint32_t>& starts,
    std::vector<std::uint32_t>& listed
  )
  {
    const std::size_t count = discs.size();
    starts.assign(count + 1U, 0U);
    listed.clear();
    // A disc with no reach takes no part, nor does one a script laid at no place at all or far off any map: the grid
    // is sized from the positions, and these comparisons are false for a position that is no number.
    constexpr float kFarthest = 1.0e6f;
    const auto takesPart = [](const HitMarkDisc& disc) {
      return disc.reach > 0.0f && disc.radius > 0.0f && disc.reach <= kFarthest && std::abs(disc.x) <= kFarthest &&
        std::abs(disc.z) <= kFarthest;
    };
    float lowX = std::numeric_limits<float>::max();
    float lowZ = lowX;
    float highX = -lowX;
    float highZ = -lowX;
    std::size_t taking = 0U;
    for (const HitMarkDisc& disc : discs) {
      if (takesPart(disc)) {
        lowX = std::min(lowX, disc.x - disc.reach);
        lowZ = std::min(lowZ, disc.z - disc.reach);
        highX = std::max(highX, disc.x + disc.reach);
        highZ = std::max(highZ, disc.z + disc.reach);
        ++taking;
      }
    }
    if (taking < 2U || most == 0U) {
      return;
    }
    // The discs lie in a grid of cells, so each one meets only those near it: a shelled field holds thousands of
    // marks in one place, and trying every pair there took milliseconds of every frame.
    constexpr float kCell = 4.0f;        // world units: a few craters across
    constexpr float kMostCells = 256.0f; // along a side; a wider field gets larger cells
    const float cell = std::max({kCell, (highX - lowX) / kMostCells, (highZ - lowZ) / kMostCells});
    const auto cellsX = static_cast<std::size_t>((highX - lowX) / cell) + 1U;
    const auto cellsZ = static_cast<std::size_t>((highZ - lowZ) / cell) + 1U;
    const auto cellOf = [cell](const float value, const float low, const std::size_t cells) {
      return std::min(static_cast<std::size_t>(std::max((value - low) / cell, 0.0f)), cells - 1U);
    };
    // calls `visit` with each cell the disc's reach touches
    const auto overCells = [&](const HitMarkDisc& disc, const auto& visit) {
      const std::size_t x0 = cellOf(disc.x - disc.reach, lowX, cellsX);
      const std::size_t x1 = cellOf(disc.x + disc.reach, lowX, cellsX);
      const std::size_t z0 = cellOf(disc.z - disc.reach, lowZ, cellsZ);
      const std::size_t z1 = cellOf(disc.z + disc.reach, lowZ, cellsZ);
      for (std::size_t z = z0; z <= z1; ++z) {
        for (std::size_t x = x0; x <= x1; ++x) {
          visit(z * cellsX + x);
        }
      }
    };

    // the discs of each cell, one cell after another: counted, then placed
    std::vector<std::uint32_t> cellStart(cellsX * cellsZ + 1U, 0U);
    for (const HitMarkDisc& disc : discs) {
      if (takesPart(disc)) {
        overCells(disc, [&](const std::size_t at) {
          ++cellStart[at + 1U];
        });
      }
    }
    for (std::size_t at = 1U; at < cellStart.size(); ++at) {
      cellStart[at] += cellStart[at - 1U];
    }
    std::vector<std::uint32_t> inCell(cellStart.back());
    std::vector<std::uint32_t> next(cellStart.begin(), cellStart.end() - 1);
    for (std::size_t i = 0U; i < count; ++i) {
      if (takesPart(discs[i])) {
        overCells(discs[i], [&](const std::size_t at) {
          inCell[next[at]++] = static_cast<std::uint32_t>(i);
        });
      }
    }

    struct Near
    {
      float apart;
      std::uint32_t index;
    };
    std::vector<Near> around;
    // two discs share several cells: each is met once
    std::vector<std::uint32_t> metBy(count, std::numeric_limits<std::uint32_t>::max());
    for (std::size_t i = 0U; i < count; ++i) {
      starts[i] = static_cast<std::uint32_t>(listed.size());
      const HitMarkDisc& disc = discs[i];
      if (!takesPart(disc)) {
        continue;
      }
      around.clear();
      overCells(disc, [&](const std::size_t at) {
        for (std::uint32_t k = cellStart[at]; k < cellStart[at + 1U]; ++k) {
          const std::uint32_t j = inCell[k];
          if (j == i || metBy[j] == i) {
            continue;
          }
          metBy[j] = static_cast<std::uint32_t>(i);
          const HitMarkDisc& other = discs[j];
          if (other.wide != disc.wide) {
            continue;
          }
          const float dx = other.x - disc.x;
          const float dz = other.z - disc.z;
          const float both = disc.reach + other.reach;
          const float apart = dx * dx + dz * dz;
          if (apart < both * both) {
            around.push_back({apart / (other.radius * other.radius), j});
          }
        }
      });
      const std::size_t kept = std::min(around.size(), most);
      std::partial_sort(
        around.begin(),
        around.begin() + static_cast<std::ptrdiff_t>(kept),
        around.end(),
        [](const Near& a, const Near& b) {
        return a.apart != b.apart ? a.apart < b.apart : a.index < b.index;
      }
      );
      for (std::size_t k = 0U; k < kept; ++k) {
        listed.push_back(around[k].index);
      }
    }
    starts[count] = static_cast<std::uint32_t>(listed.size());
  }

  /**
   * Added in our engine implementation: of the marks listed for one mark, `first` up to `last`, the first `most` that
   * are drawn (their place in `placeOf` is not negative), written to `out` as places. Returns how many.
   */
  inline std::size_t HitMarkNeighboursInView(
    const std::uint32_t* first,
    const std::uint32_t* const last,
    const std::vector<std::int32_t>& placeOf,
    const std::size_t most,
    float* const out
  )
  {
    std::size_t kept = 0U;
    for (; first != last && kept < most; ++first) {
      if (*first < placeOf.size() && placeOf[*first] >= 0) {
        out[kept++] = static_cast<float>(placeOf[*first]);
      }
    }
    return kept;
  }
} // namespace moho
