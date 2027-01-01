// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a map painted as seen from above, at any size, from its heights, its sea and the
// colours of its ground. The map editor draws the lobby picture with it, the game sharpens that picture on large
// displays. No window, file or graphics card here.

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace moho::mappicture
{
  constexpr int kLeastSide = 16;
  constexpr int kMostSide = 4096;

  /**
   * A map's heights, row by row from the north, in 1/128 of a game unit.
   */
  struct Heights
  {
    int width = 0;
    int height = 0;
    std::span<const std::uint16_t> words;
  };

  /**
   * A dot drawn on the picture: a start position, a mass or hydrocarbon point.
   */
  struct Dot
  {
    float x = 0.0f;
    float z = 0.0f;
    /**
     * 0xAARRGGBB.
     */
    std::uint32_t colour = 0xFFFFFFFFu;
    float radius = 3.0f;
  };

  struct PaintOptions
  {
    bool water = false;
    /**
     * The sea's level in game units.
     */
    float waterLevel = 0.0f;
    std::vector<Dot> dots;
    /**
     * The picture's side in pixels.
     */
    int side = 256;
    /**
     * The ground's colour at a world point (0..255 each; false: the height tint). Asked from every thread that paints.
     */
    std::function<bool(float x, float z, float (&rgb)[3])> groundColour;
    bool sun = false;
    float sunDirection[3] = {-0.5f, 0.75f, -0.5f};
    float sunColour[3] = {1.0f, 1.0f, 1.0f};
    float ambient[3] = {0.45f, 0.45f, 0.45f};
    float multiplier = 1.0f;
  };

  /**
   * Where the map sits in the square picture: at its longer side's scale, centred (FAF's lobby assumes a map that
   * isn't square is centred in its picture, resmappreview.lua). Pixel = world / scale + offset.
   */
  struct Frame
  {
    float scale = 1.0f; // game units per pixel
    float offsetX = 0.0f;
    float offsetZ = 0.0f;
  };
  [[nodiscard]] Frame FrameOf(float mapWidth, float mapDepth, int side);

  /**
   * Paints one map: the heights shaded and tinted (green low ground to grey and white peaks, or the ground's own
   * colours), the sea blue by its depth. The rows don't depend on each other. `heights` and `options` stay the
   * caller's and must outlive it.
   */
  class Painter
  {
  public:
    Painter(const Heights& heights, float mapWidth, float mapDepth, const PaintOptions& options);

    [[nodiscard]] int Side() const noexcept
    {
      return mSide;
    }
    /**
     * The rows [first, last) of `pixels`, Side() squared, 0xAARRGGBB from the north.
     */
    void Rows(int first, int last, std::uint32_t* pixels) const;
    /**
     * The dots, over the painted ground.
     */
    void Dots(std::uint32_t* pixels) const;

  private:
    [[nodiscard]] float HeightAt(float x, float z) const;

    const Heights& mHeights;
    const PaintOptions& mOptions;
    float mMapWidth;
    float mMapDepth;
    int mSide;
    Frame mFrame;
    float mLow = 0.0f;   // the land's lowest height, or the sea's level
    float mRange = 1.0f; // and from there to its highest
    bool mAny = false;   // false: nothing to paint, all black
  };

  /**
   * The whole picture on this thread.
   */
  [[nodiscard]] std::vector<std::uint32_t>
  Paint(const Heights& heights, float mapWidth, float mapDepth, const PaintOptions& options);
} // namespace moho::mappicture
