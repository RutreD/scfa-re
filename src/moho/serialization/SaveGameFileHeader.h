// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace moho
{
  constexpr std::uint32_t kSaveGameFileHeaderMagic = 0x484D4752U; // "RGMH"
  constexpr std::uint32_t kSaveGameFileHeaderVersion = 1U;
  constexpr std::size_t kSaveGameFileHeaderSize = 0x2028;
  constexpr std::size_t kSaveGameFileHeaderTextCapacity = 1024;
  constexpr std::size_t kSaveGameFileHeaderTextCopyLimit = 2047;

  /**
   * Fixed 0x2028-byte prelude block stored before serialized saved-game data.
   */
  struct SSaveGameFileHeader
  {
    std::uint32_t mMagic = kSaveGameFileHeaderMagic;
    std::uint32_t mVersion = kSaveGameFileHeaderVersion;
    std::uint32_t mByteSize = kSaveGameFileHeaderSize;
    std::int32_t mPreviewOffsetLow = 0;
    std::int32_t mPreviewOffsetHigh = 0;
    std::uint32_t mPreviewByteSize = 0;
    std::uint32_t mGameIdPart1 = 0;
    std::uint32_t mGameIdPart3 = 0;
    std::uint32_t mGameIdPart4 = 0;
    std::uint32_t mGameIdPart2 = 0;
    /**
     * UTF-16 text: char16_t, Windows' wchar_t, also where wchar_t is 32 bits (plan WPL.6, C4).
     */
    char16_t mAppNameUtf16[kSaveGameFileHeaderTextCapacity]{};
    char16_t mSessionNameUtf16[kSaveGameFileHeaderTextCapacity]{};
    std::uint8_t mReservedTail[0x1000]{};
  };

  static_assert(sizeof(SSaveGameFileHeader) == 0x2028, "SSaveGameFileHeader size must be 0x2028");
  static_assert(
    offsetof(SSaveGameFileHeader, mAppNameUtf16) == 0x28,
    "SSaveGameFileHeader::mAppNameUtf16 offset must be 0x28"
  );
  static_assert(
    offsetof(SSaveGameFileHeader, mSessionNameUtf16) == 0x828,
    "SSaveGameFileHeader::mSessionNameUtf16 offset must be 0x828"
  );
} // namespace moho
