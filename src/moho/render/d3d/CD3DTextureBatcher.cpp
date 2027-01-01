// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "scfa/gal/RenderProfiler.h"
#include <algorithm>
#include <cstring>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/textures/BatchTextureStats.h"
#include "scfa/gal/Device.hpp"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/ui/UiKeptBlocks.h"

namespace moho
{
  bool ren_TextureAtlasCache = true;

  namespace
  {
    using BatchTextureHandle = std::shared_ptr<CD3DBatchTexture>;

    /**
     * The atlas holds a shared handle to each of its textures, so an address here can't have been
     * reused while the entry exists; Reset and the destructor, which free entries, clear the table.
     */
    struct AtlasCacheSlot
    {
      const CD3DTextureBatcher* mOwner;
      const CD3DBatchTexture* mTexture;
      const scfa::Rect2f* mUvRect;
    };

    constexpr std::size_t kAtlasCacheSlots = 1024u;
    AtlasCacheSlot sAtlasCache[kAtlasCacheSlots]{};

    TConVar<bool> gTConVar_ren_TextureAtlasCache(
      "ren_TextureAtlasCache",
      "The texture atlas finds a texture it holds through a table of recent lookups (1, the default), or always "
      "searches its tree (0). Read at each lookup.",
      &ren_TextureAtlasCache
    );

    [[nodiscard]] AtlasCacheSlot& AtlasCacheSlotFor(
      const CD3DBatchTexture* const texture
    ) noexcept
    {
      const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(texture);
      return sAtlasCache[((address >> 4U) ^ (address >> 14U)) & (kAtlasCacheSlots - 1U)];
    }

    constexpr std::int32_t kCompositeWidth = 1024;
    constexpr std::int32_t kCompositeHeight = 1024;
    constexpr std::int32_t kDynamicTextureFormat = 12;
    constexpr std::int32_t kRgbaTextureFormat = 2; // 32-bit texels, as the uncompressed pictures' own sheets

    /**
     * Copies one batch-texture shared handle into destination scratch storage.
     */
    [[nodiscard]] BatchTextureHandle* AssignBatchTextureHandle(
      BatchTextureHandle* const destination,
      const BatchTextureHandle& source
    )
    {
      *destination = source;
      return destination;
    }

    /**
     * Releases one batch-texture shared handle scratch lane.
     */
    void ReleaseBatchTextureHandle(
      BatchTextureHandle* const scratchHandle
    )
    {
      if (scratchHandle != nullptr) {
        scratchHandle->reset();
      }
    }

    /**
     * Returns whether one 32-bit value lane is zero.
     */
    [[nodiscard]] bool IsZero(
      const std::uint32_t* const valueLane
    )
    {
      return valueLane != nullptr && *valueLane == 0u;
    }

  } // namespace

  /**
   * Orders atlas entries by shared-owner control block, then raw pointee.
   */
  bool CD3DTextureBatcher::TextureAtlasEntryLess::operator()(
    const TextureAtlasEntry& lhs,
    const TextureAtlasEntry& rhs
  ) const noexcept
  {
    const bool lhsOwnerFirst = lhs.mTexture.owner_before(rhs.mTexture);
    const bool rhsOwnerFirst = rhs.mTexture.owner_before(lhs.mTexture);
    if (!lhsOwnerFirst && !rhsOwnerFirst) {
      return lhs.mTexture.get() < rhs.mTexture.get();
    }
    return lhsOwnerFirst;
  }

  /**
   * Initializes the 1024x1024 composite atlas, allocates one byte-packed
   * backing store, and creates one dynamic texture sheet.
   */
  CD3DTextureBatcher::CD3DTextureBatcher()
    : CD3DTextureBatcher(kCompositeWidth, kCompositeHeight)
  {}

  CD3DTextureBatcher::CD3DTextureBatcher(
    const std::int32_t width,
    const std::int32_t height
  )
    : CD3DTextureBatcher(width, height, false)
  {}

  CD3DTextureBatcher::CD3DTextureBatcher(
    const std::int32_t width,
    const std::int32_t height,
    const bool rgba
  )
    : mWidth(width)
    , mHeight(height)
    , mRects()
    , mDynTexSheet()
    , mMap()
    , mDirty(0)
    , mPixels()
    , mRgba(rgba)
  {
    // Changed in our engine implementation: a process without a graphics device (the unit tests) gets an atlas with no
    // sheet, as a device that failed to make one does.
    CD3DDevice* const device = scfa::gal::Device::GetInstance() != nullptr ? D3D_GetDevice() : nullptr;
    if (device != nullptr) {
      if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
        (void)resources->NewDynamicTextureSheet(
          mDynTexSheet, width, height, rgba ? kRgbaTextureFormat : kDynamicTextureFormat
        );
      }
    }

    // One byte per texel, rows in blocks of four (GetCompositeTexture): 0x100000 bytes at 1024x1024; four bytes per
    // texel in rows for the 32-bit atlas.
    mPixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * (rgba ? 4u : 1u));
    Reset();
    batch_texture_stats::OnAtlas(static_cast<std::int64_t>(width) * static_cast<std::int64_t>(height));
  }

  /**
   * Releases atlas buffers, tree nodes, and retained dynamic-sheet ownership.
   */
  CD3DTextureBatcher::~CD3DTextureBatcher()
  {
    std::memset(sAtlasCache, 0, sizeof(sAtlasCache));
    mMap.clear();
    batch_texture_stats::OnAtlas(-static_cast<std::int64_t>(mWidth) * static_cast<std::int64_t>(mHeight));
  }

  /**
   * Returns cached UVs for one batch texture or allocates new atlas space,
   * uploads the texture payload, and stores one new UV mapping.
   */
  void CD3DTextureBatcher::RepeatEdgesIntoGutter(
    const int x,
    const int z,
    const int width,
    const int height
  )
  {
    const std::size_t rowBytes = static_cast<std::size_t>(mWidth) * 4u;
    std::uint8_t* const pixels = mPixels.begin();
    for (int row = z; row < z + height; ++row) {
      std::uint8_t* const line = pixels + (rowBytes * static_cast<std::size_t>(row));
      std::memcpy(line + (4 * (x - 1)), line + (4 * x), 4u);
      std::memcpy(line + (4 * (x + width)), line + (4 * (x + width - 1)), 4u);
    }
    const std::size_t spanBytes = (static_cast<std::size_t>(width) + 2u) * 4u;
    std::uint8_t* const first = pixels + (rowBytes * static_cast<std::size_t>(z)) + (4 * (x - 1));
    std::uint8_t* const last = pixels + (rowBytes * static_cast<std::size_t>(z + height - 1)) + (4 * (x - 1));
    std::memcpy(first - rowBytes, first, spanBytes);
    std::memcpy(last + rowBytes, last, spanBytes);
  }

  const scfa::Rect2f* CD3DTextureBatcher::AddTexture(
    const std::shared_ptr<CD3DBatchTexture>& texture
  )
  {
    if (!texture || texture->mUncompressed != mRgba) { // BC3 blocks, or (mRgba) 32-bit pictures only
      return nullptr;
    }

    AtlasCacheSlot& cacheSlot = AtlasCacheSlotFor(texture.get());
    if (ren_TextureAtlasCache && cacheSlot.mTexture == texture.get() && cacheSlot.mOwner == this) {
      return cacheSlot.mUvRect;
    }

    TextureAtlasEntry lookupEntry{};
    (void)AssignBatchTextureHandle(&lookupEntry.mTexture, texture);

    TextureAtlasSet::iterator found = mMap.find(lookupEntry);
    if (found == mMap.end()) {
      scfa::Rect2i allocatedRect{};
      const int border = static_cast<int>(texture->mBorder);
      // a finer picture has more texels than its layout size
      const int texelsX =
        static_cast<int>(mRgba && texture->mPixelWidth != 0u ? texture->mPixelWidth : texture->mWidth);
      const int texelsY =
        static_cast<int>(mRgba && texture->mPixelHeight != 0u ? texture->mPixelHeight : texture->mHeight);
      // 32-bit: one texel of gutter on each side repeats the picture's edge, so filtering never reads a neighbour
      const int gutter = mRgba ? 1 : 0;
      const int requiredWidth = (texelsX + (2 * border) + (2 * gutter) + 3) & ~3;
      const int requiredHeight = (texelsY + (2 * border) + (2 * gutter) + 3) & ~3;

      if (!FindRect(allocatedRect, requiredWidth, requiredHeight)) {
        SCFA_PROFILE_COUNT("atlas.full", 1);
        return nullptr;
      }

      SCFA_PROFILE_COUNT("atlas.inserted", 1);
      AllocateRect(allocatedRect);
      scfa::Rect2i pictureRect = allocatedRect;
      pictureRect.x0 += gutter;
      pictureRect.z0 += gutter;

      TextureAtlasEntry insertedEntry{};
      BatchTextureHandle insertionScratch;
      (void)AssignBatchTextureHandle(&insertionScratch, texture);
      (void)AssignBatchTextureHandle(&insertedEntry.mTexture, insertionScratch);
      insertedEntry.mUvRect.x0 = static_cast<float>(border + allocatedRect.x0) / static_cast<float>(mWidth);
      insertedEntry.mUvRect.z0 = static_cast<float>(border + allocatedRect.z0) / static_cast<float>(mHeight);
      insertedEntry.mUvRect.x1 = static_cast<float>(allocatedRect.x1 - border) / static_cast<float>(mWidth);
      insertedEntry.mUvRect.z1 = static_cast<float>(allocatedRect.z1 - border) / static_cast<float>(mHeight);
      if (mRgba) { // the picture's own texels, not the rounding after them
        insertedEntry.mUvRect.x0 = static_cast<float>(pictureRect.x0 + border) / static_cast<float>(mWidth);
        insertedEntry.mUvRect.z0 = static_cast<float>(pictureRect.z0 + border) / static_cast<float>(mHeight);
        insertedEntry.mUvRect.x1 = static_cast<float>(pictureRect.x0 + border + texelsX) / static_cast<float>(mWidth);
        insertedEntry.mUvRect.z1 = static_cast<float>(pictureRect.z0 + border + texelsY) / static_cast<float>(mHeight);
      }

      found = mMap.insert(insertedEntry).first;
      ReleaseBatchTextureHandle(&insertionScratch);

      // BC3: rows of 4x4 blocks, 16 bytes each; 32-bit: rows of texels, 4 bytes each
      const std::size_t destinationOffset = mRgba
        ? ((static_cast<std::size_t>(mWidth) * static_cast<std::size_t>(pictureRect.z0)) +
           static_cast<std::size_t>(pictureRect.x0)) *
          4u
        : (static_cast<std::size_t>(mWidth) * static_cast<std::size_t>(allocatedRect.z0)) +
          (static_cast<std::size_t>(allocatedRect.x0) * 4u);
      texture->BuildTextureData(mPixels.begin() + destinationOffset, static_cast<std::uint32_t>(4 * mWidth));
      if (mRgba) {
        RepeatEdgesIntoGutter(pictureRect.x0, pictureRect.z0, texelsX + (2 * border), texelsY + (2 * border));
      }
      mDirty = 1;
    }

    cacheSlot = AtlasCacheSlot{this, texture.get(), &found->mUvRect};
    return &found->mUvRect;
  }

  /**
   * Clears atlas mappings/free-rect lanes, restores one full free rectangle,
   * and zeroes the byte buffer.
   */
  void CD3DTextureBatcher::Reset()
  {
    if (!mMap.empty()) {
      SCFA_PROFILE_COUNT("atlas.resets", 1); // an atlas with images starts over; the constructor's reset isn't one
      UI_KeptBlocksStale();                  // kept quads hold places in it
    }
    std::memset(sAtlasCache, 0, sizeof(sAtlasCache));
    mMap.clear();
    mRects.clear();

    const scfa::Rect2i fullRect{0, 0, mWidth, mHeight};
    AddAvailableRect(fullRect);

    if (mPixels.begin() != nullptr) {
      std::memset(mPixels.begin(), 0, static_cast<std::size_t>(mPixels.end() - mPixels.begin()));
    }

    mDirty = 1;
  }

  /**
   * Uploads dirty atlas bytes to the dynamic texture and returns the retained
   * sheet handle as `ID3DTextureSheet`.
   */
  std::shared_ptr<ID3DTextureSheet> CD3DTextureBatcher::GetCompositeTexture()
  {
    const std::uint32_t dirtyLane = static_cast<std::uint32_t>(mDirty);
    if (!IsZero(&dirtyLane)) {
      scfa::gal::CpuProfileScope profileUpload("AtlasUpload"); // the lock and the copy; a failed lock is timed too
      std::uint32_t pitch = 0;
      void* lockedBits = nullptr;

      if (mDynTexSheet && mDynTexSheet->Lock(&pitch, &lockedBits)) {
        SCFA_PROFILE_COUNT(
          "atlas.uploadpixels", static_cast<std::uint64_t>(mWidth) * static_cast<std::uint64_t>(mHeight)
        );
        // Fast path copies the whole width*height-byte blob in one call (single
        // imul of width*height, bytes not pixels); otherwise height/4 blocks of
        // 4*width bytes each, destination strided by pitch. Both paths move
        // exactly width*height bytes.
        if (mRgba) {
          // Added in our engine implementation: 32-bit texels, one row of 4 * width bytes at a time
          const std::size_t rowBytes = static_cast<std::size_t>(mWidth) * 4u;
          for (std::int32_t row = 0; row < mHeight; ++row) {
            std::copy_n(
              mPixels.begin() + (rowBytes * static_cast<std::size_t>(row)),
              rowBytes,
              static_cast<std::uint8_t*>(lockedBits) + (static_cast<std::size_t>(pitch) * static_cast<std::size_t>(row))
            );
          }
        } else if (pitch == static_cast<std::uint32_t>(4 * mWidth)) {
          std::copy_n(
            mPixels.begin(),
            static_cast<std::size_t>(mWidth) * static_cast<std::size_t>(mHeight),
            static_cast<std::uint8_t*>(lockedBits)
          );
        } else {
          const std::uint32_t blockCount = static_cast<std::uint32_t>(mHeight) / 4u;
          const std::size_t blockBytes = static_cast<std::size_t>(mWidth) * 4u;
          for (std::uint32_t block = 0; block < blockCount; ++block) {
            std::copy_n(
              mPixels.begin() + (blockBytes * block),
              blockBytes,
              static_cast<std::uint8_t*>(lockedBits) + (static_cast<std::size_t>(pitch) * block)
            );
          }
        }
        (void)mDynTexSheet->Unlock();
      }

      mDirty = 0;
    }

    std::shared_ptr<ID3DTextureSheet> outTexture = mDynTexSheet;
    return outTexture;
  }

  /**
   * Selects the best-fit free rectangle (top-most, then left-most) that can
   * fit the requested dimensions.
   */
  bool CD3DTextureBatcher::FindRect(
    scfa::Rect2i& outRect,
    const int width,
    const int height
  ) const
  {
    bool found = false;
    for (scfa::Rect2i* it = mRects.begin(); it != mRects.end(); ++it) {
      const scfa::Rect2i& candidate = *it;
      if (width > (candidate.x1 - candidate.x0)) {
        continue;
      }
      if (height > (candidate.z1 - candidate.z0)) {
        continue;
      }

      if (!found || candidate.z0 < outRect.z0 || (candidate.z0 == outRect.z0 && candidate.x0 < outRect.x0)) {
        outRect.x0 = candidate.x0;
        outRect.z0 = candidate.z0;
        outRect.x1 = candidate.x0 + width;
        outRect.z1 = candidate.z0 + height;
        found = true;
      }
    }

    return found;
  }

  /**
   * Removes one allocated rectangle from the free list and re-inserts
   * remaining split fragments.
   */
  void CD3DTextureBatcher::AllocateRect(
    const scfa::Rect2i& allocatedRect
  )
  {
    AvailableRectVector currentRects(mRects);
    mRects.clear();

    for (scfa::Rect2i* it = currentRects.begin(); it != currentRects.end(); ++it) {
      const scfa::Rect2i freeRect = *it;

      const bool noStrictOverlap = allocatedRect.x0 >= freeRect.x1 || freeRect.x0 >= allocatedRect.x1 ||
        allocatedRect.z0 >= freeRect.z1 || freeRect.z0 >= allocatedRect.z1 || allocatedRect.x0 >= allocatedRect.x1 ||
        allocatedRect.z0 >= allocatedRect.z1 || freeRect.x0 >= freeRect.x1 || freeRect.z0 >= freeRect.z1;

      if (noStrictOverlap) {
        AddAvailableRect(freeRect);
        continue;
      }

      if (freeRect.x0 < allocatedRect.x0) {
        AddAvailableRect({freeRect.x0, freeRect.z0, allocatedRect.x0, freeRect.z1});
      }
      if (freeRect.z0 < allocatedRect.z0) {
        AddAvailableRect({freeRect.x0, freeRect.z0, freeRect.x1, allocatedRect.z0});
      }
      if (freeRect.x1 > allocatedRect.x1) {
        AddAvailableRect({allocatedRect.x1, freeRect.z0, freeRect.x1, freeRect.z1});
      }
      if (freeRect.z1 > allocatedRect.z1) {
        AddAvailableRect({freeRect.x0, allocatedRect.z1, freeRect.x1, freeRect.z1});
      }
    }
  }

  /**
   * Inserts one free rectangle while removing dominated fragments and skipping
   * insertion when fully covered by an existing entry.
   */
  void CD3DTextureBatcher::AddAvailableRect(
    const scfa::Rect2i& rect
  )
  {
    scfa::Rect2i* writeIt = mRects.begin();

    for (scfa::Rect2i* readIt = mRects.begin(); readIt != mRects.end(); ++readIt) {
      const scfa::Rect2i& current = *readIt;

      if (current.x0 <= rect.x0) {
        if (current.x1 >= rect.x1 && rect.z0 >= current.z0 && current.z1 >= rect.z1) {
          return;
        }
        if (current.x0 < rect.x0) {
          if (writeIt != readIt) {
            *writeIt = current;
          }
          ++writeIt;
          continue;
        }
      }

      if (rect.x1 < current.x1 || current.z0 < rect.z0 || rect.z1 < current.z1) {
        if (writeIt != readIt) {
          *writeIt = current;
        }
        ++writeIt;
      }
    }

    if (writeIt != mRects.end()) {
      mRects.erase(writeIt, mRects.end());
    }

    mRects.push_back(rect);
  }
} // namespace moho
