// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_WeatherSnowRate): lying snow worked out once for a block of 2x2 pixels.
//
// Where only ground lies that is whole under snow (ShadingRate.h), the snow works out one colour for a block of 2x2
// pixels. That colour is the one of a single pixel of the block, another pixel each frame, and the temporal
// anti-aliasing takes it for that pixel alone: the other three keep their history. So each pixel gathers its own
// colours, every fourth frame, and a still picture comes out as fine as with every pixel shaded.
//
// What multiplies that snow afterwards (ren_HitMarksRate) works out the same pixel for the same blocks, so a block
// still has one colour and the anti-aliasing treats it as snow.

#include <cstdint>

// HLSL for the pixel shaders that follow the snow's blocks.
#define SCFA_SNOW_BLOCKS_HLSL                                                                                          \
  R"hlsl(
// Whether a colour is for a block of 2x2 pixels: its middle lies between pixels, a single pixel's at its half.
bool OfABlock(float4 position)
{
    return frac(position.x) < 0.25;
}

// Which pixel of its block a colour is of, 0 or 1 across and down. `packed`: snowblocks::Packed.
uint2 PlaceInBlock(float packed)
{
    const uint turn = (uint)max(packed, 1.0) - 1u;
    return uint2(turn & 1u, turn >> 1u);
}

// The bit of SV_Coverage that is a pixel of the block: the highest of the four is the upper left one, then its right
// neighbour, then the row under them.
uint CoverOfBlock(uint2 place)
{
    return 8u >> (place.x + 2u * place.y);
}
)hlsl"

namespace moho::snowblocks
{
  /**
   * The anti-aliasing keeps at least this share of its history, or the blocks would show.
   */
  inline constexpr float kLeastHistory = 0.5f;
  /**
   * Sub-pixel offsets of a world drawn at the view's size (JitterPlaces).
   */
  inline constexpr std::uint32_t kOffsets = 8U;

  /**
   * A pixel's place in its block, 0 or 1 across and down.
   */
  struct Place
  {
    std::uint32_t x;
    std::uint32_t y;
  };

  /**
   * Whose colour the blocks take in frame `frame`: each pixel once in four frames, and in 32 frames each pixel once
   * with each of the offsets.
   */
  [[nodiscard]] constexpr Place PlaceOf(
    const std::uint32_t frame
  ) noexcept
  {
    constexpr Place kTurns[4] = {{0U, 0U}, {1U, 1U}, {1U, 0U}, {0U, 1U}};
    return kTurns[(frame + frame / kOffsets) & 3U];
  }

  /**
   * How far the pixel at `place` lies from the middle of its block, as a share of the block's side.
   */
  [[nodiscard]] constexpr float FromMiddle(
    const std::uint32_t place
  ) noexcept
  {
    return place != 0U ? 0.25f : -0.25f;
  }

  /**
   * `place` as the anti-aliasing's shader reads it; 0 there means no blocks.
   */
  [[nodiscard]] constexpr float Packed(
    const Place place
  ) noexcept
  {
    return static_cast<float>(1U + place.x + 2U * place.y);
  }

  /**
   * The snow may be drawn in blocks: `setting` is ren_WeatherSnowRate, `history` what the anti-aliasing keeps.
   */
  [[nodiscard]] constexpr bool Wanted(
    const int setting,
    const bool viewSize,
    const float history
  ) noexcept
  {
    return setting > 0 && viewSize && history >= kLeastHistory;
  }
} // namespace moho::snowblocks
