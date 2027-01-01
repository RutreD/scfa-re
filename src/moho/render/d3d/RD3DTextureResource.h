// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/gal/TextureContext.h"
#include "moho/containers/TDatList.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"

namespace moho
{
  class RD3DTextureResource : public ID3DTextureSheet
  {
  public:
    using TextureHandle = ID3DTextureSheet::TextureHandle;
    static scfa::RType* sType;

    /**
     * Initializes intrusive resource links and seeds texture context from location.
     */
    explicit RD3DTextureResource(const char* location);

    /**
     * Initializes one archive-backed texture context from in-memory bytes.
     */
    RD3DTextureResource(const char* location, void* data, std::size_t size);

    /**
     * Releases retained base texture ownership, destroys context state, and unlinks
     * this resource from intrusive tracking list.
     */
    ~RD3DTextureResource() override;

    /**
     * Copies caller-provided texture-bytes payload into retained context data lane.
     */
    bool Init(scfa::MemBuffer<const char> data);

    /**
     * Re-maps texture source bytes from disk and rebuilds base texture data.
     */
    void ReloadTexture();

    /**
     * Loads base texture on demand and returns current width/height as float vector.
     */
    moho::math::Vector3f* GetDimensions(moho::math::Vector3f* outDimensions) override;

    /**
     * Loads base texture on demand and returns original integer width/height.
     */
    moho::math::Vector2i* GetOriginalDimensions(moho::math::Vector2i* outDimensions) override;

    /**
     * Loads base texture on demand and returns retained byte-size metadata.
     */
    int GetTextureSizeInBytes() override;

    /**
     * boost::shared_ptr<scfa::gal::TextureD3D9> &
     *
     * Loads base texture on demand and copies retained texture ownership.
     */
    TextureHandle& GetTexture(TextureHandle& outTexture) override;

    /**
     * Preserves unreachable lock lane after forcing lazy texture load.
     */
    bool Lock(std::uint32_t* outPitch, void** outBits) override;

    /**
     * Preserves unreachable rect-lock lane after forcing lazy texture load.
     */
    bool LockRect(const RECT* rect, std::uint32_t* outPitch, void** outBits) override;

    /**
     * Preserves unreachable unlock lane after forcing lazy texture load.
     */
    bool Unlock() override;

    /**
     * Preserves unreachable archive-load lane after forcing lazy texture load.
     */
    bool ReadFromArchive(scfa::BinaryReader* reader) override;

    /**
     * Preserves unreachable archive-save lane after forcing lazy texture load.
     */
    bool SaveToArchive(scfa::Stream* stream, bool writeSizeHeader) override;

    /**
     * Added in our engine implementation: whether the texture is made; until then it is the file's bytes.
     */
    [[nodiscard]] bool IsOnCard() const noexcept
    {
      return mBaseTex != nullptr;
    }

    /**
     * Added in our engine implementation: the texture's file, from memory while it is there, else from the disk.
     */
    [[nodiscard]] scfa::MemBuffer<const char> FileBytes() const;

  private:
    /**
     * Builds retained base texture from context data on first use and clears source bytes.
     */
    bool LoadTexture();

  public:
    TDatListItem<RD3DTextureResource, void> mResources;
    scfa::gal::TextureContext mContext;
    TextureHandle mBaseTex;
  };
} // namespace moho
