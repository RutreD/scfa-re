// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace moho
{
  /**
   * The cache's key for a map file: with its size and write time, so a map that is downloaded or saved again under the
   * same name gets its new picture.
   */
  [[nodiscard]] inline std::string UiMapPreviewKey(
    const std::string_view mapPath,
    const std::uint32_t fileSize,
    const std::uint64_t writeTime
  )
  {
    return std::string(mapPath) + '|' + std::to_string(fileSize) + '|' + std::to_string(writeTime);
  }

  /**
   * LRU cache for map preview textures keyed by owning device resources and normalized map path. What it holds costs at
   * most its capacity: the textures' bytes.
   */
  template <typename T>
  class UiMapPreviewCache
  {
  public:
    static constexpr std::size_t kDefaultCapacity = std::size_t{96} << 20U;

    explicit UiMapPreviewCache(
      const std::size_t capacity = kDefaultCapacity
    ) noexcept
      : mCapacity(capacity)
    {}

    [[nodiscard]] std::shared_ptr<T> Find(
      const void* const ownerToken,
      const std::string_view rawPath
    )
    {
      if (ownerToken == nullptr || rawPath.empty() || mCapacity == 0U) {
        return {};
      }
      if (ownerToken != mOwnerToken) {
        Clear();
        mOwnerToken = ownerToken;
        return {};
      }
      const std::string key = NormalizeKey(rawPath);
      const auto it = mIndex.find(key);
      if (it == mIndex.end()) {
        return {};
      }
      mLru.splice(mLru.begin(), mLru, it->second);
      return it->second->value;
    }

    void Put(
      const void* const ownerToken,
      const std::string_view rawPath,
      std::shared_ptr<T> value,
      const std::size_t cost = 1U
    )
    {
      if (ownerToken == nullptr || rawPath.empty() || !value || cost > mCapacity) {
        return;
      }
      if (ownerToken != mOwnerToken) {
        Clear();
        mOwnerToken = ownerToken;
      }
      std::string key = NormalizeKey(rawPath);
      if (const auto it = mIndex.find(key); it != mIndex.end()) {
        mCost -= it->second->cost;
        mLru.erase(it->second);
        mIndex.erase(it);
      }
      while (!mLru.empty() && mCost + cost > mCapacity) {
        mCost -= mLru.back().cost;
        mIndex.erase(mLru.back().key);
        mLru.pop_back();
      }
      mCost += cost;
      mLru.push_front(Entry{std::move(key), std::move(value), cost});
      mIndex.emplace(mLru.front().key, mLru.begin());
    }

    void Clear() noexcept
    {
      mIndex.clear();
      mLru.clear();
      mCost = 0U;
      mOwnerToken = nullptr;
    }

    [[nodiscard]] std::size_t Size() const noexcept
    {
      return mLru.size();
    }

  private:
    struct Entry
    {
      std::string key;
      std::shared_ptr<T> value;
      std::size_t cost;
    };

    using EntryList = std::list<Entry>;

    [[nodiscard]] static std::string NormalizeKey(
      const std::string_view rawPath
    )
    {
      std::string out;
      out.reserve(rawPath.size());
      for (const char ch : rawPath) {
        const unsigned char uc = static_cast<unsigned char>(ch);
        if (uc == '\\') {
          out.push_back('/');
        } else if (uc >= 'A' && uc <= 'Z') {
          out.push_back(static_cast<char>(uc + ('a' - 'A')));
        } else {
          out.push_back(static_cast<char>(uc));
        }
      }
      return out;
    }

    std::size_t mCapacity;
    std::size_t mCost = 0U;
    const void* mOwnerToken = nullptr;
    EntryList mLru;
    std::unordered_map<std::string, typename EntryList::iterator> mIndex;
  };

  /**
   * Releases all cached CUIMapPreview textures (called on device reset and shutdown).
   */
  void UI_ClearMapPreviewCache() noexcept;

  /**
   * Each frame: the sharp map pictures that are ready go on show.
   */
  void UI_TakeMapPictures();
} // namespace moho
