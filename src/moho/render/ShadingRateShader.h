// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_ShadingRate): see ShadingRate.h.
//
// A thread works out four tiles, one word of the result. Sixteen points of a tile must all lie whole under snow. The
// map's heights tell that, also behind a tree or a unit: not on steep land nor in the strip the waves wash
// (WeatherSnowPatch). Where a point lies comes from the distances the last frame showed (the history of ren_Taa).

#include "moho/render/ExactNoise.h"
#include "moho/render/WeatherSnowDrift.h"

namespace moho
{
  inline constexpr char kShadingRateShaderSource[] = SCFA_EXACT_NOISE_HLSL SCFA_WEATHER_SNOW_DRIFT_HLSL R"hlsl(
cbuffer ShadingRateConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // this frame's camera without its position (EyeRelative.h)
    float4 ViewW;    // this frame's view-projection w column
    float4 Eye;      // this frame's camera position; w: the rate of a tile whole under snow
    float4 View;     // size of the history; last pixels at its far edges
    float4 Drawn;    // where in the target the world is drawn, and its size
    float4 Snow;     // the water's level, the map's size; w: how much snow lies, 0..1
    uint4 Tiles;     // tiles across and down, words a row, pixels a side of a tile
};

StructuredBuffer<float> HistoryDistanceIn : register(t0);
StructuredBuffer<uint> Heights : register(t1); // two 16-bit samples a word, row by row
RWStructuredBuffer<uint> RatesOut : register(u0);

// The point the last frame showed at `at` (history pixels), as this frame's camera sees it there.
bool WorldAt(float2 at, out float3 world)
{
    world = 0.0;
    const int2 cell = clamp(int2(at), int2(0, 0), int2(View.zw));
    const float far = HistoryDistanceIn[(uint)cell.y * (uint)View.x + (uint)cell.x];
    if (!(far > 0.0) || far > 1.0e6) {
        return false;
    }
    const float2 share = at / View.xy;
    const float4 ray = mul(float4(share.x * 2.0 - 1.0, 1.0 - share.y * 2.0, 0.5, 1.0), InverseViewProjection);
    const float3 along = ray.xyz / ray.w;
    const float depth = dot(along, ViewW.xyz);
    if (abs(depth) < 1.0e-6) {
        return false;
    }
    world = Eye.xyz + along * (far / depth);
    return true;
}

float HeightAt(int2 cell)
{
    cell = clamp(cell, int2(0, 0), int2(Snow.yz) - 1);
    const uint index = (uint)cell.y * (uint)Snow.y + (uint)cell.x;
    const uint pair = Heights[index >> 1];
    return float((index & 1) != 0 ? pair >> 16 : pair & 0xFFFFu) * 0.0078125;
}

bool UnderSnow(float2 at)
{
    float3 world;
    if (!WorldAt(at, world) || any(world.xz < 0.0) || any(world.xz > Snow.yz - 1.0)) {
        return false;
    }
    const int2 cell = int2(world.xz + 0.5);
    const float4 beside = float4(HeightAt(cell - int2(1, 0)), HeightAt(cell + int2(1, 0)), HeightAt(cell - int2(0, 1)),
                                 HeightAt(cell + int2(0, 1)));
    const float4 corners = float4(HeightAt(cell - 1), HeightAt(cell + int2(1, -1)), HeightAt(cell + int2(-1, 1)),
                                  HeightAt(cell + 1));
    const float steep = dot(beside.yw - beside.xz, beside.yw - beside.xz);
    // The snow goes by the height of each pixel, and a bank falls off between the points looked at: the lowest ground
    // round this one, and on a slope one world unit further down it.
    const float4 low = min(beside, corners);
    const float lowest = min(HeightAt(cell), min(min(low.x, low.y), min(low.z, low.w))) - 0.5 * sqrt(steep);
    // The waves keep a strip bare, at its widest where the relief of the ground's layers is strongest: that relief is
    // not known here. Room for the drift between two of the tile's points on top of what makes the snow whole.
    const float snowed =
        WeatherSnowPatch(lowest - Snow.x, WeatherSnowShoreBand, 1.0, 1.0 - Snow.w, WeatherSnowDrift(world.xz));
    // No steeper than a normal's height of 0.92: from there on the relief of the ground's layers can keep rock bare
    // (WeatherSnowGround).
    return snowed >= 1.15 && steep < 0.72;
}

[numthreads(8, 8, 1)]
void ShadingRateCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= Tiles.z || id.y >= Tiles.y) {
        return;
    }
    const float side = float(Tiles.w);
    uint word = 0;
    [loop]
    for (uint i = 0; i < 4; ++i) {
        const uint2 tile = uint2(id.x * 4 + i, id.y);
        const float2 middle = (float2(tile) + 0.5) * side - Drawn.xy;
        bool whole = tile.x < Tiles.x && all(middle > -0.5 * side) && all(middle < Drawn.zw + 0.5 * side);
        [loop]
        for (uint n = 0; n < 16 && whole; ++n) {
            const float2 at = middle + (float2(n % 4, n / 4) - 1.5) * (side * 0.25);
            whole = UnderSnow(clamp(at * (View.xy / Drawn.zw), float2(0.0, 0.0), View.zw));
        }
        word |= whole ? (uint)Eye.w << (i * 8) : 0;
    }
    RatesOut[id.y * Tiles.z + id.x] = word;
}
)hlsl";
} // namespace moho
