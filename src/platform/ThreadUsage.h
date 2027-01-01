// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the processor time of one thread, which another thread can read. This is the
// port; its adapters are beside those of platform/ProcessUsage.h.

#include <cstdint>

namespace platform
{
  class ThreadClock
  {
  public:
    /**
     * The clock of the thread that asks. It can be read from any thread while that one runs.
     */
    [[nodiscard]] static ThreadClock OfThisThread() noexcept;

    /**
     * Processor time of the thread since it began, in the system and outside it; the last answer when it is gone.
     */
    [[nodiscard]] double Seconds() const noexcept;

  private:
    std::uintptr_t mThread =
      0; ///< Windows: a handle, kept open; macOS: the Mach port; Linux and Android: the clock's id
    mutable double mLast = 0.0;
  };
} // namespace platform
