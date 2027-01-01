// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/inbound/command-line/CommandLine.h"

namespace architecture_guard
{
  std::optional<Command> CommandOf(
    const std::span<const std::string_view> words
  )
  {
    Command command;
    if (words.size() == 1 && words[0] == "explain") {
      command.explain = true;
      return command;
    }
    if (words.empty() || words[0] != "check") {
      return std::nullopt;
    }
    for (const auto word : words.subspan(1)) {
      const auto equals = word.find('=');
      const auto option = word.substr(0, equals);
      const std::string value(equals == std::string_view::npos ? std::string_view{} : word.substr(equals + 1));
      if (value.empty()) {
        return std::nullopt;
      }
      if (option == "--project" && command.project.empty()) {
        command.project = value;
      } else if (option == "--store" && command.store.empty()) {
        command.store = value;
      } else if (option == "--needs") {
        command.needed.push_back(value);
      } else {
        return std::nullopt;
      }
    }
    return command.project.empty() ? std::nullopt : std::optional(command);
  }

  int StatusOf(
    const Result result
  )
  {
    return result == Result::Passed ? 0 : result == Result::Refused ? 1 : 2;
  }

  int Follow(
    const Command& command,
    ProjectCheck& check
  )
  {
    if (command.explain) {
      check.Explain();
      return 0;
    }
    return StatusOf(ResultOf(check.Check(command.needed)));
  }
} // namespace architecture_guard
