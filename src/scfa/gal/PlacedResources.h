// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace scfa::gal
{
  /**
   * Added in our engine implementation: Direct3D 12 places file textures and static buffers
   * in large heaps created ahead of time instead of giving each its own committed resource.
   * Every committed resource costs the driver a memory allocation and a wait on its paging
   * fence, 1-2 ms each; a zoom that brings many unit types into view creates hundreds in one
   * frame (40% of a 917 ms frame). Console variable `d3d_PlacedResources` (moho), read at
   * each creation; `/con d3d_PlacedResources=0` turns it off from the start.
   */
  extern bool gPlacedResources;

  /**
   * Added in our engine implementation: megabytes of idle Direct3D 12 and Vulkan upload pages kept for reuse;
   * idle pages past it are given back. Each page is 8 MB of committed process memory, and a burst (a loading
   * screen, a terrain normal-map rebuild) would otherwise leave them mapped. Console variable
   * `d3d_UploadIdleMB` (moho), read at each retire.
   */
  extern int gUploadIdleMB;

  /**
   * Added in our engine implementation: Direct3D 12 keeps small static buffers at offsets inside
   * large buffers. A buffer of its own takes at least 64 KB of a heap, and most mesh buffers are
   * far smaller: 61 MB of them took 296 MB. Console variable `d3d_SharedBuffers` (moho), read at
   * each creation; it needs `d3d_PlacedResources`.
   */
  extern bool gSharedBuffers;

  /**
   * Added in our engine implementation: Direct3D 12 and Vulkan free the CPU copy of a static buffer
   * its owner says it won't lock again (Device::ReleaseBufferCopy). Console variable
   * `ren_ReleaseBufferCopies` (moho).
   */
  extern bool gReleaseBufferCopies;

  /**
   * Added in our engine implementation: Direct3D 12 and Vulkan rename a dynamic buffer into upload
   * memory by copying all of it, as draws may read past what a lock wrote. An owner that says it
   * doesn't (Device::CopyLockedRangeOnly) has only the locked bytes copied: the prim batcher's 0x8000
   * vertices for each flush were 11 % of an uncapped frame. Console variable `ren_LockedRangeOnly`
   * (moho).
   */
  extern bool gLockedRangeOnly;

  /**
   * Changed in our engine implementation: a dynamic buffer marked by Device::CopyWrittenOnly is drawn
   * reading only bytes written since its last discard lock. When a draw in a new recording needs a
   * fresh copy of it, only those bytes are copied instead of the whole buffer: the particle instance
   * buffer holds each particle from its birth and is drawn every frame, mostly without new writes, so
   * each frame copied its full capacity. Console variable `ren_CopyWrittenOnly` (moho).
   */
  extern bool gCopyWrittenOnly;

  /**
   * Added in our engine implementation: each Vulkan head draws into an image of its own and Present
   * copies it into the swap chain's image, scaled to the window, so the swap chain can be made
   * again when the window changes size. Without it a resized window left every acquire out of date
   * and the picture froze (the engine never resets the device on a resize; Direct3D 12's flip model
   * presents into the resized window). Costs one copy of the head per frame. Console variable
   * `ren_VulkanScaledPresent` (moho), read when the device makes its head targets.
   */
  extern bool gVulkanScaledPresent;

  /**
   * Added in our engine implementation: how the Vulkan device learns which of its submissions the GPU is done with
   * (backends/vulkan/SubmissionTracker.h). 1: a fence tells of each. 0: one timeline semaphore counts them. -1: fences
   * only with a driver that waits for the GPU whenever the semaphore is looked at. Console variable
   * `ren_VulkanFences` (moho), read when the device is made.
   */
  extern int gVulkanFences;

  /**
   * Added in our engine implementation: a Vulkan image layout change between drawing into a target,
   * sampling it and copying it waits only for the stages that used the image before and holds only
   * the stages that use it next. Without it every change waited for all earlier work and held all
   * later work, which drains the GPU at every switch: the glow passes switch between small targets
   * several times a frame. Changes into or out of the window's images keep the full wait (they
   * chain with the acquire semaphore). Console variable `ren_VulkanPreciseBarriers` (moho), read at
   * each change.
   */
  extern bool gVulkanPreciseBarriers;

  /**
   * Added in our engine implementation: the Direct3D 12 device writes its commands into a stream that a draw
   * thread replays into the command list (backends/d3d12/CommandRecorderD3D12.h), so the driver's share of every
   * draw, copy and state change leaves the frame thread. 1 (default): when the game may use four CPUs, 2: always,
   * 0: every command goes to the list on the frame thread.
   * Console variable `d3d_DrawThread` (moho), taken up between frames.
   */
  extern int gD3D12DrawThread;

  /**
   * Added in our engine implementation: with a draw thread, a Direct3D 12 frame is finished and shown by it right after
   * the frame's last draw, while the frame thread goes on with the interface and the camera. 0: the frame thread shows
   * it, a match's when the next frame starts and a menu's at once (DisplayPace.h). When it applies:
   * backends/d3d12/ShowAhead.h. Console variable `d3d_ShowAhead` (moho), taken up at each frame's end.
   */
  extern int gD3D12ShowAhead;

  /**
   * Added in our engine implementation: the Direct3D 12 device leaves out a state call that repeats what the command
   * list already holds (the same pipeline, vertex and index buffers, root arguments, topology, blend factor, stencil
   * reference, viewport and scissor as the call before). The device sets all of them for every draw. 0: every call
   * goes to the list. Console variable `d3d_StateFilter` (moho), taken up between frames.
   */
  extern int gD3D12StateFilter;

  /**
   * Added in our engine implementation: a Direct3D 12 draw that leaves the depth target as it is draws with a read-only
   * view of it while shaders can read it, so passes that read the depth and passes that only test against it follow
   * each other without the card changing its layout in between. 2: such a draw may also sample the depth it tests
   * against (Device::SamplesBoundDepth). Console variable `d3d_DepthShared` (moho), read at each use.
   */
  extern int gD3D12DepthShared;
} // namespace scfa::gal
