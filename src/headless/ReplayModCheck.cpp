// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/ReplayModCheck.h"

#include <cstddef>

// Added in our engine implementation: see ReplayModCheck.h.

namespace scfa::headless
{
  namespace
  {
    [[nodiscard]] bool IsBlank(
      const char c
    )
    {
      return c == ' ' || c == '\t' || c == '\r';
    }

    [[nodiscard]] char Lower(
      const char c
    )
    {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }

    [[nodiscard]] bool SameUid(
      const std::string_view a,
      const std::string_view b
    )
    {
      if (a.size() != b.size()) {
        return false;
      }
      for (std::size_t i = 0; i < a.size(); ++i) {
        if (Lower(a[i]) != Lower(b[i])) {
          return false;
        }
      }
      return true;
    }

    [[nodiscard]] bool IsNameChar(
      const char c
    )
    {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
    }

    /**
     * `uid = "<text>"` at the start of `code`: the text, or false when something else starts there.
     */
    [[nodiscard]] bool UidAssignment(
      std::string_view code,
      std::string& uid
    )
    {
      const auto skipBlanks = [&code] {
        while (!code.empty() && (IsBlank(code.front()) || code.front() == '\n')) {
          code.remove_prefix(1);
        }
      };
      if (!code.starts_with("uid")) {
        return false;
      }
      code.remove_prefix(3);
      skipBlanks();
      if (code.empty() || code.front() != '=') {
        return false;
      }
      code.remove_prefix(1);
      skipBlanks();
      if (code.empty() || (code.front() != '"' && code.front() != '\'')) {
        return false;
      }
      const std::size_t close = code.find_first_of(std::string{code.front(), '\n'}, 1);
      if (close == std::string_view::npos || code[close] == '\n') {
        return false;
      }
      uid.assign(code.substr(1, close - 1));
      return true;
    }
  } // namespace

  std::string MODCHECK_UidOf(
    std::string_view modInfo
  )
  {
    if (modInfo.starts_with("\xEF\xBB\xBF")) {
      modInfo.remove_prefix(3);
    }
    // The file is walked as Lua reads it, so that text inside a comment, a string or a table is not taken for the
    // assignment: only one at the top level counts, and the last of those wins.
    std::string uid;
    const std::size_t size = modInfo.size();
    const auto startsWith = [&modInfo, size](const std::size_t at, const std::string_view what) {
      return at < size && modInfo.substr(at).starts_with(what);
    };
    std::size_t at = 0;
    int tableDepth = 0;
    while (at < size) {
      const char c = modInfo[at];
      if (c == 'u' && tableDepth == 0 && (at == 0 || !IsNameChar(modInfo[at - 1]))) {
        (void)UidAssignment(modInfo.substr(at), uid);
      }
      if (c == '"' || c == '\'') {
        // A quoted string ends at its quote or, unfinished, at the end of its line.
        for (++at; at < size && modInfo[at] != c && modInfo[at] != '\n'; ++at) {
          if (modInfo[at] == '\\') {
            ++at;
          }
        }
        if (at < size && modInfo[at] == c) {
          ++at;
        }
        continue;
      }
      if (startsWith(at, "--")) {
        at += 2;
        if (!startsWith(at, "[[")) {
          const std::size_t end = modInfo.find('\n', at);
          at = end == std::string_view::npos ? size : end;
          continue;
        }
      }
      if (startsWith(at, "[[")) {
        // A block comment or a long string; the game's Lua nests them.
        int depth = 1;
        for (at += 2; at < size && depth > 0;) {
          if (startsWith(at, "[[")) {
            ++depth;
            at += 2;
          } else if (startsWith(at, "]]")) {
            --depth;
            at += 2;
          } else {
            ++at;
          }
        }
        continue;
      }
      if (c == '{') {
        ++tableDepth;
      } else if (c == '}' && tableDepth > 0) {
        --tableDepth;
      }
      ++at;
    }
    return uid;
  }

  std::string MODCHECK_Differences(
    const std::vector<SReplayMod>& mods,
    const ModInfoReader& read
  )
  {
    std::string report;
    for (const SReplayMod& mod : mods) {
      if (mod.uid.empty() || mod.location.empty()) {
        continue; // nothing to compare the folder with
      }
      const std::string recorded = "mod " + (mod.name.empty() ? mod.uid : mod.name) + ": recorded with " +
        (mod.version.empty() ? std::string() : "version " + mod.version + ", ") + "uid " + mod.uid + "; ";
      std::string text;
      if (!read(mod.location, text)) {
        report += recorded + mod.location + " has no mod_info.lua\n";
        continue;
      }
      // A mod_info.lua this reads no uid from can't be compared: the replay is played.
      const std::string mounted = MODCHECK_UidOf(text);
      if (!mounted.empty() && !SameUid(mounted, mod.uid)) {
        report += recorded + mod.location + " holds uid " + mounted + "\n";
      }
    }
    return report;
  }
} // namespace scfa::headless
