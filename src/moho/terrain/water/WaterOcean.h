// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "moho/terrain/water/WaterSimulation.h"

namespace scfa::gal
{
  class Device;
  enum class DeviceApi : std::int32_t;
} // namespace scfa::gal

namespace moho
{
  class STIMap;
} // namespace moho

namespace moho::water
{
  /**
   * Added in our engine implementation (`ren_WaterOcean`, issue #516): an ocean whose waves come from a wind-sea
   * spectrum (JONSWAP) computed with an FFT. Three cascades of 256 x 256 samples (long swell, mid waves, short chop)
   * are moved to the frame's time and transformed by an inverse FFT in compute each frame; the result is height,
   * horizontal displacement (sharp crests), slopes and the fold of the surface (whitecaps, kept over a few seconds).
   * The projected grid of the wave simulation (`ren_WaterGrid`) is lifted and shifted by them, the water pixel shaders
   * bend their normals and draw the whitecaps. A map-wide field from the simulation's shore field (depth, distance to
   * land, fetch of the wind) calms shallow water, lakes and lee shores, and the water next to a hull stays at the sea's
   * level so hulls are not hidden. Render only. Direct3D 12 and Vulkan; off by default.
   * docs/graphics/WATER_SIMULATION.md, "The ocean".
   */
  extern int ren_WaterOcean;

  /**
   * Whether the water effect should carry the ocean patch when it is built (the switch, on an API that has it).
   */
  bool OceanWanted(scfa::gal::DeviceApi api);

  /**
   * Rebuilds the water effect when `ren_WaterOcean` no longer matches the effect that was built: returns true when it
   * did, and the caller makes the terrain (and with it the water surface) again, as for the terrain.fx patch.
   */
  bool ApplyOceanLive();

  /**
   * The ocean runs: switched on, and the water effect has its patch.
   */
  bool OceanActive();

  /**
   * The water effect was built while the ocean was `wanted` (OceanWanted), and has the ocean patch or not.
   */
  void SetOceanPatched(bool wanted, bool patched);

  /**
   * A surface hull this frame (WaterMeshFeed): the ocean keeps the water around it at the sea's level.
   */
  void OceanNoteHull(float x, float z, float radius);

  /**
   * The open-water field (amplitude per 2 x 2 unit block), from the shore field the simulation made: `shore` is the
   * distance to land of each height sample followed by the fetch of the wind (ShoreField.h).
   */
  void BuildOceanField(
    const std::vector<float>& shore,
    std::uint32_t samplesX,
    std::uint32_t samplesZ,
    const std::function<bool(float, float, float&)>& levelAt,
    const std::function<float(float, float)>& groundAt
  );

  /**
   * One frame of the ocean (inside StepWaterSimulation, with its output state saved): the spectrum is made again when
   * the seed or the switches change, the cascades are moved to `time` and transformed.
   */
  void StepOcean(
    scfa::gal::Device& device,
    float time,
    float seed,
    float windAngle,
    float cameraHeight,
    float centreX,
    float centreZ
  );

  /**
   * Switches the ocean off in the effect (no water, the simulation off).
   */
  void OceanOff();

  void ReleaseOcean();

  /**
   * water2.fx after PatchWaterSimulation: the grid lift, the normals and the whitecaps of the ocean.
   */
  SimPatchResult PatchWaterOcean(std::string& source);
  /**
   * water_hd.fx after PatchWaterDetail: the normals and the whitecaps of the ocean in WaterHdPS.
   */
  SimPatchResult PatchWaterDetailOcean(std::string& source);
} // namespace moho::water
