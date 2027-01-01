// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: ImageCodec's decoder and encoder without
// d3dx11_43.dll (issue #318), on DirectXTex (dependencies/DirectXTex, MIT). See
// ImageCodec.h.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "ImageCodec.h"

namespace scfa::gal::imaging
{
  /**
   * What DecodeWithD3dx returns, from DirectXTex: same formats, sizes and mip counts; built levels differ slightly.
   */
  HRESULT DecodeWithDirectXTex(const void* data, std::size_t bytes, const DecodeOptions& options, Image& outImage);

  /**
   * The file's width and height, as ImageCodec::GetImageSize.
   */
  HRESULT
  GetImageSizeWithDirectXTex(const void* data, std::size_t bytes, std::uint32_t& outWidth, std::uint32_t& outHeight);

  /**
   * The image's first array slice as a file: DDS through ImageCodec::WriteDds, BMP, JPG and PNG through WIC.
   */
  HRESULT EncodeWithDirectXTex(const Image& image, FileFormat format, std::vector<std::uint8_t>& outBytes);

  /**
   * Encodes `rgba` (R8G8B8A8, `width` * 4 bytes per row) in BC1.
   */
  HRESULT EncodeBc123WithDirectXTex(
    DXGI_FORMAT format,
    const std::uint8_t* rgba,
    std::uint32_t width,
    std::uint32_t height,
    void* blocks,
    std::size_t rowPitch
  );
} // namespace scfa::gal::imaging
