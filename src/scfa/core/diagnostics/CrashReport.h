// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef SCFA_CORE_DIAGNOSTICS_CRASHREPORT_H
#define SCFA_CORE_DIAGNOSTICS_CRASHREPORT_H

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <string_view>

#include "platform/ProgramFolder.h"

struct _EXCEPTION_POINTERS;

namespace scfa::diag
{

  /**
   * Fault context handed to crash-section writers.
   */
  struct CrashSectionInfo
  {
    /**
     * SEH exception address, null on non-SEH fatal paths.
     */
    const void* faultAddress = nullptr;
    /**
     * Access-violation target address (read/write), null otherwise.
     */
    const void* accessTarget = nullptr;
  };

  /**
   * Callback that appends one named section to the crash report (sim state,
   * Lua stacks, ...). Registered by engine layers at startup; invoked only on
   * the crash path, with a `std::FILE*` sink already positioned inside the
   * section header.
   */
  using CrashSectionWriter = void (*)(std::FILE* sink, const CrashSectionInfo& info);

  /**
   * Section placement: sections with priority below kAfterModulesPriority run
   * between Registers and Threads (game context reads better there than
   * buried under hundreds of stack lines); the rest run after Modules.
   * Lower priority runs earlier within each group.
   */
  constexpr int kAfterModulesPriority = 500;

  /**
   * Registers one extra report section (max 8, priority order).
   */
  void AddCrashSection(const char* name, CrashSectionWriter writer, int priority = kAfterModulesPriority);

  struct CrashReportContext
  {
    /**
     * SEH exception being handled, or null for non-SEH fatal paths.
     */
    _EXCEPTION_POINTERS* exceptionInfo = nullptr;
    /**
     * Non-SEH cause: engine Die() message, "std::terminate", "pure virtual call"...
     */
    const char* reason = nullptr;
  };

  /**
   * Added in our engine implementation: beside a report, the crash window's "Send report" was pressed.
   */
  inline constexpr char kCrashSendMarker[] = ".send";
  /**
   * Added in our engine implementation: beside a report, it was sent (moho/sim/CrashUpload.h).
   */
  inline constexpr char kCrashSentMarker[] = ".sent";

  /**
   * Added in our engine implementation: what the crash window does about sending its report.
   */
  enum class ECrashReportSending
  {
    Offer,     ///< a "Send report" button
    Automatic, ///< marked for sending without asking: the player opted in (/telemetry)
    Never,     ///< nothing offered or sent
  };

  /**
   * Added in our engine implementation: set once at startup (moho::TELEMETRY_Startup), read by the crash window.
   */
  inline ECrashReportSending sCrashReportSending = ECrashReportSending::Offer;

  /**
   * @brief Where the program at `path` writes its reports and its log on Linux, macOS and Android.
   *
   * @return the folder of platform::ProgramFolder, with the '/' at the end. The current folder where that has none: for
   *   the program inside the packaged Mac app, whose launcher starts it in the folder of the logs
   *   (tools/release/macos/launcher.sh), and when `path` names no folder.
   */
  [[nodiscard]] constexpr std::string_view ReportFolderOf(
    const std::string_view path
  ) noexcept
  {
    const std::string_view folder = platform::ProgramFolder(path);
    return folder.empty() ? std::string_view("./") : folder;
  }

  /**
   * Report file path: `<exe dir>\scfa_crash_YYYYMMDD_HHMMSS.txt` (per crash).
   */
  const char* CrashReportPath();

  /**
   * Stable copy of the newest report: `<exe dir>\scfa_crash_latest.txt`.
   */
  const char* CrashLatestReportPath();

  /**
   * Minidump path: this run's report stem with `.dmp` (mirrored to latest).
   */
  const char* CrashDumpPath();

  /**
   * Writes the full crash report: build/process/system header, exception, registers, all-thread symbolised stacks,
   * module list, registered sections, recent log lines.
   */
  bool WriteCrashReport(const CrashReportContext& context);

  /**
   * Added in our engine implementation (issue #216): the report's build, process and system sections (commit, exe
   * stamp, command line, OS, CPU model and flags, RAM) on their own, for the desync dump.
   */
  void WriteEnvironmentReport(std::FILE* sink);

  /**
   * Added in our engine implementation (issue #216): the report's loaded-module list on its own.
   */
  void WriteModuleList(std::FILE* sink);

  /**
   * One fatal path end-to-end: write the report, write the minidump, show the crash-report dialog. The dialog appears
   * only on the call that actually wrote the report.
   */
  void HandleFatalPath(const CrashReportContext& context);

  /**
   * Writes `<exe dir>\scfa_crash.dmp` via MiniDumpWriteDump. On by default; set SCFA_MINIDUMP=0 to disable. (Operator
   * decision 2026-10-13: the dump is what answers the questions the text report cannot.)
   */
  bool WriteCrashMinidump(_EXCEPTION_POINTERS* exceptionInfo);

  /**
   * Added in our engine implementation (FreezeWatch.h): starts `<exe dir>\scfa_freeze_YYYYMMDD_HHMMSS.txt` with the
   * build and the system. `path` gets its name; false when it can't be written. Windows only, as the next.
   */
  bool BeginFreezeReport(char* path, std::size_t bytes, int silentSeconds);

  /**
   * Added in our engine implementation. The first look names modules and offsets alone, and so waits for no lock that
   * a frozen thread may hold for good; the second names the functions.
   */
  enum class FreezeLook
  {
    First,
    Second,
  };

  /**
   * Added in our engine implementation: adds each thread's stack and processor time, the window's thread first.
   */
  void AddFreezeStacks(const char* path, unsigned long windowThread, FreezeLook look);

  /**
   * Added in our engine implementation: adds the loaded modules. Last, as it may wait for a lock of a frozen thread.
   */
  void AddFreezeModules(const char* path);

  /**
   * Added in our engine implementation: adds that the window responds again.
   */
  void EndFreezeReport(const char* path, int silentSeconds);

  /**
   * Added in our engine implementation, debugging aid (default off): a sim Lua script error was just logged.
   */
  void NoteSimLuaError(const char* message);

  /**
   * Copies the report text to the clipboard (CF_UNICODETEXT, no CRT heap).
   * Client only (CrashReportDialog.cpp).
   */
  void CopyCrashReportToClipboard();

  /**
   * Modal crash dialog built from an in-memory template (no resource dependency): read-only report text + Copy / Open
   * folder / Close. Falls back to a message box when even that fails. Client only (CrashReportDialog.cpp).
   */
  void ShowCrashReportDialog(const char* reportPath);

  /**
   * Added in our engine implementation (net_KeepSimulating): from `seconds` on, while the program with this process id
   * runs, a crash ends the game without the dialog: that program starts a new window as soon as this process is gone.
   * The dialog still comes when that program would end as well (WatchedProgram::EndsWithWatched). The report is written
   * all the same. 0 for the id: the dialog comes again.
   */
  void LeaveCrashDialogOut(unsigned long programId, double seconds = 0.0);

  /**
   * Added in our engine implementation (dedicated-server plan WPR.12): the
   * dialog the fatal path shows after writing the report and the minidump.
   * CrashReportDialog.cpp sets it to ShowCrashReportDialog during static
   * initialisation; a program without the client (headless, the game server)
   * leaves it null and ends without a dialog.
   */
  using CrashReportDialogHook = void (*)(const char* reportPath);
  extern CrashReportDialogHook sCrashReportDialog;

  /**
   * Called on the reporting thread with true before a report reads the stacks and their symbols, and with false after
   * one that the game goes on from (a failed assertion's, a frozen window's). Between them nothing else may use
   * DbgHelp, which takes one call at a time. The frame sampler (FrameSampler.cpp, left out of headless) sets it when it
   * starts.
   */
  using CrashReportHook = void (*)(bool writing) noexcept;
  inline constinit std::atomic<CrashReportHook> gCrashReportHook{nullptr};

} // namespace scfa::diag

#endif // SCFA_CORE_DIAGNOSTICS_CRASHREPORT_H
