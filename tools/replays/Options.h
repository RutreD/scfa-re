// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Text.h"

#include <map>
#include <span>
#include <string>
#include <string_view>

namespace scfa::replays
{
  /**
   * One word of a command line: `--name value`, `--name=value`, or `--name` alone.
   */
  struct Option
  {
    enum class Takes
    {
      Nothing,
      Word,
      Words, ///< all up to the next option
    };
    std::string_view name; ///< with its dashes
    Takes takes = Takes::Word;
    bool needed = false;
    std::string_view help;
  };

  /**
   * A command line that can't be read, or `--help`: <status> is what the program ends with.
   */
  class Usage : public Failure
  {
  public:
    Usage(
      const std::string& text,
      int status
    )
      : Failure(text)
      , status(status)
    {}
    int status;
  };

  class Options
  {
  public:
    /**
     * Reads <words>, the ones behind the name of the command.
     */
    Options(std::string_view command, std::string_view about, std::span<const Option> known, const Words& words);

    [[nodiscard]] bool Has(std::string_view name) const;
    /**
     * The last value of <name>, or <other>.
     */
    [[nodiscard]] std::string Get(std::string_view name, std::string_view other = "") const;
    [[nodiscard]] Words All(std::string_view name) const;
    [[nodiscard]] long long Whole(std::string_view name, long long other = 0) const;
    [[nodiscard]] double Number(std::string_view name, double other = 0) const;

    /**
     * Refuses the command line for a reason that no single word shows.
     */
    [[noreturn]] void Refuse(const std::string& why) const;

  private:
    std::string usage_;
    std::map<std::string, Words, std::less<>> values_;
  };
} // namespace scfa::replays
