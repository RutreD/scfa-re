// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for `ren_DynamicLights` (DynamicLights.cpp). `LightsCS` runs at half resolution: each sample rebuilds its
// world position from the bound depth (`SceneDepth`, as AmbientOcclusionShader.h does) and its normal from the
// neighbouring depths, sums the lights that reach it (a smooth falloff to the light's radius, softened by the angle
// to the surface) and writes {light, camera distance}. `LightsOverPS` blurs those samples with a depth-aware 4x4 filter
// and puts the light over a copy of the frame within the room left up to white; without a copy `LightsCompositePS`
// outputs the light, which the composite's blend (GpuBlend::Brighten) turns into colour * (1 + light).
//
// With `SCFA_LIGHT_LAYER` defined, and the helpers of RayPointsShader.h and LightLayerShader.h in front, `LightsCS`
// adds the light to the points of the light layer (`ren_LightLayer`) instead, which draws it.

#include "moho/render/lights/NightLimitShader.h"

namespace moho
{
  inline constexpr int kDynamicLightSlots = 96;
  /**
   * Added in our engine implementation (ren_DynamicLightTiles): the view in tiles, one bit each, a row in two words.
   */
  inline constexpr int kDynamicLightTileColumns = 64;
  inline constexpr int kDynamicLightTileRows = 40;
  inline constexpr int kDynamicLightTileWords = kDynamicLightTileRows * 2;

  inline constexpr char kDynamicLightsShaderSource[] = SCFA_NIGHT_LIMIT_HLSL R"hlsl(
cbuffer LightConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position: world = p.xyz / p.w + Eye.xyz (EyeRelative.h)
    float4 ViewRect;   // origin and size of the view, in target pixels
    float4 BufferSize; // samples across and down, then their reciprocals
    float4 Eye;        // camera position, then the number of lights
    float4 Params;     // the brightest a pixel gets (1 + this), a test light's radius at the view's centre (0: none), the share of the room up to white a light may fill, white (LightsOverPS)
    float4 Limits;     // how much brighter than itself a light may make a pixel (LightsOverPS); the side of a screen tile in pixels (0: no tiles); above 0 for the tiles' check picture; how fast that first share falls on bright pixels
    float4 Lights[192]; // per light: position and radius; colour times intensity, unused
    uint4 DrawTiles[20];    // one bit per tile of the view (64 across, a row in two words): a light can change its pixels
    uint4 ComputeTiles[20]; // those tiles and the ones around them: their samples are computed
    float4 Night;           // how much more light open ground has at noon than now, per colour (0: day); unused
#ifdef SCFA_LIGHT_LAYER
    float4 RayGrid;         // the layer's points (RayPointsShader.h)
#endif
};

uint TileWord(uint2 tile)
{
    return min(tile.y, 39u) * 2u + (min(tile.x, 63u) >> 5);
}

bool DrawTile(uint2 tile)
{
    const uint word = TileWord(tile);
    return ((DrawTiles[word >> 2][word & 3u] >> (min(tile.x, 63u) & 31u)) & 1u) != 0u;
}

bool ComputeTile(uint2 tile)
{
    const uint word = TileWord(tile);
    return ((ComputeTiles[word >> 2][word & 3u] >> (min(tile.x, 63u) & 31u)) & 1u) != 0u;
}

#ifdef SCFA_LIGHT_LAYER
RWStructuredBuffer<uint4> LightTerms : register(u0);
#else
RWStructuredBuffer<float4> LightTerms : register(u0);
#endif
StructuredBuffer<float4> LightInput : register(t0);
Texture2D<float4> Frame : register(t4); // LightsOverPS: a copy of the frame so far
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);

float3 WorldPosition(int2 pixel, float depth)
{
    const float2 local = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
    const float4 world = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, depth, 1.0), InverseViewProjection);
    return world.xyz / world.w + Eye.xyz;
}

float3 WorldPositionAt(int2 pixel)
{
    const int2 low = int2(ViewRect.xy);
    const int2 high = low + int2(ViewRect.zw) - 1;
    pixel = clamp(pixel, low, high);
    return WorldPosition(pixel, SceneDepth.Load(int3(pixel, 0)));
}

// Of the two neighbours on one axis, the one on the same surface: the smaller step.
float3 Tangent(float3 center, int2 pixel, int2 step)
{
    const float3 forward = WorldPositionAt(pixel + step) - center;
    const float3 backward = center - WorldPositionAt(pixel - step);
    const float ahead = dot(forward, forward);
    const float behind = dot(backward, backward);
    // At the view's edge one neighbour is clamped onto the pixel itself, a zero step: take the other one (a zero
    // tangent made the normal 0/0, NaN, on the view's left column and top row).
    if (behind <= 1.0e-12) {
        return forward;
    }
    if (ahead <= 1.0e-12) {
        return backward;
    }
    return ahead < behind ? forward : backward;
}

[numthreads(8, 8, 1)]
void LightsCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) {
        return;
    }
#ifdef SCFA_LIGHT_LAYER
    const uint2 local = uint2(RayPointPixel(int2(id.xy), RayGrid, int2(ViewRect.zw)));
#else
    const uint2 local = id.xy * 2u;
#endif
    // No light reaches this tile or the ones around it: nothing reads its samples, and the layer's points hold none.
    if (Limits.y > 0.0 && !ComputeTile(local / (uint)Limits.y)) {
        return;
    }
    const uint index = id.y * (uint)BufferSize.x + id.x;
    const int2 pixel = int2(ViewRect.xy) + int2(local);
    const float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0 || depth >= 1.0) {
#ifndef SCFA_LIGHT_LAYER
        LightTerms[index] = float4(0.0, 0.0, 0.0, 1.0e9);
#endif
        return;
    }
    const float3 center = WorldPosition(pixel, depth);
#ifdef SCFA_LIGHT_LAYER
    const float3 normal = LayerNormal(LightTerms[index].x);
#else
    const float3 across = cross(Tangent(center, pixel, int2(2, 0)), Tangent(center, pixel, int2(0, 2)));
    float3 normal = (dot(across, across) > 1.0e-20) ? normalize(across) : float3(0.0, 1.0, 0.0);
    if (dot(normal, Eye.xyz - center) < 0.0) {
        normal = -normal;
    }
#endif
    float3 sum = 0.0;
    if (Params.y > 0.0) {
        // ren_DynamicLightTest: a white light on whatever the view's centre shows.
        const int2 middle = int2(ViewRect.xy + ViewRect.zw * 0.5);
        const float3 test = WorldPositionAt(middle) + float3(0.0, 2.0, 0.0);
        const float d = length(test - center);
        if (d < Params.y) {
            const float falloff = 1.0 - d / Params.y;
            sum += falloff * falloff;
        }
    }
    const int count = min((int)Eye.w, 96);
    [loop]
    for (int i = 0; i < count; ++i) {
        const float4 light = Lights[i * 2];
        const float3 toLight = light.xyz - center;
        const float d2 = dot(toLight, toLight);
        const float r2 = light.w * light.w;
        if (d2 >= r2) {
            continue;
        }
        const float d = sqrt(d2);
        float falloff = 1.0 - d / light.w;
        falloff *= falloff;
        // Facing the light gets it all, facing away a quarter (the flash fills the air around it).
        const float facing = saturate(dot(normal, toLight / max(d, 0.001))) * 0.75 + 0.25;
        sum += Lights[i * 2 + 1].rgb * falloff * facing;
    }
#ifdef SCFA_LIGHT_LAYER
    LightTerms[index].w = LayerColor(sum);
#else
    LightTerms[index] = float4(sum, length(center - Eye.xyz));
#endif
}

float4 LightsCompositeVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float3 CompositeLight(float4 position)
{
    const int2 size = int2(BufferSize.xy);
    const float2 local = floor(position.xy) - ViewRect.xy;
    const float2 at = local * 0.5;
    const int2 nearest = clamp(int2(at), int2(0, 0), size - 1);
    const float reference = LightInput[nearest.y * size.x + nearest.x].w;

    float3 total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(int2(floor(at)) + int2(x, y), int2(0, 0), size - 1);
            const float4 term = LightInput[cell.y * size.x + cell.x];
            const float2 d = at - float2(cell);
            const float near = saturate(1.0 - abs(term.w - reference) / (reference * 0.03 + 0.05));
            const float w = exp(-0.5 * dot(d, d)) * near + 1.0e-4;
            total += term.rgb * w;
            weight += w;
        }
    }
    return min(total / weight, Params.x);
}

// A pixel no light can reach keeps the colour it has: the light there is zero, which both outputs turn into the
// pixel's own colour. True for the check picture (Limits.z), which draws such a pixel to show that its light is zero.
bool SkipUnlitTile(float4 position)
{
    if (Limits.y > 0.0 && !DrawTile(uint2(max(floor(position.xy) - ViewRect.xy, 0.0)) / (uint)Limits.y)) {
        if (Limits.z <= 0.0) {
            discard;
        }
        return true;
    }
    return false;
}

// The blend makes it colour * light + colour; the target clamps the output to 0..1, so the brightest a pixel gets is
// twice its colour.
float4 LightsCompositePS(float4 position : SV_Position) : SV_Target
{
    const bool unlit = SkipUnlitTile(position);
    const float3 light = CompositeLight(position);
    if (unlit && any(light > 0.0)) {
        return float4(4.0, 0.0, 4.0, 1.0); // check picture: a skipped pixel that has light
    }
    return float4(light, 1.0);
}

// With a copy of the frame: the light on the pixel's own colour, filling the room between it and white smoothly and
// never more than Params.z of it, so bright ground does not turn white under a flash and the effect stays visible. Held
// to Limits.x of the pixel's own brightness as the terrain's lights are, so it stays in step with the exposure. By
// night the pixel is dark because its light is gone: a light shines on the colour it has at noon and may take it there
// (NightLimit), a faint one less so, which leaves the ground between the lights dark.
float4 LightsOverPS(float4 position : SV_Position) : SV_Target
{
    const bool unlit = SkipUnlitTile(position);
    const float3 lit = Frame.Load(int3(position.xy, 0)).rgb;
    const float3 light = CompositeLight(position);
    if (unlit && any(light > 0.0)) {
        return float4(1.0, 0.0, 1.0, 1.0); // check picture: a skipped pixel that has light
    }
    const float litTop = max(lit.x, max(lit.y, lit.z));
    float3 own = lit * (1.0 + Night.rgb);
    float ownTop = max(own.x, max(own.y, own.z));
    own *= min(max(litTop, 0.8) / max(ownTop, 0.0001), 1.0); // what glows by itself is no brighter by day
    ownTop = min(ownTop, max(litTop, 0.8));
    const float glow = max(light.x, max(light.y, light.z));
    const float2 limit = NightLimit(ownTop, litTop);
    const float3 added = NightColour(lerp(lit, own, glow / (glow + 2.0)) * light, limit.y);
    const float top = max(added.x, max(added.y, added.z));
    const float share = Limits.x / (1.0 + Limits.w * litTop * litTop);
    const float room = min(Params.z * max(Params.w - litTop, 0.0), max(share * max(litTop, 0.2), limit.x - litTop));
    const float fill = NightFill(top, room, limit.y);
    return float4(lit + added * (fill / max(top, 0.0001)), 1.0);
}
)hlsl";
} // namespace moho
