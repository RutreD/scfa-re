// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace moho
{
  class ID3DVertexSheet;

  /**
   * One vertex of a screen-space quad: a pre-transformed position followed by
   * a texture coordinate.
   */
  struct ScreenQuadVertex
  {
    float x;
    float y;
    float z;
    float w;
    float u;
    float v;
  };

  static_assert(sizeof(ScreenQuadVertex) == 0x18, "ScreenQuadVertex size must be 0x18");

  /**
   * Vertex-format token and stream usage/frequency the screen quads are built
   * with, identical in Shadow::Init and Silhouette::Init.
   */
  inline constexpr int kScreenQuadVertexFormatToken = 7;
  inline constexpr std::uint32_t kScreenQuadStreamUsage = 0U;
  inline constexpr int kScreenQuadVertexCount = 4;

  /**
   * Fills a freshly created four-vertex sheet with the unit screen quad, scaling positions by `scaleX`/`scaleY` and
   * texture coordinates by `scaleU`/`scaleV`. The two constants are byte-identical, so one copy serves both here.
   */
  void FillScreenQuadVertexSheet(ID3DVertexSheet& vertexSheet, float scaleX, float scaleY, float scaleU, float scaleV);
} // namespace moho
