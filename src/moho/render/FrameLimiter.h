// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation: the user-facing frame rate limit (docs/graphics/RENDERER_BACKENDS.md, "Frame rate
 * limit").
 *
 * The mechanism is the main loop's own: CScApp::Main returns to the message pump with WIN_SetWakeupTimer for the rest
 * of the frame when less than the shortest frame time has passed, and sc_FrameTimeCarry gives a late wake-up back to
 * the next frame, so the limit holds on average. This module only decides the shortest frame time (FrameLimitRule.h).
 * The pump keeps running while the loop waits, on every render API.
 */
namespace moho
{
  /**
   * ren_FpsLimit: the level of the Options > Video entry (FrameLimitRule.h). 0, until the options are read, leaves the
   * shortest frame to sc_FrameTimeClamp.
   */
  extern int ren_FpsLimit;
  /**
   * ren_MaxFps: an exact limit in frames per second; when above 0 it wins over ren_FpsLimit. /maxfps N on the command
   * line sets it.
   */
  extern float ren_MaxFps;

  /**
   * The limit in effect, frames per second; 0 = none.
   */
  [[nodiscard]] float FrameLimitFps();
  /**
   * The same on a display of `displayHz`.
   */
  [[nodiscard]] float FrameLimitFps(double displayHz);
  /**
   * The fixed limit the player chose, or a new profile set: no part of the display's rate. 0 = none, also while the
   * player saves the battery, which keeps the game to a limit that is not theirs.
   */
  [[nodiscard]] float FixedFrameLimitFps();

  /**
   * The main loop's shortest frame in milliseconds; 0 = none.
   */
  [[nodiscard]] float FrameLimiterShortestFrameMs();
} // namespace moho
