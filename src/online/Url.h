// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher plan, WP1): URL and form encoding for FAF's
// login and API requests.

#include <string>
#include <utility>
#include <vector>

namespace scfa::online
{
  /**
   * Every byte but letters, digits and `-_.~` as %XX (RFC 3986's unreserved set).
   */
  [[nodiscard]] std::string UrlEncode(const std::string& text);
  /**
   * An application/x-www-form-urlencoded body: `key=value&key=value`, both encoded.
   */
  [[nodiscard]] std::string FormBody(const std::vector<std::pair<std::string, std::string>>& fields);
} // namespace scfa::online
