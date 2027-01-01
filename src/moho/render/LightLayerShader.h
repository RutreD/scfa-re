// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL of `ren_LightLayer` (LightLayer.h). `kLightLayerShaderHelpers` goes after RayPointsShader.h's helpers in front
// of a pass's own source, together with `#define SCFA_RAY_POINTS 1` and `#define SCFA_LIGHT_LAYER 1`: the kernels of
// ambient light, the lamps and bounce light then write into one buffer. `kLightLayerShaderSource`, after the same
// helpers and QuadShare.h's, is the pass that puts the layer on the frame.
//
// A point of the layer, one uint4:
//   x  its surface's facing on an octahedron, 10 bits an axis; how rough the depth is around it, 4 bits; the ambient
//      light it keeps, 8 bits
//   y  its camera distance as a half float; its surface's plane over that distance, 16 bits signed
//   z  bounce light, w the lamps' light: red and green as floats of 11 bits, blue of 10
// After the points come the depths of their blocks' pixels (RayDepthSlot). Whoever writes the first term writes x and y
// and zeroes the rest: AoCS, or LayerSurfaceCS without traced ambient light.
//
// `kLightLayerFusedShaderSource` (`ren_LightFuse`), after all of those, puts the clouds' shadows (SkySimShader.h) on
// the frame in the same draw, and leaves out the points where none of the sixteen around a pixel holds any light.

#include <cstdint>

#include "moho/render/lights/NightLimitShader.h"

namespace moho
{
  inline constexpr char kLightLayerShaderHelpers[] = SCFA_NIGHT_LIMIT_HLSL R"hlsl(
uint LayerSurface(float3 normal, float rough, float ambient)
{
    const float3 n = normal / (abs(normal.x) + abs(normal.y) + abs(normal.z));
    const float2 folded = (1.0 - abs(n.yx)) * float2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    const float2 flat = (n.z >= 0.0) ? n.xy : folded;
    const uint2 bits = uint2(round(saturate(flat * 0.5 + 0.5) * 1022.0)); // 511 is 0: level ground is exact
    return bits.x | (bits.y << 10) | ((uint)round(saturate(rough) * 15.0) << 20) |
        ((uint)round(saturate(ambient) * 255.0) << 24);
}

float3 LayerNormal(uint surface)
{
    const float2 flat = float2(surface & 1023u, (surface >> 10) & 1023u) * (2.0 / 1022.0) - 1.0;
    float3 n = float3(flat, 1.0 - abs(flat.x) - abs(flat.y));
    const float fold = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -fold : fold, n.y >= 0.0 ? -fold : fold);
    return normalize(n);
}

float LayerAmbient(uint surface)
{
    return (surface >> 24) * (1.0 / 255.0);
}

// The point at `seen` from the camera, `distance` away, with no other light yet.
uint4 LayerPoint(float3 normal, float rough, float ambient, float3 seen, float distance)
{
    const uint surface = LayerSurface(normal, rough, ambient);
    const uint held = f32tof16(clamp(distance, 0.01, 65000.0));
    const float plane = clamp(dot(LayerNormal(surface), seen) / f16tof32(held), -1.0, 1.0);
    return uint4(surface, held | ((uint)((int)round(plane * 32767.0)) << 16), 0, 0);
}

// The sky: a plane no pixel lies on, at the farthest distance.
uint4 LayerSky()
{
    return uint4(LayerSurface(float3(0.0, 1.0, 0.0), 0.0, 1.0), f32tof16(65000.0) | (32767u << 16), 0, 0);
}

// How much a point counts for the pixel at `seen` (RayPointWeight).
float LayerWeight(uint2 stored, float3 seen, float reference, float spacing)
{
    const float distance = f16tof32(stored.y & 0xFFFFu);
    const float plane = ((int)stored.y >> 16) * (1.0 / 32767.0) * distance;
    return RayPointWeightOn(LayerNormal(stored.x), ((stored.x >> 20) & 15u) * (1.0 / 15.0), plane, distance, seen,
                            min(reference, 65000.0), spacing);
}

// A light's colour in 32 bits, rounded to the nearest: a half float without its sign and last 4 (blue 5) bits.
uint LayerColor(float3 light)
{
    const uint3 halves = f32tof16(clamp(light, 0.0, 60000.0));
    return ((halves.x + 8u) >> 4) | (((halves.y + 8u) >> 4) << 11) | (((halves.z + 16u) >> 5) << 22);
}

float3 LayerLight(uint stored)
{
    return f16tof32(uint3((stored & 0x7FFu) << 4, ((stored >> 11) & 0x7FFu) << 4, (stored >> 22) << 5));
}

// The lamps' `light` on the colour `lit`, as LightsOverPS puts it there: within the room between the colour and white.
// `limits` are the most light, the share of the room a light may fill, white, and the most a light may add to a pixel
// over its own brightness; `bright` how fast that last share falls on bright pixels, then how much more light open
// ground has at noon than now (LightsOverPS's Night).
float3 LayerLampsOver(float3 lit, float3 light, float4 limits, float4 bright)
{
    float3 own = lit * (1.0 + bright.yzw);
    const float litTop = max(lit.x, max(lit.y, lit.z));
    float ownTop = max(own.x, max(own.y, own.z));
    own *= min(max(litTop, 0.8) / max(ownTop, 0.0001), 1.0);
    ownTop = min(ownTop, max(litTop, 0.8));
    light = min(light, limits.x);
    const float glow = max(light.x, max(light.y, light.z));
    const float2 limit = NightLimit(ownTop, litTop);
    const float3 added = NightColour(lerp(lit, own, glow / (glow + 2.0)) * light, limit.y);
    const float top = max(added.x, max(added.y, added.z));
    const float share = limits.w / (1.0 + bright.x * litTop * litTop);
    const float room = min(limits.y * max(limits.z - litTop, 0.0), max(share * max(litTop, 0.2), limit.x - litTop));
    const float fill = NightFill(top, room, limit.y);
    return lit + added * (fill / max(top, 0.0001));
}
)hlsl";

  inline constexpr char kLightLayerShaderSource[] = R"hlsl(
cbuffer LayerConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position: the place from the camera is p.xyz / p.w (EyeRelative.h)
    float4 ViewRect;   // origin and size of the view, in target pixels
    float4 BufferSize; // points across and down, then their reciprocals
    float4 Params;     // 1 when the frame holds no more than 1 (8 bits a channel); 1 when CloudShade holds the clouds'
                       // shadows, 1 when LayerOpen is filled (ren_LightFuse); unused
    float4 RayGrid;    // the points' grid (RayPointsShader.h)
    float4 Lamps;      // LayerLampsOver's limits
    float4 LampsBright; // its falloff on bright pixels, and how much more light open ground has at noon
};

RWStructuredBuffer<uint4> LayerTerms : register(u0);
StructuredBuffer<uint4> LayerInput : register(t0);
Texture2D<float4> Frame : register(t4); // LayerOverPS: a copy of the frame without the layer's light
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);

// From the camera.
float3 SeenPosition(int2 pixel, float depth)
{
    const float2 local = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
    const float4 world = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, depth, 1.0), InverseViewProjection);
    return world.xyz / world.w;
}

float3 SeenPositionAt(int2 pixel)
{
    const int2 low = int2(ViewRect.xy);
    const int2 high = low + int2(ViewRect.zw) - 1;
    pixel = clamp(pixel, low, high);
    return SeenPosition(pixel, SceneDepth.Load(int3(pixel, 0)));
}

// Of the two neighbours on one axis, the one on the same surface: the smaller step, and never the pixel itself, which a
// neighbour past the view's edge is.
float3 Tangent(float3 center, float3 before, float3 after)
{
    const float3 forward = after - center;
    const float3 backward = center - before;
    const float ahead = dot(forward, forward);
    const float behind = dot(backward, backward);
    if (behind <= 1.0e-12) {
        return forward;
    }
    if (ahead <= 1.0e-12) {
        return backward;
    }
    return ahead < behind ? forward : backward;
}

float Bend(float3 center, float3 before, float3 after)
{
    return length((before + after) * 0.5 - center) / (length(after - before) + 1.0e-4);
}

// The points' surfaces and their blocks' depths, where no traced ambient light wrote them: as AoCS does.
[numthreads(8, 8, 1)]
void LayerSurfaceCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) {
        return;
    }
    const uint index = id.y * (uint)BufferSize.x + id.x;
    const uint step = (uint)RayGrid.x;
    const uint each = RayDepthsEach(step);
    const uint first = (uint)BufferSize.x * (uint)BufferSize.y + index * each;
    const int2 corner = int2(ViewRect.xy) + int2(id.xy * step);
    const int2 high = int2(ViewRect.xy) + int2(ViewRect.zw) - 1;
    for (uint slot = 0; slot < each; ++slot) {
        float4 depths = 0.0;
        [unroll]
        for (uint i = 0; i < 4; ++i) {
            const uint at = slot * 4 + i;
            depths[i] = SceneDepth.Load(int3(min(corner + int2(at % step, at / step), high), 0));
        }
        LayerTerms[first + slot] = asuint(depths);
    }
    const int2 pixel = int2(ViewRect.xy) + RayPointPixel(int2(id.xy), RayGrid, int2(ViewRect.zw));
    const float depth = SceneDepth.Load(int3(pixel, 0));
    if (depth <= 0.0 || depth >= 1.0) {
        LayerTerms[index] = LayerSky();
        return;
    }
    const float3 center = SeenPosition(pixel, depth);
    const float3 left = SeenPositionAt(pixel - int2(2, 0));
    const float3 right = SeenPositionAt(pixel + int2(2, 0));
    const float3 up = SeenPositionAt(pixel - int2(0, 2));
    const float3 down = SeenPositionAt(pixel + int2(0, 2));
    const float3 across = cross(Tangent(center, left, right), Tangent(center, up, down));
    float3 normal = (dot(across, across) > 1.0e-20) ? normalize(across) : float3(0.0, 1.0, 0.0);
    if (dot(normal, center) > 0.0) {
        normal = -normal;
    }
    const float rough = saturate((min(Bend(center, left, right), Bend(center, up, down)) - 0.15) / 0.25);
    LayerTerms[index] = LayerPoint(normal, rough, 1.0, center, length(center));
}

float4 LayerVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// The layer's light at a pixel, from the 4x4 points around it, those on its own surface alone where there are any.
void LayerAt(float4 position, out float ambient, out float3 lamps, out float3 bounce)
{
    ambient = 1.0;
    lamps = 0.0;
    bounce = 0.0;
    const int2 size = int2(BufferSize.xy);
    const int2 view = int2(ViewRect.zw);
    const int2 local = clamp(int2(position.xy) - int2(ViewRect.xy), int2(0, 0), view - 1);
    const uint2 slot = RayDepthSlot(uint2(local), (uint)RayGrid.x, uint2(size));
    const float depth = asfloat(LayerInput[slot.x][slot.y]);
    if (depth > 0.0 && depth < 1.0) {
        const float3 seen = SeenPosition(int2(ViewRect.xy) + local, depth);
        const float reference = length(seen);
        const int2 base = int2(floor((float2(local) - RayGrid.yz) / RayGrid.x));
        // The points' columns and rows, and what each counts by how far its pixel (RayPointPixel) is from this one.
        const int4 columns = clamp(base.x + int4(-1, 0, 1, 2), 0, size.x - 1);
        const int4 rows = clamp(base.y + int4(-1, 0, 1, 2), 0, size.y - 1);
        const float4 dx = float4(local.x - min(columns * (int)RayGrid.x + (int)RayGrid.y, view.x - 1)) / RayGrid.x;
        const float4 dy = float4(local.y - min(rows * (int)RayGrid.x + (int)RayGrid.z, view.y - 1)) / RayGrid.x;
        const float4 byColumn = exp(-0.5 * dx * dx);
        const float4 byRow = exp(-0.5 * dy * dy);
        float weight = 0.0;
        ambient = 0.0;
        [unroll]
        for (uint y = 0; y < 4; ++y) {
            [unroll]
            for (uint x = 0; x < 4; ++x) {
                const uint4 stored = LayerInput[rows[y] * size.x + columns[x]];
                const float w = byColumn[x] * byRow[y] * LayerWeight(stored.xy, seen, reference, RayGrid.w);
                ambient += LayerAmbient(stored.x) * w;
                bounce += LayerLight(stored.z) * w;
                lamps += LayerLight(stored.w) * w;
                weight += w;
            }
        }
        ambient /= weight;
        bounce /= weight;
        lamps /= weight;
    }
    if (Params.x > 0.0) {
        bounce = min(bounce, 1.0); // as an 8-bit target's blend holds it
    }
}

// LayerAt for a view and a grid at even places (ren_LightLayerQuads, QuadShare.h): the 4x4 points are the same for a
// block of 2x2 pixels, so each pixel reads four of them, weighs them for the whole block, and the block adds up.
void LayerAtInQuads(float4 position, out float ambient, out float3 lamps, out float3 bounce)
{
    const int2 size = int2(BufferSize.xy);
    const int2 view = int2(ViewRect.zw);
    const uint2 place = uint2(position.xy) & 1u;
    const float2 turn = QuadTurn(place);
    const int2 corner = int2(position.xy) - int2(ViewRect.xy) - int2(place); // the block's first pixel
    const int2 local = clamp(corner + int2(place), int2(0, 0), view - 1);    // a block can reach over the view's edge
    const uint2 slot = RayDepthSlot(uint2(local), (uint)RayGrid.x, uint2(size));
    const float depth = asfloat(LayerInput[slot.x][slot.y]);
    const bool surface = depth > 0.0 && depth < 1.0;
    const float3 center = SeenPosition(int2(ViewRect.xy) + local, depth);
    // Where the block's pixels are, in QuadTotal's order; the sky at the camera, or its distance would drown the others.
    float4 seen[4];
    seen[0] = surface ? float4(center, length(center)) : 0.0;
    seen[1] = QuadBeside(seen[0], turn);
    seen[2] = QuadUnder(seen[0], turn);
    seen[3] = QuadBeside(seen[2], turn);

    // This pixel's two columns and two rows of the 4x4 points, and what each counts by how far its pixel is from the
    // block's two columns and two rows of pixels, this pixel's own first.
    const int2 step = int2((int)RayGrid.x, (int)RayGrid.x);
    const int2 base = int2(floor((float2(corner) - RayGrid.yz) / RayGrid.x)) - 1 + int2(place) * 2;
    const int2 columns = clamp(base.x + int2(0, 1), 0, size.x - 1);
    const int2 rows = clamp(base.y + int2(0, 1), 0, size.y - 1);
    const int2 across = min(columns * step + (int)RayGrid.y, view.x - 1);
    const int2 down = min(rows * step + (int)RayGrid.z, view.y - 1);
    float2 byColumn[2];
    float2 byRow[2];
    [unroll]
    for (uint side = 0; side < 2; ++side) {
        const int2 pixel = corner + int2(place ^ side);
        const float2 dx = float2(pixel.x - across) / RayGrid.x;
        const float2 dy = float2(pixel.y - down) / RayGrid.x;
        byColumn[side] = exp(-0.5 * dx * dx);
        byRow[side] = exp(-0.5 * dy * dy);
    }

    // Bounce light and what ambient light takes, which sums to exactly 0 in the open: the frame keeps every bit there.
    float4 kept[4];
    float4 lit[4]; // the lamps' light, the weights
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        kept[k] = 0.0;
        lit[k] = 0.0;
    }
    [unroll]
    for (uint y = 0; y < 2; ++y) {
        [unroll]
        for (uint x = 0; x < 2; ++x) {
            const uint4 stored = LayerInput[rows[y] * size.x + columns[x]];
            const float4 keeps = float4(LayerLight(stored.z), (255u - (stored.x >> 24)) * (1.0 / 255.0));
            const float4 lights = float4(LayerLight(stored.w), 1.0);
            [unroll]
            for (uint to = 0; to < 4; ++to) {
                const float w = byColumn[to & 1][x] * byRow[to >> 1][y] *
                    LayerWeight(stored.xy, seen[to].xyz, seen[to].w, RayGrid.w);
                kept[to] += keeps * w;
                lit[to] += lights * w;
            }
        }
    }
    const float4 allKept = QuadTotal(kept, turn);
    const float4 allLit = QuadTotal(lit, turn);
    ambient = surface ? 1.0 - allKept.w / allLit.w : 1.0;
    bounce = surface ? allKept.xyz / allLit.w : 0.0;
    lamps = surface ? allLit.xyz / allLit.w : 0.0;
    if (Params.x > 0.0) {
        bounce = min(bounce, 1.0);
    }
}

// Without lamps: half of what the frame is multiplied with (GpuBlend::MultiplyDouble), so it needs no copy.
float4 LayerFactorPS(float4 position : SV_Position) : SV_Target
{
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAt(position, ambient, lamps, bounce);
    return float4(ambient * (1.0 + bounce) * 0.5, 1.0);
}

float4 LayerFactorInQuadsPS(float4 position : SV_Position) : SV_Target
{
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAtInQuads(position, ambient, lamps, bounce);
    return float4(ambient * (1.0 + bounce) * 0.5, 1.0);
}

// Ambient light, then the lamps over what it leaves, then bounce light on both.
float4 LayerOver(float4 position, float ambient, float3 lamps, float3 bounce)
{
    float3 lit = LayerLampsOver(Frame.Load(int3(position.xy, 0)).rgb * ambient, lamps, Lamps, LampsBright);
    if (Params.x > 0.0) {
        lit = saturate(lit);
    }
    return float4(lit * (1.0 + bounce), 1.0);
}

float4 LayerOverPS(float4 position : SV_Position) : SV_Target
{
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAt(position, ambient, lamps, bounce);
    return LayerOver(position, ambient, lamps, bounce);
}

float4 LayerOverInQuadsPS(float4 position : SV_Position) : SV_Target
{
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAtInQuads(position, ambient, lamps, bounce);
    return LayerOver(position, ambient, lamps, bounce);
}
)hlsl";

  /**
   * One element of the open cells: 8 cells across and 4 down, one bit each.
   */
  inline constexpr std::uint32_t kLayerOpenAcross = 8U;
  inline constexpr std::uint32_t kLayerOpenDown = 4U;

  /**
   * Elements across or down for `points` points: a pixel can lie before the first of them, so a cell more.
   */
  [[nodiscard]] constexpr std::uint32_t LayerOpenBlocks(
    const std::uint32_t points,
    const std::uint32_t cells
  ) noexcept
  {
    return (points + cells) / cells;
  }

  /**
   * ren_LightFuse: goes after the source above.
   */
  inline constexpr char kLightLayerFusedShaderSource[] = R"hlsl(
StructuredBuffer<uint> LayerOpen : register(t1);
StructuredBuffer<float4> CloudShade : register(t2); // SkySim's shadow terms, one every second pixel; z the frame's factor
RWStructuredBuffer<uint> LayerOpenOut : register(u1);

// LayerOpenBlocks for both axes: kLayerOpenAcross by kLayerOpenDown cells an element.
uint2 LayerOpenSize()
{
    return (uint2(BufferSize.xy) + uint2(8, 4)) >> uint2(3, 2);
}

// A cell is the pixels between four points, which take their light from the 4x4 points around it. Its bit is set when
// none of those takes or gives any light, as on open ground.
[numthreads(8, 8, 1)]
void LayerOpenCS(uint3 id : SV_DispatchThreadID)
{
    const int2 size = int2(BufferSize.xy);
    const uint2 blocks = LayerOpenSize();
    if (id.x >= blocks.x || id.y >= blocks.y) {
        return;
    }
    const int2 first = int2(id.xy) * int2(8, 4) - 2; // the first cell lies before the first point
    uint rows[7];
    [loop]
    for (int y = 0; y < 7; ++y) {
        const int row = clamp(first.y + y, 0, size.y - 1) * size.x;
        uint open = 0u;
        [loop]
        for (int x = 0; x < 11; ++x) {
            const uint4 stored = LayerInput[row + clamp(first.x + x, 0, size.x - 1)];
            open |= ((stored.x >> 24) == 255u && (stored.z | stored.w) == 0u) ? (1u << x) : 0u;
        }
        rows[y] = open & (open >> 1) & (open >> 2) & (open >> 3) & 255u;
    }
    LayerOpenOut[id.y * blocks.x + id.x] =
        (rows[0] & rows[1] & rows[2] & rows[3]) | ((rows[1] & rows[2] & rows[3] & rows[4]) << 8) |
        ((rows[2] & rows[3] & rows[4] & rows[5]) << 16) | ((rows[3] & rows[4] & rows[5] & rows[6]) << 24);
}

// Whether the pixel at `local`, from the view's corner, lies in an open cell.
bool LayerIsOpen(int2 local)
{
    uint open = 0u;
    [branch]
    if (Params.z > 0.0) {
        const uint2 cell = uint2(int2(floor((float2(local) - RayGrid.yz) / RayGrid.x)) + 1);
        open = LayerOpen[(cell.y >> 2) * LayerOpenSize().x + (cell.x >> 3)] >> ((cell.y & 3u) * 8u + (cell.x & 7u));
    }
    return (open & 1u) != 0u;
}

float CloudShadeAt(int2 cell)
{
    const int2 size = (int2(ViewRect.zw) + 1) >> 1;
    cell = min(cell, size - 1);
    return CloudShade[cell.y * size.x + cell.x].z;
}

// What CloudShadowPS multiplies the frame with at `local`; a factor it leaves out is 1.
float CloudsOver(int2 local)
{
    float factor = 1.0;
    [branch]
    if (Params.y > 0.0) {
        const int2 base = local >> 1;
        const float2 f = float2(local & 1) * 0.5;
        factor = lerp(lerp(CloudShadeAt(base), CloudShadeAt(base + int2(1, 0)), f.x),
                      lerp(CloudShadeAt(base + int2(0, 1)), CloudShadeAt(base + int2(1, 1)), f.x), f.y);
    }
    return abs(factor - 1.0) <= 1.0e-3 ? 1.0 : factor;
}

// The same for a view at even pixels: a block of 2x2 pixels lies between the same four samples, and each reads one.
float CloudsOverInQuads(int2 corner, uint2 place)
{
    float factor = 1.0;
    [branch]
    if (Params.y > 0.0) {
        factor = CloudShadeAt((corner >> 1) + int2(place));
    }
    const float2 turn = QuadTurn(place);
    const float beside = QuadBeside(factor.xxxx, turn).x;
    factor = place.x != 0u ? (factor + beside) * 0.5 : factor;
    const float under = QuadUnder(factor.xxxx, turn).x;
    factor = place.y != 0u ? (factor + under) * 0.5 : factor;
    return abs(factor - 1.0) <= 1.0e-3 ? 1.0 : factor;
}

float4 LayerFactorOpen(float clouds)
{
    if (clouds == 1.0) {
        discard;
    }
    return float4((clouds * 0.5).xxx, 1.0);
}

float4 LayerFactorFusedPS(float4 position : SV_Position) : SV_Target
{
    const int2 local = clamp(int2(position.xy) - int2(ViewRect.xy), int2(0, 0), int2(ViewRect.zw) - 1);
    const float clouds = CloudsOver(local);
    [branch]
    if (LayerIsOpen(local)) {
        return LayerFactorOpen(clouds);
    }
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAt(position, ambient, lamps, bounce);
    return float4(ambient * (1.0 + bounce) * (0.5 * clouds), 1.0);
}

float4 LayerFactorFusedInQuadsPS(float4 position : SV_Position) : SV_Target
{
    const uint2 place = uint2(position.xy) & 1u;
    const int2 corner = int2(position.xy) - int2(ViewRect.xy) - int2(place); // the same way for the whole block
    const float clouds = CloudsOverInQuads(corner, place);
    [branch]
    if (LayerIsOpen(corner)) {
        return LayerFactorOpen(clouds);
    }
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAtInQuads(position, ambient, lamps, bounce);
    return float4(ambient * (1.0 + bounce) * (0.5 * clouds), 1.0);
}

float4 LayerOverOpen(float4 position, float clouds)
{
    if (clouds == 1.0) {
        discard;
    }
    return float4(Frame.Load(int3(position.xy, 0)).rgb * clouds, 1.0);
}

float4 LayerOverClouds(float4 position, float ambient, float3 lamps, float3 bounce, float clouds)
{
    float3 lit = LayerOver(position, ambient, lamps, bounce).rgb;
    if (Params.x > 0.0) {
        lit = saturate(lit); // as the target holds it before the clouds' own draw
    }
    return float4(lit * clouds, 1.0);
}

float4 LayerOverFusedPS(float4 position : SV_Position) : SV_Target
{
    const int2 local = clamp(int2(position.xy) - int2(ViewRect.xy), int2(0, 0), int2(ViewRect.zw) - 1);
    const float clouds = CloudsOver(local);
    [branch]
    if (LayerIsOpen(local)) {
        return LayerOverOpen(position, clouds);
    }
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAt(position, ambient, lamps, bounce);
    return LayerOverClouds(position, ambient, lamps, bounce, clouds);
}

float4 LayerOverFusedInQuadsPS(float4 position : SV_Position) : SV_Target
{
    const uint2 place = uint2(position.xy) & 1u;
    const int2 corner = int2(position.xy) - int2(ViewRect.xy) - int2(place);
    const float clouds = CloudsOverInQuads(corner, place);
    [branch]
    if (LayerIsOpen(corner)) {
        return LayerOverOpen(position, clouds);
    }
    float ambient;
    float3 lamps;
    float3 bounce;
    LayerAtInQuads(position, ambient, lamps, bounce);
    return LayerOverClouds(position, ambient, lamps, bounce, clouds);
}
)hlsl";

  /**
   * ren_LightOpenShared: a thread group of LayerOpenSharedCS makes this many elements each way.
   */
  inline constexpr std::uint32_t kLayerOpenShared = 4U;

  /**
   * LayerOpenCS with the points read once for sixteen elements; goes after the source above.
   */
  inline constexpr char kLightLayerOpenSharedShaderSource[] = R"hlsl(
groupshared uint OpenLit[19 * 2]; // a bit for each point that takes or gives light, two words a row of 35 points

// 4x4 elements ask 35x19 points between them, where each of its own would ask 11x7.
[numthreads(64, 1, 1)]
void LayerOpenSharedCS(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    if (thread < 38u) {
        OpenLit[thread] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const int2 size = int2(BufferSize.xy);
    const int2 first = int2(group.xy) * int2(32, 16) - 2; // the first cell lies before the first point
    [unroll]
    for (uint turn = 0; turn < 11; ++turn) {
        const uint asked = min(thread + turn * 64u, 35u * 19u - 1u); // the last turn asks the last point more than once
        const uint2 at = uint2(asked % 35u, asked / 35u);
        const int2 place = clamp(first + int2(at), int2(0, 0), size - 1);
        const uint4 stored = LayerInput[place.y * size.x + place.x];
        if ((stored.x >> 24) != 255u || (stored.z | stored.w) != 0u) {
            InterlockedOr(OpenLit[at.y * 2u + (at.x >> 5)], 1u << (at.x & 31u));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const uint2 blocks = LayerOpenSize();
    const uint2 within = uint2(thread & 3u, thread >> 2);
    const uint2 id = group.xy * 4u + within;
    if (thread >= 16u || id.x >= blocks.x || id.y >= blocks.y) {
        return;
    }
    const uint shift = within.x * 8u;
    uint rows[7];
    [unroll]
    for (uint y = 0; y < 7; ++y) {
        const uint word = (within.y * 4u + y) * 2u;
        const uint lit = (OpenLit[word] >> shift) | ((OpenLit[word + 1u] << (31u - shift)) << 1);
        rows[y] = ~(lit | (lit >> 1) | (lit >> 2) | (lit >> 3)) & 255u;
    }
    LayerOpenOut[id.y * blocks.x + id.x] =
        (rows[0] & rows[1] & rows[2] & rows[3]) | ((rows[1] & rows[2] & rows[3] & rows[4]) << 8) |
        ((rows[2] & rows[3] & rows[4] & rows[5]) << 16) | ((rows[3] & rows[4] & rows[5] & rows[6]) << 24);
}
)hlsl";
} // namespace moho
