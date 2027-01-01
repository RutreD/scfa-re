// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Added in our engine implementation (`ren_Taa`, TemporalUpscaler.h): temporal anti-aliasing. The world is drawn with
// its projection moved by a sub-pixel offset that changes every frame (a Halton (2, 3) sequence, `JitterPlaces`);
// `TaaCS` rebuilds each pixel's world point from the depth and this frame's camera, finds where it was in the last
// frame's (unshifted) view, reads the history there (bilinear), clips it to the colour range of the pixel's 3x3
// neighbourhood this frame (mean +- 1.25 standard deviations, in YCoCg) so a unit that moved doesn't leave a trail, and
// blends it in. The result is the new history and, through `TaaCompositeVS`/`PS`, the frame. Alpha (the glow amount the
// bloom reads) is blended the same way, its history clipped to the neighbourhood's range: taken from this frame alone
// it moved with the offset, and thin glowing lines and units a pixel wide blinked in the bloom at every frame. With
// `ren_RenderScale` under 1 the world is drawn into a smaller area and this pass rebuilds the full view from it
// (temporal upscaling).
//
// A pixel on a unit that moves reads its history where that point of the unit was (`ren_TaaMotion`): `Units` has each
// moving unit's box with its place now and a frame ago, `UnitTiles` which of them each square of the view may show
// (UnitMotion.h; their text, kMoversShaderSource, goes before this one). What moves within a unit (turrets, legs)
// follows its body.
//
// The history also keeps each pixel's distance along the view (clip w). Where the point a pixel shows now was at
// another distance in the last frame - a unit moved away from it, or onto it - the history there belongs to something
// else and is dropped (`ren_TaaReject`), so units leave no trail.
//
// The copy of the frame is read at t4, the scene depth at t6 (Vulkan binding 10).
//
// `ren_TaaTextures` (after a `#define TAA_FRAME_OUT 1` line): the resolve also writes its picture into a texture of the
// frame's size, which sharpening and grading then read; without it a draw over the view copies the history into the
// frame for them.
//
// `ren_TaaPack` (the source after a `#define TAA_PACKED 1` line): the history holds 16 bits a channel in two words a
// pixel, half of what four floats read and write; colour and glow are 0 to 1 here, after the tone curve.
//
// `ren_TaaTiles` (after a `#define TAA_TILES 1` line): a group of 8x8 pixels first reads the 10x10 pixels of the frame
// and the depth its neighbourhoods cover into group memory, about 1.6 a pixel where every pixel reading its own nine
// is 9. Only where the world is drawn at the view's size, so a pixel's sample is its own.
//
// `ren_TaaSharp` (after a `#define TAA_SHARP 1` line): the last frames are read with a Catmull-Rom filter where the
// point lies between their pixels, as bilinear reads blur a little more each frame the camera moves. A world drawn
// smaller than the view gives each pixel a colour from the nine drawn samples round it by their distance (Lanczos, held
// within their range) instead of the nearest one's, whose square blocks showed wherever no history helps. A pixel that
// stands still keeps a history a little outside its neighbourhood's colours, as fine lines are.
//
// With `ren_RenderScale` above 1 (after a `#define TAA_DEPTH_APART 1` line) the frame is the larger world shrunk to the
// view, while the depth is still the larger one's: a pixel takes the depth at its middle.
//
// `ren_WeatherSnowRate` (Params.w, SnowBlocks.h): lying snow may show one colour in a block of 2x2 pixels, worked out
// for one of them. No mark says where: a block whose four pixels look alike is taken for one, as flat things come out
// the same either way. There a pixel takes a new colour only when it is its own, every fourth frame and with four times
// the weight, and its history may lie further from the neighbourhood, which holds other pixels' colours. A pixel
// without a history shows what lies between the colours around it, so no block shows.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace scfa::gal
{
  /**
   * How many offsets a world drawn at `share` of the view's size takes in turn (`ren_TaaSharp`): 8 at full size, and as
   * many for each output pixel when fewer pixels are drawn. Below 0.45 of it that would be more than the history holds
   * frames of, which leaves more error and more flicker than 8 do.
   */
  [[nodiscard]] inline std::uint32_t JitterPlaces(
    const float share
  ) noexcept
  {
    if (!(share < 1.0f && share >= 0.45f)) {
      return 8U;
    }
    return static_cast<std::uint32_t>(std::clamp(std::lround(8.0f / (share * share)), 8L, 32L));
  }

  /**
   * What `ren_TaaTextures` (`asked`) comes to: 1 the resolve writes the frame itself, 0 a draw does.
   */
  [[nodiscard]] constexpr int TaaTexturesFor(
    const int asked,
    const bool writes
  ) noexcept
  {
    return writes ? std::clamp(asked, 0, 1) : 0;
  }

  inline constexpr char kTemporalAAShaderSource[] = R"hlsl(
cbuffer TaaConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // this frame's camera (unshifted: a still point maps to a pixel centre),
                                              // without its position: world = p.xyz / p.w + Eye.xyz (EyeRelative.h)
    row_major float4x4 PrevViewProjection;    // the last frame's camera (unshifted)
    float4 ViewRect;  // origin and size of the view (the output), in target pixels
    float4 Params;    // history weight, 1 when the history is valid, 1 when upscaling, which pixel of a block of 2x2 the
                      // snow's colour is of (1 + across + 2 down; 0: no blocks)
    float4 LowRect;   // origin and size of the area the world was drawn into (ren_RenderScale; the view at 1)
    float4 Jitter;    // this frame's offset in drawn pixels (x right, y down), 1 to drop history at another distance, unused
    float4 ViewW;     // this frame's view-projection w column (unshifted): a world point's distance along the view
    float4 Eye;       // this frame's camera position, 1 when FrameOut takes the picture
    float4 DepthRect; // TAA_DEPTH_APART: origin and size of the view in the depth, which has another size
    float4 UnitGrid;  // ren_TaaMotion: side of a square of UnitTiles in pixels of the view, squares in a row, 1 when any
                      // unit moved, unused
};

#ifdef TAA_PACKED
#define TaaStored uint2
uint2 TaaStore(float4 c)
{
    const uint4 q = uint4(round(saturate(c) * 65535.0));
    return uint2(q.r | (q.g << 16), q.b | (q.a << 16));
}
float4 TaaLoad(uint2 p)
{
    return float4(p.x & 0xFFFFu, p.x >> 16, p.y & 0xFFFFu, p.y >> 16) * (1.0 / 65535.0);
}
#else
#define TaaStored float4
float4 TaaStore(float4 c)
{
    return c;
}
float4 TaaLoad(float4 c)
{
    return c;
}
#endif

RWStructuredBuffer<TaaStored> HistoryOut : register(u0);
RWStructuredBuffer<float> HistoryDistanceOut : register(u1);
#ifdef TAA_FRAME_OUT
#ifdef __spirv__
[[vk::binding(0, 1)]] [[vk::image_format("rgba8")]]
#endif
RWTexture2D<unorm float4> FrameOut : register(u2); // as large as the frame, the view at its place
#endif
StructuredBuffer<TaaStored> HistoryIn : register(t0);
StructuredBuffer<float> HistoryDistanceIn : register(t1);
Texture2D<float4> Frame : register(t4);
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);

// Where the depth of a drawn pixel lies.
int3 DepthAt(int2 cell)
{
#ifdef TAA_DEPTH_APART
    return int3(int2(DepthRect.xy + (float2(cell) + 0.5) * (DepthRect.zw / LowRect.zw)), 0);
#else
    return int3(int2(LowRect.xy) + cell, 0);
#endif
}

float3 ToYCoCg(float3 c)
{
    return float3(dot(c, float3(0.25, 0.5, 0.25)), dot(c, float3(0.5, 0.0, -0.5)), dot(c, float3(-0.25, 0.5, -0.25)));
}

float3 FromYCoCg(float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

float4 HistoryAt(int2 cell)
{
    const int2 size = int2(ViewRect.zw);
    cell = clamp(cell, int2(0, 0), size - 1);
    return TaaLoad(HistoryIn[cell.y * size.x + cell.x]);
}

#ifdef TAA_SHARP
// The weights of a Catmull-Rom filter for the four pixels along one side, `f` behind the second.
float4 CatmullRom(float f)
{
    return float4(f * (-0.5 + f * (1.0 - 0.5 * f)), 1.0 + f * f * (-2.5 + 1.5 * f), f * (0.5 + f * (2.0 - 1.5 * f)), f * f * (-0.5 + 0.5 * f));
}

// The history at `at`, in pixels from the first one's middle. A still camera asks for a pixel's own middle.
float4 HistoryBetween(float2 at)
{
    const float2 whole = round(at);
    if (all(abs(at - whole) < 1.0 / 32.0)) {
        return HistoryAt(int2(whole));
    }
    const float2 base = floor(at);
    const float4 across = CatmullRom(at.x - base.x);
    const float4 down = CatmullRom(at.y - base.y);
    float4 sum = 0.0;
    float weights = 0.0;
    [unroll]
    for (int y = 0; y < 4; ++y) {
        [unroll]
        for (int x = 0; x < 4; ++x) {
            // The four corners weigh next to nothing.
            if ((x == 1 || x == 2) || (y == 1 || y == 2)) {
                const float weight = across[x] * down[y];
                sum += HistoryAt(int2(base) + int2(x - 1, y - 1)) * weight;
                weights += weight;
            }
        }
    }
    return max(sum / weights, 0.0);
}

// The Lanczos kernel with two lobes, for the squared distance in drawn pixels.
float Lanczos2(float squared)
{
    const float x2 = min(squared, 4.0);
    const float window = 0.25 * x2 - 1.0;
    const float base = 0.4 * x2 - 1.0;
    return ((25.0 / 16.0) * base * base - 9.0 / 16.0) * (window * window);
}
#endif

// How far the last frame's distance at `cell` lies outside [`nearest`, `farthest`], relative to it.
float OutsideRange(int2 cell, float nearest, float farthest)
{
    const int2 size = int2(ViewRect.zw);
    cell = clamp(cell, int2(0, 0), size - 1);
    const float stored = HistoryDistanceIn[cell.y * size.x + cell.x];
    return max(max(nearest - stored, stored - farthest), 0.0) / max(stored, 1.0e-3);
}

// One drawn pixel as the neighbourhoods use it: its colour in YCoCg with the glow amount, and the distance along the last
// frame's view of the point it shows.
float4 ReadSample(int2 cell, out float before)
{
    const int2 origin = int2(LowRect.xy);
    const float4 sampled = Frame.Load(int3(origin + cell, 0));
    const float2 at = (float2(cell) + 0.5) / LowRect.zw;
    const float4 around = mul(float4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, saturate(SceneDepth.Load(DepthAt(cell))), 1.0), InverseViewProjection);
    before = mul(float4(around.xyz / around.w + Eye.xyz, 1.0), PrevViewProjection).w;
    return float4(ToYCoCg(sampled.rgb), sampled.a);
}

#ifdef TAA_TILES
static const int kTile = 10; // a group's pixels and one more all round
groupshared float4 TileColour[kTile * kTile];
groupshared float TileBefore[kTile * kTile];
#endif

// The colour (YCoCg) and glow of the drawn pixel `to` away from `cell`, one of its neighbours or itself.
float4 SampleBeside(int2 cell, int2 inGroup, int2 to)
{
#ifdef TAA_TILES
    return TileColour[(inGroup.y + 1 + to.y) * kTile + inGroup.x + 1 + to.x];
#else
    const float4 sampled = Frame.Load(int3(int2(LowRect.xy) + clamp(cell + to, int2(0, 0), int2(LowRect.zw) - 1), 0));
    return float4(ToYCoCg(sampled.rgb), sampled.a);
#endif
}

// How far the drawn pixel `cell` lies in a block with one colour for its four pixels, 0 to 1. `own`: that colour is this
// pixel's; `between`: else what a pixel at its place shows, midway between the colours of the blocks round it.
float InBlock(int2 cell, int2 inGroup, float4 drawn, out bool own, out float4 between)
{
    own = true;
    between = drawn;
    if (Params.w <= 0.0) {
        return 0.0;
    }
    const uint turn = (uint)Params.w - 1u;
    const int2 place = (int2(LowRect.xy) + cell) & 1;
    const int2 inward = 1 - 2 * place;
    const float4 mine = SampleBeside(cell, inGroup, int2(0, 0));
    const float3 apart = max(max(abs(SampleBeside(cell, inGroup, int2(inward.x, 0)).rgb - mine.rgb),
                                 abs(SampleBeside(cell, inGroup, int2(0, inward.y)).rgb - mine.rgb)),
                             abs(SampleBeside(cell, inGroup, inward).rgb - mine.rgb));
    const float2 away = float2(place != int2(turn & 1u, turn >> 1u));
    own = !any(away > 0.0);
    if (!own) {
        const float4 row = lerp(mine, SampleBeside(cell, inGroup, int2(-inward.x, 0)), 0.5 * away.x);
        const float4 above = SampleBeside(cell, inGroup, int2(0, -inward.y));
        const float4 next = lerp(above, SampleBeside(cell, inGroup, -inward), 0.5 * away.x);
        const float4 middle = lerp(row, next, 0.5 * away.y);
        between = float4(FromYCoCg(middle.rgb), middle.a);
    }
    // The light and the haze over a block differ by a level or two.
    return saturate((8.0 / 255.0 - max(apart.x, max(apart.y, apart.z))) * (255.0 / 4.0));
}

// Each output pixel takes the drawn sample nearest to it (the drawn area can be smaller than the view: temporal
// upscaling), weighted by how far that sample's unshifted position lies from the pixel's centre, and the history
// reprojected from the last frame, clipped to the colour range of the sample's 3x3 neighbourhood this frame.
[numthreads(8, 8, 1)]
void TaaCS(uint3 id : SV_DispatchThreadID, uint3 inGroup : SV_GroupThreadID, uint thread : SV_GroupIndex)
{
    const int2 size = int2(ViewRect.zw);
#ifdef TAA_TILES
    const int2 corner = int2(id.xy) - int2(inGroup.xy) - 1;
    [loop]
    for (uint part = 0; part < 2; ++part) {
        const uint slot = thread + part * 64;
        if (slot < (uint)(kTile * kTile)) {
            float before;
            const float4 sampled = ReadSample(clamp(corner + int2(slot % kTile, slot / kTile), int2(0, 0), int2(LowRect.zw) - 1), before);
            TileColour[slot] = sampled;
            TileBefore[slot] = before;
        }
    }
    GroupMemoryBarrierWithGroupSync();
#endif
    if (id.x >= (uint)size.x || id.y >= (uint)size.y) {
        return;
    }
    const float2 scale = LowRect.zw / ViewRect.zw; // drawn pixels per output pixel
    const int2 lowSize = int2(LowRect.zw);
    const int2 lowOrigin = int2(LowRect.xy);
    // The output pixel's centre in drawn pixels; the drawn image is shifted by the offset.
    const float2 centre = (float2(id.xy) + 0.5) * scale;
    // At full scale (Params.z 0) the pixel's own sample with full weight: the plain TAA blend.
    const bool upscaling = Params.z > 0.0;
    const int2 nearest = upscaling ? clamp(int2(floor(centre + Jitter.xy)), int2(0, 0), lowSize - 1) : int2(id.xy);
    float4 drawn = Frame.Load(int3(lowOrigin + nearest, 0));
    const float2 offset = (float2(nearest) + 0.5 - Jitter.xy - centre) / scale; // in output pixels
    const float closeness = upscaling ? exp(-dot(offset, offset) / (2.0 * 0.5 * 0.5)) : 1.0;

    float3 m1 = 0.0;
    float3 m2 = 0.0;
    float2 glowRange = float2(drawn.a, drawn.a);
    // The neighbourhood's nearest and farthest point along the last frame's view: an edge pixel, whose sample lands on
    // the unit one frame and on the ground behind it the next, keeps a history at either distance.
    float nearestBefore = 1.0e30;
    float farthestBefore = 0.0;
    int2 front = 0; // which of them is the nearest
#ifdef TAA_SHARP
    float4 around = 0.0;
    float aroundWeight = 0.0;
    float3 lowest = 1.0e30;
    float3 highest = -1.0e30;
#endif
    [unroll]
    for (int y = -1; y <= 1; ++y) {
        [unroll]
        for (int x = -1; x <= 1; ++x) {
#ifdef TAA_TILES
            const int slot = ((int)inGroup.y + 1 + y) * kTile + (int)inGroup.x + 1 + x;
            const float4 sampled = TileColour[slot];
            const float before = TileBefore[slot];
#else
            float before;
            const float4 sampled = ReadSample(clamp(nearest + int2(x, y), int2(0, 0), lowSize - 1), before);
#endif
            const float3 s = sampled.rgb;
            glowRange = float2(min(glowRange.x, sampled.a), max(glowRange.y, sampled.a));
            m1 += s;
            m2 += s * s;
            front = before < nearestBefore ? int2(x, y) : front;
            nearestBefore = min(nearestBefore, before);
            farthestBefore = max(farthestBefore, before);
#ifdef TAA_SHARP
            if (upscaling) {
                const float2 away = float2(nearest + int2(x, y)) + 0.5 - Jitter.xy - centre;
                const float kernel = Lanczos2(dot(away, away));
                around += sampled * kernel;
                aroundWeight += kernel;
                lowest = min(lowest, s);
                highest = max(highest, s);
            }
#endif
        }
    }
    const float3 mean = m1 / 9.0;
    const float3 sigma = sqrt(max(m2 / 9.0 - mean * mean, 0.0));
    bool own;
    float4 between;
    float block = InBlock(nearest, int2(inGroup.xy), drawn, own, between);

#ifdef TAA_SHARP
    const float4 single = drawn;
    if (upscaling && aroundWeight > 0.05) {
        const float4 blended = around / aroundWeight;
        drawn = float4(FromYCoCg(clamp(blended.rgb, lowest, highest)), clamp(blended.a, glowRange.x, glowRange.y));
    }
#endif
    float4 result = lerp(drawn, between, block);
    const float depth = SceneDepth.Load(DepthAt(nearest));
    // This pixel's point in the world, and its distance along this frame's view (kept for the next frame).
    const float2 local = (float2(id.xy) + 0.5) / ViewRect.zw;
    const float4 world = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, saturate(depth), 1.0), InverseViewProjection);
    const float3 seen = world.xyz / world.w + Eye.xyz;
    const float distance = dot(float4(seen, 1.0), ViewW);
    if (Params.y > 0.0 && depth > 0.0) {
        // Where this pixel's point was in the last frame's view.
        const float4 previous = mul(float4(seen, 1.0), PrevViewProjection);
        if (previous.w > 0.0) {
            const float2 ndc = previous.xy / previous.w;
            float2 at = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * ViewRect.zw - 0.5;
            if (UnitGrid.z > 0.0) {
                // The nearest of the neighbourhood decides, so a unit's edge moves with the unit.
                const int2 cell = clamp(nearest + front, int2(0, 0), lowSize - 1);
                const float2 place = (float2(cell) + 0.5) / LowRect.zw;
                const float4 onFront = mul(float4(place.x * 2.0 - 1.0, 1.0 - place.y * 2.0, saturate(SceneDepth.Load(DepthAt(cell))), 1.0), InverseViewProjection);
                const float3 shown = onFront.xyz / onFront.w;
                float3 before;
                [branch]
                if (WasOnUnit(shown, id.xy, UnitGrid, before)) {
                    block = 0.0; // every pixel of a unit is shaded
                    const float4 there = mul(float4(shown + Eye.xyz, 1.0), PrevViewProjection);
                    const float4 then = mul(float4(before + Eye.xyz, 1.0), PrevViewProjection);
                    if (there.w > 0.0 && then.w > 0.0) {
                        at += (then.xy / then.w - there.xy / there.w) * float2(0.5, -0.5) * ViewRect.zw;
                        nearestBefore = min(nearestBefore, then.w);
                        farthestBefore = max(farthestBefore, then.w);
                    }
                }
            }
            if (all(at >= -0.5) && all(at <= ViewRect.zw - 0.5)) {
                const float2 base = floor(at);
                const float2 f = at - base;
                const int2 c = int2(base);
#ifdef TAA_SHARP
                const float4 history = HistoryBetween(at);
#else
                const float4 history = lerp(lerp(HistoryAt(c), HistoryAt(c + int2(1, 0)), f.x),
                                            lerp(HistoryAt(c + int2(0, 1)), HistoryAt(c + int2(1, 1)), f.x), f.y);
#endif
                float3 kept = ToYCoCg(history.rgb);
                bool lenient = block > 0.0;
#ifdef TAA_SHARP
                // Fine lines reach a little beyond the box: a pixel that stands still keeps them. What lies further out
                // belongs to something that left, and goes to the box as ever.
                lenient = lenient || all(abs(at - round(at)) < 1.0 / 32.0);
#endif
                if (!lenient || any(abs(kept - mean) > lerp(2.0 * sigma, 3.0 * sigma + 0.02, block))) {
                    const float3 reach = 1.25 * sigma + 0.006 * block;
                    kept = clamp(kept, mean - reach, mean + reach);
                }
                const float4 clipped = float4(
                    FromYCoCg(kept), clamp(history.a, glowRange.x, glowRange.y));
                // The history there showed a point at a distance none of the neighbourhood has (a unit that moved
                // away, or one that arrived): none of it. The closest of the four samples decides; 3 % covers the
                // sub-pixel offset and the bilinear step.
                const float mismatch = min(min(OutsideRange(c, nearestBefore, farthestBefore), OutsideRange(c + int2(1, 0), nearestBefore, farthestBefore)),
                                           min(OutsideRange(c + int2(0, 1), nearestBefore, farthestBefore), OutsideRange(c + int2(1, 1), nearestBefore, farthestBefore)));
                const float keep = (Jitter.z > 0.0) ? saturate(1.0 - (mismatch - 0.03) / 0.03) : 1.0;
#ifdef TAA_SHARP
                // The history gathers single samples: the smoothed colour would blur it.
                drawn = lerp(drawn, single, keep);
#endif
                const float weight = Params.x * keep;
                const float current = lerp((1.0 - Params.x) * closeness, own ? 4.0 * (1.0 - Params.x) : 1.0 - keep, block);
                const float4 fresh = lerp(drawn, between, block);
                // No history kept and a far sample: the drawn colour as it is.
                result = (weight + current > 1.0e-4) ? (clipped * weight + fresh * current) / (weight + current) : fresh;
            }
        }
    }
    const TaaStored stored = TaaStore(result);
    HistoryOut[id.y * (uint)size.x + id.x] = stored;
#ifdef TAA_FRAME_OUT
    if (Eye.w > 0.0) {
        FrameOut[uint2(ViewRect.xy) + id.xy] = TaaLoad(stored);
    }
#endif
    HistoryDistanceOut[id.y * (uint)size.x + id.x] = distance;
}

float4 TaaCompositeVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 TaaCompositePS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(ViewRect.zw);
    const int2 cell = clamp(int2(floor(position.xy) - ViewRect.xy), int2(0, 0), size - 1);
    return TaaLoad(HistoryIn[cell.y * size.x + cell.x]);
}
)hlsl";
} // namespace scfa::gal
