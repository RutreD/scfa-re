// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the console variables of the frame pacing (see scfa/gal/FramePacing.h).

#include "moho/console/CConCommand.h"
#include "platform/PlatformDefines.h"
#include "scfa/gal/DisplayPace.h"
#include "scfa/gal/FramePacing.h"
#include "scfa/gal/LongFrameLog.h"

namespace moho
{
  namespace
  {
    /**
     * Added in our engine implementation: `ren_FramesAhead` (see scfa/gal/DisplayPace.h).
     */
    TConVar<int> gTConVar_ren_FramesAhead(
      "ren_FramesAhead",
      "With vertical sync: how many finished pictures may wait for the display, 1 or 2. Each one more is a refresh "
      "more between the mouse and the screen; with fewer, a slow picture is seen sooner. 0 (default) takes 1 in the "
      "menus and 2 in a match, and one more where refreshes are missed. 3 is the original way: the system lets three "
      "wait, and a picture is shown when the next frame starts, behind the mouse's messages.",
      &scfa::gal::gFramesAhead
    );

    /**
     * Added in our engine implementation: `ren_ReleaseThread` (see scfa/gal/FramePacing.h).
     */
    TConVar<bool> gTConVar_ren_ReleaseThread(
      "ren_ReleaseThread",
      "Direct3D 12 and Vulkan: textures and buffers the graphics card is done with are given back to the driver on a "
      "thread of their own (1, the default), or by the frame thread between frames (0).",
      &scfa::gal::gReleaseThread
    );

    /**
     * Added in our engine implementation: `ren_LongFrameLog` (see scfa/gal/LongFrameLog.h).
     */
    TConVar<int> gTConVar_ren_LongFrameLog(
      "ren_LongFrameLog",
      "A frame of a running game that takes longer than this many milliseconds (default 33), and half as "
      "long again as usual, gets a log line that says "
      "what the frame thread did in it, at most ten lines a minute. 0 is off.",
      &scfa::gal::gLongFrameLog
    );

    // The Direct3D 12 backend's switches; it is Windows-only.
#if SCFA_PLATFORM_WINDOWS

    /**
     * Added in our engine implementation: `d3d_SlowFrameLog` (see scfa/gal/FramePacing.h).
     */
    TConVar<int> gTConVar_d3d_SlowFrameLog(
      "d3d_SlowFrameLog",
      "Direct3D 12: a frame that takes longer than this many milliseconds (30 is a good value) gets a log line that "
      "says where its time went: the frame thread's work, Present, the wait for the card, the card standing still. "
      "0 (default) is off. Taken up between frames.",
      &scfa::gal::gD3D12SlowFrameLog
    );

    /**
     * Added in our engine implementation: `d3d_SwapImages` (see scfa/gal/FramePacing.h).
     */
    TConVar<int> gTConVar_d3d_SwapImages(
      "d3d_SwapImages",
      "Direct3D 12 without vsync: how many images the window's swap chain has, 2 to 8 (default 5). With 3 the card "
      "often waits until the desktop gives one back at the display's next refresh. 0 is as many as frames in flight, "
      "3. A change makes the swap chain again.",
      &scfa::gal::gD3D12SwapImages
    );
#endif
  } // namespace
} // namespace moho
