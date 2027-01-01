// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <mutex>
#include <memory>
#include "scfa/core/containers/DList.h"
#include "scfa/core/containers/String.h"
#include "moho/math/Vector2.h"

namespace moho
{
  class CD3DRawBatchTexture;
  class CD3DDynamicTextureSheet;
  class DeviceExitListener;
  class ID3DTextureSheet;

  /**
   * links a texture holding a device sheet onto `DeviceExitListener`'s list.
   */
  class CD3DBatchTexture : public scfa::DListItem<CD3DBatchTexture>
  {
    friend class DeviceExitListener;
    friend class CD3DTextureBatcher;

  public:
    using TextureSheetHandle = std::shared_ptr<ID3DTextureSheet>;
    using DynamicTextureSheetHandle = std::shared_ptr<CD3DDynamicTextureSheet>;

    /**
     * Releases the retained texture sheet (the `mTextureSheet` member) and
     * unlinks this texture from the device-exit list (the `DListItem` base).
     */
    virtual ~CD3DBatchTexture();

    /**
     * boost::shared_ptr<moho::ID3DTextureSheet> &,moho::math::Vector2f &,moho::math::Vector2f & Lazily creates one
     * dynamic texture sheet for this batch texture, uploads pixels through `BuildTextureData`.
     */
    TextureSheetHandle& GetTextureSheet(
      TextureSheetHandle& outTextureSheet,
      moho::math::Vector2f& outUvScale,
      moho::math::Vector2f& outUvBorder
    );

    /**
     * Releases retained dynamic texture-sheet ownership.
     */
    void ResetTextureSheet();

    /**
     * Returns the configured border texel count.
     */
    [[nodiscard]] std::uint32_t GetBorder() const;

    /**
     * Returns one cached solid-color batch texture, creating it on first use.
     */
    [[nodiscard]] static std::shared_ptr<CD3DBatchTexture> FromSolidColor(std::uint32_t rgba);

    /**
     * Loads one file-backed batch texture by cache key `(filename,border)`,
     * reusing retained file-texture instances when available.
     */
    [[nodiscard]] static std::shared_ptr<CD3DBatchTexture> FromFile(scfa::StrArg filename, std::uint32_t border);

    /**
     * Wraps caller-provided DXT5 block bytes into one `CD3DRawBatchTexture`
     * instance with zero border.
     */
    [[nodiscard]] static std::shared_ptr<CD3DBatchTexture>
    FromDXT5(std::uint32_t width, std::uint32_t height, const void* dxt5Blocks, std::uint32_t sourcePitchBytes);

    /**
     * Writes one texture payload into a locked dynamic-texture sheet surface.
     */
    virtual void BuildTextureData(void* destination, std::uint32_t destinationPitchBytes) = 0;

    /**
     * unsigned int,unsigned int
     *
     * Returns one alpha sample for the requested texel coordinate.
     */
    [[nodiscard]] virtual std::uint8_t GetAlphaAt(std::uint32_t x, std::uint32_t y) const = 0;

  protected:
    /**
     * unsigned int,unsigned int,unsigned int Initializes intrusive-list links, dimensions, border width, and clears the
     * retained dynamic-texture sheet handle.
     */
    CD3DBatchTexture(std::uint32_t width, std::uint32_t height, std::uint32_t border);

    /**
     * Ensures the process-wide device-exit listener exists and links this texture
     * into its tracked texture ring.
     */
    void AddExitListener();

  public:
    std::uint32_t mWidth;
    std::uint32_t mHeight;
    std::uint32_t mBorder;
    DynamicTextureSheetHandle mTextureSheet;
    /**
     * Added in our engine implementation: 32-bit texels on a sheet of its own (format 2) instead of BC3 in the atlas.
     */
    bool mUncompressed = false;
    /**
     * Added in our engine implementation: texels inside the border on the sheet, when finer than mWidth x mHeight
     * (the layout size); 0 when they are the same.
     */
    std::uint32_t mPixelWidth = 0;
    std::uint32_t mPixelHeight = 0;
    /**
     * Added in our engine implementation: the vector pack picture this texture was drawn from (uiart::FindVecSource),
     * which a bitmap draws on the GPU instead; its index once looked up, for pack generation mVecGeneration.
     */
    std::string mVecSource;
    std::int32_t mVecPicture = -1;
    std::uint32_t mVecGeneration = 0;
    /**
     * Added in our engine implementation: a texture of one colour (FromSolidColor) and that colour (ARGB), so a bitmap
     * can tell without a type check that it draws nothing or hides what lies under it.
     */
    bool mSolid = false;
    std::uint32_t mSolidColor = 0;
  };

  /**
   * Startup thunk that ensures the shared batch-texture cache mutex is
   * materialized before texture-cache startup lanes run.
   */
  void register_sResourceLock();

  extern std::recursive_mutex sResourceLock;

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4):
   * CD3DBatchTexture::FromFile for simulation code (blueprint strategic icons,
   * entity strategic underlays), whose textures are the client's.
   * CD3DBatchTexture.cpp sets it during static initialisation; defined in
   * moho/entity/REntityBlueprint.cpp. Without a client it is null and the simulation
   * holds no texture.
   */
  using BatchTextureFromFileHook = std::shared_ptr<CD3DBatchTexture> (*)(scfa::StrArg filename, std::uint32_t border);
  extern BatchTextureFromFileHook sBatchTextureFromFile;
} // namespace moho
