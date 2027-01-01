// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "../PlatformDefines.h"

// Added in our engine implementation (Android port): the calling thread's return
// addresses, for the crash diagnostics and moho::PLAT_GetCallStack on POSIX. Linux and
// macOS take backtrace(3) and backtrace_symbols_fd(3) from their C library; bionic
// declares them only from Android 13 (API level 33), so Android walks the stack with the
// unwinder's _Unwind_Backtrace (platform/posix/Backtrace.cpp), which every C++ runtime
// with exceptions has.

#if SCFA_PLATFORM_POSIX

#if !SCFA_PLATFORM_ANDROID // bionic declares backtrace(3) from API level 33 only
#include <execinfo.h>
#endif

/**
 * GUARDED(platform): the functions that led to a place, for a report about a fault.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/threads-and-programs.md#call-stack
 * - **Differs:** Windows walks the stack by its debug library, with other registers on each processor, Linux and macOS
 * by backtrace, Android by its unwinder.
 * - **Right:** the innermost function first.
 * - **Use:** moho::PLAT_GetCallStack in the engine.
 * - **Never:** anything of the game by it: the addresses differ in every build.
 * - **Test:** CrashReport.EndsWhileAnotherThreadHoldsTheHeapLock,
 *   CrashReportDeathTest.ACrashInTheReportLeavesTheReasonAndTheStack,
 *   CrashReportDeathTest.ABrokenHeapEndsTheProgramBeforeItsHooks
 */
namespace platform::posix
{
#if SCFA_PLATFORM_ANDROID // the unwinder's walk, in Backtrace.cpp
  /**
   * Up to `maxFrames` return addresses of the calling thread, the innermost first, as
   * backtrace(3): frame 0 is an address in the function that called Backtrace.
   */
  [[nodiscard]] int Backtrace(void** frames, int maxFrames) noexcept;

  /**
   * One line per frame on `fd`, as backtrace_symbols_fd(3): the module, the nearest symbol
   * and its offset where dladdr finds them, and the address. Allocates nothing.
   */
  void BacktraceSymbolsFd(void* const* frames, int count, int fd) noexcept;
#else
  /**
   * Inlined, so that frame 0 stays in the caller, as with backtrace(3) itself.
   */
  [[nodiscard, gnu::always_inline]] inline int Backtrace(
    void** const frames,
    const int maxFrames
  ) noexcept
  {
    return ::backtrace(frames, maxFrames);
  }

  [[gnu::always_inline]] inline void BacktraceSymbolsFd(
    void* const* const frames,
    const int count,
    const int fd
  ) noexcept
  {
    ::backtrace_symbols_fd(frames, count, fd);
  }
#endif
} // namespace platform::posix

#endif // SCFA_PLATFORM_POSIX
