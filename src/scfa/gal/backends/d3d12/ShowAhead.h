// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: when a Direct3D 12 frame is shown right after its last draw, from the draw thread
// (`d3d_ShowAhead`), and when the frame thread shows it (scfa/gal/DisplayPace.h).

namespace scfa::gal::d3d12
{
  struct ShowAheadState
  {
    int setting = 0;         // d3d_ShowAhead
    bool threaded = false;   // a draw thread replays the commands
    bool paced = false;      // the frame limiter spaces the presents: they stay where it puts them
    bool vsync = false;      // a present may wait for the display, which would only add delay to the picture
    bool fullscreen = false; // exclusive full screen: the window's own thread presents
    bool measured = false;   // the performance panel or d3d_SlowFrameLog times the present on the frame thread
  };

  [[nodiscard]] constexpr bool ShowsAhead(
    const ShowAheadState& state
  ) noexcept
  {
    return state.setting > 0 && state.threaded && !state.paced && !state.vsync && !state.fullscreen && !state.measured;
  }
} // namespace scfa::gal::d3d12
