// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a player's profile as a file, to take to another device or back after a new
// install (data/scfa/modules/lua/ui/launcher/profilefile.lua says what is in it). A preferences table as JSON text and
// back: read as data, never run as Lua.

#include <cstddef>
#include <expected>
#include <string>

struct lua_State;

namespace moho::profile_file
{
  /**
   * A file larger than this is no profile.
   */
  constexpr std::size_t kLargestFile = 8 * 1024 * 1024;

  /**
   * The table at `index` as JSON text, its keys in order. Preferences tell the key 1 from '1', which JSON does not: a
   * table that is no list from 1 has its number keys written as "#1", and a text key that starts with # gets one more.
   * What preferences don't hold (functions, a number that is none) is left out; tables nested too deep are an error.
   */
  [[nodiscard]] std::expected<std::string, std::string> TableText(lua_State* L, int index);

  /**
   * Pushes the table `text` holds, TableText's or written by hand; on an error nothing is pushed.
   */
  [[nodiscard]] std::expected<void, std::string> PushTable(lua_State* L, const std::string& text);
} // namespace moho::profile_file
