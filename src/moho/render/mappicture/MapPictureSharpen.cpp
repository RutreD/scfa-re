// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/mappicture/MapPictureSharpen.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "moho/render/mappicture/MapPainter.h"

namespace moho::mappicture
{
  namespace
  {
    /**
     * Measured on 130 maps: 124 lie above, 99 of 100 pictures held against another map's ground below. The other
     * six keep the picture as it is stored.
     * The picture that FAF's generator gives a map with hidden ground: 0.05 and below on 18 of them.
     */
    constexpr double kSameGround = 0.2;

    [[nodiscard]] float Channel(
      const std::uint32_t pixel,
      const int shift
    )
    {
      return static_cast<float>(pixel >> shift & 0xFFu);
    }

    [[nodiscard]] float Brightness(
      const std::uint32_t pixel
    )
    {
      return 0.299f * Channel(pixel, 16) + 0.587f * Channel(pixel, 8) + 0.114f * Channel(pixel, 0);
    }

    /**
     * How much the brightness changes at a pixel that isn't on the rim; its root, so that a few cliffs don't decide.
     */
    [[nodiscard]] double Edge(
      const std::vector<std::uint32_t>& pixels,
      const int side,
      const int x,
      const int y
    )
    {
      const std::size_t at = static_cast<std::size_t>(y) * side + x;
      const float dx = Brightness(pixels[at + 1]) - Brightness(pixels[at - 1]);
      const float dy = Brightness(pixels[at + side]) - Brightness(pixels[at - side]);
      return std::sqrt(std::sqrt(static_cast<double>(dx * dx + dy * dy)));
    }

    /**
     * Where one pixel of the sharp picture lies between four of the stored one (Catmull and Rom's cubic).
     */
    struct Between
    {
      int at[4]{};
      float share[4]{};
    };

    [[nodiscard]] std::vector<Between> Steps(
      const int stored,
      const int side
    )
    {
      std::vector<Between> steps(static_cast<std::size_t>(side));
      for (int i = 0; i < side; ++i) {
        const float place =
          (static_cast<float>(i) + 0.5f) * static_cast<float>(stored) / static_cast<float>(side) - 0.5f;
        const int before = static_cast<int>(std::floor(place));
        const float t = place - static_cast<float>(before);
        Between& step = steps[static_cast<std::size_t>(i)];
        for (int k = 0; k < 4; ++k) {
          step.at[k] = std::clamp(before - 1 + k, 0, stored - 1);
        }
        step.share[0] = ((-0.5f * t + 1.0f) * t - 0.5f) * t;
        step.share[1] = (1.5f * t - 2.5f) * t * t + 1.0f;
        step.share[2] = ((-1.5f * t + 2.0f) * t + 0.5f) * t;
        step.share[3] = (0.5f * t - 0.5f) * t * t;
      }
      return steps;
    }

    /**
     * One pixel of the stored picture beside the painted one's mean over it: alpha, red, green, blue, then the mean.
     */
    struct Pair
    {
      float v[7]{};
    };
  } // namespace

  int SideFor(
    const int stored,
    const float covered
  )
  {
    if (stored <= 0 || !(covered > static_cast<float>(stored))) {
      return 0;
    }
    int side = 0;
    for (const int times : {2, 3, 4, 6, 8, 12, 16}) {
      if (stored * times > kMostSide) {
        break;
      }
      side = stored * times;
      if (static_cast<float>(side) >= covered) {
        break;
      }
    }
    return side;
  }

  bool ShowsTheGround(
    const std::vector<std::uint32_t>& stored,
    const std::vector<std::uint32_t>& painted,
    const int side
  )
  {
    // The rim stays out: many stored pictures have a black one.
    const int rim = std::max(1, side / 40);
    double sumA = 0.0;
    double sumB = 0.0;
    double sumAA = 0.0;
    double sumBB = 0.0;
    double sumAB = 0.0;
    double count = 0.0;
    for (int y = rim; y < side - rim; ++y) {
      for (int x = rim; x < side - rim; ++x) {
        const double a = Edge(stored, side, x, y);
        const double b = Edge(painted, side, x, y);
        sumA += a;
        sumB += b;
        sumAA += a * a;
        sumBB += b * b;
        sumAB += a * b;
        count += 1.0;
      }
    }
    const double spreadA = count * sumAA - sumA * sumA;
    const double spreadB = count * sumBB - sumB * sumB;
    if (!(spreadA > 0.0) || !(spreadB > 0.0)) {
      return false;
    }
    return (count * sumAB - sumA * sumB) / std::sqrt(spreadA * spreadB) >= kSameGround;
  }

  bool Sharpen(
    const MapPictureFile& file,
    const GroundColour::Colours& colours,
    const int side,
    const RowRunner& run,
    std::vector<std::uint32_t>& out
  )
  {
    const int small = file.stored.width;
    if (small < kLeastSide || small != file.stored.height || side <= small || side > kMostSide || side % small != 0) {
      return false;
    }
    const Heights heights{file.width + 1, file.depth + 1, file.heights};
    const GroundColour ground(file, colours);
    PaintOptions options;
    options.water = file.water;
    options.waterLevel = file.waterLevel;
    options.groundColour = [&ground](const float x, const float z, float (&rgb)[3]) {
      ground.At(x, z, rgb);
      return true;
    };
    options.sun = true;
    std::copy(std::begin(file.sunDirection), std::end(file.sunDirection), options.sunDirection);
    std::copy(std::begin(file.sunColour), std::end(file.sunColour), options.sunColour);
    std::copy(std::begin(file.ambient), std::end(file.ambient), options.ambient);
    options.multiplier = file.multiplier;
    const float width = static_cast<float>(file.width);
    const float depth = static_cast<float>(file.depth);

    const auto paint = [&](const int size, std::vector<std::uint32_t>& pixels) {
      options.side = size;
      const Painter painter(heights, width, depth, options);
      pixels.resize(static_cast<std::size_t>(size) * size);
      return run(size, [&](const int first, const int last) {
        painter.Rows(first, last, pixels.data());
      });
    };
    std::vector<std::uint32_t> check;
    if (!paint(small, check) || !ShowsTheGround(file.stored.pixels, check, small) || !paint(side, out)) {
      return false;
    }

    const int times = side / small;
    std::vector<Pair> pairs(static_cast<std::size_t>(small) * small);
    const auto mean = [&](const int first, const int last) {
      const float each = 1.0f / static_cast<float>(times * times);
      for (int y = first; y < last; ++y) {
        Pair* const row = pairs.data() + static_cast<std::size_t>(y) * small;
        const std::uint32_t* const stored = file.stored.pixels.data() + static_cast<std::size_t>(y) * small;
        for (int x = 0; x < small; ++x) {
          for (int c = 0; c < 4; ++c) {
            row[x].v[c] = Channel(stored[x], 24 - 8 * c);
          }
        }
        for (int line = y * times; line < (y + 1) * times; ++line) {
          const std::uint32_t* const painted = out.data() + static_cast<std::size_t>(line) * side;
          for (int x = 0; x < side; ++x) {
            float* const sum = row[x / times].v + 4;
            sum[0] += Channel(painted[x], 16) * each;
            sum[1] += Channel(painted[x], 8) * each;
            sum[2] += Channel(painted[x], 0) * each;
          }
        }
      }
    };
    if (!run(small, mean)) {
      return false;
    }

    const std::vector<Between> steps = Steps(small, side);
    const auto mix = [&](const int first, const int last) {
      std::vector<Pair> line(static_cast<std::size_t>(small));
      for (int y = first; y < last; ++y) {
        const Between& down = steps[static_cast<std::size_t>(y)];
        for (int x = 0; x < small; ++x) {
          Pair sum;
          for (int k = 0; k < 4; ++k) {
            const Pair& from = pairs[static_cast<std::size_t>(down.at[k]) * small + x];
            for (int c = 0; c < 7; ++c) {
              sum.v[c] += from.v[c] * down.share[k];
            }
          }
          line[static_cast<std::size_t>(x)] = sum;
        }
        std::uint32_t* const pixels = out.data() + static_cast<std::size_t>(y) * side;
        for (int x = 0; x < side; ++x) {
          const Between& across = steps[static_cast<std::size_t>(x)];
          Pair sum;
          for (int k = 0; k < 4; ++k) {
            const Pair& from = line[static_cast<std::size_t>(across.at[k])];
            for (int c = 0; c < 7; ++c) {
              sum.v[c] += from.v[c] * across.share[k];
            }
          }
          // The painted pixel against its surroundings, as wide as a stored one: how much lighter or darker it is. The
          // added part keeps nearly black ground from turning into noise.
          constexpr float kDark = 12.0f;
          std::uint32_t pixel = static_cast<std::uint32_t>(std::clamp(sum.v[0] + 0.5f, 0.0f, 255.0f)) << 24;
          for (int c = 0; c < 3; ++c) {
            const float around = std::max(sum.v[4 + c], 0.0f);
            const float detail = std::clamp((Channel(pixels[x], 16 - 8 * c) + kDark) / (around + kDark), 0.4f, 2.5f);
            pixel |= static_cast<std::uint32_t>(std::clamp(sum.v[1 + c] * detail + 0.5f, 0.0f, 255.0f)) << (16 - 8 * c);
          }
          pixels[x] = pixel;
        }
      }
    };
    return run(side, mix);
  }
} // namespace moho::mappicture
