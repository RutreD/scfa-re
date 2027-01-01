// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "IWinApp.h"

#include <Windows.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>
#include <new>
#include <type_traits>

#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/BackgroundLogFile.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/core/Thread.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/resource/ResourceManager.h"

using namespace moho;

extern char** __argv;

namespace
{
  [[nodiscard]]
  std::filesystem::path ResolveLaunchDirectory()
  {
    return moho::DISK_GetLaunchDir();
  }
} // namespace

/**
 * Initializes app identity strings used by startup/logging flows.
 */
IWinApp::IWinApp(
  const scfa::StrArg shortNameArg,
  const scfa::StrArg longNameArg
)
{
  const char* const shortNameText = shortNameArg ? shortNameArg : "";
  const char* const longNameText = longNameArg ? longNameArg : "";
  shortName.assign_owned(shortNameText);
  longName.assign_owned(longNameText);
  exitValue = 0;
}

/**
 * Releases owned string buffers and resets base app identity state.
 */
IWinApp::~IWinApp()
{
  longName.tidy(true, 0U);
  shortName.tidy(true, 0U);
}

/**
 * std::basic_string<char,...>&, bool
 *
 * Default command-line help text provider.
 */
bool IWinApp::AppGetHelpText(
  fa::string& outHelpText,
  const bool shortMode
)
{
  (void)shortMode;
  outHelpText.assign_owned("");
  return false;
}

/**
 * Performs shared app service bootstrap before concrete app init: records the
 * main thread for `THREAD_InvokeAsync` / `CON_Printf` (it has no other caller),
 * then with `/log <file>`, opens `<file>.sclog` and attaches it once as a
 * static stream log target.
 */
namespace
{
  /**
   * Added in our engine implementation: `log_Background` (scfa/core/utils/BackgroundLogFile.h). With the file
   * opened by `/logsync`, the writes stay in the logging thread whatever this says.
   */
  moho::TConVar<bool> gTConVar_log_Background(
    "log_Background",
    "The /log file is written on a thread of its own (1), or in the thread that logs at every message (0, as the "
    "original; /logsync at startup). The same file either way.",
    &scfa::log_Background
  );
} // namespace

bool IWinApp::AppInitCommonServices()
{
  THREAD_InitInvoke();
  scfa::EnableLogHistory(100);

  fa::vector<fa::string> logArgs;
  if (CFG_GetArgOption("/log", 1, &logArgs) && !logArgs.empty()) {
    const fa::string logFileName = FILE_SuggestedExt(logArgs[0].c_str(), "sclog");
    // This construction is the real source-level trigger for a chain of
    // Dinkumware iostream/CRT internals, none of which need a hand-written
    // body -- they're satisfied automatically once this expression compiles:
    //   locale's codecvt facet.
    //   basic_filebuf::open.
    if (CFG_GetArgOption("/logsync", 0, nullptr)) {
      scfa::log_Background = false;
    }
    std::ostream* logStream = nullptr;
    if (scfa::log_Background) {
      logStream = scfa::OpenBackgroundLogFile(logFileName.c_str());
    } else {
      auto* const fileStream = new std::ofstream(logFileName.c_str(), std::ios::out | std::ios::trunc);
      if ((fileStream->rdstate() & (std::ios::failbit | std::ios::badbit)) != 0) {
        delete fileStream;
      } else {
        logStream = fileStream;
      }
    }
    if (logStream != nullptr) {
      // Stopped before the end by `StopBackgroundLog`.
      static scfa::StreamLogTarget sStartupLogTarget(*logStream, 3U);
    }
  }

  // Added in our engine implementation (issue #215): the commit this exe was built
  // from, as the log's first line, after the `/log` target exists so the line
  // lands in the .sclog.
  scfa::Logf("Engine build: %s", scfa::diag::BuildIdentity());
  if (CFG_GetArgOption("/sse2", 0, nullptr)) {
    scfa::Warnf("/sse2 has no effect any more: the game always computes acos, asin and pow as without it");
  }
  scfa::Logf("Engine replay-tested on FAF game versions: %s", scfa::diag::BuildTestedGameVersions());

  // x64 port test mode; see scfa::LogHighMemoryReservation. After the `/log`
  // target exists so the line lands in the .sclog.
  scfa::LogHighMemoryReservation();

  scfa::REF_RegisterAllTypes();
  RES_EnsureResourceManager();
  RES_ActivatePendingFactories();

  const std::filesystem::path launchDirectory = ResolveLaunchDirectory();
  const fa::string dataPathScriptName("SupComDataPath.lua");
  if (!DISK_SetupDataAndSearchPaths(dataPathScriptName, launchDirectory)) {
    scfa::Die("Could not set up the initial search path.");
  }

  return true;
}

/**
 * Low-level keyboard-hook gating probe (default false).
 */
bool IWinApp::AppDoSuppressWindowsKeys() const
{
  return false;
}

/**
 * Returns the cached process exit code lane stored in `exitValue`.
 */
std::int32_t IWinApp::GetExitValue() const
{
  return exitValue;
}
