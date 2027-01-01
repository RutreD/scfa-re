// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_FarTeamColour): whether a unit's texture says where its team colour goes.
// The unit shaders read that from a texture's alpha. Some units' far level of detail has a texture with no alpha at
// all, so the unit loses its colour where that level begins; the Mantis turns black.

#include <cstddef>
#include <span>
#include <string_view>

namespace moho::teamcolour
{
  enum class Mask
  {
    Unknown, ///< not a DDS file of a format read here
    Empty,   ///< no pixel takes the team colour
    Painted,
  };

  /**
   * Reads the alpha of a DDS file's largest picture: DXT2 to DXT5 and 32-bit colour with alpha.
   */
  [[nodiscard]] Mask ReadMask(std::span<const std::byte> dds) noexcept;

  enum class MaskTexture
  {
    None, ///< not a unit's shader
    SpecTeam,
    Albedo,
  };

  /**
   * Which texture's alpha the shader `shader` takes the team colour by: the SpecTeam's, for Seraphim units the
   * albedo's.
   */
  [[nodiscard]] MaskTexture ShaderMaskTexture(std::string_view shader) noexcept;
} // namespace moho::teamcolour
