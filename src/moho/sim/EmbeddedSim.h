// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>

#include "moho/sim/SimThreadRole.h"

// Added in our engine implementation (issue #720): a second game in the process of a game window. The window of a
// simulating PC only shows the game: it plays a server's session and has no sim. With net_CarryInProcess the player
// that runs the sim is a live lockstep player on threads of the same process (headless/SimulateInGame.cpp), and code
// that answers for "the game of this process" asks here which of the two it answers for.

namespace moho
{
  /**
   * Set from before the embedded player's thread starts until everything it made is gone.
   */
  inline std::atomic<bool> gEmbeddedSimRuns{false};

  /**
   * Set to true on the one thread that runs the embedded player's frames, never on its sim or worker threads.
   */
  inline thread_local bool tEmbeddedRunner = false;

  /**
   * Ends the embedded player and waits for it; null where no build of this process can run one. Main thread.
   */
  inline void (*gStopEmbeddedSim)() = nullptr;

  /**
   * Issue #275: with true, while a player is on the way back into a match, the sim-speed probe (headless/SimProbe.h)
   * ends at its next beat, not waited for, and none starts until false. Null where there is no probe. Main thread.
   */
  inline void (*gHoldBackgroundSim)(bool hold) = nullptr;

  /**
   * True while the sim of this process belongs to the embedded player, so the window's session has none.
   */
  [[nodiscard]] inline bool SIM_EmbeddedRuns() noexcept
  {
    return gEmbeddedSimRuns.load(std::memory_order_acquire);
  }

  /**
   * True on the thread that runs the embedded player's frames.
   */
  [[nodiscard]] inline bool SIM_OnEmbeddedRunner() noexcept
  {
    return tEmbeddedRunner;
  }

  /**
   * True on the embedded player's sim thread, where the sim's Lua runs.
   */
  [[nodiscard]] inline bool SIM_IsEmbeddedSimThread() noexcept
  {
    return IsSimThread() && SIM_EmbeddedRuns();
  }
} // namespace moho
