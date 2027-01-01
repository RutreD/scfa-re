// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace moho
{
  /**
   * Added in our engine implementation: whether a word of the command line is an option ("/clan") and not a value: one
   * slash, then only letters, digits, '_' and '-'. A path ("/maps/x/x_scenario.lua") is a value.
   */
  [[nodiscard]] constexpr bool IsOptionWord(
    const std::string_view word
  ) noexcept
  {
    return word.size() > 1 && word.front() == '/' && std::ranges::all_of(word.substr(1), [](const char c) {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
  }

  /**
   * Added in our engine implementation: a map folder's name without the version the map vault ends it with
   * ("adaptive_x.v0012" is "adaptive_x"); the name itself when it has none. The scenario file has no version.
   */
  [[nodiscard]] inline std::string MapNameWithoutVersion(
    const std::string_view name
  )
  {
    const std::size_t mark = name.rfind(".v");
    if (mark == std::string_view::npos || mark == 0 || name.size() - mark != 6) {
      return std::string(name);
    }
    const bool digits = std::ranges::all_of(name.substr(mark + 2), [](const char c) {
      return c >= '0' && c <= '9';
    });
    return std::string(digits ? name.substr(0, mark) : name);
  }
} // namespace moho
