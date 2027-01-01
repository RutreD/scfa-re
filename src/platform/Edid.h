// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113): what a display says of itself in its EDID.

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "scfa/view/ScreenSpaces.h"

namespace platform::window
{
  struct Edid
  {
    std::string name;               // empty when it has none
    scfa::view::Extent millimetres; // as it stands there: 0 x 0, or a bare shape as 160 x 90, too
  };

  /**
   * @brief Reads the first block of an EDID. Nothing when it is cut off or its checksum is wrong.
   */
  [[nodiscard]] std::optional<Edid> ReadEdid(std::span<const std::uint8_t> bytes);
} // namespace platform::window
