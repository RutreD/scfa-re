// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "moho/render/textures/CD3DBatchTexture.h"

namespace moho
{
  struct SBatchTextureData;

  class CD3DRawBatchTexture : public CD3DBatchTexture
  {
  public:
    using DataHandle = std::shared_ptr<SBatchTextureData>;

    /**
     * boost::shared_ptr<moho::SBatchTextureData>,unsigned int Initializes one raw DXT-backed batch texture from decoded
     * block payload dimensions and stores shared ownership of the source data.
     */
    CD3DRawBatchTexture(const DataHandle& data, std::uint32_t border);

    /**
     * Releases retained source block ownership before base batch-texture
     * teardown.
     */
    ~CD3DRawBatchTexture() override;

    /**
     * Copies DXT block rows into one locked dynamic-texture sheet destination.
     */
    void BuildTextureData(void* destination, std::uint32_t destinationPitchBytes) override;

    /**
     * unsigned int,unsigned int
     *
     * Decodes one alpha texel from the retained DXT block payload.
     */
    [[nodiscard]] std::uint8_t GetAlphaAt(std::uint32_t x, std::uint32_t y) const override;

    /**
     * Added in our engine implementation: draws a deferred picture's texels the first time they are read.
     */
    void DrawRgba() const;

  public:
    DataHandle mData;
  };
} // namespace moho
