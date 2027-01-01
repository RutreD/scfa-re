// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation: how the Direct3D 12 device paces its frames, set by the console variables in
 * moho/app/FramePacingSettings.cpp.
 */
namespace scfa::gal
{
  /**
   * The slow frame log (backends/d3d12/FramePacingLogD3D12.h): a frame that took longer than this many milliseconds is
   * written to the log with where its time went. 0: off, and nothing is measured. Console variable
   * `d3d_SlowFrameLog`, taken up between frames.
   */
  extern int gD3D12SlowFrameLog;

  /**
   * How many images the swap chain has without vsync. A desktop that composes the window keeps the image it shows
   * until its next refresh; a frame that draws into an image still kept can't start on the card, and with it nothing
   * behind it, so one late refresh becomes a slow frame. With more images there is a free one. 0: as many as frames
   * in flight (3), which vsync and exclusive full screen always have. Console variable `d3d_SwapImages`; a change makes
   * the swap chain again.
   */
  extern int gD3D12SwapImages;

  /**
   * Direct3D 12 and Vulkan: textures and buffers the card is done with are given back to the driver on a thread, as one
   * release can take milliseconds. False: on the frame thread. Console variable `ren_ReleaseThread`, read each frame.
   */
  inline bool gReleaseThread = true;
} // namespace scfa::gal
