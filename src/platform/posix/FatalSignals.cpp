// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/posix/FatalSignals.h"

#include <cstddef>

#include "platform/posix/Backtrace.h"

int platform::posix::TakeSignals(
  const SignalHandler handler,
  const int flags,
  const std::span<const int> signals,
  const std::span<struct sigaction> earlier
) noexcept
{
  void* frame = nullptr;
  (void)Backtrace(&frame, 1); // before the first handler: see the header

  struct sigaction action{};
  action.sa_sigaction = handler;
  action.sa_flags = SA_SIGINFO | flags;
  sigemptyset(&action.sa_mask);
  int refused = 0;
  for (std::size_t index = 0; index < signals.size(); ++index) {
    struct sigaction before{};
    if (::sigaction(signals[index], &action, &before) != 0) {
      refused = refused != 0 ? refused : signals[index];
    } else if (index < earlier.size()) {
      earlier[index] = before;
    }
  }
  return refused;
}

void platform::posix::GiveSignalBack(
  const int signalNumber,
  const struct sigaction& earlier
) noexcept
{
  (void)::sigaction(signalNumber, &earlier, nullptr);
}
