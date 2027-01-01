// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: what a backend counts of its frames for the performance panel
// (moho/render/PerformanceHooks.h). Nothing is counted and no clock is read while the panel is closed.

#include <chrono>
#include <cstdint>

namespace scfa::gal
{
  /**
   * Written by the backend and read by the panel, both on the frame thread.
   */
  struct FrameCounters
  {
    bool on = false;            ///< the panel is open
    float displayWaitMs = 0.0f; ///< waited for the display's next image since the panel last took it
    double gpuMs = 0.0;         ///< the card's time on whole frames, from the first command to the present
    std::uint64_t gpuFrames = 0;
    std::uint64_t displayed = 0; ///< frames that reached the screen
    bool displayedKnown = false; ///< the system tells which frames did
  };
  inline FrameCounters gFrameCounters;

  /**
   * Counts the time it lives as a wait for the display.
   */
  class DisplayWaitScope
  {
  public:
    DisplayWaitScope() noexcept
    {
      if (gFrameCounters.on) {
        mStart = std::chrono::steady_clock::now();
      }
    }
    DisplayWaitScope(const DisplayWaitScope&) = delete;
    DisplayWaitScope& operator=(const DisplayWaitScope&) = delete;
    ~DisplayWaitScope()
    {
      if (gFrameCounters.on && mStart != std::chrono::steady_clock::time_point{}) {
        gFrameCounters.displayWaitMs +=
          std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - mStart).count();
      }
    }

  private:
    std::chrono::steady_clock::time_point mStart{};
  };
} // namespace scfa::gal
