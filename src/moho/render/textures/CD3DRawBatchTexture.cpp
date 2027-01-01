// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/textures/CD3DRawBatchTexture.h"

#include <algorithm>

#include "moho/render/textures/DXTCodec.h"
#include "moho/render/textures/SBatchTextureData.h"

namespace
{
  /**
   * The layout size of a picture: its own size inside the border, or the finer picture's layout size.
   */
  std::uint32_t LayoutSize(
    const std::uint32_t pixels,
    const std::uint32_t layout,
    const std::uint32_t border,
    const bool rgba
  )
  {
    return rgba && layout != 0u ? layout : pixels - (2u * border);
  }
} // namespace

namespace moho
{
  CD3DRawBatchTexture::CD3DRawBatchTexture(
    const DataHandle& data,
    const std::uint32_t border
  )
    : CD3DBatchTexture(
        LayoutSize(data->mWidth, data->mLayoutWidth, border, !data->mRgba.empty() || data->mRgbaSource),
        LayoutSize(data->mHeight, data->mLayoutHeight, border, !data->mRgba.empty() || data->mRgbaSource),
        border
      )
    , mData(data)
  {
    mUncompressed = !data->mRgba.empty() || data->mRgbaSource != nullptr;
    if (mUncompressed && data->mLayoutWidth != 0u && data->mLayoutHeight != 0u) {
      mPixelWidth = data->mWidth - (2u * border);
      mPixelHeight = data->mHeight - (2u * border);
    }
  }

  CD3DRawBatchTexture::~CD3DRawBatchTexture()
  {
    mData.reset();
  }

  void CD3DRawBatchTexture::DrawRgba() const
  {
    if (mData && mData->mRgbaSource) {
      SBatchRgbaSource& source = *mData->mRgbaSource;
      std::call_once(source.once, [&] {
        source.draw(mData->mRgba);
      });
    }
  }

  void CD3DRawBatchTexture::BuildTextureData(
    void* const destination,
    const std::uint32_t destinationPitchBytes
  )
  {
    if (destination == nullptr || !mData) {
      return;
    }

    if (mUncompressed) {
      // Added in our engine implementation: 32-bit rows, blue first, as every backend keeps format 2 in memory.
      DrawRgba();
      const std::size_t rowBytes = static_cast<std::size_t>(mData->mWidth) * 4u;
      const std::uint8_t* source = mData->mRgba.begin();
      std::uint8_t* row = static_cast<std::uint8_t*>(destination);
      if (mData->mRgba.size() < rowBytes * mData->mHeight) { // a picture that failed to draw stays clear
        for (std::uint32_t y = 0; y < mData->mHeight; ++y, row += destinationPitchBytes) {
          std::fill_n(row, rowBytes, std::uint8_t{0});
        }
        return;
      }
      for (std::uint32_t y = 0; y < mData->mHeight; ++y) {
        for (std::size_t x = 0; x < rowBytes; x += 4) {
          row[x] = source[x + 2];
          row[x + 1] = source[x + 1];
          row[x + 2] = source[x];
          row[x + 3] = source[x + 3];
        }
        source += rowBytes;
        row += destinationPitchBytes;
      }
      return;
    }

    const std::size_t encodedRowBytes = static_cast<std::size_t>(16u * DXT_BlockCount(mData->mWidth));
    const std::size_t encodedRows = static_cast<std::size_t>(DXT_BlockCount(mData->mHeight));

    const std::uint8_t* sourceRow = mData->mDxt5Blocks.begin();
    std::uint8_t* destinationRow = static_cast<std::uint8_t*>(destination);

    // Raw GPU upload: DXT row blobs into the locked, pitched texture.
    for (std::size_t row = 0; row < encodedRows; ++row) {
      std::copy_n(sourceRow, encodedRowBytes, destinationRow);
      destinationRow += destinationPitchBytes;
      sourceRow += encodedRowBytes;
    }
  }

  std::uint8_t CD3DRawBatchTexture::GetAlphaAt(
    const std::uint32_t x,
    const std::uint32_t y
  ) const
  {
    if (!mData) {
      return 0;
    }

    if (mUncompressed) {
      DrawRgba();
      // a finer picture: the layout point's texel
      const std::uint32_t px = mPixelWidth != 0u && mWidth != 0u ? x * mPixelWidth / mWidth : x;
      const std::uint32_t py = mPixelHeight != 0u && mHeight != 0u ? y * mPixelHeight / mHeight : y;
      const std::size_t texel = (static_cast<std::size_t>(mBorder + py) * mData->mWidth) + mBorder + px;
      return texel * 4u + 3u < mData->mRgba.size() ? mData->mRgba[texel * 4u + 3u] : std::uint8_t{0};
    }

    return DXT_GetTexelAlpha(
      mBorder + y,
      mData->mDxt5Blocks.begin(),
      mBorder + x,
      static_cast<std::uint32_t>(16u * DXT_BlockCount(mData->mWidth))
    );
  }
} // namespace moho
