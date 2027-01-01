// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleTrim.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "moho/render/lights/LightTexture.h"

namespace moho::particletrim
{
  namespace
  {
    using lights::Rgba8Image;

    struct Point
    {
      double x = 0.0;
      double y = 0.0;
    };
    using Polygon = std::vector<Point>; // convex, turning left

    constexpr std::uint8_t kAlpha = 1U;
    constexpr std::uint8_t kColour = 2U;
    constexpr double kWorthIt = 0.97; // a hull with more of the square than this stays the square

    /**
     * Above 0 when `c` lies left of the line from `a` to `b`.
     */
    [[nodiscard]] double Turn(
      const Point& a,
      const Point& b,
      const Point& c
    ) noexcept
    {
      return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    }

    [[nodiscard]] double Area(
      const Polygon& polygon
    ) noexcept
    {
      double twice = 0.0;
      for (std::size_t index = 2U; index < polygon.size(); ++index) {
        twice += Turn(polygon[0], polygon[index - 1U], polygon[index]);
      }
      return 0.5 * twice;
    }

    [[nodiscard]] Polygon ConvexHull(
      Polygon points
    )
    {
      const auto less = [](const Point& a, const Point& b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
      };
      std::sort(points.begin(), points.end(), less);
      const auto same = [](const Point& a, const Point& b) {
        return a.x == b.x && a.y == b.y;
      };
      points.erase(std::unique(points.begin(), points.end(), same), points.end());
      if (points.size() < 3U) {
        return points;
      }
      Polygon hull;
      const auto add = [&hull](const Point& point, const std::size_t keep) {
        while (hull.size() > keep && Turn(hull[hull.size() - 2U], hull.back(), point) <= 0.0) {
          hull.pop_back();
        }
        hull.push_back(point);
      };
      for (const Point& point : points) {
        add(point, 1U);
      }
      const std::size_t lower = hull.size();
      for (std::size_t index = points.size() - 1U; index > 0U; --index) {
        add(points[index - 1U], lower);
      }
      hull.pop_back(); // the first point again
      return hull;
    }

    [[nodiscard]] bool InSquare(
      const Point& point
    ) noexcept
    {
      return point.x >= 0.0 && point.x <= 1.0 && point.y >= 0.0 && point.y <= 1.0;
    }

    /**
     * The box round `polygon` with its four corners cut off, as near to it as straight cuts at 45 degrees go.
     */
    [[nodiscard]] Polygon CutBox(
      const Polygon& polygon
    )
    {
      double left = 1.0;
      double right = 0.0;
      double top = 1.0;
      double bottom = 0.0;
      double least[2] = {2.0, 2.0}; // of x + y and x - y
      double most[2] = {-2.0, -2.0};
      for (const Point& point : polygon) {
        left = std::min(left, point.x);
        right = std::max(right, point.x);
        top = std::min(top, point.y);
        bottom = std::max(bottom, point.y);
        const double along[2] = {point.x + point.y, point.x - point.y};
        for (std::size_t way = 0U; way < 2U; ++way) {
          least[way] = std::min(least[way], along[way]);
          most[way] = std::max(most[way], along[way]);
        }
      }
      return ConvexHull(
        {{least[0] - top, top},
         {left, least[0] - left},
         {left, left - least[1]},
         {least[1] + bottom, bottom},
         {most[0] - bottom, bottom},
         {right, most[0] - right},
         {right, right - most[1]},
         {most[1] + top, top}}
      );
    }

    /**
     * `polygon` with at most `corners` corners, none of it lost and none outside the square.
     */
    [[nodiscard]] Polygon Simplify(
      const Polygon& polygon,
      const std::size_t corners
    )
    {
      Polygon left = polygon;
      while (left.size() > corners) {
        // Leave out the side whose neighbours, drawn on until they meet, add the least.
        std::size_t best = left.size();
        double least = 2.0;
        Point meet;
        for (std::size_t index = 0U; index < left.size(); ++index) {
          const Point& before = left[(index + left.size() - 1U) % left.size()];
          const Point& from = left[index];
          const Point& to = left[(index + 1U) % left.size()];
          const Point& after = left[(index + 2U) % left.size()];
          const Point one{from.x - before.x, from.y - before.y};
          const Point two{to.x - after.x, to.y - after.y};
          const double cross = one.x * two.y - one.y * two.x;
          if (cross >= -1.0e-12) {
            continue; // they don't meet on this side
          }
          const double along = ((to.x - from.x) * two.y - (to.y - from.y) * two.x) / cross;
          const Point point{from.x + one.x * along, from.y + one.y * along};
          const double added = 0.5 * std::abs(Turn(from, to, point));
          if (along >= 0.0 && InSquare(point) && added < least) {
            best = index;
            least = added;
            meet = point;
          }
        }
        if (best == left.size()) {
          break;
        }
        left[best] = meet;
        left.erase(left.begin() + static_cast<std::ptrdiff_t>((best + 1U) % left.size()));
      }
      Polygon box = CutBox(polygon);
      return left.size() > corners || Area(box) < Area(left) ? box : left;
    }

    /**
     * What isn't 0 of the texture, in half texels of its largest level: wherever a lookup may find it.
     */
    class Map
    {
    public:
      Map(
        const std::uint32_t width,
        const std::uint32_t height
      )
        : mWidth(width)
        , mHeight(height)
        , mCells(std::size_t{4} * width * height, 0U)
      {}

      void Add(
        const Rgba8Image& level
      )
      {
        const auto wide = static_cast<std::int64_t>(level.width);
        const auto high = static_cast<std::int64_t>(level.height);
        for (std::int64_t y = 0; y < high; ++y) {
          for (std::int64_t x = 0; x < wide; ++x) {
            const std::uint8_t* const texel = &level.rgba[static_cast<std::size_t>(y * wide + x) * 4U];
            const auto what = static_cast<std::uint8_t>(
              (texel[3] != 0U ? kAlpha : 0U) | ((texel[0] | texel[1] | texel[2]) != 0 ? kColour : 0U)
            );
            if (what != 0U) {
              Fill(x, wide, y, high, what);
            }
          }
        }
      }

      /**
       * Whether the blend shows anything in the half texel.
       */
      [[nodiscard]] bool Shows(
        const std::int64_t x,
        const std::int64_t y,
        const Shown shown
      ) const noexcept
      {
        const std::uint8_t cell = mCells[static_cast<std::size_t>(y * 2 * mWidth + x)];
        switch (shown) {
        case Shown::Alpha:
          return (cell & kAlpha) != 0U;
        case Shown::Colour:
          return (cell & kColour) != 0U;
        case Shown::Both:
          return cell == (kAlpha | kColour);
        default:
          return cell != 0U;
        }
      }

    private:
      /**
       * Marks the texel and half a texel round it.
       */
      void Fill(
        const std::int64_t x,
        const std::int64_t wide,
        const std::int64_t y,
        const std::int64_t high,
        const std::uint8_t what
      )
      {
        const auto ends = [](const std::int64_t at, const std::int64_t count, const std::int64_t size) {
          // floor and ceiling; `at` is -1 at the least
          const std::int64_t from = ((2 * at - 1) * size + 4 * count * size) / count - 4 * size;
          const std::int64_t to = ((2 * at + 3) * size + count - 1) / count;
          return std::pair{from, std::min(to, from + 2 * size)};
        };
        const auto [left, right] = ends(x, wide, mWidth);
        const auto [top, bottom] = ends(y, high, mHeight);
        for (std::int64_t row = top; row < bottom; ++row) {
          std::uint8_t* const cells =
            &mCells[static_cast<std::size_t>((row + 2 * mHeight) % (2 * mHeight) * 2 * mWidth)];
          for (std::int64_t column = left; column < right; ++column) {
            cells[(column + 2 * mWidth) % (2 * mWidth)] |= what;
          }
        }
      }

      std::int64_t mWidth;
      std::int64_t mHeight;
      std::vector<std::uint8_t> mCells;
    };

    /**
     * The next smaller level, with something in each texel that has something under it.
     */
    [[nodiscard]] Rgba8Image Halve(
      const Rgba8Image& from
    )
    {
      Rgba8Image to;
      to.width = std::max(1U, from.width / 2U);
      to.height = std::max(1U, from.height / 2U);
      to.rgba.assign(std::size_t{4} * to.width * to.height, 0U);
      for (std::uint32_t y = 0U; y < from.height; ++y) {
        for (std::uint32_t x = 0U; x < from.width; ++x) {
          const std::size_t at =
            std::size_t{std::min(y / 2U, to.height - 1U)} * to.width + std::min(x / 2U, to.width - 1U);
          for (std::size_t channel = 0U; channel < 4U; ++channel) {
            std::uint8_t& value = to.rgba[at * 4U + channel];
            value = std::max(value, from.rgba[(std::size_t{y} * from.width + x) * 4U + channel]);
          }
        }
      }
      return to;
    }
  } // namespace

  std::pair<double, double> UnpackCorner(
    const float corner
  ) noexcept
  {
    const auto packed = static_cast<std::uint32_t>(corner);
    return {(packed & 4095U) / static_cast<double>(kSteps), (packed >> 12U) / static_cast<double>(kSteps)};
  }

  namespace
  {
    /**
     * The level a card reads isn't exact: the least size of a square is that much above the one the level begins at.
     */
    constexpr double kLevelSlack = 1.25;

    [[nodiscard]] double Texels(
      const std::uint32_t width,
      const std::uint32_t height,
      const Frames frames
    ) noexcept
    {
      return std::max(static_cast<double>(width) / frames.across, static_cast<double>(height) / frames.down);
    }
  } // namespace

  float Shape::LeastPixels(
    const std::size_t hull
  ) const noexcept
  {
    return static_cast<float>(kLevelSlack * texels / (1U << kHullLevels[hull]));
  }

  Hull FindHull(
    const std::span<const Rgba8Image> levels,
    const Shown shown,
    const Frames frames,
    const std::uint32_t coarsest
  )
  {
    Hull hull;
    if (
      shown == Shown::Unknown || levels.empty() || levels[0].width == 0U || levels[0].height == 0U ||
      frames.across == 0U || frames.down == 0U || frames.across > kMostFrames || frames.down > kMostFrames
    ) {
      return hull;
    }
    const std::uint32_t width = levels[0].width;
    const std::uint32_t height = levels[0].height;
    Map map(width, height);
    Rgba8Image made;
    for (std::uint32_t level = 0U; level <= coarsest; ++level) {
      if (level >= levels.size()) {
        made = Halve(level == levels.size() ? levels.back() : made);
      }
      map.Add(level < levels.size() ? levels[level] : made);
    }

    const double wide = static_cast<double>(width) / frames.across; // a frame, in texels
    const double high = static_cast<double>(height) / frames.down;
    // In texels, for the largest pixel a square of LeastPixels has: how far from the pixel's middle a sample can be,
    // and how far along the pixel an anisotropic lookup reads. And what PackCorner rounds off.
    const double spread = (0.625 + 0.5) * (1U << coarsest) / kLevelSlack;
    const double growX = spread / wide + 1.0 / kSteps;
    const double growY = spread / high + 1.0 / kSteps;
    Polygon points;
    for (std::uint32_t strip = 0U; strip < frames.down; ++strip) {
      const auto top = static_cast<std::int64_t>(std::floor(2.0 * high * strip));
      const auto bottom = static_cast<std::int64_t>(std::ceil(2.0 * high * (strip + 1U)));
      for (std::int64_t y = top; y < bottom; ++y) {
        double least = 2.0;
        double most = -1.0;
        for (std::uint32_t frame = 0U; frame < frames.across; ++frame) {
          const auto left = static_cast<std::int64_t>(std::floor(2.0 * wide * frame));
          const auto right = static_cast<std::int64_t>(std::ceil(2.0 * wide * (frame + 1U)));
          std::int64_t from = left;
          std::int64_t to = right;
          while (from < right && !map.Shows(from, y, shown)) {
            ++from;
          }
          while (to > from && !map.Shows(to - 1, y, shown)) {
            --to;
          }
          if (from < to) {
            least = std::min(least, from / (2.0 * wide) - frame);
            most = std::max(most, to / (2.0 * wide) - frame);
          }
        }
        if (most < least) {
          continue;
        }
        const auto clamp = [](const double at) {
          return std::clamp(at, 0.0, 1.0);
        };
        for (const double row : {y / (2.0 * high) - strip - growY, (y + 1) / (2.0 * high) - strip + growY}) {
          points.push_back({clamp(least - growX), clamp(row)});
          points.push_back({clamp(most + growX), clamp(row)});
        }
      }
    }
    if (points.empty()) {
      hull.corners.fill(PackCorner(0U, 0U)); // nothing of it shows
      hull.area = 0.0F;
      return hull;
    }

    Polygon polygon = Simplify(ConvexHull(std::move(points)), kCorners);
    for (Point& point : polygon) {
      point = {std::round(point.x * kSteps), std::round(point.y * kSteps)};
    }
    polygon = ConvexHull(std::move(polygon));
    const double area = Area(polygon) / (static_cast<double>(kSteps) * kSteps);
    if (area > kWorthIt || polygon.size() > kCorners) {
      return hull;
    }
    for (std::size_t corner = 0U; corner < kCorners; ++corner) {
      const Point& point = polygon[std::min(corner, polygon.size() - 1U)];
      hull.corners[corner] = PackCorner(static_cast<std::uint32_t>(point.x), static_cast<std::uint32_t>(point.y));
    }
    hull.area = static_cast<float>(area);
    return hull;
  }

  Softness FindSoftness(
    const Rgba8Image& image,
    const Shown shown
  )
  {
    Softness softness;
    std::uint32_t width = image.width;
    std::uint32_t height = image.height;
    if (shown == Shown::Unknown || image.rgba.size() < std::size_t{4U} * width * height) {
      return softness;
    }
    using Texel = std::array<float, 4U>;
    std::vector<Texel> level(std::size_t{width} * height);
    for (std::size_t texel = 0U; texel < level.size(); ++texel) {
      for (std::size_t channel = 0U; channel < 4U; ++channel) {
        level[texel][channel] = image.rgba[4U * texel + channel];
      }
    }
    const bool byAlpha = shown == Shown::Alpha || shown == Shown::Both; // the colour is multiplied by it
    const bool withAlpha = shown == Shown::Alpha || shown == Shown::Either;
    const auto taken = [byAlpha, withAlpha](const Texel& texel) {
      const float scale = byAlpha ? texel[3] / 255.0F : 1.0F;
      return Texel{texel[0] * scale, texel[1] * scale, texel[2] * scale, withAlpha ? texel[3] : 0.0F};
    };
    constexpr float kFine = 8.0F; // parts of a step that the differences are counted in
    std::vector<std::uint32_t> counts;
    while (softness.levels < kSoftLevels && std::min(width, height) >= 4U) {
      const std::uint32_t halfWidth = width / 2U;
      const std::uint32_t halfHeight = height / 2U;
      std::vector<Texel> half(std::size_t{halfWidth} * halfHeight);
      counts.assign(static_cast<std::size_t>(255.0F * kFine) + 1U, 0U);
      std::uint32_t seen = 0U;
      for (std::uint32_t y = 0U; y < halfHeight; ++y) {
        for (std::uint32_t x = 0U; x < halfWidth; ++x) {
          const std::size_t first = 2U * (std::size_t{y} * width + x);
          const std::array<const Texel*, 4U> block = {
            &level[first], &level[first + 1U], &level[first + width], &level[first + width + 1U]
          };
          Texel& middle = half[std::size_t{y} * halfWidth + x];
          for (std::size_t channel = 0U; channel < 4U; ++channel) {
            middle[channel] =
              0.25F * ((*block[0])[channel] + (*block[1])[channel] + (*block[2])[channel] + (*block[3])[channel]);
          }
          const Texel after = taken(middle);
          for (const Texel* const texel : block) {
            const Texel before = taken(*texel);
            float most = 0.0F;
            float apart = 0.0F;
            for (std::size_t channel = 0U; channel < 4U; ++channel) {
              most = std::max({most, before[channel], after[channel]});
              apart = std::max(apart, std::fabs(before[channel] - after[channel]));
            }
            if (most > 1.0F) { // else nobody sees either
              ++counts[std::min(static_cast<std::size_t>(apart * kFine + 0.5F), counts.size() - 1U)];
              ++seen;
            }
          }
        }
      }
      const auto below = [&counts, seen](const double part) { // what this part of the texels differs by at most
        std::uint64_t left = static_cast<std::uint64_t>(std::ceil(part * seen));
        std::size_t at = 0U;
        while (at + 1U < counts.size() && counts[at] < left) {
          left -= counts[at++];
        }
        return static_cast<float>(at) / kFine;
      };
      softness.steps[softness.levels++] = seen != 0U ? std::max(below(0.95), below(0.995) / 3.0F) : 0.0F;
      level = std::move(half);
      width = halfWidth;
      height = halfHeight;
    }
    return softness;
  }

  std::uint32_t LeastSoftPixels(
    const Softness& softness,
    const float texels,
    const float allowed
  ) noexcept
  {
    constexpr float kLeast = 16.0F; // below that a particle has few pixels to save
    if (softness.levels == 0U || !(allowed > 0.0F) || !(texels > 0.0F)) {
      return kNeverSoft;
    }
    float pixels = texels;
    if (softness.steps[0] > allowed) {
      pixels = texels * softness.steps[0] / allowed; // larger than its texture, where the steps get smaller
    } else {
      float level = static_cast<float>(softness.levels - 1U);
      for (std::uint32_t next = 1U; next < softness.levels; ++next) {
        if (softness.steps[next] > allowed) {
          const float from = softness.steps[next - 1U];
          level = static_cast<float>(next - 1U) + (allowed - from) / (softness.steps[next] - from);
          break;
        }
      }
      pixels = texels * std::exp2(-level);
    }
    return static_cast<std::uint32_t>(std::clamp(std::ceil(pixels), kLeast, static_cast<float>(kNeverSoft)));
  }

  Shape FindShape(
    const std::span<const std::uint8_t> file,
    const Shown shown,
    const Frames frames,
    const std::uint32_t skipped
  )
  {
    Shape shape;
    std::vector<Rgba8Image> levels(1U);
    if (
      frames.across == 0U || frames.down == 0U ||
      !lights::DecodeDds(file.data(), file.size(), 16384U, levels[0], lights::Rounding::Up)
    ) {
      return shape;
    }
    shape.texels = static_cast<float>(Texels(levels[0].width, levels[0].height, frames));
    shape.softness = FindSoftness(levels[0], shown);
    shape.shown = shown;
    const std::uint32_t largest = std::max(levels[0].width, levels[0].height);
    const std::uint32_t coarsest = std::max(kHullLevels.back(), skipped);
    for (std::uint32_t level = 1U; level <= coarsest && level < 16U && (largest >> level) != 0U; ++level) {
      Rgba8Image image;
      if (
        !lights::DecodeDds(file.data(), file.size(), largest >> level, image, lights::Rounding::Up) ||
        std::max(image.width, image.height) != largest >> level
      ) {
        break; // the file ends here
      }
      levels.push_back(std::move(image));
    }
    for (std::size_t hull = 0U; hull < kHullLevels.size(); ++hull) {
      shape.hulls[hull] = FindHull(levels, shown, frames, std::max(kHullLevels[hull], skipped));
      if (!shape.hulls[hull].Trims()) {
        break; // the wider one saves less
      }
    }
    return shape;
  }

  void WriteShape(
    const Shape* const shape,
    float* const out,
    const float coarse
  ) noexcept
  {
    constexpr float kNever = 1.0e9F;
    std::fill(out, out + std::size_t{4U} * kVectors, 0.0F);
    float* const least = out + std::size_t{kCorners} * kHullLevels.size();
    for (std::size_t hull = 0U; hull < kHullLevels.size(); ++hull) {
      least[hull] = kNever;
      if (shape != nullptr && shape->hulls[hull].Trims()) {
        std::copy(shape->hulls[hull].corners.begin(), shape->hulls[hull].corners.end(), out + kCorners * hull);
        least[hull] = shape->LeastPixels(hull);
      }
    }
    if (shape == nullptr || !(coarse > 0.0F)) {
      return;
    }
    // A weaker particle changes by less of what its texture does.
    std::array<float, 4U> soft; // each below 4096, so two of them fit in a float exactly
    for (std::size_t strength = 0U; strength < soft.size(); ++strength) {
      const float allowed = coarse * static_cast<float>(1U << strength);
      soft[strength] = static_cast<float>(LeastSoftPixels(shape->softness, shape->texels, allowed));
    }
    const bool byAlpha = shape->shown == Shown::Alpha || shape->shown == Shown::Both;
    out[4U * kVectors - 2U] = (soft[0] + 4096.0F * soft[1]) * (byAlpha ? -1.0F : 1.0F);
    out[4U * kVectors - 1U] = (soft[2] + 4096.0F * soft[3]) * (shape->shown == Shown::Both ? -1.0F : 1.0F);
  }
} // namespace moho::particletrim
