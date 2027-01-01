// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/Vector.h"

namespace moho
{
  class CD3DBatchTexture;
  class CD3DDynamicTextureSheet;
  class ID3DTextureSheet;

  /**
   * Added in our engine implementation: `ren_TextureAtlasCache`. CD3DTextureBatcher::AddTexture runs
   * for each glyph and strategic icon, and its tree search with a shared handle copy was 2 % of an
   * uncapped frame. With this on it first looks at a small table of the last entries found, by
   * texture address.
   */
  extern bool ren_TextureAtlasCache;

  /**
   * Packs multiple `CD3DBatchTexture` payloads into one dynamic texture sheet
   * and returns cached UV rectangles keyed by source texture handle.
   */
  class CD3DTextureBatcher final
  {
  public:
    struct TextureAtlasEntry
    {
      std::shared_ptr<CD3DBatchTexture> mTexture;
      scfa::Rect2f mUvRect;
    };

    struct TextureAtlasEntryLess
    {
      /**
       * Orders atlas entries by shared-owner control block, then raw pointee.
       */
      [[nodiscard]] bool operator()(const TextureAtlasEntry& lhs, const TextureAtlasEntry& rhs) const noexcept;
    };

    using AvailableRectVector = fa::vector<scfa::Rect2i>;
    using DynamicTextureSheetHandle = std::shared_ptr<CD3DDynamicTextureSheet>;
    using TextureAtlasSet = fa::set<TextureAtlasEntry, TextureAtlasEntryLess>;
    using PixelByteVector = fa::vector<std::uint8_t>;

    /**
     * Initializes the 1024x1024 composite atlas, allocates one byte-packed
     * backing store, and creates one dynamic texture sheet.
     */
    CD3DTextureBatcher();

    /**
     * Added in our engine implementation: the same atlas at another size (a multiple of 4 in both directions). The
     * terrain splat atlas uses 2048x2048 (`ren_SplatAtlasFix`, CWldSplat.h).
     */
    CD3DTextureBatcher(std::int32_t width, std::int32_t height);

    /**
     * Added in our engine implementation: with `rgba`, an atlas of 32-bit texels (format 2) for the uncompressed
     * pictures (the interface's SVG art), which the BC3 atlas can't hold (`ren_UiRgbaAtlas`, CD3DPrimBatcher.cpp).
     */
    CD3DTextureBatcher(std::int32_t width, std::int32_t height, bool rgba);

    /**
     * Releases atlas buffers, tree nodes, and retained dynamic-sheet ownership.
     */
    ~CD3DTextureBatcher();

    /**
     * Returns cached UVs for one batch texture or allocates new atlas space,
     * uploads the texture payload, and stores one new UV mapping.
     */
    [[nodiscard]] const scfa::Rect2f* AddTexture(const std::shared_ptr<CD3DBatchTexture>& texture);

    /**
     * Clears atlas mappings/free-rect lanes, restores one full free rectangle,
     * and zeroes the byte buffer.
     */
    void Reset();

    /**
     * Uploads dirty atlas bytes to the dynamic texture and returns the retained
     * sheet handle as `ID3DTextureSheet`.
     */
    [[nodiscard]] std::shared_ptr<ID3DTextureSheet> GetCompositeTexture();

  private:
    /**
     * Selects the best-fit free rectangle (top-most, then left-most) that can
     * fit the requested dimensions.
     */
    [[nodiscard]] bool FindRect(scfa::Rect2i& outRect, int width, int height) const;

    /**
     * Removes one allocated rectangle from the free list and re-inserts
     * remaining split fragments.
     */
    void AllocateRect(const scfa::Rect2i& allocatedRect);

    /**
     * Inserts one free rectangle while removing dominated fragments and skipping
     * insertion when fully covered by an existing entry.
     */
    void AddAvailableRect(const scfa::Rect2i& rect);

  public:
    std::int32_t mWidth;
    std::int32_t mHeight;
    AvailableRectVector mRects;
    DynamicTextureSheetHandle mDynTexSheet;
    /**
     * Added in our engine implementation: copies a 32-bit picture's edge texels one texel outward.
     */
    void RepeatEdgesIntoGutter(int x, int z, int width, int height);

    TextureAtlasSet mMap;
    std::uint8_t mDirty;
    PixelByteVector mPixels;
    bool mRgba = false; // Added in our engine implementation: 32-bit texels, uncompressed pictures only
  };
} // namespace moho
