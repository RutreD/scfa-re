// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1489): a program that ends with this one on Windows, for platform::process
// and the replay viewer's hidden helper. In ProcessWindows.cpp, as every program with that has this too.

#include <expected>
#include <string>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace platform::process
{
  /**
   * The steps of the system in a start. Tests put one in here that refuses.
   */
  struct SStartCalls
  {
    decltype(&::CreateJobObjectW) makeJob = &::CreateJobObjectW;
    decltype(&::SetInformationJobObject) setJob = &::SetInformationJobObject;
    decltype(&::CreateProcessW) start = &::CreateProcessW;
    decltype(&::AssignProcessToJobObject) putInJob = &::AssignProcessToJobObject;
    decltype(&::ResumeThread) letRun = &::ResumeThread;
  };
  extern SStartCalls gStartCalls;

  struct SOwnedStart
  {
    std::wstring program;    ///< empty: the command line's first word
    std::wstring line;       ///< the command line, quoted
    std::wstring folder;     ///< the working folder; empty: this program's
    HANDLE output = nullptr; ///< inheritable, for both outputs; null: none
    HANDLE errors = nullptr; ///< for the second output instead
    DWORD priority = 0;      ///< a priority class; 0: this program's
    bool outlives = false;   ///< it goes on when this program ends without a word; End and ~OwnedProcess still end it
  };

  /**
   * A running program without a window, in a job that ends it, and what it started, with this program however that
   * ends.
   */
  class OwnedProcess
  {
  public:
    OwnedProcess() = default;
    OwnedProcess(OwnedProcess&& other) noexcept;
    OwnedProcess& operator=(OwnedProcess&& other) noexcept;
    /**
     * Ends it, without waiting for that.
     */
    ~OwnedProcess();

    /**
     * Starts one. A program that the system wouldn't end with this one hasn't run at all: the error says which step was
     * refused.
     */
    [[nodiscard]] static std::expected<OwnedProcess, std::string> Start(SOwnedStart how);

    /**
     * Null when there is none.
     */
    [[nodiscard]] HANDLE Process() const noexcept
    {
      return mProcess;
    }
    /**
     * Ends it and, unless it may outlive this program, what it started. Only begins that: wait for `Process`.
     */
    void End(unsigned exitCode) noexcept;

  private:
    HANDLE mProcess = nullptr;
    HANDLE mJob = nullptr; ///< null for one that may outlive this program
  };
} // namespace platform::process
