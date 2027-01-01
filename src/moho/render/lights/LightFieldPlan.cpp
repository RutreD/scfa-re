// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lights/LightFieldPlan.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <utility>

namespace moho::lights
{
  namespace
  {
    constexpr float kHeightUnit = 0.0078125f;
    constexpr std::uint32_t kAllLayers = (1U << kFieldLayers) - 1U;
    constexpr std::uint32_t kLightFloats = 12U;
    constexpr std::uint32_t kCasterFloats = 16U;

    /**
     * The bits first..last of a word.
     */
    [[nodiscard]] std::uint64_t Bits(
      const std::int32_t first,
      const std::int32_t last
    ) noexcept
    {
      return (~std::uint64_t{0} >> (63 - (last - first))) << first;
    }

    [[nodiscard]] std::uint64_t Mixed(
      std::uint64_t value
    ) noexcept
    {
      value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9U;
      value = (value ^ (value >> 27U)) * 0x94D049BB133111EBU;
      return value ^ (value >> 31U);
    }

    [[nodiscard]] std::uint64_t HashOf(
      const std::span<const float> values
    ) noexcept
    {
      std::uint64_t hash = 0x9E3779B97F4A7C15U;
      for (const float value : values) {
        hash = Mixed(hash ^ std::bit_cast<std::uint32_t>(value));
      }
      return hash;
    }

    [[nodiscard]] std::uint32_t Wrapped(
      const std::int32_t value,
      const std::uint32_t count
    ) noexcept
    {
      const std::int32_t rest = value % static_cast<std::int32_t>(count);
      return static_cast<std::uint32_t>(rest < 0 ? rest + static_cast<std::int32_t>(count) : rest);
    }

    struct Span
    {
      std::int32_t first = 0;
      std::int32_t last = -1;
      [[nodiscard]] bool Empty() const noexcept
      {
        return last < first;
      }
    };

    /**
     * The tiles that [low, high] touches, the edges included (the test of the field's HLSL); none for a NaN.
     */
    [[nodiscard]] Span Touched(
      const float low,
      const float high,
      const float origin,
      const float tileSize,
      const std::uint32_t tiles
    ) noexcept
    {
      const float count = static_cast<float>(tiles);
      const float from = (low - origin) / tileSize;
      const float to = (high - origin) / tileSize;
      if (!(from <= count) || !(to >= 0.0f)) {
        return {};
      }
      return {
        static_cast<std::int32_t>(std::ceil(std::clamp(from, 0.0f, count))) - (from > 0.0f ? 1 : 0),
        static_cast<std::int32_t>(std::floor(std::min(to, count - 1.0f)))
      };
    }

    struct Point
    {
      double x = 0.0;
      double z = 0.0;
    };

    /**
     * The corners of the smallest convex shape round the points, in order round it.
     */
    [[nodiscard]] std::vector<Point> Hull(
      std::vector<Point> points
    )
    {
      std::ranges::sort(points, [](const Point& a, const Point& b) {
        return a.x != b.x ? a.x < b.x : a.z < b.z;
      });
      std::vector<Point> hull;
      const auto side = [&](const std::size_t from) {
        const std::size_t least = hull.size() + 2U;
        for (std::size_t step = 0; step < points.size(); ++step) {
          const Point& p = from == 0U ? points[step] : points[points.size() - 1U - step];
          while (hull.size() >= least) {
            const Point& a = hull[hull.size() - 2U];
            const Point& b = hull.back();
            if ((b.x - a.x) * (p.z - a.z) - (b.z - a.z) * (p.x - a.x) > 0.0) {
              break;
            }
            hull.pop_back();
          }
          hull.push_back(p);
        }
        hull.pop_back(); // the other side starts with it
      };
      if (points.size() < 2U) {
        return points;
      }
      side(0U);
      side(1U);
      return hull;
    }

    /**
     * What the view shows from `low` up, seen from above; empty when it can't be told.
     */
    [[nodiscard]] std::vector<Point> ShownGround(
      const FieldView& view,
      const FieldWindow& window,
      const float low
    )
    {
      const double size = static_cast<double>(window.cellSize) * window.cells;
      double farthest = 0.0;
      for (int corner = 0; corner < 4; ++corner) {
        const double x = window.originX + ((corner & 1) != 0 ? size : 0.0) - view.pos[0][0];
        const double z = window.originZ + ((corner & 2) != 0 ? size : 0.0) - view.pos[0][2];
        farthest = std::max(farthest, std::sqrt(x * x + z * z));
      }
      // Past this the view is outside the window: the rays' ends lie nearer than their length along the view's middle.
      const double reach = 2.0 * (farthest + std::fabs(static_cast<double>(view.pos[0][1]) - low)) + 1000.0;
      double corners[8][3];
      for (int ray = 0; ray < 4; ++ray) {
        for (int axis = 0; axis < 3; ++axis) {
          corners[ray][axis] = view.pos[ray][axis];
          corners[ray + 4][axis] = view.pos[ray][axis] + view.dir[ray][axis] * reach;
          if (!std::isfinite(corners[ray + 4][axis])) {
            return {};
          }
        }
      }
      std::vector<Point> points;
      const auto edge = [&](const int from, const int to) {
        const double* const a = corners[from];
        const double* const b = corners[to];
        const double overA = a[1] - low;
        const double overB = b[1] - low;
        if (overA >= 0.0) {
          points.push_back({a[0], a[2]});
        }
        if (overB >= 0.0) {
          points.push_back({b[0], b[2]});
        }
        if ((overA < 0.0) != (overB < 0.0)) {
          const double t = overA / (overA - overB);
          points.push_back({a[0] + (b[0] - a[0]) * t, a[2] + (b[2] - a[2]) * t});
        }
      };
      for (int ray = 0; ray < 4; ++ray) {
        const int next = (ray + 1) % 4;
        edge(ray, next);
        edge(ray + 4, next + 4);
        edge(ray, ray + 4);
      }
      return Hull(std::move(points));
    }
  } // namespace

  void HeightBounds::Build(
    const std::span<const std::uint32_t> words,
    const std::uint32_t width,
    const std::uint32_t height
  )
  {
    mLevels.clear();
    mWidth = width;
    mHeight = height;
    if (width < 2U || height < 2U || words.size() < (static_cast<std::size_t>(width) * height + 1U) / 2U) {
      return;
    }
    // A square holds the samples of its far edge too: a point between two samples is read from both.
    Level first;
    first.width = (width - 2U) / 8U + 1U;
    first.height = (height - 2U) / 8U + 1U;
    first.low.assign(static_cast<std::size_t>(first.width) * first.height, 0xFFFFU);
    first.high.assign(first.low.size(), 0U);
    // First down the columns, whole rows at a time, which the compiler makes vector instructions of: a map has millions
    // of samples.
    std::vector<std::uint16_t> samples(width); // a row, as it lies in the words
    std::vector<std::uint16_t> lowest(width);
    std::vector<std::uint16_t> highest(width);
    for (std::uint32_t row = 0; row < first.height; ++row) {
      std::ranges::fill(lowest, std::uint16_t{0xFFFFU});
      std::ranges::fill(highest, std::uint16_t{0U});
      const std::uint32_t last = std::min(row * 8U + 8U, height - 1U);
      for (std::uint32_t z = row * 8U; z <= last; ++z) {
        const std::size_t start = static_cast<std::size_t>(z) * width * sizeof(std::uint16_t);
        std::memcpy(samples.data(), std::as_bytes(words).data() + start, samples.size() * sizeof(std::uint16_t));
        for (std::uint32_t x = 0; x < width; ++x) {
          lowest[x] = std::min(lowest[x], samples[x]);
        }
        for (std::uint32_t x = 0; x < width; ++x) {
          highest[x] = std::max(highest[x], samples[x]);
        }
      }
      for (std::uint32_t x = 0; x < first.width; ++x) {
        const std::uint32_t end = std::min(x * 8U + 9U, width);
        std::uint16_t low = 0xFFFFU;
        std::uint16_t high = 0U;
        for (std::uint32_t sample = x * 8U; sample < end; ++sample) {
          low = std::min(low, lowest[sample]);
          high = std::max(high, highest[sample]);
        }
        const std::size_t at = static_cast<std::size_t>(row) * first.width + x;
        first.low[at] = low;
        first.high[at] = high;
      }
    }
    mLevels.push_back(std::move(first));
    while (mLevels.back().width > 1U || mLevels.back().height > 1U) {
      const Level& fine = mLevels.back();
      Level coarse;
      coarse.width = (fine.width + 1U) / 2U;
      coarse.height = (fine.height + 1U) / 2U;
      coarse.low.assign(static_cast<std::size_t>(coarse.width) * coarse.height, 0xFFFFU);
      coarse.high.assign(coarse.low.size(), 0U);
      for (std::uint32_t z = 0; z < fine.height; ++z) {
        for (std::uint32_t x = 0; x < fine.width; ++x) {
          const std::size_t from = static_cast<std::size_t>(z) * fine.width + x;
          const std::size_t to = static_cast<std::size_t>(z / 2U) * coarse.width + x / 2U;
          coarse.low[to] = std::min(coarse.low[to], fine.low[from]);
          coarse.high[to] = std::max(coarse.high[to], fine.high[from]);
        }
      }
      mLevels.push_back(std::move(coarse));
    }
  }

  HeightBounds::Range HeightBounds::Over(
    const float x0,
    const float z0,
    const float x1,
    const float z1
  ) const
  {
    if (mLevels.empty()) { // no map: any height
      return {-std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    }
    const auto square = [](const float at, const std::uint32_t samples) {
      return static_cast<std::uint32_t>(std::clamp(at, 0.0f, static_cast<float>(samples) - 1.001f)) / 8U;
    };
    std::uint32_t left = std::min(square(x0, mWidth), mLevels[0].width - 1U);
    std::uint32_t right = std::min(square(x1, mWidth), mLevels[0].width - 1U);
    std::uint32_t top = std::min(square(z0, mHeight), mLevels[0].height - 1U);
    std::uint32_t bottom = std::min(square(z1, mHeight), mLevels[0].height - 1U);
    std::size_t level = 0;
    while (std::max(right - left, bottom - top) >= 4U && level + 1U < mLevels.size()) {
      left /= 2U;
      right /= 2U;
      top /= 2U;
      bottom /= 2U;
      ++level;
    }
    const Level& in = mLevels[level];
    std::uint16_t low = 0xFFFFU;
    std::uint16_t high = 0U;
    for (std::uint32_t z = top; z <= bottom; ++z) {
      for (std::uint32_t x = left; x <= right; ++x) {
        const std::size_t at = static_cast<std::size_t>(z) * in.width + x;
        low = std::min(low, in.low[at]);
        high = std::max(high, in.high[at]);
      }
    }
    return {static_cast<float>(low) * kHeightUnit, static_cast<float>(high) * kHeightUnit};
  }

  FieldTileRows FieldTilesInView(
    const FieldView& view,
    const FieldWindow& window,
    const float low,
    const float margin
  )
  {
    const std::uint32_t tiles = window.cells / kFieldTileCells;
    FieldTileRows rows{};
    const std::vector<Point> shape = ShownGround(view, window, low);
    if (shape.empty()) {
      rows.fill(~std::uint64_t{0});
      return rows;
    }
    const double tileSize = static_cast<double>(window.cellSize) * kFieldTileCells;
    for (std::uint32_t row = 0; row < tiles; ++row) {
      // the part of the shape in the strip of the row, wider by the margin
      const double stripLow = window.originZ + row * tileSize - margin;
      const double stripHigh = stripLow + tileSize + 2.0 * margin;
      double left = std::numeric_limits<double>::max();
      double right = -std::numeric_limits<double>::max();
      for (std::size_t corner = 0; corner < shape.size(); ++corner) {
        const Point& a = shape[corner];
        const Point& b = shape[(corner + 1U) % shape.size()];
        if (std::max(a.z, b.z) < stripLow || std::min(a.z, b.z) > stripHigh) {
          continue;
        }
        const auto put = [&](const double z) {
          const double t = a.z == b.z ? 0.0 : std::clamp((z - a.z) / (b.z - a.z), 0.0, 1.0);
          const double x = a.x + (b.x - a.x) * t;
          left = std::min(left, x);
          right = std::max(right, x);
        };
        put(stripLow);
        put(stripHigh);
        if (a.z == b.z) {
          left = std::min(left, b.x);
          right = std::max(right, b.x);
        }
      }
      if (left > right) {
        continue;
      }
      const double first = std::floor((left - margin - window.originX) / tileSize);
      const double last = std::floor((right + margin - window.originX) / tileSize);
      if (last < 0.0 || first >= static_cast<double>(tiles)) {
        continue;
      }
      rows[row] = Bits(
        static_cast<std::int32_t>(std::max(first, 0.0)),
        static_cast<std::int32_t>(std::min(last, static_cast<double>(tiles) - 1.0))
      );
    }
    return rows;
  }

  void FieldPlan::Forget() noexcept
  {
    mTiles.fill(Tile{});
    mDark.fill(0U);
    mGroundKnown = false;
    std::ranges::fill(mRest, Rest{});
  }

  std::uint8_t FieldPlan::CountRest(
    const std::size_t place,
    const bool same
  )
  {
    Rest& rest = mRest[place];
    rest.runs = same && rest.held == rest.last ? static_cast<std::uint8_t>(std::min(rest.runs + 1, 255)) : 0U;
    rest.last = std::exchange(rest.held, 0U); // the next run adds its own up
    return rest.runs;
  }

  /**
   * The lights into the lists of the blocks they reach, and the tiles they reach into mLit.
   */
  void FieldPlan::PutLights(
    const FieldPlanInput& in
  )
  {
    const float tileSize = in.window.cellSize * static_cast<float>(kFieldTileCells);
    const float least = 1.5f * in.window.cellSize; // the HLSL grows a light to this
    const std::size_t count = in.lights.size() / kLightFloats;
    for (std::size_t light = 0; light < count; ++light) {
      const float* const a = in.lights.data() + light * kLightFloats;
      const float* const e = a[3] < 0.0f ? a : a + 8; // a spotlight has no second end
      const float reach = std::max(std::fabs(a[3]), least);
      const Span x =
        Touched(std::min(a[0], e[0]) - reach, std::max(a[0], e[0]) + reach, in.window.originX, tileSize, mTilesPerSide);
      const Span z =
        Touched(std::min(a[2], e[2]) - reach, std::max(a[2], e[2]) + reach, in.window.originZ, tileSize, mTilesPerSide);
      if (x.Empty() || z.Empty()) {
        continue;
      }
      const std::uint64_t held = in.lean >= kFieldLeanRest ? HashOf({a, kLightFloats}) : 0U;
      const float bottom = std::min(a[1], e[1]) - reach;
      const float top = std::max(a[1], e[1]) + reach;
      constexpr auto kSide = static_cast<std::int32_t>(kFieldBlockTiles);
      for (std::int32_t bz = z.first / kSide; bz <= z.last / kSide; ++bz) {
        const std::int32_t firstRow = std::max(z.first, bz * kSide);
        const std::int32_t lastRow = std::min(z.last, bz * kSide + kSide - 1);
        for (std::int32_t bx = x.first / kSide; bx <= x.last / kSide; ++bx) {
          const std::uint64_t tiles = Bits(std::max(x.first, bx * kSide), std::min(x.last, bx * kSide + kSide - 1));
          std::uint64_t wanted = 0U;
          for (std::int32_t row = firstRow; row <= lastRow; ++row) {
            wanted |= mWanted[static_cast<std::size_t>(row)] & tiles;
          }
          if (wanted == 0U) {
            continue;
          }
          const std::size_t block = static_cast<std::size_t>(bz) * kFieldMaxBlocks + static_cast<std::size_t>(bx);
          std::uint32_t layers = kAllLayers;
          if (in.lean >= kFieldLeanHeights) {
            // What is farther than its reach above or below a light gets nothing from it.
            const HeightBounds::Range ground = mGround[block];
            const float low = std::max(ground.low, in.waterLow);
            const float high = std::max(ground.high, in.waterHigh);
            layers = 0U;
            for (std::uint32_t layer = 0; layer < kFieldLayers; ++layer) {
              const float over = kFieldLayerHeights[layer];
              const bool reached =
                top >= (layer == 0U ? ground.low : low) + over && bottom <= (layer == 0U ? ground.high : high) + over;
              layers |= reached ? 1U << layer : 0U;
            }
          }
          if (layers == 0U) {
            continue;
          }
          if (in.lean >= kFieldLeanLists) {
            mLights[block].push_back(static_cast<std::uint32_t>(light) | layers << 16U);
          }
          for (std::uint32_t layer = 0; layer < kFieldLayers; ++layer) {
            const std::uint64_t reached = (layers >> layer & 1U) != 0U ? tiles : 0U;
            for (std::int32_t row = firstRow; row <= lastRow; ++row) {
              mLit[layer][static_cast<std::size_t>(row)] |= reached;
              if (in.lean < kFieldLeanRest) {
                continue;
              }
              // The sum, so the order of the lights doesn't count.
              for (std::uint64_t left = reached & mWanted[static_cast<std::size_t>(row)]; left != 0U;
                   left &= left - 1U) {
                const std::size_t tile = static_cast<std::size_t>(row) * kFieldMaxTiles + std::countr_zero(left);
                mRest[tile * kFieldLayers + layer].held += held;
              }
            }
          }
        }
      }
    }
  }

  void FieldPlan::PutCasters(
    const FieldPlanInput& in
  )
  {
    const float tileSize = in.window.cellSize * static_cast<float>(kFieldTileCells);
    const std::size_t count = in.casters.size() / kCasterFloats;
    for (std::size_t caster = 0; caster < count; ++caster) {
      const float* const c = in.casters.data() + caster * kCasterFloats;
      // the reach of the field's HLSL: the longest half axis and what a shadow is followed past it
      const float squared = std::min({c[7], c[11], c[15]});
      const float reach = 1.8f / std::sqrt(squared) + 16.01f;
      const Span x = Touched(c[0] - reach, c[0] + reach, in.window.originX, tileSize, mTilesPerSide);
      const Span z = Touched(c[2] - reach, c[2] + reach, in.window.originZ, tileSize, mTilesPerSide);
      if (x.Empty() || z.Empty()) {
        continue;
      }
      const std::uint64_t held = in.lean >= kFieldLeanRest ? HashOf({c, kCasterFloats}) : 0U;
      constexpr auto kSide = static_cast<std::int32_t>(kFieldBlockTiles);
      for (std::int32_t bz = z.first / kSide; bz <= z.last / kSide; ++bz) {
        for (std::int32_t bx = x.first / kSide; bx <= x.last / kSide; ++bx) {
          const std::size_t block = static_cast<std::size_t>(bz) * kFieldMaxBlocks + static_cast<std::size_t>(bx);
          mCastersHeld[block] += held;
          if (!mLights[block].empty()) {
            mCasters[block].push_back(static_cast<std::uint32_t>(caster));
          }
        }
      }
    }
  }

  /**
   * The lists go behind the groups; the words of each block say where its own are.
   */
  void FieldPlan::PutLists()
  {
    const auto put = [&](const std::vector<std::uint32_t>& list, const std::size_t at) {
      mWords[at] = static_cast<std::uint32_t>(mWords.size());
      mWords[at + 1U] = static_cast<std::uint32_t>(list.size());
      mWords.insert(mWords.end(), list.begin(), list.end());
    };
    for (std::size_t block = 0; block < mLights.size(); ++block) {
      put(mLights[block], block * 4U);
      put(mCasters[block], block * 4U + 2U);
    }
  }

  std::uint32_t FieldPlan::Make(
    const FieldPlanInput& in
  )
  {
    const FieldWindow& window = in.window;
    if (window.cells != mCells || window.cellSize != mCellSize) {
      Forget();
      mCells = window.cells;
      mCellSize = window.cellSize;
      mTilesPerSide = std::min(window.cells / kFieldTileCells, kFieldMaxTiles);
      mBlocks = (mTilesPerSide + kFieldBlockTiles - 1U) / kFieldBlockTiles;
    }
    const float tileSize = window.cellSize * static_cast<float>(kFieldTileCells);
    const auto firstX = static_cast<std::int32_t>(std::lround(window.originX / tileSize));
    const auto firstZ = static_cast<std::int32_t>(std::lround(window.originZ / tileSize));
    const bool moved = firstX != mFirstX || firstZ != mFirstZ;
    mFirstX = firstX;
    mFirstZ = firstZ;
    mHomeX = Wrapped(firstX, mTilesPerSide);
    mHomeZ = Wrapped(firstZ, mTilesPerSide);
    if (moved || in.groundChanged) {
      // The upper layers hold zeroes where there is no light, whatever the place.
      for (std::uint8_t& dark : mDark) {
        dark &= static_cast<std::uint8_t>(~3U);
      }
    }
    if (moved || in.groundChanged || !mGroundKnown) {
      const float blockSize = tileSize * static_cast<float>(kFieldBlockTiles);
      for (std::uint32_t z = 0; z < mBlocks; ++z) {
        for (std::uint32_t x = 0; x < mBlocks; ++x) {
          const float left = window.originX + static_cast<float>(x) * blockSize;
          const float top = window.originZ + static_cast<float>(z) * blockSize;
          mGround[z * kFieldMaxBlocks + x] = in.heights != nullptr
            ? in.heights->Over(left, top, left + blockSize, top + blockSize)
            : HeightBounds().Over(left, top, left, top);
        }
      }
      mGroundKnown = true;
    }

    // The tiles the view shows (a cell more: the shaders read between cells), and those round it.
    FieldTileRows shown;
    shown.fill(~std::uint64_t{0});
    mWanted = shown;
    if (in.lean >= kFieldLeanView && in.view != nullptr) {
      shown = FieldTilesInView(*in.view, window, in.viewLow, window.cellSize);
      mWanted = FieldTilesInView(*in.view, window, in.viewLow, window.cellSize + std::max(kFieldViewMargin, tileSize));
    }

    for (FieldTileRows& rows : mLit) {
      rows.fill(0U);
    }
    for (std::vector<std::uint32_t>& list : mLights) {
      list.clear();
    }
    for (std::vector<std::uint32_t>& list : mCasters) {
      list.clear();
    }
    mCastersHeld.fill(0U);
    PutLights(in);
    const bool lists = in.lean >= kFieldLeanLists;
    if (lists && in.shadows) {
      PutCasters(in);
    }
    const bool same = !moved && !in.groundChanged && in.shadows == mShadowsLast && in.sunOn == mSunLast;
    mShadowsLast = in.shadows;
    mSunLast = in.sunOn;

    mWords.assign(kFieldWorkItems, 0U);
    constexpr std::uint32_t kEvenLayers = 0b10101U;
    std::uint32_t homeZ = mHomeZ;
    for (std::uint32_t z = 0; z < mTilesPerSide; ++z, homeZ = homeZ + 1U == mTilesPerSide ? 0U : homeZ + 1U) {
      Tile* const homeRow = mTiles.data() + static_cast<std::size_t>(homeZ) * kFieldMaxTiles;
      std::uint32_t homeX = mHomeX;
      for (std::uint32_t x = 0; x < mTilesPerSide; ++x, homeX = homeX + 1U == mTilesPerSide ? 0U : homeX + 1U) {
        Tile& tile = homeRow[homeX];
        const bool wanted = (mWanted[z] >> x & 1U) != 0U;
        if (!wanted && in.sun == SunWork::Keep && tile.away >= kFieldRunsAway && tile.history == 0U) {
          continue; // most of the window: nothing to run and nothing to forget, whichever tile it holds
        }
        const std::int32_t worldX = firstX + static_cast<std::int32_t>(x);
        const std::int32_t worldZ = firstZ + static_cast<std::int32_t>(z);
        if (!tile.owned || tile.x != worldX || tile.z != worldZ) {
          tile = Tile{.x = worldX, .z = worldZ, .owned = true};
        }
        const std::uint32_t along = static_cast<std::uint32_t>(worldX);
        const std::uint32_t down = static_cast<std::uint32_t>(worldZ);
        // FieldKeepsSun: all of it anew, or an eighth of the tiles; one that isn't worked out now stays marked
        if (in.sun == SunWork::March || (in.sun == SunWork::Refresh && ((along + down * 3U + in.frame) & 7U) == 0U)) {
          tile.sun = 0U;
        }
        const std::uint32_t march = in.sunOn ? ~std::uint32_t{tile.sun} & 3U : 0U;

        std::uint32_t lit = 0U;
        for (std::uint32_t layer = 0; layer < kFieldLayers; ++layer) {
          lit |= static_cast<std::uint32_t>(mLit[layer][z] >> x & 1U) << layer;
        }
        std::uint8_t& dark = mDark[z * kFieldMaxTiles + x];
        std::uint32_t run = 0U;
        std::uint32_t turn = 0U;    // layers that test their lights: every other frame
        std::uint32_t settled = 0U; // layers whose old shadow is gone: all their turns count alike
        if (wanted) {
          // Two views take turns with the runs, so a tile only one of them is near would always meet the same half.
          turn = tile.away != 0U                     ? kAllLayers
            : ((along + down + in.frame) & 1U) == 0U ? kEvenLayers
                                                     : kAllLayers & ~kEvenLayers;
          run = lit | march | (~std::uint32_t{dark} & kAllLayers);
          if (!moved && (shown[z] >> x & 1U) == 0U) {
            // Round the view a lit tile runs on its turn. In a moved window its place holds another tile's light.
            run &= turn | ~lit;
          }
          if (in.lean >= kFieldLeanRest) {
            const std::uint64_t casters = mCastersHeld[z / kFieldBlockTiles * kFieldMaxBlocks + x / kFieldBlockTiles];
            for (std::uint32_t layer = 0; layer < kFieldLayers; ++layer) {
              const std::uint32_t bit = 1U << layer;
              const std::size_t place = (z * kFieldMaxTiles + x) * kFieldLayers + layer;
              mRest[place].held += (lit & bit) != 0U ? casters : 0U;
              const std::uint8_t runs = std::min(CountRest(place, same), tile.beside);
              settled |= runs >= kFieldFramesSettling ? bit : 0U;
              if (runs != 0U) {
                // It holds what it would be given: off its turn at once, and on it when more turns change nothing one
                // sees.
                run &= ~(lit & bit) | march | (runs < kFieldRunsToRest ? turn : 0U);
              }
            }
          }
          tile.beside = static_cast<std::uint8_t>(std::min(tile.beside + 1, 255));
          // An old shadow is forgotten with its light.
          tile.history = static_cast<std::uint8_t>(in.shadows ? tile.history & lit : 0U);
          tile.away = 0U;
        } else {
          tile.beside = 0U;
          if (tile.away < kFieldRunsAway) {
            ++tile.away;
          } else {
            tile.history = 0U;
          }
        }
        for (std::uint32_t layer = 0; run >> layer != 0U; ++layer) {
          if ((run >> layer & 1U) == 0U) {
            continue;
          }
          const auto bit = [&](const std::uint32_t mask) {
            return mask >> layer & 1U;
          };
          mWords.push_back(
            x | z << 6U | layer << 12U | bit(tile.history) << 15U | bit(march) << 16U | bit(lit) << 17U |
            bit(turn) << 18U | bit(settled) << 19U
          );
        }
        dark = static_cast<std::uint8_t>((dark & ~run) | (run & ~lit));
        tile.sun = static_cast<std::uint8_t>(tile.sun | (in.sunOn ? run & 3U : 0U));
        tile.history = static_cast<std::uint8_t>(tile.history | (in.shadows ? run & lit : 0U));
      }
    }
    const std::uint32_t groups = static_cast<std::uint32_t>(mWords.size()) - kFieldWorkItems;
    if (groups == 0U) {
      return 0U;
    }
    if (lists) {
      PutLists();
      return groups;
    }
    // One list of all lights and one of all casters, for every block.
    const auto all = [&](const std::size_t count, const std::uint32_t mask, const std::size_t at) {
      const std::uint32_t first = static_cast<std::uint32_t>(mWords.size());
      for (std::size_t block = 0; block < mLights.size(); ++block) {
        mWords[block * 4U + at] = first;
        mWords[block * 4U + at + 1U] = static_cast<std::uint32_t>(count);
      }
      for (std::uint32_t index = 0; index < count; ++index) {
        mWords.push_back(index | mask);
      }
    };
    all(in.lights.size() / kLightFloats, kAllLayers << 16U, 0U);
    all(in.shadows ? in.casters.size() / kCasterFloats : 0U, 0U, 2U);
    return groups;
  }
} // namespace moho::lights
