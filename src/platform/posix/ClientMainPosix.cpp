// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issues #255, #256): the Linux client's entry point, in
// WinMain's place (moho/app/WinMain.cpp, Windows only). It keeps what WinMain does around the game
// itself: the main thread's name, the crash diagnostics and the report of an engine Die(), the
// application object run by WIN_AppExecute, its exit value, and the fatal-error report for an
// exception nothing caught. WinMain's Windows-only switches (the crash tests, hardware watches,
// accessibility keys, Media Center) have no Linux counterpart yet.

#include <cstdio>
#include <exception>
#include <optional>
#include <string>

#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/BackgroundLogFile.h"
#include "scfa/gal/effects/EffectRuntime.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Error.hpp"
#include "headless/HeadlessMain.h"
#include "moho/app/CScApp.h"
#include "moho/app/OutsideLaunch.h"
#include "moho/app/WinApp.h"
#include "moho/misc/StartupHelpers.h"
#include "platform/Window.h"

#if SCFA_PLATFORM_ANDROID // SDL's activity starts the program: SDL_main.h names its main SDL_main
#include <cstdlib>
#include <thread>

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_system.h>
#include <android/log.h>
#include <unistd.h>

#include "platform/posix/SystemPosix.h"
#include "scfa/core/memory/MemoryRefusal.h"

/**
 * The MSVC CRT's copies of the command line (platform/posix/Win32Shim.cpp), which the engine reads.
 */
extern int __argc;
extern char** __argv;

namespace
{
  /**
   * stdout and stderr into the system's log (logcat), line by line: an app's go nowhere on Android, and the
   * engine writes what it says before its log file exists (and where a report went) there.
   */
  void LogStandardOutput()
  {
    int ends[2] = {-1, -1};
    if (::pipe(ends) != 0) {
      return;
    }
    (void)::dup2(ends[1], STDOUT_FILENO);
    (void)::dup2(ends[1], STDERR_FILENO);
    (void)::close(ends[1]);
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::thread([readEnd = ends[0]] {
      std::string line;
      char buffer[1024];
      for (ssize_t got; (got = ::read(readEnd, buffer, sizeof(buffer))) > 0;) {
        for (ssize_t i = 0; i < got; ++i) {
          if (buffer[i] != '\n') {
            line += buffer[i];
            continue;
          }
          __android_log_write(ANDROID_LOG_INFO, "scfa", line.c_str());
          line.clear();
        }
      }
    }).detach();
  }
} // namespace
#endif

/**
 * Set by headless/GameEntry.cpp, as in the Windows game (moho/app/WinMain.cpp defines it there).
 */
int (*gGameReplayPlayerMain)(int argc, char** argv) = nullptr;

namespace
{
  /**
   * WinMain's die handler (moho/app/WinMain.cpp): scfa::Die writes the crash report before it stops
   * the process with a breakpoint trap, a signal the fatal-signal hooks don't take.
   */
  void FatalErrorDieHandler(
    const char* const message
  )
  {
    scfa::diag::CrashReportContext reportContext{};
    reportContext.reason = (message != nullptr) ? message : "engine Die()";
    scfa::diag::HandleFatalPath(reportContext);
  }

  /**
   * The program, as WinMain runs it.
   */
  int RunClient()
  {
    // The replay viewer's hidden process (moho/sim/ReplayTimeline.cpp): this same program with
    // `/replaykeyframes` plays the replay with no window or device, as WinMain hands it over. It reads
    // its arguments from the command line itself, so it needs none here.
    if (gGameReplayPlayerMain != nullptr && moho::CFG_GetArgOption("/replaykeyframes", 0, nullptr)) {
      return gGameReplayPlayerMain(0, nullptr);
    }
    // Added in our engine implementation (issue #720): the same for a game with carried players, where a simulating
    // PC's game starts this program again to simulate and to serve the players (moho/app/SimulateStart.cpp).
    if (gGameReplayPlayerMain != nullptr && moho::CFG_GetArgOption("--live-match", 0, nullptr)) {
      return gGameReplayPlayerMain(0, nullptr);
    }

    scfa::SetThreadName(0xFFFFFFFFu, "Main");

    // The fatal signals' and std::terminate's report (scfa/core/diagnostics/posix/DiagnosticsPosix.cpp), as WinMain
    // installs its hooks: without them a crash leaves only the constructors' early trace on stderr. WinMain's
    // `/heapcheck` is the MSVC CRT's heap validation, which POSIX has not.
    scfa::diag::InstallCrtDiagnosticHooks();
    scfa::SetDieHandler(&FatalErrorDieHandler);
    scfa::RefusalsEndTheProgram();

    // The window system (platform/Window.h, SDL3) before anything makes a window.
    if (!platform::window::Init()) {
      std::fprintf(stderr, "No window system (is DISPLAY or WAYLAND_DISPLAY set?); see the log for the reason.\n");
      return 1;
    }

    // How the game was started (moho/app/OutsideLaunch.h), as WinMain checks it.
    if (const std::optional<std::string> refusal = moho::APP_CheckOutsideLaunch(); refusal.has_value()) {
      moho::WIN_OkBox("Supreme Commander: Forged Alliance", refusal->c_str());
      platform::window::Shutdown();
      return 1;
    }

    int exitCode = 0;
    try {
      CScApp app;
      moho::WIN_AppExecute(&app);
      exitCode = app.GetExitValue();
    } catch (const scfa::gal::Error& galError) {
      scfa::Die("GAL Exception: %s (%s:%d)", galError.what(), galError.GetFile(), galError.GetLine());
    } catch (const std::bad_alloc& refusal) {
      scfa::EndGameForRefusedMemory(refusal);
    } catch (const std::exception& exception) {
      scfa::Die("Unhandled C++ error:\n\n%s", exception.what());
    }
    platform::window::Shutdown();
    scfa::gal::effects::StopShaderWorkers();
    scfa::StopBackgroundLog();
    return exitCode;
  }
} // namespace

#if SCFA_PLATFORM_ANDROID // SDL's activity calls this on a Java thread of its own, with the app's arguments
int main(
  const int argc,
  char* argv[]
)
{
  // SDL puts "app_process" first, then the app's arguments: the program's path, as FAF's client starts the game, then
  // its command line. The engine reads that command line (the library's constructors saw the app runtime's), and the
  // program's folder holds the engine's files, as an install's does. GetCommandLine stays the process's, so the
  // switches read from it (/nopipelinecache and the like) can't be given on Android.
  LogStandardOutput();
  if (argc < 2) {
    std::fprintf(stderr, "The app names no program path.\n");
    return 1;
  }
  __argc = argc - 1;
  __argv = argv + 1;
  platform::posix::SetExecutablePath(__argv[0]);
  // The user's folders, which the engine finds under HOME (platform/posix/Win32Shim.cpp): the shared folder the player
  // chose in the setup page (SCFA_ANDROID_HOME, set by GameActivity), else the app's folder on the shared storage, else
  // its private one; temporary files in its cache. Set here, not by the app's Java: an emulator's ARM translation keeps
  // an environment of its own for the library.
  const char* const chosen = std::getenv("SCFA_ANDROID_HOME");
  const char* const shared = SDL_GetAndroidExternalStoragePath();
  const char* const home = (chosen != nullptr && chosen[0] != '\0')
    ? chosen
    : (shared != nullptr ? shared : SDL_GetAndroidInternalStoragePath());
  if (home == nullptr) {
    std::fprintf(stderr, "The app has no folder for the player's files: %s\n", SDL_GetError());
    return 1;
  }
  (void)::setenv("HOME", home, 1);
  // The game's own data, Windows' local application data (its preferences, caches and FAF sign-in), in the private
  // folder: on the shared storage a file is not the app's alone, whatever its permissions say (the sign-in's are
  // the owner's only, moho/app/OnlineLauncher.cpp), and up to Android 10 other apps may read it.
  if (const char* const own = SDL_GetAndroidInternalStoragePath(); own != nullptr) {
    (void)::setenv("XDG_DATA_HOME", own, 1);
  }
  if (const char* const cache = SDL_GetAndroidCachePath(); cache != nullptr) {
    (void)::setenv("TMPDIR", cache, 1);
    (void)::setenv("XDG_CACHE_HOME", cache, 1); // what the game can download again (update/FafServers.h)
  }
  // The Java thread has the runtime's default stack, 1 MB: the program runs on a thread with Linux's 8 MB, which
  // std::thread gets here (platform/PosixCompat.h).
  int exitCode = 0;
  std::thread([&exitCode] {
    exitCode = RunClient();
  }).join();
  return exitCode;
}
#else
int main()
{
  return RunClient();
}
#endif
