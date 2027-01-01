// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho::lights
{
  /**
   * Added in our engine implementation: how a light sits on the water (LightEffectPatch adds it to water2.fx).
   */
  inline constexpr const char* kWaterOverSource = R"HLSL(
float4 dynWater = float4(0.8, 0.0, 1.0, 0.5);   // x: how much brighter than its own look a light may make the water; y: how fast that share falls on bright water, times the square of its brightness; z: white (above 1 when the HDR pass maps the frame); w: the share of the room up to white the glints may fill

// What the lights add to water that looks like `water`: `scatter` is the light that comes back out of it, `glint` what
// its waves mirror. The scattered light is held to the water's own brightness, as the ground holds it, and nears that
// limit slowly, so a light still falls off from its middle instead of ending in a disc of one colour. The glints are
// small and may be brighter, but never fill the room up to white.
float3 WaterLightsOver(float3 water, float3 scatter, float3 glint)
{
    float top = max(water.x, max(water.y, water.z));
    float scattered = max(scatter.x, max(scatter.y, scatter.z));
    float room = min(0.7 * max(dynWater.z - top, 0.0), dynWater.x / (1.0 + dynWater.y * top * top) * max(top, 0.2));
    float3 added = scatter * (room / max(room + scattered, 0.0001));
    float mirrored = max(glint.x, max(glint.y, glint.z));
    float left = dynWater.w * max(dynWater.z - top - room, 0.0);
    return added + glint * (left / max(left + mirrored, 0.0001));
}
)HLSL";
} // namespace moho::lights
