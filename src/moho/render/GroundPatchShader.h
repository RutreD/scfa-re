// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/render/ExactNoise.h"

// HLSL shared by what is laid on the ground (WreckGround, HitMarks, UnitWet), put before their own source: noise, the
// heightfield copy (GroundHeights), a grid that lies on it and SkySim's sun on the ground.

namespace moho
{
  inline constexpr char kGroundPatchShaderSource[] = R"hlsl(
StructuredBuffer<uint> TerrainHeights : register(t1); // two 16-bit samples per element, row by row
StructuredBuffer<float4> SunOnGround : register(t3);  // SkySim's: the clouds' darkening, whether the sun gets there

)hlsl" SCFA_EXACT_NOISE_HLSL R"hlsl(
// Whole numbers too, for places that are no lattice: takes steps of 1 / 1024.
float Hash(float3 p)
{
    uint3 v = asuint(int3(floor(p * 1024.0 + 0.5))) * 1664525u + 1013904223u;
    v += v.yzx * v.zxy;
    v ^= v >> 16u;
    v += v.yzx * v.zxy;
    return float(v.x >> 8u) * (1.0 / 16777216.0);
}

float Noise(float2 p, float seed)
{
    const float2 i = floor(p);
    const float2 f = p - i;
    const float2 u = f * f * (3.0 - 2.0 * f);
    const float4 h = ExactCorners(i + floor(seed * 64.0 + 0.25) * float2(1.0, 7.0)); // a place of its own for each seed
    return lerp(lerp(h.x, h.y, u.x), lerp(h.z, h.w, u.x), u.y);
}

// Three turned octaves, 0..1: no lattice shows.
float Cloud(float2 p, float seed)
{
    const float2x2 turn = float2x2(1.62, 1.26, -1.26, 1.62);
    float sum = Noise(p, seed) * 0.53;
    p = mul(turn, p) + 7.3;
    sum += Noise(p, seed + 1.7) * 0.30;
    p = mul(turn, p) + 3.1;
    return sum + Noise(p, seed + 5.9) * 0.17;
}

// `field` has the samples across and down, then the world units between them.
float FieldHeight(int2 cell, float4 field)
{
    cell = clamp(cell, int2(0, 0), int2(field.xy) - 1);
    const uint index = (uint)cell.y * (uint)field.x + (uint)cell.x;
    const uint pair = TerrainHeights[index >> 1];
    return (float)(((index & 1) != 0) ? (pair >> 16) : (pair & 0xFFFF)) * 0.0078125;
}

float FieldHeightAt(float2 world, float4 field)
{
    const float2 xz = world / field.z;
    const float2 base = floor(xz);
    const float2 f = xz - base;
    const int2 c = int2(base);
    return lerp(lerp(FieldHeight(c, field), FieldHeight(c + int2(1, 0), field), f.x),
                lerp(FieldHeight(c + int2(0, 1), field), FieldHeight(c + int2(1, 1), field), f.x), f.y);
}

// A vertex of a grid of `side` by `side` cells laid on the heightfield's own samples round `at`, so it follows the
// ground as the terrain does: `over` higher, then a hair towards the eye. False for a cell out of `reach`.
bool GroundGrid(uint vertex, uint side, float2 at, float reach, float over, float3 eye, float4 field, out float2 xz,
                out float3 world)
{
    static const uint2 kCorner[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint quad = vertex / 6;
    const float size = max(1.0, ceil((2.0 * reach + 1.0) / (float)side));
    const float2 cell = floor(at - reach) + float2(quad % side, quad / side) * size;
    xz = cell + float2(kCorner[vertex % 6]) * size;
    world = float3(xz.x, FieldHeightAt(xz, field) + over, xz.y);
    const float3 toEye = eye - world;
    const float away = length(toEye);
    world += toEye / max(away, 0.001) * (0.03 + 0.002 * away);
    return !any(cell > at + reach);
}

// The sun on the ground at a pixel, 0..1: SkySim's, or all of it when there is none (`known` 0).
float SunAt(int2 pixel, float4 view, float known)
{
    if (known < 0.5) {
        return 1.0;
    }
    const int2 size = int2(ceil(view.zw * 0.5));
    const int2 cell = clamp((pixel - int2(view.xy)) / 2, int2(0, 0), size - 1);
    const float2 sun = SunOnGround[cell.y * size.x + cell.x].xy;
    return sun.y * (1.0 - sun.x);
}
)hlsl";
} // namespace moho
