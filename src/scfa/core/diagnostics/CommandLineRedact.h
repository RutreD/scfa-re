// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the command line as reports and logs show it, with the values of the options
// that carry a secret replaced by `[redact]`: `/telemetrytoken <token>`, `/servertoken <token>` and the nonce of
// `/scfahandoff <address> <nonce>`. Option names match in any case; the words after one are its values, always.
#ifndef SCFA_CORE_DIAGNOSTICS_COMMANDLINEREDACT_H
#define SCFA_CORE_DIAGNOSTICS_COMMANDLINEREDACT_H

#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

namespace scfa::diag
{
  /**
   * What a hidden value is shown as.
   */
  inline constexpr std::string_view kRedactedValue = "[redact]";

  /**
   * Receives the redacted command line piece by piece, in order.
   */
  using RedactSink = void (*)(const char* piece, std::size_t length, void* context);

  /**
   * Hands `commandLine` to `sink` with secret values replaced; uses no heap, so the crash path can call it.
   */
  void RedactCommandLine(std::string_view commandLine, RedactSink sink, void* context);

  /**
   * Writes the redacted command line to `file` (no heap).
   */
  void WriteRedactedCommandLine(std::FILE* file, std::string_view commandLine) noexcept;

  /**
   * The redacted command line as a string.
   */
  [[nodiscard]] std::string RedactedCommandLine(std::string_view commandLine);

  /**
   * Whether `option` (`/servertoken`, any case, quotes ignored) carries a secret; Lua is never given those.
   */
  [[nodiscard]] bool IsSecretOption(std::string_view option) noexcept;
} // namespace scfa::diag

#endif // SCFA_CORE_DIAGNOSTICS_COMMANDLINEREDACT_H
