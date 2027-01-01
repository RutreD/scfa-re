// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho::lights
{
  /**
   * Added in our engine implementation (ren_DynLightsUnits): how a light sits on units and props (LightEffectPatch adds
   * it to mesh.fx).
   */
  inline constexpr const char* kMeshOverSource = R"HLSL(
float4 dynMesh = float4(0.8, 0.3, 0.0, 0.0);   // x: how much of its own colour's brightness a light may add to a surface; y: the same for what the surface mirrors, of half of white more than that; x 0: a soft limit at five times white only

// What the lights add to a surface of the colour `albedo`: `shine` is the light it scatters, `mirror` what it mirrors.
// Both are held to the surface's own brightness by one factor for all channels, so a hull between many beams keeps its
// plates and its colour instead of turning into one flat colour. A weak light is hardly changed.
float3 MeshLightsOver(float3 albedo, float3 shine, float3 mirror)
{
    float shone = max(shine.x, max(shine.y, shine.z));
    float mirrored = max(mirror.x, max(mirror.y, mirror.z));
    if (dynMesh.x <= 0.0)
    {
        float3 total = shine + mirror;
        return total / (1.0 + 0.2 * max(total.x, max(total.y, total.z)));
    }
    float own = clamp(max(albedo.x, max(albedo.y, albedo.z)), 0.2, 1.0);
    float room = dynMesh.x * own;
    float mirrorRoom = dynMesh.y * (0.5 + own);
    return shine * (room / sqrt(room * room + shone * shone)) + mirror * (mirrorRoom / sqrt(mirrorRoom * mirrorRoom + mirrored * mirrored));
}
)HLSL";
} // namespace moho::lights
