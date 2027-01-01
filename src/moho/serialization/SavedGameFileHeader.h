// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/serialization/SaveGameFileHeader.h"

namespace moho
{
  /**
   * Compatibility aliases:
   * - canonical layout owner: `SSaveGameFileHeader` in `SaveGameFileHeader.h`
   * - this header is retained for legacy include paths/symbol names.
   */
  constexpr std::uint32_t kSavedGameFileMagic = kSaveGameFileHeaderMagic;
  constexpr std::uint32_t kSavedGameFileVersion = kSaveGameFileHeaderVersion;
  constexpr std::size_t kSavedGameFileHeaderSize = kSaveGameFileHeaderSize;
  constexpr std::size_t kSavedGameHeaderTextCapacity = kSaveGameFileHeaderTextCapacity;

  /**
   * Fixed-size savegame file header persisted before serialized archive payload.
   */
  using SavedGameFileHeader = SSaveGameFileHeader;

  static_assert(sizeof(SavedGameFileHeader) == kSavedGameFileHeaderSize, "SavedGameFileHeader size must be 0x2028");
  static_assert(
    offsetof(SavedGameFileHeader, mAppNameUtf16) == 0x28,
    "SavedGameFileHeader::mAppNameUtf16 offset must be 0x28"
  );
  static_assert(
    offsetof(SavedGameFileHeader, mSessionNameUtf16) == 0x828,
    "SavedGameFileHeader::mSessionNameUtf16 offset must be 0x828"
  );
} // namespace moho
