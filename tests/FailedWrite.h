// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// A real failed write for tests, as on a full disk, with no seam in the code under test.

#include <gtest/gtest.h>

#include <filesystem>

#include "platform/PlatformDefines.h"
#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN // the full header brings the old winsock, which <winsock2.h> after it can't live with
#endif
#include <Windows.h>
#else
#include <csignal>
#include <sys/resource.h>
#endif

namespace scfa::test
{
  /**
   * While it lives, writing `file` fails. Windows: another handle locks its bytes. Elsewhere: no file of this program
   * grows past 4 bytes.
   */
  class CRefusedWrites
  {
  public:
    explicit CRefusedWrites(
      [[maybe_unused]] const std::filesystem::path& file
    )
    {
#if SCFA_PLATFORM_WINDOWS
      mFile = ::CreateFileW(
        file.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
      );
      EXPECT_NE(mFile, INVALID_HANDLE_VALUE);
      OVERLAPPED from{};
      EXPECT_TRUE(::LockFileEx(mFile, LOCKFILE_EXCLUSIVE_LOCK, 0, MAXDWORD, MAXDWORD, &from));
#else
      mHandler = std::signal(SIGXFSZ, SIG_IGN);
      EXPECT_EQ(::getrlimit(RLIMIT_FSIZE, &mBefore), 0);
      rlimit small = mBefore;
      small.rlim_cur = 4;
      EXPECT_EQ(::setrlimit(RLIMIT_FSIZE, &small), 0);
#endif
    }
    CRefusedWrites(const CRefusedWrites&) = delete;
    CRefusedWrites& operator=(const CRefusedWrites&) = delete;
    ~CRefusedWrites()
    {
#if SCFA_PLATFORM_WINDOWS
      ::CloseHandle(mFile); // drops the lock
#else
      (void)::setrlimit(RLIMIT_FSIZE, &mBefore);
      (void)std::signal(SIGXFSZ, mHandler);
#endif
    }

  private:
#if SCFA_PLATFORM_WINDOWS
    HANDLE mFile = INVALID_HANDLE_VALUE;
#else
    void (*mHandler)(int) = SIG_DFL;
    rlimit mBefore{};
#endif
  };
} // namespace scfa::test
