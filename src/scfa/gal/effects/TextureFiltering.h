// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Added in our engine implementation (`ren_TextureAnisotropy`): the game's effects sample their tiled textures (terrain
// layers, unit albedo, normal and specular maps) trilinearly, so ground and hulls seen at a slant blur into their
// smallest mips. On Direct3D 11, 12 and Vulkan those samplers can take anisotropic filtering instead. Only a sampler
// that is trilinear and wraps in both directions changes: screen targets, shadow maps, lookups with point or no mips
// and clamped textures keep what their effect asks for, and so do lookup tables read by computed coordinates (a texture
// named *lookup*, such as mesh.fx's lookupTexture for shields and scrolling). Direct3D 11 takes the same rule
// (TakesTextureAnisotropy) on the sampler states of its Effects 11 samplers.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>

#include "EffectDescription.h"

namespace scfa::gal::effects
{
  /**
   * Anisotropy for tiled trilinear textures, 2 to 16; 0 or 1 leaves every sampler as its effect wrote it.
   */
  extern int gTextureAnisotropy;

  /**
   * Added in our engine implementation (`ren_TaaSharp`): how much finer the same textures are read while the world is
   * drawn smaller than it is shown, in half mip levels. Its passes set it, 0 everywhere else.
   */
  constexpr int kTextureDetails = 4;
  extern int gTextureDetail;

  /**
   * The detail for a world drawn at `share` of its size and rebuilt from several frames: about log2(share) - 0.5, and
   * one and a half levels at most, because still finer ones are further from the picture at full size.
   */
  [[nodiscard]] inline int TextureDetailOf(
    const float share
  )
  {
    if (!(share < 0.99f)) {
      return 0;
    }
    return std::clamp(
      static_cast<int>(std::lround(1.0f - 2.0f * std::log2(std::max(share, 0.01f)))), 1, kTextureDetails - 1
    );
  }

  /**
   * The rule, on a sampler's description alone: trilinear (`filter` 0x15, D3D11_FILTER_MIN_MAG_MIP_LINEAR).
   */
  [[nodiscard]] inline bool TakesTextureAnisotropy(
    const std::uint32_t filter,
    const std::uint32_t addressU,
    const std::uint32_t addressV,
    std::string texture
  )
  {
    constexpr std::uint32_t kMinMagMipLinear = 0x15U;
    constexpr std::uint32_t kWrap = 1U;
    std::transform(texture.begin(), texture.end(), texture.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return filter == kMinMagMipLinear && addressU == kWrap && addressV == kWrap &&
      texture.find("lookup") == std::string::npos;
  }

  [[nodiscard]] inline SamplerDesc WithTextureAnisotropy(
    SamplerDesc desc
  )
  {
    constexpr std::uint32_t kAnisotropic = 0x55U;
    if (gTextureAnisotropy > 1 && TakesTextureAnisotropy(desc.filter, desc.addressU, desc.addressV, desc.texture)) {
      desc.filter = kAnisotropic;
      desc.maxAnisotropy = static_cast<std::uint32_t>(std::min(gTextureAnisotropy, 16));
    }
    return desc;
  }

  /**
   * With the anisotropy and the detail of the pass that is drawn now.
   */
  [[nodiscard]] inline SamplerDesc WithTextureFiltering(
    const SamplerDesc& desc
  )
  {
    SamplerDesc filtered = WithTextureAnisotropy(desc);
    if (gTextureDetail > 0 && TakesTextureAnisotropy(desc.filter, desc.addressU, desc.addressV, desc.texture)) {
      filtered.mipLodBias -= 0.5f * static_cast<float>(std::min(gTextureDetail, kTextureDetails - 1));
    }
    return filtered;
  }
} // namespace scfa::gal::effects
