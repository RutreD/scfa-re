// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: vector pictures the interface's Lua makes while the game runs, compiled from
// their SVG text (UiVecSvg.h) and kept apart from the file pack. The Lua thread adds them by name; the render thread
// reads them as a second pack placed after the file pack in the same GPU buffer, a picture there named by its index
// with kUiVecLuaBit set. Each picture also has a serial that is never reused, so nothing cached per picture can show
// an older one.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "moho/ui/UiVecPack.h"
#include "moho/ui/UiVecSvg.h"

namespace moho
{
  /**
   * At most this many Lua-made pictures: adding one more drops the one drawn longest ago.
   */
  inline constexpr std::size_t kUiVecLuaLimit = 384u;
  /**
   * A shader picture number with this bit names a Lua-made picture by its index in their pack.
   */
  inline constexpr std::uint32_t kUiVecLuaBit = 0x80000000u;

  /**
   * Adds Lua-made picture `name` (kept as it is when already there); its serial, or 0 when its points don't fit the
   * pack's 16-bit grid.
   */
  std::uint32_t UI_AddLuaVecPicture(const std::string& name, UiVecCompiled picture);

  /**
   * The serial of Lua-made picture `name`, 0 when there is none.
   */
  [[nodiscard]] std::uint32_t UI_FindLuaVecPicture(std::string_view name);

  /**
   * Counts changes to the Lua-made pictures (added or dropped).
   */
  [[nodiscard]] std::uint32_t UI_LuaVecGeneration();

  /**
   * Render thread: the Lua-made pictures as one pack, rebuilt when they changed; null when there are none.
   */
  [[nodiscard]] std::shared_ptr<const UiVecPack> UI_LuaVecPack();

  /**
   * Index of the picture of `serial` in the pack UI_LuaVecPack last returned, -1 when it isn't there; also marks it
   * as drawn now.
   */
  [[nodiscard]] int UI_LuaVecIndex(std::uint32_t serial);

  /**
   * Drops every Lua-made picture (tests).
   */
  void UI_ClearLuaVecPictures();
} // namespace moho
