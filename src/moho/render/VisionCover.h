// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

/**
 * Added in our engine implementation (`ren_FogCover`): which circles of vision the fog of war needs. The fog pass
 * counts, for each pixel, the circles it is in, and shows the map where the count isn't 0. Where units stand together,
 * one place is in a hundred circles, and every one of them is drawn over it. A circle whose whole area the others cover
 * changes nothing but the count, so it is left out.
 *
 * The area is cut into cells. A kept circle marks the cells that lie wholly in it, and a circle is left out when all
 * the cells it touches are marked: both err to the side of a circle too many, never one too few.
 */
namespace moho
{
  /**
   * A square of `Side` by `Side` cells, a bit for each: it lies wholly in a kept circle. Places are in cells.
   */
  template <int Side>
  class VisionCells
  {
  public:
    static_assert(Side % 64 == 0);
    static constexpr int kWords = Side / 64;
    using Row = std::array<std::uint64_t, kWords>;

    struct Circle
    {
      float x;
      float z;
      float radius;
    };

    /**
     * Cells of a row, or rows, from `first` to `last`; none when `last` is the smaller.
     */
    struct Span
    {
      int first;
      int last;
    };

    /**
     * No cell of the first `rows` rows is marked.
     */
    void Clear(
      const int rows
    )
    {
      mRows.resize(Side);
      std::fill_n(mRows.begin(), std::min(rows, Side), Row{});
    }

    [[nodiscard]] Row& At(
      const int row
    )
    {
      return mRows[static_cast<std::size_t>(row)];
    }

    /**
     * Whether every cell that the circle touches is marked.
     */
    [[nodiscard]] bool Covers(
      const Circle& circle
    ) const
    {
      const Span rows = RowsOf(circle);
      for (int row = rows.first; row <= rows.last; ++row) {
        const float above = static_cast<float>(row) - circle.z;
        const float half = HalfWidth(circle, std::max({above, -1.0f - above, 0.0f}));
        const Row& marked = mRows[static_cast<std::size_t>(row)];
        const Span touched = Within(circle.x - half, circle.x + half);
        if (half >= 0.0f && !ForWords(touched, [&](const std::size_t word, const std::uint64_t bits) {
          return (marked[word] & bits) == bits;
        })) {
          return false;
        }
      }
      return true;
    }

    /**
     * Marks the cells that lie wholly in both circles.
     */
    void Mark(
      const Circle& one,
      const Circle& other
    )
    {
      const Span rows = RowsOf(one);
      for (int row = rows.first; row <= rows.last; ++row) {
        const float above = static_cast<float>(row) - one.z;
        const float otherAbove = static_cast<float>(row) - other.z;
        const float half = HalfWidth(one, std::max(std::abs(above), std::abs(above + 1.0f)));
        const float otherHalf = HalfWidth(other, std::max(std::abs(otherAbove), std::abs(otherAbove + 1.0f)));
        if (half < 0.0f || otherHalf < 0.0f) {
          continue;
        }
        const Span filled{
          std::max(static_cast<int>(std::ceil(std::max(one.x - half, other.x - otherHalf))), 0),
          std::min(static_cast<int>(std::floor(std::min(one.x + half, other.x + otherHalf))) - 1, Side - 1)
        };
        Row& marked = At(row);
        ForWords(filled, [&](const std::size_t word, const std::uint64_t bits) {
          marked[word] |= bits;
          return true;
        });
      }
    }

    /**
     * The rows the circle touches.
     */
    [[nodiscard]] static Span RowsOf(
      const Circle& circle
    )
    {
      return Within(circle.z - circle.radius, circle.z + circle.radius);
    }

  private:
    [[nodiscard]] static Span Within(
      const float from,
      const float to
    )
    {
      return {std::max(static_cast<int>(std::floor(from)), 0), std::min(static_cast<int>(std::floor(to)), Side - 1)};
    }

    /**
     * Half the width of a circle `away` from its middle, less than 0 beyond it.
     */
    [[nodiscard]] static float HalfWidth(
      const Circle& circle,
      const float away
    )
    {
      const float squared = circle.radius * circle.radius - away * away;
      return squared >= 0.0f ? std::sqrt(squared) : -1.0f;
    }

    /**
     * Calls `visit(word, bits)` for the span's words until it says false; whether it never did.
     */
    template <class Visit>
    static bool ForWords(
      const Span span,
      const Visit& visit
    )
    {
      if (span.first > span.last) {
        return true;
      }
      const int first = span.first / 64;
      const int last = span.last / 64;
      for (int word = first; word <= last; ++word) {
        const std::uint64_t from = word == first ? ~0ULL << (span.first % 64) : ~0ULL;
        const std::uint64_t to = word == last ? ~0ULL >> (63 - span.last % 64) : ~0ULL;
        if (!visit(static_cast<std::size_t>(word), from & to)) {
          return false;
        }
      }
      return true;
    }

    std::vector<Row> mRows;
  };

  class VisionCover
  {
  public:
    /**
     * Fills `needed` with the emitters that together cover what all of them do, at every moment between their previous
     * and their current circle. An emitter has `mPrevious` and `mCurrent`, circles with `Center` and `Radius`.
     */
    template <class Emitter>
    void Reduce(
      const std::vector<Emitter>& emitters,
      std::vector<Emitter>& needed,
      const float mergeEps = 0.0f
    )
    {
      std::vector<Emitter> scratch;
      Reduce(emitters, needed, scratch, mergeEps);
    }

    /**
     * Same as `Reduce(emitters, needed, mergeEps)`, reusing `scratch` to avoid per-beat heap allocations.
     */
    template <class Emitter>
    void Reduce(
      const std::vector<Emitter>& emitters,
      std::vector<Emitter>& needed,
      std::vector<Emitter>& scratch,
      const float mergeEps = 0.0f
    )
    {
      mBoxMargin = 0.0f;
      const float eps = std::isfinite(mergeEps) ? std::clamp(mergeEps, 0.0f, 16.0f) : 0.0f;
      if (!Lay(emitters)) {
        needed = emitters;
        return;
      }
      // The large circles first, and those of one size scattered: neighbours one after the other would each add a
      // sliver.
      std::sort(mOrder.begin(), mOrder.end());

      DeduplicateOrMerge(emitters, eps, scratch);
      if (eps > 0.0f) {
        if (!Lay(scratch)) {
          // Only 0 or 1 cluster survived; if 1, it covers every original circle so ground-box culling needs no margin.
          needed.swap(scratch);
          return;
        }
        std::sort(mOrder.begin(), mOrder.end());
      }
      Choose(scratch);
      // Then the chosen ones the other way round: the last fill the gaps and the rim, and with them many of the first
      // are covered as well.
      std::swap(mOrder, mChosen);
      std::reverse(mOrder.begin(), mOrder.end());
      Choose(scratch);
      needed.clear();
      for (const auto& [key, index] : mChosen) {
        needed.push_back(scratch[index]);
      }
      if (needed.size() < emitters.size()) {
        for (const Emitter& emitter : scratch) {
          mBoxMargin = std::max({mBoxMargin, 2.0f * emitter.mPrevious.Radius, 2.0f * emitter.mCurrent.Radius});
        }
      }
    }

    /**
     * How much further the camera's box has to reach on each side after `Reduce`. The pass draws only circles that meet
     * the box, which holds the ground in view: a tall unit's top or the water at the screen's edge is outside it. A
     * circle left out may have met the box where the one that covers such a place doesn't. The place is at most the
     * circle's width away from the box.
     */
    [[nodiscard]] float BoxMargin() const
    {
      return mBoxMargin;
    }

  private:
    static constexpr int kSide = 1024;
    /**
     * Cells along a side of a block. Most circles of an army are found covered by the blocks, 64 cells at once.
     */
    static constexpr int kBlock = 8;
    using Cells = VisionCells<kSide>;
    using Blocks = VisionCells<kSide / kBlock>;
    using Circle = Cells::Circle;

    /**
     * The circle is drawn with 45 corners: this share of its radius is inside all its edges (cos(pi / 45) = 0.99756).
     */
    static constexpr float kInsideEdges = 0.9975f;
    /**
     * What rounding may do to a place in cells.
     */
    static constexpr float kSlack = 0.01f;

    /**
     * A circle that holds the emitter's at every moment between its two.
     */
    template <class Emitter>
    [[nodiscard]] static Circle Around(
      const Emitter& emitter
    )
    {
      const float moveX = emitter.mCurrent.Center.x - emitter.mPrevious.Center.x;
      const float moveZ = emitter.mCurrent.Center.y - emitter.mPrevious.Center.y;
      return {
        emitter.mPrevious.Center.x + 0.5f * moveX,
        emitter.mPrevious.Center.y + 0.5f * moveZ,
        std::max(emitter.mPrevious.Radius, emitter.mCurrent.Radius) + 0.5f * std::sqrt(moveX * moveX + moveZ * moveZ)
      };
    }

    /**
     * Lays the cells over all circles and gives each its place in the order. False where nothing can be left out: with
     * fewer than two circles, or where one is no number.
     */
    template <class Emitter>
    [[nodiscard]] bool Lay(
      const std::vector<Emitter>& emitters
    )
    {
      if (emitters.size() < 2U) {
        return false;
      }
      mOrder.clear();
      const Circle first = Around(emitters[0]);
      float left = first.x;
      float right = first.x;
      float top = first.z;
      float bottom = first.z;
      for (std::size_t index = 0; index < emitters.size(); ++index) {
        const Circle circle = Around(emitters[index]);
        if (!(std::abs(circle.x) + std::abs(circle.z) + std::abs(circle.radius) < 1.0e6f)) {
          return false;
        }
        left = std::min(left, circle.x - circle.radius);
        right = std::max(right, circle.x + circle.radius);
        top = std::min(top, circle.z - circle.radius);
        bottom = std::max(bottom, circle.z + circle.radius);
        const auto size = static_cast<std::uint32_t>(std::max(circle.radius, 0.0f) * 4.0f);
        const auto number = static_cast<std::uint32_t>(index);
        mOrder.emplace_back((static_cast<std::uint64_t>(~size) << 32U) | (number * 2654435769U), number);
      }
      mLeft = left;
      mTop = top;
      // A unit of the map to a cell, or more on an area that is larger than the cells.
      mPerUnit = 1.0f / std::max(1.0f, std::max(right - left, bottom - top) / static_cast<float>(kSide - 2));
      mUsedRows = static_cast<int>((bottom - top) * mPerUnit) + 2;
      return true;
    }

    [[nodiscard]] Circle InCells(
      const float x,
      const float z,
      const float radius
    ) const
    {
      return {(x - mLeft) * mPerUnit, (z - mTop) * mPerUnit, radius * mPerUnit};
    }

    /**
     * Whether `outer` contains `inner` in full (accounting for the 45-gon edge factor `kInsideEdges`).
     */
    template <class DrawnCircle>
    [[nodiscard]] static bool CircleCovers(
      const DrawnCircle& outer,
      const DrawnCircle& inner
    )
    {
      const float dr = outer.Radius - inner.Radius;
      if (dr < 0.0f) {
        return false;
      }
      const float dx = outer.Center.x - inner.Center.x;
      const float dz = outer.Center.y - inner.Center.y;
      const float maxDist = dr * kInsideEdges;
      return dx * dx + dz * dz <= maxDist * maxDist;
    }

    /**
     * Pre-pass before the cell grid: drops any emitter whose previous and current circles are both covered by a
     * single already-kept emitter (by convexity of the norm, it stays covered for every t in [0, 1]).
     * When `mergeEps > 0`, also absorbs nearby emitters by expanding the cluster's radius by at most
     * `min(mergeEps, 5% of base radius)` (still conservative: never hides a visible pixel).
     */
    template <class Emitter>
    void DeduplicateOrMerge(
      const std::vector<Emitter>& emitters,
      const float mergeEps,
      std::vector<Emitter>& out
    )
    {
      constexpr std::uint32_t kBuckets = 4096U;
      constexpr std::uint32_t kEmpty = ~0U;
      constexpr std::uint32_t kMaxChainChecks = 32U;
      const float cellSize = mergeEps > 0.0f ? std::max(1.0f, mergeEps) : 1.0f;

      mHashHeads.assign(kBuckets, kEmpty);
      mHashNext.assign(emitters.size(), kEmpty);
      mHashCells.assign(emitters.size(), 0U);
      if (mergeEps > 0.0f) {
        mBasePrevR.clear();
        mBasePrevR.reserve(mOrder.size());
        mBaseCurrR.clear();
        mBaseCurrR.reserve(mOrder.size());
      }
      out.clear();
      out.reserve(mOrder.size());
      mUnique.clear();
      mUnique.reserve(mOrder.size());

      const auto cellKey = [](const std::int32_t cx, const std::int32_t cz) -> std::uint64_t {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) << 32U) | static_cast<std::uint32_t>(cz);
      };
      const auto bucketOf = [](const std::uint64_t key) -> std::uint32_t {
        std::uint64_t h = key ^ (key >> 33U);
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33U;
        return static_cast<std::uint32_t>(h) & (kBuckets - 1U);
      };
      const auto neededRadius = [](const auto& outer, const auto& inner) -> float {
        const float dx = outer.Center.x - inner.Center.x;
        const float dz = outer.Center.y - inner.Center.y;
        return (std::sqrt(dx * dx + dz * dz) + inner.Radius) / kInsideEdges;
      };

      for (const auto& entry : mOrder) {
        const Emitter& inner = emitters[entry.second];
        const auto cx = static_cast<std::int32_t>(std::floor(inner.mPrevious.Center.x / cellSize));
        const auto cz = static_cast<std::int32_t>(std::floor(inner.mPrevious.Center.y / cellSize));

        bool handled = false;
        for (std::int32_t dz = -1; dz <= 1 && !handled; ++dz) {
          for (std::int32_t dx = -1; dx <= 1 && !handled; ++dx) {
            const std::uint64_t neighborKey = cellKey(cx + dx, cz + dz);
            const std::uint32_t bucket = bucketOf(neighborKey);
            std::uint32_t checks = 0U;
            for (std::uint32_t outIdx = mHashHeads[bucket]; outIdx != kEmpty && checks < kMaxChainChecks;
                 outIdx = mHashNext[outIdx]) {
              ++checks;
              if (mHashCells[outIdx] != neighborKey) {
                continue;
              }
              Emitter& outer = out[outIdx];
              if (CircleCovers(outer.mPrevious, inner.mPrevious) && CircleCovers(outer.mCurrent, inner.mCurrent)) {
                handled = true;
                break;
              }
              if (mergeEps > 0.0f) {
                const float reqPrev = neededRadius(outer.mPrevious, inner.mPrevious);
                const float reqCurr = neededRadius(outer.mCurrent, inner.mCurrent);
                const float capPrev = std::min(mergeEps, 0.05f * mBasePrevR[outIdx]);
                const float capCurr = std::min(mergeEps, 0.05f * mBaseCurrR[outIdx]);
                if (reqPrev <= mBasePrevR[outIdx] + capPrev && reqCurr <= mBaseCurrR[outIdx] + capCurr) {
                  outer.mPrevious.Radius = std::max(outer.mPrevious.Radius, reqPrev);
                  outer.mCurrent.Radius = std::max(outer.mCurrent.Radius, reqCurr);
                  handled = true;
                  break;
                }
              }
            }
          }
        }
        if (handled) {
          continue;
        }
        const auto outIdx = static_cast<std::uint32_t>(out.size());
        const std::uint64_t key = cellKey(cx, cz);
        const std::uint32_t bucket = bucketOf(key);
        out.push_back(inner);
        if (mergeEps > 0.0f) {
          mBasePrevR.push_back(inner.mPrevious.Radius);
          mBaseCurrR.push_back(inner.mCurrent.Radius);
        }
        mHashCells[outIdx] = key;
        mHashNext[outIdx] = mHashHeads[bucket];
        mHashHeads[bucket] = outIdx;
        mUnique.emplace_back(entry.first, outIdx);
      }

      std::swap(mOrder, mUnique);
    }

    /**
     * Goes through the circles in their order and keeps those that those before them don't cover.
     */
    template <class Emitter>
    void Choose(
      const std::vector<Emitter>& emitters
    )
    {
      mChosen.clear();
      mCells.Clear(mUsedRows);
      mBlocks.Clear(mUsedRows / kBlock + 1);
      for (const auto& entry : mOrder) {
        const Emitter& emitter = emitters[entry.second];
        const Circle around = Around(emitter);
        Circle circle = InCells(around.x, around.z, around.radius);
        circle.radius += kSlack;
        constexpr float kBlocksPerCell = 1.0f / static_cast<float>(kBlock);
        if (
          mBlocks.Covers({circle.x * kBlocksPerCell, circle.z * kBlocksPerCell, circle.radius * kBlocksPerCell}) ||
          mCells.Covers(circle)
        ) {
          continue;
        }
        mChosen.push_back(entry);
        const auto inside = [&](const auto& drawn) {
          Circle cells = InCells(drawn.Center.x, drawn.Center.y, drawn.Radius * kInsideEdges);
          cells.radius = std::max(cells.radius - kSlack, 0.0f);
          return cells;
        };
        // What is in both its circles is in every one between them.
        mCells.Mark(inside(emitter.mPrevious), inside(emitter.mCurrent));
        MarkBlocks(circle);
      }
    }

    /**
     * Marks the blocks at the circle whose cells are all marked.
     */
    void MarkBlocks(
      const Circle& circle
    )
    {
      const Cells::Span rows = Cells::RowsOf(circle);
      for (int block = rows.first / kBlock; block <= rows.last / kBlock; ++block) {
        Cells::Row all = mCells.At(block * kBlock);
        for (int row = 1; row < kBlock; ++row) {
          const Cells::Row& cells = mCells.At(block * kBlock + row);
          for (std::size_t word = 0; word < all.size(); ++word) {
            all[word] &= cells[word];
          }
        }
        // A word holds the cells of 8 blocks, a byte each.
        Blocks::Row& marked = mBlocks.At(block);
        for (std::size_t word = 0; word < all.size(); ++word) {
          for (std::size_t byte = 0; all[word] != 0U && byte < 8U; ++byte) {
            const std::uint64_t full = ((all[word] >> (8U * byte)) & 0xFFU) == 0xFFU ? 1U : 0U;
            const std::size_t at = 8U * word + byte;
            marked[at / 64U] |= full << (at % 64U);
          }
        }
      }
    }

    using Order = std::vector<std::pair<std::uint64_t, std::uint32_t>>; // what it is sorted by, and the emitter
    Order mOrder;
    Order mUnique;
    Order mChosen;
    std::vector<std::uint32_t> mHashHeads;
    std::vector<std::uint32_t> mHashNext;
    std::vector<std::uint64_t> mHashCells;
    std::vector<float> mBasePrevR;
    std::vector<float> mBaseCurrR;
    Cells mCells;
    Blocks mBlocks;
    float mLeft = 0.0f;
    float mTop = 0.0f;
    float mPerUnit = 1.0f;
    int mUsedRows = 0;
    float mBoxMargin = 0.0f;
  };
} // namespace moho
