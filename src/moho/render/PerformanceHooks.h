// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: where the engine meets the performance panel (ren_PerformancePanel).
//
// GUARDED(speed): the engine includes this header of the panel and no other. With the panel closed and no dump asked
//   for, nothing is called, counted, read, kept or drawn. The frame sync checks both measurement and visibility for
//   transitions. The other hooks each check one flag.
//   - Why: these places are passed with every frame or mouse move.
//   - Evidence:
//   https://github.com/Draiget/scfa-re/blob/master/docs/playing/PERFORMANCE_PANEL.md#how-it-is-measured
//   - Guard: tests/render/PerformanceHooksTests.cpp puts counters in the panel's place (closed: no call) and reads who
//     includes what.
//   - To change it: a new place gets its inline function here, its counter there and its row on that page.
//
// The renderer and the timing hooks share gFrameCounters.on. PACE_KeepRecentTicks mirrors it on the sim thread.

#include "scfa/gal/FrameCounters.h"

namespace moho
{
  class CD3DPrimBatcher;
}

namespace moho::perfpanel
{
  /**
   * The panel is open.
   */
  extern bool ren_PerformancePanel;

  namespace measured
  {
    void Sample();
    void HeldByLimit() noexcept;
    void FrameStart() noexcept;
  } // namespace measured

  namespace opened
  {
    [[nodiscard]] bool Mouse(unsigned message, float x, float y);
    void Draw(CD3DPrimBatcher* batcher, float screenWidth, float screenHeight);
  } // namespace opened

  /**
   * Before each rendered frame: sample the completed frame and reconcile changes in visibility.
   */
  inline void Sync()
  {
    if (scfa::gal::gFrameCounters.on || ren_PerformancePanel) [[unlikely]] {
      measured::Sample();
    }
  }

  /**
   * The frame rate limit holds the next frame back; called again and again until NoteFrameStart.
   */
  inline void NoteHeldByLimit() noexcept
  {
    if (scfa::gal::gFrameCounters.on) [[unlikely]] {
      measured::HeldByLimit();
    }
  }

  /**
   * The frame begins.
   */
  inline void NoteFrameStart() noexcept
  {
    if (scfa::gal::gFrameCounters.on) [[unlikely]] {
      measured::FrameStart();
    }
  }

  /**
   * A mouse message for the game window, at (`x`, `y`) of the picture. True: a tab or a key of the panel took it, and
   * the game does not see it. All else of the panel lets the mouse through, so that nothing under it is lost to the
   * player.
   */
  [[nodiscard]] inline bool OnMouse(
    const unsigned message,
    const float x,
    const float y
  )
  {
    if (!ren_PerformancePanel) [[likely]] {
      return false;
    }
    return opened::Mouse(message, x, y);
  }

  /**
   * Draws the panel on a screen of this size, in pixels.
   */
  inline void Draw(
    CD3DPrimBatcher* const batcher,
    const float screenWidth,
    const float screenHeight
  )
  {
    if (ren_PerformancePanel) [[unlikely]] {
      opened::Draw(batcher, screenWidth, screenHeight);
    }
  }

  /**
   * Shift+F11: opens the large window on the tab Network, or closes the panel when that is what it shows.
   */
  void ToggleNetwork() noexcept;

  /**
   * The game ends: a file that ren_PerformanceDump has begun is written to its end while the log still stands.
   */
  void Finish() noexcept;
} // namespace moho::perfpanel
