// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/d3d/CD3DTextureResourceFactory.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <string.h>
#include <typeinfo>

#include "scfa/core/reflection/Reflection.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/resource/ResourceManager.h"
#include "moho/resource/ResourceReflectionHelpers.h"
#include "moho/serialization/PrefetchHandleBase.h"
#include "moho/render/d3d/RD3DTextureResource.h"

namespace moho
{
  namespace
  {
    /**
     * Memory-maps a DDS file; an out-of-line wrapper over `DISK_MemoryMapFile`.
     */
    [[nodiscard]] scfa::MemBuffer<const char> MapFromFile(
      const scfa::StrArg path
    )
    {
      return DISK_MemoryMapFile(path);
    }

    /**
     * The texture file's bytes; both texture loaders inline this.
     */
    [[nodiscard]] scfa::MemBuffer<const char> MapTextureFile(
      const scfa::StrArg path
    )
    {
      scfa::MemBuffer<const char> data;
      data = _stricmp(FILE_Ext(path), "dds") == 0 ? MapFromFile(path) : DISK_MemoryMapFile(path);
      return data;
    }
  } // namespace

  /**
   * Resolves `RD3DTextureResource` type metadata and registers the
   * `"d3d_textures"` prefetch lane.
   */
  void register_PrefetchType_d3d_textures()
  {
    // Changed in our engine implementation: by type_info, resolved at first use (static-init order, see
    // RES_RegisterPrefetchType).
    RES_RegisterPrefetchType("d3d_textures", typeid(RD3DTextureResource));
  }

  std::shared_ptr<RD3DTextureResource> CD3DTextureResourceFactory::LoadImpl(
    const scfa::StrArg path
  )
  {
    if (path != nullptr && path[0] != '\0') {
      const scfa::MemBuffer<const char> data = MapTextureFile(path);
      if (data.mBegin != nullptr) {
        std::shared_ptr<RD3DTextureResource> resource(new RD3DTextureResource(path));
        if (resource->Init(data)) {
          return resource;
        }
      }
    }
    return std::shared_ptr<RD3DTextureResource>();
  }

  std::shared_ptr<scfa::MemBuffer<const char>> CD3DTextureResourceFactory::PreloadImpl(
    const scfa::StrArg path
  )
  {
    if (path != nullptr && path[0] != '\0') {
      const scfa::MemBuffer<const char> data = MapTextureFile(path);
      if (data.mBegin != nullptr) {
        // Added in our engine implementation: a mapped file is read when it is first touched, so the worker touches
        // every page here; else the disk would still make the frame wait that unpacks the texture.
        constexpr std::ptrdiff_t kPage = 4096;
        char touched = 0;
        for (const char* at = data.mBegin; at < data.mEnd; at += std::min(kPage, data.mEnd - at)) {
          touched = static_cast<char>(touched ^ *static_cast<const volatile char*>(at));
        }
        static_cast<void>(touched);
        return std::shared_ptr<scfa::MemBuffer<const char>>(new scfa::MemBuffer<const char>(data));
      }
    }
    return std::shared_ptr<scfa::MemBuffer<const char>>();
  }

  std::shared_ptr<RD3DTextureResource> CD3DTextureResourceFactory::LoadFromImpl(
    const scfa::StrArg path,
    const std::shared_ptr<scfa::MemBuffer<const char>> prefetchData
  )
  {
    std::shared_ptr<RD3DTextureResource> resource(new RD3DTextureResource(path));
    if (!resource->Init(*prefetchData)) {
      return std::shared_ptr<RD3DTextureResource>();
    }
    return resource;
  }
} // namespace moho

moho::CD3DTextureResourceFactory moho::gTextureResourceFactory;

namespace
{
  struct TextureResourceFactoryStartupRegistrations
  {
    TextureResourceFactoryStartupRegistrations()
    {
      moho::register_PrefetchType_d3d_textures();
    }
  };

  [[maybe_unused]] TextureResourceFactoryStartupRegistrations gTextureResourceFactoryStartupRegistrations;
} // namespace
