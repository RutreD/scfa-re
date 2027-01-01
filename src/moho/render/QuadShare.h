// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// A pass over the whole view that blurs a coarser grid of samples up to its pixels reads the same samples for all four
// pixels of a 2x2 block: the block lies between the same grid places. The card shades such a block together, so each
// of its pixels can read a quarter of the samples, weigh them for all four, and take the sums the other three made for
// it from their screen derivatives. The result is that of reading every sample at every pixel, up to the rounding of
// sums. Used by ren_LightLayerQuads, ren_AtmosphereQuads and ren_CloudsQuads.
//
// Derivatives need the values at every pixel of the block, so nothing before the last trade may leave the pixel early.
// A trade loses what is far smaller than the other pixel's number, so numbers as large as the sky's distance are read,
// not traded.

namespace moho
{
  /**
   * Whether the blocks the card shades lie between the same samples: a view at even pixels and a sample every `step`
   * pixels, even as well, from the even place (`placeX`, `placeY`) on.
   */
  [[nodiscard]] constexpr bool QuadsShareSamples(
    const int x,
    const int y,
    const int step,
    const int placeX,
    const int placeY
  ) noexcept
  {
    return x % 2 == 0 && y % 2 == 0 && step > 0 && step % 2 == 0 && placeX % 2 == 0 && placeY % 2 == 0;
  }

  /**
   * Goes in front of a source that trades within a block. `turn` is QuadTurn of the pixel's place in its block.
   */
  inline constexpr char kQuadShareShaderHelpers[] = R"hlsl(
// Which way a pixel's neighbours in its block lie: 1 for right and down, -1 for left and up.
float2 QuadTurn(uint2 place)
{
    return 1.0 - 2.0 * float2(place);
}

// `mine` as the pixel beside this one in its block has it.
float4 QuadBeside(float4 mine, float2 turn)
{
    return mine + ddx_fine(mine) * turn.x;
}

// `mine` as the pixel over or under this one in its block has it.
float4 QuadUnder(float4 mine, float2 turn)
{
    return mine + ddy_fine(mine) * turn.y;
}

// What all four pixels summed for this one. `sums` are this pixel's: for itself, for the one beside it, for the one
// over or under it, and for the one across the corner.
float4 QuadTotal(float4 sums[4], float2 turn)
{
    const float4 own = sums[0] + QuadUnder(sums[2], turn);
    const float4 beside = sums[1] + QuadUnder(sums[3], turn);
    return own + QuadBeside(beside, turn);
}
)hlsl";
} // namespace moho
