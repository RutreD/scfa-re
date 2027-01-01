// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/mappicture/MapPainter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace moho::mappicture
{
  namespace
  {
    struct Rgb
    {
      float r, g, b;
    };

    Rgb Mix(
      const Rgb& a,
      const Rgb& b,
      const float t
    )
    {
      return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
    }

    std::uint32_t Pack(
      const Rgb& c
    )
    {
      const auto byte = [](const float v) {
        return static_cast<std::uint32_t>(std::clamp(std::lround(v), 0L, 255L));
      };
      return 0xFF000000u | (byte(c.r) << 16) | (byte(c.g) << 8) | byte(c.b);
    }

    /**
     * The land's colour at `t` (0 the lowest land, 1 the highest).
     */
    Rgb LandColour(
      const float t
    )
    {
      static constexpr Rgb kStops[] = {
        {94.0f, 127.0f, 58.0f},   // low ground
        {128.0f, 132.0f, 74.0f},  // plains
        {140.0f, 120.0f, 88.0f},  // hills
        {150.0f, 146.0f, 138.0f}, // rock
        {236.0f, 236.0f, 236.0f}, // peaks
      };
      constexpr int kLast = static_cast<int>(sizeof(kStops) / sizeof(kStops[0])) - 1;
      const float at = std::clamp(t, 0.0f, 1.0f) * kLast;
      const int i = std::min(static_cast<int>(at), kLast - 1);
      return Mix(kStops[i], kStops[i + 1], at - static_cast<float>(i));
    }
  } // namespace

  Frame FrameOf(
    const float mapWidth,
    const float mapDepth,
    const int side
  )
  {
    Frame f;
    const float longer = std::max({mapWidth, mapDepth, 1.0f});
    f.scale = longer / static_cast<float>(side);
    f.offsetX = (static_cast<float>(side) - mapWidth / f.scale) * 0.5f;
    f.offsetZ = (static_cast<float>(side) - mapDepth / f.scale) * 0.5f;
    return f;
  }

  Painter::Painter(
    const Heights& heights,
    const float mapWidth,
    const float mapDepth,
    const PaintOptions& options
  )
    : mHeights(heights)
    , mOptions(options)
    , mMapWidth(mapWidth)
    , mMapDepth(mapDepth)
    , mSide(std::clamp(options.side, kLeastSide, kMostSide))
    , mFrame(FrameOf(mapWidth, mapDepth, mSide))
  {
    mAny = heights.width >= 2 && heights.height >= 2 &&
      heights.words.size() >= static_cast<std::size_t>(heights.width) * static_cast<std::size_t>(heights.height) &&
      mapWidth > 0.0f && mapDepth > 0.0f;
    if (!mAny) {
      return;
    }
    // The land's range: from the sea (or the lowest ground) to the highest.
    std::uint16_t lowWord = 65535;
    std::uint16_t highWord = 0;
    for (const std::uint16_t word : heights.words) {
      lowWord = std::min(lowWord, word);
      highWord = std::max(highWord, word);
    }
    mLow = options.water ? std::max(options.waterLevel, lowWord / 128.0f) : lowWord / 128.0f;
    mRange = std::max(1.0f, highWord / 128.0f - mLow);
  }

  /**
   * The height (game units) at a world point, between samples.
   */
  float Painter::HeightAt(
    const float x,
    const float z
  ) const
  {
    const float sx = std::clamp(x / mMapWidth, 0.0f, 1.0f) * static_cast<float>(mHeights.width - 1);
    const float sz = std::clamp(z / mMapDepth, 0.0f, 1.0f) * static_cast<float>(mHeights.height - 1);
    const int x0 = std::min(static_cast<int>(sx), mHeights.width - 2);
    const int z0 = std::min(static_cast<int>(sz), mHeights.height - 2);
    const float tx = sx - static_cast<float>(x0);
    const float tz = sz - static_cast<float>(z0);
    const auto w = [this](const int i, const int j) {
      return static_cast<float>(mHeights.words[static_cast<std::size_t>(j) * mHeights.width + i]);
    };
    const float top = w(x0, z0) * (1.0f - tx) + w(x0 + 1, z0) * tx;
    const float bottom = w(x0, z0 + 1) * (1.0f - tx) + w(x0 + 1, z0 + 1) * tx;
    return (top * (1.0f - tz) + bottom * tz) / 128.0f;
  }

  void Painter::Rows(
    const int first,
    const int last,
    std::uint32_t* const pixels
  ) const
  {
    std::fill(
      pixels + static_cast<std::size_t>(first) * mSide, pixels + static_cast<std::size_t>(last) * mSide, 0xFF000000u
    );
    if (!mAny) {
      return;
    }
    // Lit from the north-west, above; or by the map's sun.
    const float lx = mOptions.sun ? mOptions.sunDirection[0] : -0.5f;
    const float ly = mOptions.sun ? mOptions.sunDirection[1] : 0.75f;
    const float lz = mOptions.sun ? mOptions.sunDirection[2] : -0.5f;
    const float ll = std::sqrt(lx * lx + ly * ly + lz * lz);
    for (int py = first; py < last; ++py) {
      for (int px = 0; px < mSide; ++px) {
        const float x = (static_cast<float>(px) + 0.5f - mFrame.offsetX) * mFrame.scale;
        const float z = (static_cast<float>(py) + 0.5f - mFrame.offsetZ) * mFrame.scale;
        if (x < 0.0f || z < 0.0f || x > mMapWidth || z > mMapDepth) {
          continue;
        }
        const float h = HeightAt(x, z);
        Rgb colour{};
        if (mOptions.water && h < mOptions.waterLevel) {
          const float depth = std::clamp((mOptions.waterLevel - h) / 25.0f, 0.0f, 1.0f);
          colour = Mix({70.0f, 130.0f, 160.0f}, {20.0f, 42.0f, 92.0f}, depth);
        } else {
          // A slope's light: the surface's normal from the heights a pixel apart.
          const float step = mFrame.scale;
          const float dx = HeightAt(x + step, z) - HeightAt(x - step, z);
          const float dz = HeightAt(x, z + step) - HeightAt(x, z - step);
          const float nx = -dx;
          const float ny = 2.0f * step;
          const float nz = -dz;
          const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
          const float light = std::clamp((nx * lx + ny * ly + nz * lz) / (nl * ll), 0.0f, 1.0f);
          float painted[3] = {0.0f, 0.0f, 0.0f};
          const bool fromLayers = mOptions.groundColour && mOptions.groundColour(x, z, painted);
          const Rgb land = fromLayers ? Rgb{painted[0], painted[1], painted[2]} : LandColour((h - mLow) / mRange);
          if (mOptions.sun) {
            // The map's light: its ambience plus the sun's colour by the slope's light, times its multiplier.
            float lit[3];
            for (int i = 0; i < 3; ++i) {
              lit[i] = std::clamp(
                (mOptions.ambient[i] + mOptions.sunColour[i] * light) * mOptions.multiplier * 0.75f, 0.0f, 1.6f
              );
            }
            colour = {land.r * lit[0], land.g * lit[1], land.b * lit[2]};
          } else {
            const float shade = 0.45f + 0.75f * light;
            colour = {land.r * shade, land.g * shade, land.b * shade};
          }
        }
        pixels[static_cast<std::size_t>(py) * mSide + px] = Pack(colour);
      }
    }
  }

  void Painter::Dots(
    std::uint32_t* const pixels
  ) const
  {
    if (!mAny) {
      return;
    }
    for (const Dot& dot : mOptions.dots) {
      const float cx = dot.x / mFrame.scale + mFrame.offsetX;
      const float cz = dot.z / mFrame.scale + mFrame.offsetZ;
      const int r = static_cast<int>(std::ceil(dot.radius));
      for (int dz = -r; dz <= r; ++dz) {
        for (int dx = -r; dx <= r; ++dx) {
          const int x = static_cast<int>(cx) + dx;
          const int z = static_cast<int>(cz) + dz;
          if (
            static_cast<float>(dx * dx + dz * dz) <= dot.radius * dot.radius && x >= 0 && z >= 0 && x < mSide &&
            z < mSide
          ) {
            pixels[static_cast<std::size_t>(z) * mSide + x] = dot.colour;
          }
        }
      }
    }
  }

  std::vector<std::uint32_t> Paint(
    const Heights& heights,
    const float mapWidth,
    const float mapDepth,
    const PaintOptions& options
  )
  {
    const Painter painter(heights, mapWidth, mapDepth, options);
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(painter.Side()) * painter.Side());
    painter.Rows(0, painter.Side(), pixels.data());
    painter.Dots(pixels.data());
    return pixels;
  }
} // namespace moho::mappicture
