// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see D3dx11Texture.h.

#include "D3dx11Texture.h"

#include <vector>

#include "ImageCodecDirectXTex.h"
#include "scfa/core/utils/Logging.h"

namespace scfa::gal::imaging
{
  namespace
  {
    constexpr auto kD3dxFaulted = static_cast<HRESULT>(EXCEPTION_ACCESS_VIOLATION);

    /**
     * D3DX11's own faults come back as kD3dxFaulted.
     */
    HRESULT GuardedCreateTexture(
      const decltype(&::D3DX11CreateTextureFromMemory) createTexture,
      ID3D11Device* const device,
      const void* const data,
      const std::size_t bytes,
      D3DX11_IMAGE_LOAD_INFO* const loadInfo,
      ID3D11Resource** const outTexture
    )
    {
      __try {
        return createTexture(device, data, bytes, loadInfo, nullptr, outTexture, nullptr);
      } __except (
        GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH
      ) {
        return kD3dxFaulted;
      }
    }

    /**
     * A field of D3DX11_IMAGE_LOAD_INFO, or `otherwise` where the caller leaves it to D3DX11.
     */
    [[nodiscard]] constexpr UINT Asked(
      const UINT field,
      const UINT otherwise
    ) noexcept
    {
      return field == D3DX11_DEFAULT || field == D3DX11_FROM_FILE ? otherwise : field;
    }

    HRESULT CreateWithDirectXTex(
      ID3D11Device* const device,
      const void* const data,
      const std::size_t bytes,
      const D3DX11_IMAGE_LOAD_INFO& loadInfo,
      ID3D11Resource** const outTexture
    )
    {
      DecodeOptions options;
      options.width = Asked(loadInfo.Width, 0U);
      options.height = Asked(loadInfo.Height, 0U);
      options.mipLevels = Asked(loadInfo.MipLevels, 0U);
      options.format = static_cast<DXGI_FORMAT>(Asked(static_cast<UINT>(loadInfo.Format), DXGI_FORMAT_UNKNOWN));
      options.filter = loadInfo.Filter == D3DX11_FILTER_NONE ? ResizeFilter::None : ResizeFilter::Default;
      Image image;
      HRESULT result = DecodeWithDirectXTex(data, bytes, options, image);
      if (FAILED(result)) {
        return result;
      }

      std::vector<D3D11_SUBRESOURCE_DATA> levels;
      levels.reserve(image.subresources.size());
      for (const Image::Subresource& level : image.subresources) {
        levels.push_back({image.bytes.data() + level.offset, level.rowPitch, level.slicePitch});
      }
      const auto usage = static_cast<D3D11_USAGE>(Asked(static_cast<UINT>(loadInfo.Usage), D3D11_USAGE_DEFAULT));
      const UINT bindFlags = Asked(loadInfo.BindFlags, D3D11_BIND_SHADER_RESOURCE);
      const UINT cpuAccess = Asked(loadInfo.CpuAccessFlags, 0U);
      // D3DX11 marks a cube as one whatever the caller asks for.
      const UINT miscFlags = Asked(loadInfo.MiscFlags, 0U) | (image.cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0U);
      if (image.volume) {
        const CD3D11_TEXTURE3D_DESC desc(
          image.format, image.width, image.height, image.depth, image.mipLevels, bindFlags, usage, cpuAccess, miscFlags
        );
        ID3D11Texture3D* volume = nullptr;
        result = device->CreateTexture3D(&desc, levels.data(), &volume);
        *outTexture = volume;
        return result;
      }
      const CD3D11_TEXTURE2D_DESC desc(
        image.format,
        image.width,
        image.height,
        image.arraySize,
        image.mipLevels,
        bindFlags,
        usage,
        cpuAccess,
        1U,
        0U,
        miscFlags
      );
      ID3D11Texture2D* texture = nullptr;
      result = device->CreateTexture2D(&desc, levels.data(), &texture);
      *outTexture = texture;
      return result;
    }
  } // namespace

  HRESULT CreateTextureFromMemory(
    const decltype(&::D3DX11CreateTextureFromMemory) createTexture,
    ID3D11Device* const device,
    const void* const data,
    const std::size_t bytes,
    D3DX11_IMAGE_LOAD_INFO* const loadInfo,
    ID3D11Resource** const outTexture
  )
  {
    const HRESULT result = GuardedCreateTexture(createTexture, device, data, bytes, loadInfo, outTexture);
    if (result != kD3dxFaulted) {
      return result;
    }
    scfa::Logf("imaging: d3dx11_43.dll can't decode a texture of %zu bytes, DirectXTex does", bytes);
    return CreateWithDirectXTex(
      device, data, bytes, loadInfo != nullptr ? *loadInfo : D3DX11_IMAGE_LOAD_INFO{}, outTexture
    );
  }
} // namespace scfa::gal::imaging
