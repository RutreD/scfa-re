// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "moho/render/font/MsdfFontCook.h"

namespace moho
{
  /**
   * Which font files the engine has, and their MSDF atlases. A font is cooked the first time text asks for it, on one
   * background thread at below-normal priority.
   */
  void MSDF_RegisterFontFile(const char* path, const void* fontBytes, std::size_t byteCount);

  /**
   * `ren_ModFonts`: whether fonts from mods load at all. See docs/reference/SWITCHES.md.
   */
  extern bool ren_ModFonts;

  /**
   * A font from a mod, which isn't trusted (issue #305): it has to pass `MSDF_CheckFontStructure`, it is cooked within
   * the mod limits of `MSDF_MakeModCookOptions`, its names are never read and it never reaches GDI.
   */
  [[nodiscard]] std::string MSDF_RegisterModFont(const char* path, const void* fontBytes, std::size_t byteCount);

  /**
   * The atlas for a face name, as `CD3DFont::Create` gets it (any case). Null while it is cooking, and
   * for names no registered file answers to, such as a system font.
   */
  [[nodiscard]] std::shared_ptr<const SMsdfFontAtlas> MSDF_FindAtlas(const char* faceName);

  /**
   * Whether a face name (any case) belongs to a font of the interface's own pack, under /scfa/fonts.
   */
  [[nodiscard]] bool MSDF_IsInterfaceFace(const char* faceName);

  /**
   * Lets the background thread finish its current font and stop. Safe to call more than once.
   */
  void MSDF_ShutdownFontRegistry();
} // namespace moho
