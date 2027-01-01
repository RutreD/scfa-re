// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: crash reports sent to the scfa-re desync server on the start after the crash.
// A report (scfa_crash_<time>.txt beside the exe) is sent when the player pressed "Send report" in the crash window
// (it left `<report>.send` beside it) or the game runs with /telemetry; never with /notelemetry. Each one goes up as
// crash_<game>_<time>_<id>.txt.gz through the dump endpoint, cleaned like a desync dump, with one faf.crash record;
// `<report>.sent` marks it done. The report's "Game" section names the game it crashed in.
#ifndef MOHO_SIM_CRASHUPLOAD_H
#define MOHO_SIM_CRASHUPLOAD_H

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace moho
{
  /**
   * What a crash report says about itself, for the faf.crash record and the upload's name.
   */
  struct SCrashSummary
  {
    std::string kind = "crash"; ///< "crash", or "assert" for a failed assertion's report (the game went on)
    std::string reason;         ///< one line: the exception code and name, or the engine's reason
    std::string signature;      ///< up to 5 frames from the top of the faulting stack: function, else module+0xoffset
    std::string gameId;         ///< the FAF game id from the report's Game section, or "local"
    std::string map;            ///< the map from the Game section, or empty
  };

  /**
   * Reads a Windows or POSIX crash report's text.
   */
  [[nodiscard]] SCrashSummary CRASH_Summarize(std::string_view text);

  /**
   * `crash_<game>_<stamp>[_assert]_<hex8>.txt.gz` for report file `scfa_crash_<stamp>[_assert].txt`; empty otherwise.
   */
  [[nodiscard]] std::string CRASH_UploadName(const std::string& gameId, const std::string& reportFile, unsigned id);

  /**
   * The reports in `folder` to send now, newest first (at most `limit`): not sent yet, at most `maxAge` old, and
   * marked by the crash window or covered by `telemetryOn`.
   */
  [[nodiscard]] std::vector<std::filesystem::path> CRASH_PendingReports(
    const std::filesystem::path& folder,
    bool telemetryOn,
    std::chrono::hours maxAge = std::chrono::hours(24 * 14),
    std::size_t limit = 5
  );

  /**
   * `text` as a gzip file's bytes; false when zlib fails.
   */
  [[nodiscard]] bool CRASH_Gzip(const std::string& text, std::string& out);

  /**
   * Sends the pending reports beside the exe (TELEMETRY_Startup calls it). `refused` is /notelemetry.
   */
  void CRASH_SendPendingReports(bool telemetryOn, bool refused);

  /**
   * The game a crash from now on happened in, for the report's Game section (session start).
   */
  void CRASH_NoteSession(const std::string& gameId, const std::string& map);
} // namespace moho

#endif // MOHO_SIM_CRASHUPLOAD_H
