// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the launcher's "Report a bug". What the player wrote goes with the build and
// system, this run's log, the last logs and the last crash reports with their dumps, as one zip
// (bug_<time>_<id>.zip) to the scfa-re desync server, only when the player presses Send. User folder names and the
// ingest token are masked in every file. A report that isn't sent stays in the launcher's data folder.
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace moho
{
  /**
   * A file on disk that goes into a bug report.
   */
  struct SBugReportFile
  {
    std::string name; ///< inside the zip, "crash/scfa_crash_....txt"
    std::filesystem::path path;
    std::uintmax_t bytes = 0; ///< what goes in, at most the kind's limit
    bool text = true;         ///< a text's end is kept when it is over the limit; a dump goes whole
  };

  /**
   * What a bug report says besides its files.
   */
  struct SBugReportWords
  {
    std::string what;     ///< the player's description
    std::string contact;  ///< how to answer them; may be empty
    std::string player;   ///< the FAF login; may be empty
    std::string renderer; ///< the graphics API, card and driver
  };

  /**
   * The crash a report would be about.
   */
  struct SBugReportCrash
  {
    std::string stamp; ///< YYYYMMDD_HHMMSS, or empty when there is none
    std::filesystem::path report;
  };

  /**
   * @brief The files to attach, the most useful first: the newest crash reports with their dumps and the
   * newest reports of a frozen window (two weeks), this run's log file and the ones beside it that share its first name
   * (three days), and the diagnostics log.
   *
   * @param programFolder where crash reports and scfa_diag.log are
   * @param logFile this run's /log file, or empty
   */
  [[nodiscard]] std::vector<SBugReportFile>
  BUGREPORT_Find(const std::filesystem::path& programFolder, const std::filesystem::path& logFile);

  /**
   * The newest crash of the last week whose report wasn't sent, a failed assertion (the game went on) aside.
   */
  [[nodiscard]] SBugReportCrash BUGREPORT_UnsentCrash(const std::filesystem::path& programFolder);

  /**
   * `bug_<YYYYMMDD_HHMMSS>_<8 hex>.zip`, as the receiver takes it (tools/cmd/desync-diff/serve.go).
   */
  [[nodiscard]] std::string BUGREPORT_FileName(std::string_view stamp, unsigned id);

  /**
   * The zip's bytes. A file that can't be read is left out and named in report.txt.
   */
  [[nodiscard]] std::expected<std::string, std::string> BUGREPORT_Pack(
    const SBugReportWords& words,
    std::string environment,
    std::string recentLog,
    const std::vector<SBugReportFile>& files
  );

  /**
   * Overwrites user folder names and `secret` in a binary file (8-bit and UTF-16 text) without moving a byte.
   */
  void BUGREPORT_MaskBytes(std::string& bytes, std::string_view secret);

  /**
   * Marks the crash reports among `files` as sent in `upload`, so no later start offers or sends them again.
   */
  void BUGREPORT_MarkSent(const std::vector<SBugReportFile>& files, const std::string& upload);

  /**
   * From now on this run's log is kept in memory for a report, as most starts write no log file.
   */
  void BUGREPORT_KeepLog();
  [[nodiscard]] std::string BUGREPORT_KeptLog();

  /**
   * Before this run opens its log: the last run's becomes `<name>.previous.<ext>`, which a report after a crash or a
   * freeze still has.
   */
  void BUGREPORT_KeepPreviousLog(const std::filesystem::path& logFile);

  /**
   * Where a report goes: `endpoint`, over https when it is our server's (it names people and holds a contact).
   */
  [[nodiscard]] std::string BUGREPORT_Address(std::string endpoint);

  /**
   * This run's /log file, or empty.
   */
  [[nodiscard]] std::filesystem::path BUGREPORT_LogFile();
} // namespace moho
