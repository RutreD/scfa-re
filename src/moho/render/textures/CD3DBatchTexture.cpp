// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/textures/CD3DBatchTexture.h"

#include <bit>
#include <cstdint>
#include <type_traits>

#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/textures/CD3DRawBatchTexture.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/render/textures/DeviceExitListener.h"
#include "moho/render/textures/SBatchTextureData.h"

namespace
{
  template <typename TUnsigned>
  [[nodiscard]] TUnsigned AlignToPowerOfTwo(
    const TUnsigned value
  )
  {
    static_assert(std::is_unsigned_v<TUnsigned>, "AlignToPowerOfTwo requires an unsigned integer type");
    return std::bit_ceil(value == 0 ? static_cast<TUnsigned>(1) : value);
  }
} // namespace

namespace moho
{
  /**
   * Recursive, which takes it again.
   */
  std::recursive_mutex sResourceLock{};

  void register_sResourceLock()
  {
    (void)sResourceLock;
  }

  CD3DBatchTexture::CD3DBatchTexture(
    const std::uint32_t width,
    const std::uint32_t height,
    const std::uint32_t border
  )
    : mWidth(width)
    , mHeight(height)
    , mBorder(border)
    , mTextureSheet()
  {}

  CD3DBatchTexture::~CD3DBatchTexture() = default;

  void CD3DBatchTexture::ResetTextureSheet()
  {
    mTextureSheet.reset();
  }

  std::uint32_t CD3DBatchTexture::GetBorder() const
  {
    return mBorder;
  }

  CD3DBatchTexture::TextureSheetHandle& CD3DBatchTexture::GetTextureSheet(
    TextureSheetHandle& outTextureSheet,
    moho::math::Vector2f& outUvScale,
    moho::math::Vector2f& outUvBorder
  )
  {
    const std::uint32_t pixelWidth = mPixelWidth != 0u ? mPixelWidth : mWidth;
    const std::uint32_t pixelHeight = mPixelHeight != 0u ? mPixelHeight : mHeight;
    const std::uint32_t paddedWidth = pixelWidth + (mBorder * 2u);
    const std::uint32_t paddedHeight = pixelHeight + (mBorder * 2u);
    const std::uint32_t sheetWidth = AlignToPowerOfTwo(paddedWidth);
    const std::uint32_t sheetHeight = AlignToPowerOfTwo(paddedHeight);

    if (!mTextureSheet) {
      if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
        if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
          (void)resources->NewDynamicTextureSheet(
            mTextureSheet, static_cast<int>(sheetWidth), static_cast<int>(sheetHeight), mUncompressed ? 2 : 12
          );
        }
      }

      if (mTextureSheet) {
        D3DLOCKED_RECT lockedRect{};
        if (mTextureSheet->Lock(reinterpret_cast<std::uint32_t*>(&lockedRect.Pitch), &lockedRect.pBits)) {
          BuildTextureData(lockedRect.pBits, static_cast<std::uint32_t>(lockedRect.Pitch));
          (void)mTextureSheet->Unlock();
        }

        AddExitListener();
      }
    }

    const float border = static_cast<float>(mBorder);
    outUvBorder.x = border / static_cast<float>(sheetWidth);
    outUvBorder.y = border / static_cast<float>(sheetHeight);

    outUvScale.x = static_cast<float>(pixelWidth) / static_cast<float>(sheetWidth);
    outUvScale.y = static_cast<float>(pixelHeight) / static_cast<float>(sheetHeight);

    outTextureSheet = mTextureSheet;
    return outTextureSheet;
  }

  void CD3DBatchTexture::AddExitListener()
  {
    if (!sDeviceExitListener) {
      sDeviceExitListener.reset(new DeviceExitListener());
    }

    sDeviceExitListener->mTrackedTextures.push_back(this);
  }

  std::shared_ptr<CD3DBatchTexture> CD3DBatchTexture::FromDXT5(
    const std::uint32_t width,
    const std::uint32_t height,
    const void* const dxt5Blocks,
    const std::uint32_t sourcePitchBytes
  )
  {
    std::shared_ptr<CD3DBatchTexture> outTexture;

    std::shared_ptr<SBatchTextureData> data(new SBatchTextureData());

    if (!BuildBatchTextureDataFromRows(*data, width, height, dxt5Blocks, sourcePitchBytes)) {
      return outTexture;
    }

    std::shared_ptr<CD3DRawBatchTexture> rawTexture(new CD3DRawBatchTexture(data, 0u));
    outTexture = rawTexture;
    return outTexture;
  }
} // namespace moho

namespace
{
  struct BatchTextureResourceLockBootstrap
  {
    BatchTextureResourceLockBootstrap()
    {
      moho::register_sResourceLock();
    }
  };

  BatchTextureResourceLockBootstrap gBatchTextureResourceLockBootstrap;

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): sBatchTextureFromFile
   * (CD3DBatchTexture.h).
   */
  [[maybe_unused]] const bool gBatchTextureFromFileSet =
    (moho::sBatchTextureFromFile = &moho::CD3DBatchTexture::FromFile, true);
} // namespace
