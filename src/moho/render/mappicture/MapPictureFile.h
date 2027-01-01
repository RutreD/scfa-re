// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: what a picture of a map needs from its file, read from the file's bytes: the
// picture stored in it, the heights, the sea, the light, the ground's layers and where they lie. Loads no terrain and
// asks for no graphics card, so any thread may read a map's file with it.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace moho::mappicture
{
  /**
   * A picture in memory: 0xAARRGGBB, row by row.
   */
  struct Picture
  {
    int width = 0;
    int height = 0;
    std::vector<std::uint32_t> pixels;
  };

  /**
   * One level of a DDS file (BC1 to BC3, or 32-bit colours with 8-bit channels): the smallest that is at least
   * `leastSide` wide and high, or the largest when none is. False for any other file, or one cut short.
   */
  [[nodiscard]] bool ReadDds(std::span<const char> file, int leastSide, Picture& out);

  /**
   * A texture's average colour (0..255 red, green, blue), from one of its small levels.
   */
  [[nodiscard]] bool AverageColour(std::span<const char> dds, std::array<float, 3>& rgb);

  /**
   * The ground's layers whose share the masks give, above the lowest one.
   */
  constexpr std::size_t kMaskedLayers = 8;

  struct MapPictureFile
  {
    Picture stored;
    int width = 0; // in game units; the heights have one more each way
    int depth = 0;
    std::vector<std::uint16_t> heights;
    bool water = false;
    float waterLevel = 0.0f;
    float multiplier = 1.0f;
    float sunDirection[3] = {};
    float ambient[3] = {};
    float sunColour[3] = {};
    std::string shader;
    /**
     * The textures of the lowest layer and of the eight above it; empty where the map has none.
     */
    std::array<std::string, 1 + kMaskedLayers> layers;
    /**
     * Red, green, blue and alpha of the first are the shares of layers 1 to 4, those of the second of 5 to 8.
     */
    std::array<Picture, 2> masks;
  };

  /**
   * Reads a `.scmap`. False when it is none, is cut short or holds a picture ReadDds can't read.
   */
  [[nodiscard]] bool ReadMapPictureFile(std::span<const char> file, MapPictureFile& out);

  /**
   * The ground's colour of a map at a world point: `colours` of its layers (0..255) by their shares there. It keeps
   * `file` and may be asked from several threads.
   */
  class GroundColour
  {
  public:
    using Colours = std::array<std::array<float, 3>, 1 + kMaskedLayers>;

    GroundColour(const MapPictureFile& file, const Colours& colours);
    void At(float x, float z, float (&rgb)[3]) const;

  private:
    struct Layer
    {
      const Picture* mask = nullptr;
      int shift = 0;       // of the layer's byte in the mask's pixels
      bool halved = false; // the shader reads the upper half of the mask's range only
      float colour[3] = {};
    };

    const MapPictureFile& mFile;
    float mBase[3] = {};
    std::vector<Layer> mLayers;
  };
} // namespace moho::mappicture
