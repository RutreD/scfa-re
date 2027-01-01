// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Starts the program from a command line, and answers with the status that it ends with.
#pragma once

#include "application/outcome/Outcome.h"
#include "application/ports/inbound/ProjectCheck.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace architecture_guard
{
  struct Command
  {
    bool explain = false; ///< Else it checks.
    std::string project;
    std::string store; ///< Empty for none.
    std::vector<std::string> needed;
  };

  constexpr std::string_view kUsage = "git ls-files -z --cached --others --exclude-standard |\n"
                                      "  architecture-guard check --project=DIR [--needs=MODULE]... [--store=FILE]\n"
                                      "architecture-guard explain\n"
                                      "ends with 0: passed, 1: refused, 2: not judged\n";

  /**
   * Nothing when the words, those behind the program's name, are none of the two commands.
   */
  std::optional<Command> CommandOf(std::span<const std::string_view> words);

  int StatusOf(Result result);

  /**
   * Has `check` do what `command` says, and returns the status.
   */
  int Follow(const Command& command, ProjectCheck& check);
} // namespace architecture_guard
