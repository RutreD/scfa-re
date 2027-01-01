// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (in-game launcher plan, WP2): running a helper program and reading what it
 * prints, one interface with one implementation per platform. The lobby client runs FAF's faf-uid with it.
 *
 * - Windows (src/platform/windows/ProcessWindows.cpp): CreateProcessW with no window, both outputs through pipes.
 * - POSIX (src/platform/posix/ProcessPosix.cpp): posix_spawn with both outputs through pipes.
 *
 * OpenInBrowser hands a web page to the system's browser: the FAF sign-in page. CurrentProgram, CurrentArgs and Start
 * let the game start itself again, on another featured mod's files.
 */

#include <atomic>
#include <chrono>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "platform/PlatformDefines.h"

/**
 * GUARDED(platform): another program is started, watched and ended.
 * - **Place:**
 * https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/threads-and-programs.md#another-program
 * - **Differs:** Windows gives a handle that keeps the number of the program, elsewhere the number is free once its end
 *   was read. An app on Android starts no program of its own.
 * - **Right:** the program ends with the game, and no other one is hit by its number.
 * - **Use:** platform::process::Run, Child and Start.
 * - **Never:** CreateProcess, fork or a shell elsewhere.
 * - **Test:** ThreadWork.AProgramStartedBehindTellsHowItEnded,
 * ExitWithParent.AProgramEndsWhenTheOneThatStartedItIsKilled
 */
namespace platform::process
{
  struct Output
  {
    int exitCode = -1;
    std::string out;
    std::string err;
  };

  /**
   * Runs `program` with `args` (each one argument, quoted as needed), with no window, and waits for it to end. A
   * program still running after `timeout` is stopped, and that is an error, as is one that can't start.
   */
  [[nodiscard]] std::expected<Output, std::string>
  Run(const std::string& program, const std::vector<std::string>& args, std::chrono::milliseconds timeout);

  /**
   * Opens `url` (http or https only; anything else is refused) in the system's browser and returns once the system took
   * it or refused it.
   */
  [[nodiscard]] std::expected<void, std::string> OpenInBrowser(const std::string& url);

#if SCFA_PLATFORM_ANDROID // the app's services, through SDL
  /**
   * Android's opener for OpenInBrowser: the system opens pages for the window system (SDL, through the app's Java
   * side), which sets this when it starts (src/platform/posix/WindowSdlPosix.cpp). Any thread may call it.
   */
  extern bool (*gOpenInBrowserHook)(const char* utf8Url);

  /**
   * The game's logs for a bug report, where a computer opens their folder (moho/app/NetworkTray.h): the app gathers
   * them (this run's /log file, the run's before it, the crash report) and hands them to the system's share sheet.
   */
  [[nodiscard]] std::expected<void, std::string> ShareLogs();

  /**
   * The app's side of ShareLogs, set by the window system as gOpenInBrowserHook is.
   */
  extern bool (*gShareLogsHook)();

  /**
   * Asks the Android app to reopen its Game files setup screen cleanly once the game exits.
   */
  [[nodiscard]] std::expected<void, std::string> OpenGameFiles();

  /**
   * The app's side of OpenGameFiles, set by the window system as gShareLogsHook is.
   */
  extern bool (*gOpenGameFilesHook)();

  struct AndroidStartupLanguage
  {
    std::string code;
    bool forced = false;
  };

  /**
   * Queries the Android app's UI language for startup (`forced` when changed explicitly on the setup screen).
   */
  [[nodiscard]] std::expected<AndroidStartupLanguage, std::string> StartupLanguage();

  /**
   * The app's side of StartupLanguage, set by the window system as gShareLogsHook is.
   */
  extern bool (*gStartupLanguageHook)(std::string& code, bool& forced);

  /**
   * Updates the Android app's per-app locale to match the game's language choice.
   */
  [[nodiscard]] std::expected<void, std::string> SetAppLanguage(const std::string& code);

  /**
   * The app's side of SetAppLanguage, set by the window system as gShareLogsHook is.
   */
  extern bool (*gSetAppLanguageHook)(const char* code);

  /**
   * Only the APK's map generator. Android's generic Start, Run and Child::Spawn stay disabled.
   */
  using GenerateMap = std::expected<int, std::string>(
    const std::string& jar,
    const std::string& name,
    const std::string& maps,
    const std::string& log,
    const std::atomic<bool>& stop
  );
  extern GenerateMap* gGenerateMapHook;
#endif

  /**
   * The running program's process id: the updater's setup waits for it to end before it swaps the files.
   */
  [[nodiscard]] unsigned long CurrentProcessId();

  /**
   * The running program's own file, as a full path.
   */
  [[nodiscard]] std::expected<std::string, std::string> CurrentProgram();

  /**
   * The running program's arguments as it was started with them, without the program itself. Windows: the process's own
   * command line read as CommandLineToArgvW reads it (UTF-8 here); Linux: /proc/self/cmdline.
   */
  [[nodiscard]] std::vector<std::string> CurrentArgs();

  /**
   * Starts `program` with `args` (each one argument, quoted as needed) and doesn't wait for it: it runs on after this
   * program ends. Same working folder and environment; no handle or pipe is passed on.
   */
  [[nodiscard]] std::expected<void, std::string>
  Start(const std::string& program, const std::vector<std::string>& args);

  /**
   * Added in our engine implementation: whether Start can start programs on this system (an app can't).
   */
  [[nodiscard]] bool CanStartPrograms() noexcept;
  /**
   * Added in our engine implementation: whether `program` is a file that Start and Child::Spawn can start here.
   */
  [[nodiscard]] bool CanStart(const std::string& program);

  /**
   * Added in our engine implementation (docs/servers/CLIENT_SERVER.md "The master server"): a program this one runs
   * beside itself and ends with itself: the server of a game the player hosts. Its output goes to `logFile`; it ends
   * when `Stop` is called or the `Child` goes, and when this program ends at all (Windows: a job object that closes
   * with the process; Linux: the child asks the kernel for SIGTERM when its parent dies; macOS has no such request, so
   * there a program of ours is told this one's id and watches for its end itself, platform/posix/SystemPosix.h
   * `ExitWithParent`). Where the system refuses that, or any other step of the start, there is no child (issue #1489).
   */
  class Child
  {
  public:
    /**
     * Whether a child may go on when this program ends without a word (`Spawn`): on Windows.
     */
    static constexpr bool kMayOutlive = SCFA_PLATFORM_WINDOWS != 0;

    /**
     * Starts `program` with `args` in `workingFolder`, its output (both streams) to `logFile`. With `outlives`, where
     * `kMayOutlive`, it runs on when this program crashes; `Stop` and the end of the `Child` still end it.
     */
    [[nodiscard]] static std::expected<std::unique_ptr<Child>, std::string> Spawn(
      const std::string& program,
      const std::vector<std::string>& args,
      const std::string& workingFolder,
      const std::string& logFile,
      bool outlives = false
    );
    ~Child();
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;

    /**
     * Still running; false once it ended (then `ExitCode` holds its code).
     */
    [[nodiscard]] bool Running();
    [[nodiscard]] int ExitCode() const noexcept
    {
      return mExitCode;
    }
    /**
     * The system's number for it.
     */
    [[nodiscard]] long long Id() const;
    /**
     * Asks it to end (Windows: ends it; POSIX: SIGTERM) and waits up to `wait` for it, then ends it outright. It has
     * ended when this returns: its files are free.
     */
    void Stop(std::chrono::milliseconds wait);

  private:
    Child() = default;
    struct SNative;
    std::unique_ptr<SNative> mNative;
    int mExitCode = -1;
  };
} // namespace platform::process
