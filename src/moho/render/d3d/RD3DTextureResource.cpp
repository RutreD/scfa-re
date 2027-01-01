// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/d3d/RD3DTextureResource.h"

#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/DeviceD3D9.hpp"
#include "scfa/gal/backends/d3d9/TextureD3D9.hpp"
#endif
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/d3d/CD3DDevice.h"

namespace moho
{
  scfa::RType* RD3DTextureResource::sType = nullptr;

  namespace
  {
    constexpr std::uint32_t kTextureSourceArchive = 1u;
    constexpr std::uint32_t kTextureUsageStatic = 1u;
    constexpr const char* kUnreachableExpr = "Entered the supposedly unreachable.";
    constexpr const char* kTextureSourcePath = __FILE__;
  } // namespace

  /**
   * Initializes intrusive resource links and seeds texture context from location.
   */
  RD3DTextureResource::RD3DTextureResource(
    const char* const location
  )
    : mResources()
    , mContext(location != nullptr ? location : "", 0U, 0U, 0U)
    , mBaseTex()
  {}

  /**
   * Initializes one archive-backed texture context from in-memory bytes.
   */
  RD3DTextureResource::RD3DTextureResource(
    const char* const location,
    void* const data,
    const std::size_t size
  )
    : mResources()
    , mContext()
    , mBaseTex()
  {
    mContext.source_ = kTextureSourceArchive;
    mContext.location_.assign_owned(location != nullptr ? location : "");
    mContext.SetDataBuffer(scfa::CopyMemBuffer(data, size));
  }

  /**
   * Releases retained base texture ownership, destroys context state, and unlinks
   * this resource from intrusive tracking list.
   */
  RD3DTextureResource::~RD3DTextureResource()
  {
    mBaseTex.reset();
  }

  /**
   * Copies caller-provided texture-bytes payload into retained context data lane.
   */
  bool RD3DTextureResource::Init(
    scfa::MemBuffer<const char> data
  )
  {
    mContext.SetDataBuffer(data);
    return true;
  }

  void RD3DTextureResource::ReloadTexture()
  {
    const scfa::MemBuffer<const char> textureBytes = DISK_MemoryMapFile(mContext.location_.c_str());
    if (textureBytes.mBegin == nullptr) {
      return;
    }

    mBaseTex.reset();
    Init(textureBytes);
    LoadTexture();
  }

  scfa::MemBuffer<const char> RD3DTextureResource::FileBytes() const
  {
    return mContext.dataBuffer_.mBegin != nullptr ? mContext.dataBuffer_
                                                  : DISK_MemoryMapFile(mContext.location_.c_str());
  }

  /**
   * Builds retained base texture from context data on first use and clears source bytes.
   */
  bool RD3DTextureResource::LoadTexture()
  {
    if (mBaseTex.get() != nullptr) {
      return true;
    }

    if (mContext.dataBuffer_.mBegin == nullptr) {
      return false;
    }

    mContext.format_ = 0;
    mContext.usage_ = kTextureUsageStatic;
    mContext.source_ = kTextureSourceArchive;

    CD3DDevice* const device = D3D_GetDevice();
    if (device == nullptr) {
      scfa::Warnf("Could not load texture: %s", mContext.location_.c_str());
      return false;
    }

    if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
      mContext.reserved0x44_ = static_cast<std::uint32_t>(resources->GetSkipMipLevels());
    }

    if (device->GetGalDevice() == nullptr) {
      scfa::Warnf("Could not load texture: %s", mContext.location_.c_str());
      return false;
    }

    try {
      mBaseTex = scfa::gal::Texture::Create(mContext);
      mContext.ClearDataBuffer();
      return mBaseTex.get() != nullptr;
    } catch (...) {
      scfa::Warnf("Could not load texture: %s", mContext.location_.c_str());
      return false;
    }
  }

  /**
   * Loads base texture on demand and returns current width/height as float vector.
   */
  moho::math::Vector3f* RD3DTextureResource::GetDimensions(
    moho::math::Vector3f* const outDimensions
  )
  {
    if (outDimensions == nullptr) {
      return nullptr;
    }

    if (!LoadTexture() || mBaseTex.get() == nullptr) {
      outDimensions->x = 0.0f;
      outDimensions->y = 0.0f;
      outDimensions->z = 0.0f;
      return outDimensions;
    }

    const scfa::gal::TextureContext* const context = mBaseTex->GetContext();
    outDimensions->x = static_cast<float>(context->width_);
    outDimensions->y = static_cast<float>(context->height_);
    outDimensions->z = 0.0f;
    return outDimensions;
  }

  /**
   * Loads base texture on demand and returns original integer width/height.
   */
  moho::math::Vector2i* RD3DTextureResource::GetOriginalDimensions(
    moho::math::Vector2i* const outDimensions
  )
  {
    if (outDimensions == nullptr) {
      return nullptr;
    }

    if (!LoadTexture() || mBaseTex.get() == nullptr) {
      outDimensions->x = 0;
      outDimensions->y = 0;
      return outDimensions;
    }

    const scfa::gal::TextureContext* const context = mBaseTex->GetContext();
    outDimensions->x = static_cast<int>(context->width_);
    outDimensions->y = static_cast<int>(context->height_);
    return outDimensions;
  }

  /**
   * Loads base texture on demand and returns retained byte-size metadata.
   */
  int RD3DTextureResource::GetTextureSizeInBytes()
  {
    if (!LoadTexture() || mBaseTex.get() == nullptr) {
      return 0;
    }

    return static_cast<int>(mBaseTex->GetContext()->reserved0x50_);
  }

  /**
   * boost::shared_ptr<scfa::gal::TextureD3D9> &
   *
   * Loads base texture on demand and copies retained texture ownership.
   */
  RD3DTextureResource::TextureHandle& RD3DTextureResource::GetTexture(
    TextureHandle& outTexture
  )
  {
    LoadTexture();
    outTexture = mBaseTex;
    return outTexture;
  }

  /**
   * Preserves unreachable lock lane after forcing lazy texture load.
   */
  bool RD3DTextureResource::Lock(
    std::uint32_t* const,
    void** const
  )
  {
    LoadTexture();
    scfa::HandleAssertFailure(kUnreachableExpr, 189, kTextureSourcePath);
    return false;
  }

  /**
   * Preserves unreachable rect-lock lane after forcing lazy texture load.
   */
  bool RD3DTextureResource::LockRect(
    const RECT* const,
    std::uint32_t* const,
    void** const
  )
  {
    LoadTexture();
    scfa::HandleAssertFailure(kUnreachableExpr, 195, kTextureSourcePath);
    return false;
  }

  /**
   * Preserves unreachable unlock lane after forcing lazy texture load.
   */
  bool RD3DTextureResource::Unlock()
  {
    LoadTexture();
    scfa::HandleAssertFailure(kUnreachableExpr, 202, kTextureSourcePath);
    return false;
  }

  /**
   * Preserves unreachable archive-load lane after forcing lazy texture load.
   */
  bool RD3DTextureResource::ReadFromArchive(
    scfa::BinaryReader* const
  )
  {
    LoadTexture();
    scfa::HandleAssertFailure(kUnreachableExpr, 208, kTextureSourcePath);
    return false;
  }

  /**
   * Preserves unreachable archive-save lane after forcing lazy texture load.
   */
  bool RD3DTextureResource::SaveToArchive(
    scfa::Stream* const,
    const bool
  )
  {
    LoadTexture();
    scfa::HandleAssertFailure(kUnreachableExpr, 214, kTextureSourcePath);
    return false;
  }
} // namespace moho
