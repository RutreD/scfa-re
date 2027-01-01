// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

namespace moho
{
  class SPeer;

  /**
   * Added in our engine implementation (docs/playing/LAN_FILES.md): the address of a lobby's player on this local
   * network, as the lobby's own link has it, or empty for one elsewhere.
   */
  [[nodiscard]] std::string LocalAddressOf(const SPeer& peer);
} // namespace moho
