// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1223): the words of the performance panel in the languages of the
// interface. The code names a text by its English and hands over the numbers.
#pragma once

#include <array>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>

namespace moho::perfpanel
{
  /**
   * The interface's languages but English, as its `__language` names them.
   */
  inline constexpr std::array<std::string_view, 11>
    kLanguages{"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"};

  struct Word
  {
    const char* english;
    std::array<const char*, kLanguages.size()> texts; ///< in the order of kLanguages
  };
  /**
   * The labels of the rows, and what else the panel says.
   */
  [[nodiscard]] std::span<const Word> Labels() noexcept;
  [[nodiscard]] std::span<const Word> OtherWords() noexcept;

  /**
   * What the panel says in one language: English for one without texts, and a text without a translation as it is.
   */
  class Words
  {
  public:
    Words() = default;
    explicit Words(std::string_view language) noexcept;

    [[nodiscard]] std::string operator()(std::string_view english) const;
    /**
     * The text with `values` in place of {1}, {2} and so on, where its language has them.
     */
    [[nodiscard]] std::string Filled(std::string_view english, std::initializer_list<std::string_view> values) const;

    [[nodiscard]] bool operator==(const Words&) const = default;

  private:
    int mColumn = -1; ///< of kLanguages; below 0: English
  };
} // namespace moho::perfpanel
