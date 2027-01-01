// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <expected>
#include <string>

#include "moho/render/font/MsdfFontCook.h"

namespace moho
{
  /**
   * The largest mod font. The game's biggest font is 367 KB.
   */
  constexpr std::size_t kMsdfMaxFontBytes = 32u * 1024u * 1024u;

  /**
   * What a file from a mod has to be before any parser sees it: a plain TrueType or OpenType file whose every byte
   * belongs to a table on the allowed list, or pads one to four bytes.
   */
  [[nodiscard]] std::expected<void, std::string> MSDF_CheckFontStructure(const void* bytes, std::size_t byteCount);

  /**
   * Whether Lua may load a font from this path: under `/mods/<mod>/fonts/`, a `.ttf` or `.otf`, and nothing that could
   * climb out of the folder.
   */
  [[nodiscard]] std::expected<void, std::string> MSDF_IsAllowedModFontPath(const char* path);

  /**
   * Whether an atlas that passed `MSDF_LoadAtlas`, so one with sound counts and rectangles, can have come from these
   * options: its size and range, codepoints that were asked for, and quads of a sane size.
   */
  [[nodiscard]] std::expected<void, std::string>
  MSDF_CheckCookedAtlas(const SMsdfFontAtlas& atlas, const SMsdfCookOptions& options);

  /**
   * Decode a stored atlas and check it against the options that requested it.
   */
  [[nodiscard]] bool
  MSDF_LoadCookedAtlas(const void* bytes, std::size_t byteCount, const SMsdfCookOptions& options, SMsdfFontAtlas& out);
} // namespace moho
