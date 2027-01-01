// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Where the bytes of a store lie from one run to the next. The store knows their format, and this only the place.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace architecture_guard
{
  /**
   * Bytes that begin where a number of eight bytes may lie, so that the numbers in them are read in place.
   */
  class AlignedBytes
  {
  public:
    explicit AlignedBytes(
      const std::size_t size = 0
    )
      : words_((size + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t))
      , size_(size)
    {}

    std::span<std::uint8_t> All()
    {
      return {reinterpret_cast<std::uint8_t*>(words_.data()), size_};
    }

  private:
    std::vector<std::uint64_t> words_;
    std::size_t size_;
  };

  class StoredBytes
  {
  public:
    virtual ~StoredBytes() = default;
    /**
     * All of them. None when nothing lies there, when they are more than `most`, or when they cannot be read whole.
     */
    virtual AlignedBytes Read(std::size_t most) = 0;
    /**
     * Puts `bytes` in place of those that lie there, all at once: whoever reads meanwhile gets the old or the new.
     */
    virtual void Write(std::span<const std::uint8_t> bytes) = 0;
  };
} // namespace architecture_guard
