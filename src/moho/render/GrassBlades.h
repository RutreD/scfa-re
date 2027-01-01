// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_GrassBladeIndices): the vertices of a tuft of grass (GrassVS), named by
// number.

#include <array>
#include <cstddef>
#include <cstdint>

namespace moho
{
  inline constexpr std::uint32_t kGrassBlades = 6U;         // of a tuft (the shader's GRASS_BLADES)
  inline constexpr std::uint32_t kGrassBladeVertices = 15U; // five triangles (GRASS_BLADE_VERTS)

  /**
   * For each vertex of a blade's five triangles the first one at the same corner of the blade: GrassVS makes the same
   * of both, so a draw by these numbers works out seven vertices a blade and not fifteen.
   */
  inline constexpr std::array<std::uint16_t, kGrassBladeVertices>
    kGrassBladeCorners{0U, 1U, 2U, 2U, 1U, 5U, 2U, 5U, 8U, 8U, 5U, 11U, 8U, 11U, 14U};

  /**
   * The indices of one tuft.
   */
  [[nodiscard]] constexpr std::array<std::uint16_t, kGrassBlades * kGrassBladeVertices> GrassTuftIndices() noexcept
  {
    std::array<std::uint16_t, kGrassBlades * kGrassBladeVertices> indices{};
    for (std::uint32_t blade = 0U; blade < kGrassBlades; ++blade) {
      for (std::uint32_t vertex = 0U; vertex < kGrassBladeVertices; ++vertex) {
        const std::uint32_t first = blade * kGrassBladeVertices;
        indices[first + vertex] = static_cast<std::uint16_t>(first + kGrassBladeCorners[vertex]);
      }
    }
    return indices;
  }
} // namespace moho
