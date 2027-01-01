// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_TaaMotion): how a shader finds where a point of a unit that moves was a frame
// ago (UpscaleMovers). It goes before the text of each upscaler that asks.

namespace scfa::gal
{
  inline constexpr char kMoversShaderSource[] = R"hlsl(
struct MovingUnit
{
    float4 ToBox[3];  // a point relative to the camera, in the unit's box: -1 to 1 along each side
    float4 Before[3]; // where that point was a frame ago, relative to this frame's camera
    float4 Ground;    // how high the ground lies in the box at its corners (-x -z, +x -z, -x +z, +x +z); it stands still
};
StructuredBuffer<MovingUnit> Units : register(t2);
StructuredBuffer<uint> UnitTiles : register(t3); // a square's first entry << 8 | its number of them; then the entries

// Where the point `seen`, in the pixel `at` of the view, was a frame ago, both relative to this frame's camera; false
// when it is on no unit that moved. `grid`: the side of a square of UnitTiles in pixels, and the squares in a row.
bool WasOnUnit(float3 seen, uint2 at, float4 grid, out float3 before)
{
    const float4 p = float4(seen, 1.0);
    before = seen;
    const uint tile = UnitTiles[(at.y / (uint)grid.x) * (uint)grid.y + at.x / (uint)grid.x];
    const uint first = tile >> 8;
    const uint end = first + (tile & 0xFFu);
    [loop]
    for (uint index = first; index < end; ++index) {
        const MovingUnit unit = Units[UnitTiles[index]];
        const float3 own = float3(dot(unit.ToBox[0], p), dot(unit.ToBox[1], p), dot(unit.ToBox[2], p));
        const float2 along = own.xz * 0.5 + 0.5;
        const float ground = lerp(lerp(unit.Ground.x, unit.Ground.y, along.x), lerp(unit.Ground.z, unit.Ground.w, along.x), along.y);
        if (all(abs(own) <= 1.0) && own.y > ground) {
            before = float3(dot(unit.Before[0], p), dot(unit.Before[1], p), dot(unit.Before[2], p));
            return true;
        }
    }
    return false;
}
)hlsl";
} // namespace scfa::gal
