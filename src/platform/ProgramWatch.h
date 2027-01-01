// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: another program that this one watches without owning it. It may be older than
// this one, and it runs on when this one ends (platform/Process.h's `Child` ends with it). This is the port; its
// adapters are platform/windows/ProgramWatchWindows.cpp and platform/posix/ProgramWatchPosix.cpp.

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "platform/PlatformDefines.h"

namespace platform::process
{
  /**
   * Whether this system tells how a program that isn't this one's child ended. Linux and macOS tell only a parent, so
   * there `WatchedProgram` can't be had.
   */
  inline constexpr bool kCanWatchPrograms = SCFA_PLATFORM_WINDOWS != 0;

  class WatchedProgram
  {
  public:
    /**
     * The running program with this process id.
     */
    [[nodiscard]] static std::expected<std::unique_ptr<WatchedProgram>, std::string> Of(unsigned long id);
    /**
     * Starts `program` with `args` (UTF-8, each one argument). It inherits nothing and runs on after this one.
     */
    [[nodiscard]] static std::expected<std::unique_ptr<WatchedProgram>, std::string>
    Start(const std::string& program, const std::vector<std::string>& args);

    /**
     * The running program's own id, which another program watches it by.
     */
    [[nodiscard]] static unsigned long OwnId();

    /**
     * Tells others whether this program ends when the one it watches ends, and asks it of the program with this process
     * id. Windows only: elsewhere no program runs on without its window, and nobody is told to.
     */
    static void SayEndsWithWatched(bool ends);
    [[nodiscard]] static bool EndsWithWatched(unsigned long id);

    ~WatchedProgram();
    WatchedProgram(const WatchedProgram&) = delete;
    WatchedProgram& operator=(const WatchedProgram&) = delete;

    /**
     * Still running. A cheap question, but a system call.
     */
    [[nodiscard]] bool Running();
    /**
     * What it ended with, once it doesn't run: 0 for an orderly end, the exception's code for a crash.
     */
    [[nodiscard]] std::uint32_t ExitCode() const noexcept
    {
      return mExitCode;
    }

  private:
    WatchedProgram();

    struct SNative;
    std::unique_ptr<SNative> mNative;
    std::uint32_t mExitCode = 0;
  };
} // namespace platform::process
