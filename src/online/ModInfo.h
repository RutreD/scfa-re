// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: what the mod_info.lua of a mod from another computer says, without running it
// (docs/playing/LAN_FILES.md).

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>

namespace scfa::online
{
  /**
   * The bytes of a mod_info.lua: the game's Lua makes a program of all of it. The largest of 195 had 14 KB.
   */
  inline constexpr std::size_t kLanMostModInfo = 256 * 1024;

  /**
   * What a mod's mod_info.lua says of it.
   */
  struct LanModInfo
  {
    std::string uid;
    std::string name;
    bool uiOnly = false;

    bool operator==(const LanModInfo&) const = default;
  };

  /**
   * A mod_info.lua as the game will read it, or why that can't be told. Only one that assigns plain values is taken:
   * texts, numbers, true, false, nil and tables of them, as all but a few of FAF's mods do. What a script computes
   * would show only when it runs.
   */
  [[nodiscard]] std::expected<LanModInfo, std::string> ReadModInfo(std::string_view text);
} // namespace scfa::online
