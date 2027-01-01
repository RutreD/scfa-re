// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "FafGameVersion.h"

#include "SourceLines.h"

#include <charconv>
#include <format>
#include <regex>
#include <system_error>

namespace scfa::gates::faf_version
{
  namespace
  {
    /**
     * The number that <pattern> takes from the first line it fits, nothing when it fits none.
     */
    std::optional<int> NumberIn(
      std::string_view text,
      const std::string& pattern
    )
    {
      const std::regex wanted(pattern);
      for (const std::string_view line : source::LinesOf(text)) {
        const std::string own(line);
        std::smatch found;
        if (std::regex_search(own, found, wanted, std::regex_constants::match_continuous)) {
          const std::string digits = found[1];
          int number = 0;
          if (std::from_chars(digits.data(), digits.data() + digits.size(), number).ec != std::errc{}) {
            throw Failure(std::format("{} is no version", digits));
          }
          return number;
        }
      }
      return std::nullopt;
    }

    int Defined(
      std::string_view header,
      const std::string& name
    )
    {
      const std::optional<int> number = NumberIn(header, R"(\s*#\s*define\s+)" + name + R"(\s+(\d+)\s*$)");
      if (!number) {
        throw Failure(std::format("{} has no #define {}", kHeader, name));
      }
      return *number;
    }

    std::string Loaded(
      System& system,
      const std::string& path
    )
    {
      std::optional<std::string> text = system.Load(path);
      if (!text) {
        throw Failure(std::format("{} cannot be read", path));
      }
      return *std::move(text);
    }
  } // namespace

  std::pair<int, int> SupportedRange(
    std::string_view header
  )
  {
    return {Defined(header, "SCFA_FAF_GAME_VERSION_OLDEST"), Defined(header, "SCFA_FAF_GAME_VERSION_LATEST")};
  }

  std::optional<int> ModVersion(
    std::string_view modInfo
  )
  {
    return NumberIn(modInfo, R"(\s*version\s*=\s*(\d+))");
  }

  Answer Check(
    System& system,
    const std::string& root,
    const Words& branches
  )
  {
    const auto [oldest, latest] = SupportedRange(Loaded(system, std::format("{}/{}", root, kHeader)));
    Answer answer;
    for (const std::string& row : branches) {
      const std::size_t at = row.find('=');
      if (at == std::string::npos) {
        throw Failure(std::format("'{}' is no <branch>=<file>", row));
      }
      const std::string branch = row.substr(0, at);
      if (at + 1 == row.size()) {
        answer.seen.push_back(std::format("{}: no mod_info.lua (branch missing), skipped", branch));
        continue;
      }
      const std::optional<int> version = ModVersion(Loaded(system, row.substr(at + 1)));
      if (!version) {
        throw Failure(std::format("FAForever/fa {}: mod_info.lua has no 'version = N' line", branch));
      }
      answer.seen.push_back(std::format("{}: game version {}", branch, *version));
      if (*version > latest) {
        answer.refused.push_back(
          std::format(
            "FAForever/fa {} is at game version {}; the engine supports up to {}. Raise SCFA_FAF_GAME_VERSION_LATEST "
            "in "
            "{}, add the engine patches FAF released with it to the fix table in src/moho/sim/FafGameVersion.cpp, and "
            "release before FAF deploys it.",
            branch,
            *version,
            latest,
            kHeader
          )
        );
      }
    }
    answer.seen.push_back(std::format("engine supports game versions {} to {}", oldest, latest));
    return answer;
  }
} // namespace scfa::gates::faf_version
