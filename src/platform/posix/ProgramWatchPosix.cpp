// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: Linux' and macOS' answer to ProgramWatch.h, which is that they can't
// (kCanWatchPrograms): the exit code of a program goes to its parent alone.

#include "platform/ProgramWatch.h"

#include <unistd.h>

namespace platform::process
{
  std::expected<std::unique_ptr<WatchedProgram>, std::string> WatchedProgram::Of(
    const unsigned long
  )
  {
    return std::unexpected("this system doesn't tell how another program ended");
  }

  std::expected<std::unique_ptr<WatchedProgram>, std::string> WatchedProgram::Start(
    const std::string&,
    const std::vector<std::string>&
  )
  {
    return std::unexpected("this system doesn't tell how another program ended");
  }

  unsigned long WatchedProgram::OwnId()
  {
    return static_cast<unsigned long>(::getpid());
  }

  void WatchedProgram::SayEndsWithWatched(
    const bool
  )
  {}

  bool WatchedProgram::EndsWithWatched(
    const unsigned long
  )
  {
    return false;
  }

  struct WatchedProgram::SNative
  {};

  WatchedProgram::~WatchedProgram() = default;

  bool WatchedProgram::Running()
  {
    return false;
  }
} // namespace platform::process
