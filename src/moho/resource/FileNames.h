// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace moho::resource_file
{
  /**
   * Added in our engine implementation (https://github.com/Draiget/scfa-re/issues/1000): whether `count` names, each
   * with the zero byte that ends it, lie one after the other from `at` on within the `size` bytes of a file.
   */
  [[nodiscard]] inline bool HoldsNames(
    const char* const bytes,
    const std::size_t size,
    std::size_t at,
    const std::uint32_t count
  ) noexcept
  {
    for (std::uint32_t name = 0; name < count; ++name) {
      const void* const end = at < size ? std::memchr(bytes + at, 0, size - at) : nullptr;
      if (end == nullptr) {
        return false;
      }
      at = static_cast<std::size_t>(static_cast<const char*>(end) - bytes) + 1u;
    }
    return true;
  }
} // namespace moho::resource_file
