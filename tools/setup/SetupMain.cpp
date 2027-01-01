// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup's entry point (Setup.h).

#include <cstdio>
#include <string>
#include <vector>

#include "Setup.h"
#include "platform/Http.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#endif

int main()
{
#if SCFA_PLATFORM_WINDOWS
  // Paths and FAF's answers are UTF-8: the console shows them as such.
  ::SetConsoleOutputCP(CP_UTF8);
  // And colours, which a QR code is drawn with (SteamFiles.cpp).
  const HANDLE console = ::GetStdHandle(STD_OUTPUT_HANDLE);
  if (DWORD mode = 0; ::GetConsoleMode(console, &mode) != 0) {
    ::SetConsoleMode(console, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
  }
#endif
  platform::http::SetDefaultUserAgent("scfa-re-setup/" + scfa::setup::Version());
  // The arguments as UTF-8 on every system (Windows: the process's own command line).
  const std::vector<std::string> args = platform::process::CurrentArgs();
  const auto options = scfa::setup::ParseArgs(args);
  if (!options) {
    if (options.error() == "help") {
      std::fputs(scfa::setup::Usage(), stderr);
      return 0;
    }
    std::fprintf(stderr, "%s\n\n%s", options.error().c_str(), scfa::setup::Usage());
    return 2;
  }
  const int code = scfa::setup::RunUpdate(*options);
  if (!options->yes) {
    scfa::setup::PauseIfOwnConsole();
  }
  return code;
}
