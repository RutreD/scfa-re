// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a vector picture (UiVecFormat.h) drawn into pixels on the CPU with the
// arithmetic of the GPU's UiVecShade (kUiVecHlsl), for the textures that stand in for the GPU route (a tinted or
// tiled bitmap, the GPU text pass off), so those match what the GPU draws without a second SVG renderer.

#include <cstdint>
#include <span>

#include "moho/ui/UiVecPack.h"

namespace moho
{
  /**
   * Straight-alpha colour, 0 to 1.
   */
  struct UiVecColor
  {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
  };

  /**
   * `picture` at x, y (picture units) with `aa` picture units per pixel, as UiVecShade: every segment read.
   */
  [[nodiscard]] UiVecColor UiVecShadePixel(
    const UiVecPack& pack,
    const UiVecPicture& picture,
    float x,
    float y,
    float aa,
    UiVecColor current = {},
    float strokeScale = 1.0f
  );

  /**
   * `picture` drawn into `width` x `height` straight RGBA bytes (rows from the top); pixel i, j shows the point
   * x0 + (i + 0.5) * unit, y0 + (j + 0.5) * unit. Only the segments near each 8 x 8 tile are read; same result.
   */
  void UiVecRasterize(
    const UiVecPack& pack,
    const UiVecPicture& picture,
    int width,
    int height,
    float x0,
    float y0,
    float unit,
    std::span<std::uint8_t> rgba,
    UiVecColor current = {}
  );
} // namespace moho
