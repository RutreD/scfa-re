// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/textures/CD3DSolidBatchTexture.h"

#include <map>

#include <memory>

namespace moho
{
  namespace
  {
    using SolidTextureHandle = std::shared_ptr<CD3DSolidBatchTexture>;
    using SolidTextureWeakHandle = std::weak_ptr<CD3DSolidBatchTexture>;
    using SolidTextureMap = std::map<std::uint32_t, SolidTextureWeakHandle>;

    constexpr std::uint32_t kSolidTextureWidth = 2u;
    constexpr std::uint32_t kSolidTextureHeight = 2u;
    constexpr std::uint32_t kSolidTextureBorder = 1u;

    SolidTextureMap sSolidTextureMap;

    /**
     * Returns the global solid-texture cache map.
     */
    [[nodiscard]] SolidTextureMap& GetSolidTextureMap()
    {
      return sSolidTextureMap;
    }

    /**
     * Initializes solid-texture map storage/sentinel state.
     */
    [[nodiscard]] SolidTextureMap& InitializeSolidTextureMapStorage()
    {
      return GetSolidTextureMap();
    }

    /**
     * Returns the map sentinel/end iterator lane.
     */
    template <class Map>
    [[nodiscard]] typename Map::iterator GetMapEnd(
      Map& map
    )
    {
      return map.end();
    }

    [[nodiscard]] SolidTextureMap::iterator SolidTextureMapEnd()
    {
      return GetMapEnd(GetSolidTextureMap());
    }

    /**
     * Returns the first map entry whose key is not less than `color`.
     */
    template <class Map>
    [[nodiscard]] typename Map::iterator GetMapLowerBound(
      Map& map,
      const typename Map::key_type& key
    )
    {
      return map.lower_bound(key);
    }

    /**
     * Returns an iterator/cursor result unchanged.
     */
    template <class Iterator>
    [[nodiscard]] Iterator CopyIteratorResult(
      Iterator iterator
    )
    {
      return iterator;
    }

    /**
     * Advances one solid-texture iterator to the next in-order entry. End
     * iterators stay at end.
     */
    template <class Map>
    void AdvanceMapIterator(
      Map& map,
      typename Map::iterator& iterator
    )
    {
      if (iterator != map.end()) {
        ++iterator;
      }
    }

    /**
     * Moves one solid-texture iterator to the previous in-order entry.
     * `end()` maps to the rightmost entry and `begin()` wraps to `end()`.
     */
    template <class Map>
    void RetreatMapIterator(
      Map& map,
      typename Map::iterator& iterator
    )
    {
      if (map.empty()) {
        iterator = map.end();
        return;
      }

      if (iterator == map.end()) {
        iterator = map.end();
        --iterator;
        return;
      }

      if (iterator == map.begin()) {
        iterator = map.end();
        return;
      }

      --iterator;
    }

    /**
     * Returns the rightmost (maximum-key) solid-texture cache entry.
     */
    template <class Map>
    [[nodiscard]] typename Map::iterator GetMapRightmost(
      Map& map
    )
    {
      if (map.empty()) {
        return map.end();
      }

      typename Map::iterator it = map.end();
      --it;
      return it;
    }

    /**
     * Returns the leftmost (minimum-key) solid-texture cache entry.
     */
    template <class Map>
    [[nodiscard]] typename Map::iterator GetMapLeftmost(
      Map& map
    )
    {
      if (map.empty()) {
        return map.end();
      }
      return map.begin();
    }

    /**
     * Copies one `(iterator,inserted)` result lane used by map insert/find
     * helpers.
     */
    template <class Iterator>
    struct InsertCursorResult
    {
      Iterator iterator;
      bool inserted = false;
    };

    template <class Iterator>
    [[nodiscard]] InsertCursorResult<Iterator>& CopyInsertCursorResult(
      InsertCursorResult<Iterator>& destination,
      const InsertCursorResult<Iterator>& source
    )
    {
      destination = source;
      return destination;
    }

    [[nodiscard]] SolidTextureMap::iterator FindSolidTextureEntry(
      const std::uint32_t color
    )
    {
      SolidTextureMap& solidTextureMap = GetSolidTextureMap();
      SolidTextureMap::iterator it = GetMapLowerBound(solidTextureMap, color);
      const SolidTextureMap::iterator end = SolidTextureMapEnd();
      if (it == end || color < it->first) {
        return end;
      }
      return CopyIteratorResult(it);
    }

    /**
     * Locks one weak cached solid-texture handle into a shared handle only when
     * the control block still has live owners.
     */
    [[nodiscard]] std::shared_ptr<CD3DBatchTexture> LockSolidTextureWeakHandle(
      const SolidTextureWeakHandle& weakTexture
    )
    {
      const SolidTextureHandle lockedTexture = weakTexture.lock();
      std::shared_ptr<CD3DBatchTexture> outTexture = lockedTexture;
      return outTexture;
    }

    /**
     * Builds one owning shared handle from a raw solid-texture pointer.
     */
    [[nodiscard]] SolidTextureHandle BuildSolidTextureSharedHandle(
      CD3DSolidBatchTexture* const rawTexture
    )
    {
      return SolidTextureHandle(rawTexture);
    }

  } // namespace

  void register_sSolidTextureMap()
  {
    (void)InitializeSolidTextureMapStorage();
  }

  /**
   * std::uint32_t rgba
   *
   * Initializes one 2x2 border-1 batch texture that stores one solid RGBA color.
   */
  CD3DSolidBatchTexture::CD3DSolidBatchTexture(
    const std::uint32_t rgba
  )
    : CD3DBatchTexture(kSolidTextureWidth, kSolidTextureHeight, kSolidTextureBorder)
    , mColor(rgba)
  {
    mSolid = true;
    mSolidColor = rgba;
  }

  /**
   * Removes this solid-color texture from the global color cache and then
   * releases base batch-texture ownership/list links.
   */
  CD3DSolidBatchTexture::~CD3DSolidBatchTexture()
  {
    std::lock_guard<std::recursive_mutex> scopedLock(sResourceLock);

    SolidTextureMap& solidTextureMap = GetSolidTextureMap();
    const SolidTextureMap::iterator it = FindSolidTextureEntry(mColor);
    // Added in our engine implementation: a new texture of the color can be in the entry by now, and it stays.
    if (it != SolidTextureMapEnd() && it->second.expired()) {
      solidTextureMap.erase(it);
    }
  }

  /**
   * Writes one constant-color DXT-compatible 4x4 block into destination memory.
   */
  void CD3DSolidBatchTexture::BuildTextureData(
    void* const destination,
    const std::uint32_t pitch
  )
  {
    (void)pitch;
    if (destination == nullptr) {
      return;
    }

    std::uint16_t* const words = static_cast<std::uint16_t*>(destination);

    const std::uint8_t alpha = static_cast<std::uint8_t>((mColor >> 24u) & 0xFFu);
    const std::uint16_t alphaEndpoints = static_cast<std::uint16_t>(alpha | (static_cast<std::uint16_t>(alpha) << 8u));

    const std::uint8_t blue = static_cast<std::uint8_t>(mColor & 0xFFu);
    const std::uint8_t green = static_cast<std::uint8_t>((mColor >> 8u) & 0xFFu);
    const std::uint8_t red = static_cast<std::uint8_t>((mColor >> 16u) & 0xFFu);

    const std::uint16_t rgb565 = static_cast<std::uint16_t>(
      ((static_cast<std::uint16_t>(red) & 0xF8u) << 8u) | ((static_cast<std::uint16_t>(green) & 0xFCu) << 3u) |
      ((static_cast<std::uint16_t>(blue) >> 3u) & 0x1Fu)
    );

    words[0] = alphaEndpoints;
    words[1] = 0u;
    words[2] = 0u;
    words[3] = 0u;
    words[4] = rgb565;
    words[5] = rgb565;
    words[6] = 0u;
    words[7] = 0u;
  }

  /**
   * std::uint32_t,std::uint32_t
   *
   * Returns the alpha byte from this solid RGBA color.
   */
  std::uint8_t CD3DSolidBatchTexture::GetAlphaAt(
    const std::uint32_t x,
    const std::uint32_t y
  ) const
  {
    (void)x;
    (void)y;
    return static_cast<std::uint8_t>((mColor >> 24u) & 0xFFu);
  }

  /**
   * Returns one cached shared batch-texture handle for a solid RGBA color,
   * creating/inserting a `CD3DSolidBatchTexture` instance on cache miss.
   */
  std::shared_ptr<CD3DBatchTexture> CD3DBatchTexture::FromSolidColor(
    const std::uint32_t rgba
  )
  {
    std::lock_guard<std::recursive_mutex> scopedLock(sResourceLock);
    (void)InitializeSolidTextureMapStorage();

    SolidTextureMap& solidTextureMap = GetSolidTextureMap();
    std::shared_ptr<CD3DBatchTexture> outTexture;
    SolidTextureMap::iterator it = FindSolidTextureEntry(rgba);
    if (it != SolidTextureMapEnd()) {
      outTexture = LockSolidTextureWeakHandle(it->second);
    }

    if (!outTexture) {
      const SolidTextureHandle createdTexture = BuildSolidTextureSharedHandle(new CD3DSolidBatchTexture(rgba));

      solidTextureMap[rgba] = createdTexture;
      outTexture = createdTexture;
    }

    return outTexture;
  }
} // namespace moho

namespace
{
  struct SolidBatchTextureCacheBootstrap
  {
    SolidBatchTextureCacheBootstrap()
    {
      moho::register_sSolidTextureMap();
    }
  };

  SolidBatchTextureCacheBootstrap gSolidBatchTextureCacheBootstrap;
} // namespace
