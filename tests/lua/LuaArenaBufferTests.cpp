// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaArena.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace
{
  /**
   * Linux maps a large buffer itself, in steps of 2 MB. The scripts' collector reads its bits from such buffers, so
   * each one has to come zeroed, from everywhere.
   */
  TEST(
    LuaArenaBuffer,
    ComesZeroedInEverySizeAlsoWhenItIsTakenAgain
  )
  {
    constexpr std::size_t kMegabyte = std::size_t{1} << 20;
    for (const std::size_t bytes : {std::size_t{0}, std::size_t{1}, kMegabyte - 1u, kMegabyte, 5u * kMegabyte + 3u}) {
      for (int round = 0; round < 3; ++round) {
        auto* const buffer = static_cast<unsigned char*>(lua::LargeBufferAllocate(bytes));
        ASSERT_NE(buffer, nullptr);
        EXPECT_TRUE(
          std::all_of(
            buffer,
            buffer + bytes,
            [](const unsigned char byte) {
          return byte == 0u;
        }
          )
        ) << bytes
          << " bytes, round " << round;
        std::memset(buffer, 0xA5, bytes);
        lua::LargeBufferFree(buffer, bytes);
      }
    }
    lua::LargeBufferFree(nullptr, kMegabyte);
  }
} // namespace
