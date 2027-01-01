// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

namespace moho::perfpanel
{
  struct Reading;

  /**
   * The panel's five tabs and raw readings, with players identified by their position in the reading.
   * Values outside the JSON codec's signed 64-bit range are represented as decimal strings.
   */
  [[nodiscard]] std::string ToJson(const Reading& reading);
} // namespace moho::perfpanel
