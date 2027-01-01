// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <type_traits>

#include "scfa/core/streams/MemBufferStream.h"
#include "legacy/containers/Vector.h"

namespace scfa
{
  class RType;
}

namespace moho
{
  template <typename TUnsigned>
  [[nodiscard]] constexpr TUnsigned DXT_BlockCount(
    const TUnsigned texelCount
  )
  {
    static_assert(std::is_unsigned_v<TUnsigned>, "DXT_BlockCount requires an unsigned integer type");
    return (texelCount + static_cast<TUnsigned>(3)) >> static_cast<TUnsigned>(2);
  }

  /**
   * Added in our engine implementation: draws an mRgba picture once, the first time its texels are read.
   */
  struct SBatchRgbaSource
  {
    std::once_flag once;
    std::function<void(fa::vector<std::uint8_t>& rgba)> draw;
  };

  struct SBatchTextureData
  {
    static scfa::RType* sType;

    std::uint32_t mWidth = 0;
    std::uint32_t mHeight = 0;
    fa::vector<std::uint8_t> mDxt5Blocks = {};
    /**
     * Added in our engine implementation: straight RGBA rows, 4 bytes a texel, in place of the BC3 blocks; set only
     * for the pictures the UI draws itself (moho/ui/UiArt.h), whose thin lines block compression smears.
     */
    fa::vector<std::uint8_t> mRgba = {};
    /**
     * Added in our engine implementation: the size the UI lays an mRgba picture out at inside its border, when it is
     * drawn finer than that (sharp at any UI scale); 0 when its own size is its layout size.
     */
    std::uint32_t mLayoutWidth = 0;
    std::uint32_t mLayoutHeight = 0;
    /**
     * Added in our engine implementation: set when mRgba is drawn only once read (CD3DRawBatchTexture::DrawRgba), for
     * a UI picture the GPU usually draws from its vector form instead.
     */
    std::shared_ptr<SBatchRgbaSource> mRgbaSource;
  };

  /**
   * Builds one `SBatchTextureData` payload from DXT block rows, handling both
   * tightly-packed and caller-pitched sources.
   */
  [[nodiscard]] bool BuildBatchTextureDataFromRows(
    SBatchTextureData& outData,
    std::uint32_t width,
    std::uint32_t height,
    const void* sourceBlocks,
    std::uint32_t sourcePitchBytes
  );

  /**
   * Copies one decoded block byte-range from a temporary mem-buffer into
   * `SBatchTextureData` owned storage.
   */
  [[nodiscard]] bool
  CopyBatchTextureDataFromMemBuffer(SBatchTextureData& outData, const scfa::MemBuffer<char>& sourceBuffer);
} // namespace moho
