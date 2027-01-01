// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: what a mod of a LAN game says of itself (docs/playing/LAN_FILES.md), as the game
// will read it.

#include <expected>
#include <string>

#include "online/ModInfo.h"

namespace moho
{
  /**
   * online/ModInfo.h's ReadModInfo, and refused as well when the game's own Lua finds another uid, name or ui_only in
   * the text: where the two read a script differently, a host could send another mod than the one it named.
   */
  [[nodiscard]] std::expected<scfa::online::LanModInfo, std::string> ReadLanModInfo(const std::string& text);
} // namespace moho
