// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <charconv>
#include <concepts>
#include <span>
#include <string_view>

namespace platform::window::test::steps
{
  inline constexpr std::string_view kStepWhitespace = " \t\r\n\v\f";

  /**
   * A drag has the longest fixed form, seven words. An eighth marks trailing input.
   * Free-form payloads use the original line. No token owns a string.
   */
  using ArgumentStorage = std::array<std::string_view, 8>;
  using Arguments = std::span<const std::string_view>;
  [[nodiscard]] Arguments ParseWords(std::string_view line, ArgumentStorage& buffer);
  [[nodiscard]] bool HasStepArguments(Arguments words);
  [[nodiscard]] bool ReadNumber(std::string_view word, float& value);
  [[nodiscard]] int VirtualKeyOfWord(std::string_view word);

  template <std::integral Number>
  [[nodiscard]] bool ReadNumber(
    std::string_view word,
    Number& value
  )
  {
    if (word.starts_with('+')) {
      word.remove_prefix(1);
      if (word.starts_with('-')) {
        return false;
      }
    }
    const char* const end = word.data() + word.size();
    const auto parsed = std::from_chars(word.data(), end, value);
    return parsed.ptr == end && parsed.ec == std::errc{};
  }
} // namespace platform::window::test::steps
