// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "PlatformMacros.h"

#include <format>
#include <regex>

namespace scfa::gates::platform_macros
{
  namespace
  {
    constexpr std::string_view kHeader = "src/platform/PlatformDefines.h"; // the one file that reads the compiler's own

    std::optional<std::string> Refuses(
      std::string_view line
    )
    {
      // Most lines are none of the preprocessor, and a regex is slow to say so.
      const std::size_t first = line.find_first_not_of(" \t");
      if (first == std::string_view::npos || line[first] != '#') {
        return std::nullopt;
      }
      static const std::regex directive(R"(^\s*#\s*(if|elif|ifdef|ifndef|elifdef|elifndef)\b(.*)$)");
      static const std::regex comment(R"((//|/\*)\s*\S)");
      static const std::regex oldName(R"(\bFAFRE_((PLATFORM|ARCH)_[A-Z0-9_]+))");
      static const std::regex compiler(
        R"(\b(_WIN32|_WIN64|__linux__|__linux|__ANDROID__|__APPLE__|__MACH__|__unix__|__unix)\b)"
      );
      static const std::regex processor(
        R"(\b(_M_IX86|__i386__|_M_X64|_M_AMD64|__x86_64__|_M_ARM64|__aarch64__|__arm64__)\b)"
      );
      static const std::regex onePosix(R"(\bSCFA_PLATFORM_(LINUX|MACOS|ANDROID)\b)");

      const std::string text(line);
      std::smatch match;
      if (!std::regex_match(text, match, directive)) {
        return std::nullopt;
      }
      const std::string rest = match[2];
      std::smatch note;
      const bool explained = std::regex_search(rest, note, comment);
      const std::string condition = explained ? note.prefix().str() : rest;

      std::smatch found;
      if (std::regex_search(condition, found, oldName)) {
        return std::format("tests FAFRE_{0}, the name before 2026-12-08; use SCFA_{0} ({1})", found[1].str(), kHeader);
      }
      if (std::regex_search(condition, found, compiler)) {
        return std::format(
          "tests the compiler macro {}; use SCFA_PLATFORM_WINDOWS / _POSIX / _LINUX / _MACOS / _ANDROID ({})",
          found[1].str(),
          kHeader
        );
      }
      if (std::regex_search(condition, found, processor)) {
        return std::format(
          "tests the compiler macro {}; use SCFA_ARCH_X86 / _X64 / _ARM64 / _64BIT / _X87 ({})", found[1].str(), kHeader
        );
      }
      if (!explained && std::regex_search(condition, found, onePosix)) {
        const std::string name = found[1];
        return std::format(
          "tests SCFA_PLATFORM_{} alone: code every POSIX system shares tests SCFA_PLATFORM_POSIX; for an API only {} "
          "has, name it in a comment on this line",
          name,
          name == "LINUX"     ? "Linux"
            : name == "MACOS" ? "macOS"
                              : "Android"
        );
      }
      return std::nullopt;
    }
  } // namespace

  const source::LineRule& Rule()
  {
    static const source::LineRule rule{
      .folders = {"src", "tests", "tools"},
      .covers =
        [](std::string_view path) {
      return (path.starts_with("src/") || path.starts_with("tests/") || path.starts_with("tools/")) &&
        path != kHeader &&
        source::EndsWithOneOf(path, {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl"});
    },
      .refuses = Refuses,
      .planted = "#ifdef _WIN32",
    };
    return rule;
  }
} // namespace scfa::gates::platform_macros
