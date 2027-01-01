// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "../PlatformDefines.h"

// Added in our engine implementation: the one way of a POSIX program to take the signals of a crash.
//
// A crash can come while its thread holds the heap's lock: glibc finds a block freed twice inside of free(), and
// abort() runs the handler right there. So a handler takes no memory. The first walk of a stack in a program does
// (glibc loads its unwinder then), which is why it is made here, before a handler is set.

#if SCFA_PLATFORM_POSIX

#include <array>
#include <csignal>
#include <span>

namespace platform::posix
{
  /**
   * The signals of a crash. A compiler's trap is SIGILL on x86 and SIGTRAP on ARM64, where macOS ends a program with
   * a broken heap by one.
   */
  inline constexpr std::array kFatalSignals{SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP};

  using SignalHandler = void (*)(int signalNumber, siginfo_t* info, void* context);

  /**
   * Sets `handler` for each of `signals`, with `flags` beside SA_SIGINFO. The handler may walk the stack.
   * `earlier`, as long as `signals` or empty, gets what took them until now.
   * Returns the first signal that the system refused, whose number `errno` explains; 0 when it took all.
   */
  [[nodiscard]] int TakeSignals(
    SignalHandler handler,
    int flags,
    std::span<const int> signals = kFatalSignals,
    std::span<struct sigaction> earlier = {}
  ) noexcept;

  /**
   * Gives a signal to what took it before. For a handler too.
   */
  void GiveSignalBack(int signalNumber, const struct sigaction& earlier) noexcept;
} // namespace platform::posix

#endif // SCFA_PLATFORM_POSIX
