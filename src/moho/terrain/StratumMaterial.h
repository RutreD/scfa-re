// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "legacy/containers/String.h"
#include "moho/math/Vector2.h"

namespace moho
{
  class ID3DTextureSheet;
  class IWldTerrainRes;
  class RD3DTextureResource;

  /**
   * Per-layer terrain texture state.
   */
  struct CStratumMaterial
  {
    CStratumMaterial() = default;

    fa::string mPath{};
    float mScaleX{1.0f};
    float mScaleY{1.0f};
    float v3{0.0f};
    float v4{1.0f};
    std::shared_ptr<RD3DTextureResource> mTextureSheet{};
    float mSize{1.0f};

    /**
     * Releases one retained texture-sheet handle and destroys the owned path
     * string buffer if heap-backed.
     */
    ~CStratumMaterial();

    /**
     * Copies one texture-layer descriptor, retaining the source texture-sheet
     * control block and deep-copying the path string.
     */
    CStratumMaterial(const CStratumMaterial& source);

    /**
     * Loads the texture sheet for one layer when needed, then scales the layer
     * against the provided `(width,height)` bounds.
     */
    static void SetSize(const moho::math::Vector2f& maxSize, CStratumMaterial& material);
  };

  /**
   * Terrain stratum material set used by CWldTerrainRes.
   */
  class StratumMaterial
  {
  public:
    /**
     * Initializes the default terrain shader name, weak mask handles, and all
     * twenty layer descriptors to their default sizes/paths.
     */
    StratumMaterial();

    /**
     * Copies the terrain shader name, mask handles, and all twenty layer
     * descriptors while retaining the shared texture control blocks.
     */
    StratumMaterial(const StratumMaterial& source);

    /**
     * Releases all twenty layer descriptors, drops the two shared mask handles,
     * and clears the shader name buffer.
     */
    ~StratumMaterial();

    /**
     * Applies world-map dimensions to every configured terrain stratum layer.
     */
    void SetSizeTo(IWldTerrainRes* terrainRes);

  public:
    std::uint8_t byte0{0};
    std::uint8_t byte1{0};
    fa::string mShaderName{};
    /**
     * The stratum-mask textures' own dimensions, half the chart size:
     * `CWldTerrainRes::Reset` halves each axis and stores them here right
     * before creating the two masks below at that size.
     */
    std::uint32_t mStratumMaskWidth{0};
    std::uint32_t mStratumMaskHeight{0};
    /**
     * Map load stores the `_utilitya/b_mask.dds` texture resources here; `CWldTerrainRes::Reset` stores dynamic
     * sheets. Both are `ID3DTextureSheet`s, which is all the shader binding needs.
     */
    std::shared_ptr<ID3DTextureSheet> mStratumMask0{};
    std::shared_ptr<ID3DTextureSheet> mStratumMask1{};
    CStratumMaterial mLowerAlbedoTexture{};
    CStratumMaterial mStratum0AlbedoTexture{};
    CStratumMaterial mStratum1AlbedoTexture{};
    CStratumMaterial mStratum2AlbedoTexture{};
    CStratumMaterial mStratum3AlbedoTexture{};
    CStratumMaterial mStratum4AlbedoTexture{};
    CStratumMaterial mStratum5AlbedoTexture{};
    CStratumMaterial mStratum6AlbedoTexture{};
    CStratumMaterial mStratum7AlbedoTexture{};
    CStratumMaterial mUpperAlbedoTexture{};
    CStratumMaterial mLowerNormalTexture{};
    CStratumMaterial mStratum0NormalTexture{};
    CStratumMaterial mStratum1NormalTexture{};
    CStratumMaterial mStratum2NormalTexture{};
    CStratumMaterial mStratum3NormalTexture{};
    CStratumMaterial mStratum4NormalTexture{};
    CStratumMaterial mStratum5NormalTexture{};
    CStratumMaterial mStratum6NormalTexture{};
    CStratumMaterial mStratum7NormalTexture{};
    CStratumMaterial mUpperNormalTexture{};
  };
} // namespace moho
