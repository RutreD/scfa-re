// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: what this process has used of the computer, as the system's own monitor counts
// it. This is the port; platform/windows, platform/macos and platform/linux have its adapters, and a build takes only
// its own.

#include <cstdint>

namespace platform::process
{
  /**
   * What this process has used so far. A 0 is "the system did not tell".
   */
  struct Usage
  {
    double cpuSeconds = 0.0; ///< processor time of all threads, in the system and outside it, since the start
    /**
     * Bytes of main memory in use now, by the count that the system's monitor shows:
     * - Windows: the private working set, Task Manager's "Memory";
     * - macOS: the physical footprint, Activity Monitor's "Memory";
     * - Linux and Android: the resident set, `top`'s RES.
     */
    std::uint64_t memory = 0;
  };

  /**
   * A few system calls: for about once a second, not for each frame.
   */
  [[nodiscard]] Usage ReadUsage() noexcept;

  /**
   * Bytes of main memory that the computer has; 0 when the system did not tell.
   */
  [[nodiscard]] std::uint64_t MemoryOfTheComputer() noexcept;
} // namespace platform::process
