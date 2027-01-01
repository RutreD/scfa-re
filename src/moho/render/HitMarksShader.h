// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

#include "moho/render/GroundPatchShader.h"
#include "moho/render/SnowBlocks.h"

// HLSL for HitMarks, after GroundPatchShader.h's helpers: a crater with its thrown-up rim and the soot round it, laid
// on the ground. Everything comes from the mark's place, size and seed, so it never moves.
//
// A mark is put on the ground the frame shows, not on a mesh of its own: the terrain is drawn coarser than the
// heightfield and its relief sinks it further, so a mesh laid on the heightfield would dip under it in places.
// `MarkDepthCS` copies the view's depth into a buffer, `MarkVS` draws the far sides of a box round the mark (they
// cover it once from anywhere, also with the eye inside), and `MarkPS` finds the ground at each pixel from that depth.
// With MARK_DEPTH_DIRECT `MarkPS` reads the depth itself and `MarkGroundCS` copies only the ground's colours; with
// MARK_OWNER_FIRST it gives up the pixels of a deeper crater before it works out any noise (ren_HitMarksLean).
// With MARK_BLOCKS (ren_HitMarksRate) a colour may be for a block of 2x2 pixels of lying snow: it is that of the pixel
// whose snow the block shows (SnowBlocks.h), and the block's pixels that show a unit are left out one by one.

namespace moho
{
  inline constexpr float kHitMarkReach = 2.0f; // the shader's MARK_REACH: how far a mark goes, in crater radii

  inline constexpr char kHitMarksShaderSource[] = R"hlsl(
cbuffer HitMarksConstants : register(b0)
{
    row_major float4x4 ViewProjection;        // world to clip
    row_major float4x4 InverseViewProjection; // without the camera's position: world - eye = p.xyz / p.w
    float4 ViewRect; // origin and size of the view, in target pixels
    float4 Eye;      // camera position, then pixels per world unit at distance 1
    float4 Field;    // the heightfield copy's samples across and down, world units between them; MARK_BLOCKS: which
                     // pixel of a block its colour is of (snowblocks::Packed)
    float4 Sun;      // towards the sun; 1 when SunOnGround is there
    float4 Late;     // 1 when units are drawn already (marks on snow), how high lying snow stands, how deep a bowl
                     // looks (0 plain), 1 when the ground's colours follow the depths
};

struct Mark
{
    float2 at;      // its middle
    float radius;   // of the crater, to the crest of its rim
    float pit;      // how deep the crater is, 0..1
    float burn;     // how much and how far the ground is burnt, 0..1
    float strength; // how much of the mark shows
    float seed;     // 0..1
    float list;     // where the marks that reach into this one are listed: an entry after the marks (Listed)
    float low;      // the ground under the mark lies between these heights, with room to spare
    float high;
    float listed;   // how many are listed
    float onBurnt;  // how much of a crater lies on burnt ground that is a mark of its own, 0..1
};

// MarkPS: MarkDepthCS's copy of the view's depth (a float's bits), row by row, and after those the ground's colour
// per GROUND_BLOCK pixels each way (GroundBlock); with MARK_DEPTH_DIRECT the colours alone
StructuredBuffer<uint> Depth : register(t0);
StructuredBuffer<Mark> Marks : register(t2);
RWStructuredBuffer<uint> DepthOut : register(u0);
Texture2D<float4> SceneColour : register(t4); // MarkDepthCS, MarkGroundCS: the frame the marks are drawn into
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6); // MarkDepthCS, or MarkPS with MARK_DEPTH_DIRECT: the bound depth target

#define MARK_REACH 2.0

#define GROUND_BLOCK 8
#define GROUND_MOST 4.0 // the brightest colour a block keeps

// The ground's colour over the block of the view that begins at `corner`: 10 bits a channel of its square root.
uint GroundKept(int2 corner, int2 size)
{
    float3 sum = 0.0;
    [unroll]
    for (int tap = 0; tap < 16; ++tap) {
        const int2 at = min(corner + 2 * int2(tap & 3, tap >> 2) + 1, size - 1);
        sum += SceneColour.Load(int3(int2(ViewRect.xy) + at, 0)).rgb;
    }
    const uint3 kept = uint3(sqrt(saturate(sum / (16.0 * GROUND_MOST))) * 1023.0 + 0.5);
    return kept.x | (kept.y << 10) | (kept.z << 20);
}

#ifdef MARK_DEPTH_DIRECT
// A thread per block of the view.
[numthreads(8, 8, 1)]
void MarkGroundCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = (uint2)ViewRect.zw;
    const uint2 blocks = (size + GROUND_BLOCK - 1) / GROUND_BLOCK;
    if (all(id.xy < blocks)) {
        DepthOut[id.y * blocks.x + id.x] = GroundKept(int2(id.xy) * GROUND_BLOCK, int2(size));
    }
}
#else
[numthreads(8, 8, 1)]
void MarkDepthCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = (uint2)ViewRect.zw;
    if (any(id.xy >= size)) {
        return;
    }
    DepthOut[id.y * size.x + id.x] = asuint(SceneDepth.Load(int3(int2(ViewRect.xy) + int2(id.xy), 0)));
    // a block's first thread also takes the ground's colour over the block
    if (Late.w > 0.5 && all((id.xy & (GROUND_BLOCK - 1)) == 0)) {
        const uint kept = GroundKept(int2(id.xy), int2(size));
        const uint2 blocks = (size + GROUND_BLOCK - 1) / GROUND_BLOCK;
        DepthOut[size.x * size.y + (id.y / GROUND_BLOCK) * blocks.x + id.x / GROUND_BLOCK] = kept;
    }
}
#endif

float3 GroundBlock(int index)
{
    const uint kept = Depth[index];
    const float3 root = float3(kept & 1023u, (kept >> 10) & 1023u, (kept >> 20) & 1023u) / 1023.0;
    return root * root * GROUND_MOST;
}

// The colour the ground had at a pixel of the view before the marks, evened out over a block or two: what a mark
// multiplies is the frame itself, so the ground's own texture stays in what it makes of this.
float3 GroundWas(int2 inView)
{
    const int2 size = int2(ViewRect.zw);
    const int2 blocks = (size + GROUND_BLOCK - 1) / GROUND_BLOCK;
    const float2 at = float2(inView) / GROUND_BLOCK - 0.5;
    const int2 first = int2(floor(at));
    const float2 part = at - first;
    const int2 low = clamp(first, int2(0, 0), blocks - 1);
    const int2 high = clamp(first + 1, int2(0, 0), blocks - 1);
#ifdef MARK_DEPTH_DIRECT
    const int base = 0;
#else
    const int base = size.x * size.y;
#endif
    return lerp(
        lerp(GroundBlock(base + low.y * blocks.x + low.x), GroundBlock(base + low.y * blocks.x + high.x), part.x),
        lerp(GroundBlock(base + high.y * blocks.x + low.x), GroundBlock(base + high.y * blocks.x + high.x), part.x),
        part.y);
}

#define BURNT_MIDDLE 0.2 // ground this bright keeps `kept` of its light when it burns

// What turns ground of the colour `was` into burnt ground of the hue `hue`: bright ground loses more of its light
// than dark ground does, and none gains any, so that a crater on dark grass is no black hole and one in the shade
// doesn't glow.
float3 Burnt(float3 was, float kept, float3 hue)
{
    const float light = max(dot(was, float3(0.3, 0.55, 0.15)), 1e-4);
    const float keep = clamp(kept * sqrt(BURNT_MIDDLE / light), 0.55 * kept, 1.0);
    return min(light * keep * hue / max(was, 0.05 * light), 2.0);
}

// A single multiplier keeps the ground's hue. Choose one that leaves as much light as the tint would have
// left on this patch, so giving the ground its colour back does not flatten the lit rim or the shadow inside it.
float3 GroundHue(float3 was, float3 tint, float amount)
{
    const float3 light = max(was, 1e-4) * float3(0.3, 0.55, 0.15);
    const float neutral = dot(light, tint) / (light.x + light.y + light.z);
    return lerp(tint, neutral.xxx, amount);
}

struct MarkVertex
{
    float4 position : SV_Position;
    nointerpolation float4 mark : TEXCOORD0;  // pit, burn, strength, seed
    nointerpolation float4 place : TEXCOORD1; // the middle, radius, where its neighbours are listed
    nointerpolation float2 listed : TEXCOORD2; // how many of them, and how much of the mark lies on burnt ground
};

// The six sides of the mark's box, two triangles each; a side that faces the eye is left out.
MarkVertex MarkVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    static const float2 kCorner[6] = {
        float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1)};
    const Mark mark = Marks[instance];
    const float reach = mark.radius * MARK_REACH;
    const float3 low = float3(mark.at.x - reach, mark.low, mark.at.y - reach);
    const float3 high = float3(mark.at.x + reach, mark.high, mark.at.y + reach);
    MarkVertex result;
    result.mark = float4(mark.pit, mark.burn, mark.strength, mark.seed);
    result.place = float4(mark.at, mark.radius, mark.list);
    result.listed = float2(mark.listed, mark.onBurnt);
    const uint side = (vertex / 6) % 6;
    const uint axis = side >> 1;
    const float back = (float)(side & 1);
    const float2 corner = kCorner[vertex % 6];
    const float3 along =
        axis == 0 ? float3(back, corner) : (axis == 1 ? float3(corner.x, back, corner.y) : float3(corner, back));
    const float3 world = lerp(low, high, along);
    const float3 outward = float3(axis == 0, axis == 1, axis == 2) * (back * 2.0 - 1.0);
    result.position = dot(outward, Eye.xyz - world) > 0.0 ? float4(0.0, 0.0, -2.0, 1.0)
                                                          : mul(float4(world, 1.0), ViewProjection);
    return result;
}

// How much of a pattern whose cells are `size` world units across the view shows: none under three pixels a cell.
float Shown(float size, float pixels)
{
    return saturate((size * pixels - 3.0) / 3.0);
}

float2 Lean(float2 cell, float seed)
{
    const float turn = 6.2832 * Hash(float3(cell, seed));
    return float2(cos(turn), sin(turn));
}

// Smooth noise with its slope: a value of about -0.7..0.7, then its change along x and y. No lattice shows.
float3 Grain(float2 p, float seed)
{
    const float2 i = floor(p);
    const float2 f = p - i;
    const float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    const float2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    const float2 ga = Lean(i, seed);
    const float2 gb = Lean(i + float2(1, 0), seed);
    const float2 gc = Lean(i + float2(0, 1), seed);
    const float2 gd = Lean(i + float2(1, 1), seed);
    const float va = dot(ga, f);
    const float vb = dot(gb, f - float2(1, 0));
    const float vc = dot(gc, f - float2(0, 1));
    const float vd = dot(gd, f - float2(1, 1));
    const float k = va - vb - vc + vd;
    return float3(va + u.x * (vb - va) + u.y * (vc - va) + u.x * u.y * k,
                  ga + u.x * (gb - ga) + u.y * (gc - ga) + u.x * u.y * (ga - gb - gc + gd) +
                      du * (u.yx * k + float2(vb, vc) - va));
}

// Broken earth at every size from `coarse` world units down to a few pixels (`pixels` a world unit covers): about
// -1..1, its slope, and in w the finest size alone, the grain of the earth itself. The sizes of a few pixels weigh
// most and lumps of tens of pixels least, so it never reads as a coarse pattern; no size comes or goes at once.
// `most`: how many sizes at most, 7 for all of them.
float4 Earth(float2 world, float coarse, float pixels, float seed, int most)
{
    const float2x2 turn = float2x2(0.8, 0.6, -0.6, 0.8);
    float2x2 turned = float2x2(1.0, 0.0, 0.0, 1.0);
    float3 sum = 0.0;
    float finest = 0.0;
    float total = 0.0;
    float size = coarse;
    [loop]
    for (int n = 0; n < most; ++n) {
        const float shown = saturate(size * pixels / 2.5 - 1.0);
        if (shown <= 0.0) {
            break;
        }
        const float3 grain = Grain(mul(turned, world) / size + 17.0 * n, seed + 1.3 * n);
        const float weight = shown * lerp(1.0, 0.3, smoothstep(8.0, 40.0, size * pixels));
        sum += weight * float3(grain.x, mul(grain.yz, turned));
        total += weight * weight;
        finest = lerp(finest, grain.x, shown);
        size *= 0.47;
        turned = mul(turn, turned);
    }
    return float4(sum / sqrt(max(total, 0.5)), finest);
}

// Stones the blast threw out, one at most in a cell of `p`, `thick` of the cells holding one: 1 on a stone, how
// light it is (-1..1), then the way from its middle in its own radii.
float4 Stone(float2 p, float seed, float thick)
{
    const float2 cell = floor(p);
    const float pick = Hash(float3(cell, seed));
    if (pick >= thick) {
        return 0.0;
    }
    const float2 spot = float2(Hash(float3(cell, seed + 1.7)), Hash(float3(cell, seed + 3.1)));
    const float across = 0.1 + 0.15 * frac(pick * 53.0 / max(thick, 0.01));
    const float2 from = (p - cell - 0.25 - 0.5 * spot) / across;
    return dot(from, from) < 1.0 ? float4(1.0, frac(pick * 197.0) * 2.0 - 1.0, from) : 0.0;
}

// The crater's surface over flat ground, in its radii, `bent` radii from the middle: a bowl `pit` deep, the crest of
// the rim at 1, and the earth thrown over it thinning outwards.
float CraterProfile(float bent, float pit)
{
    const float deep = 0.42 * pit;
    const float crest = 0.09 * pit;
    return bent < 1.0 ? (deep + crest) * pow(saturate(bent), 2.4) - deep : crest * pow(max(bent, 1.0), -3.5);
}

// How fast CraterProfile rises outwards, the crest rounded.
float CraterRise(float bent, float pit)
{
    const float inner = 1.224 * pit * pow(saturate(bent), 1.4);
    const float outer = -0.315 * pit * pow(max(bent, 1.0), -4.5);
    return lerp(inner, outer, smoothstep(0.92, 1.08, bent));
}

// Soot: ragged tongues outwards, streaked along the blast, frayed and grained by `earth` (Earth's result at the
// point). How much of the ground it covers, and how black it is there (0 ash, 1 charred). `fray`: how much of a
// radius the edge frays by, 1 for a crater; wide burnt ground frays by as many world units, a smaller part of it.
float2 Soot(float2 world, float away, float2 outwards, float burn, float seed, float4 earth, float fray)
{
    // a few long tongues and many short spikes between them, as a blast throws its soot
    const float spikes = Noise(outwards * 13.0 + 3.0, seed * 23.0);
    const float tongues = 0.45 * Noise(outwards * 2.4 + 5.0, seed * 61.0) +
        0.3 * Noise(outwards * 5.3 + 11.0, seed * 19.0) + 0.25 * spikes * spikes;
    const float reach = 0.1 + 0.95 * burn + 0.65 * tongues;
    [branch]
    if (away > reach + 0.6) {
        return 0.0;
    }
    const float ragged = Cloud(world * 1.6 + 13.0, seed * 53.0);
    // the edge frays and the black is flecked at every size the view shows
    const float edge = away + ((ragged - 0.5) * 0.9 + 0.22 * earth.x) * fray;
    const float burnt = smoothstep(reach + 0.25, reach - 0.25, edge) * saturate(0.35 + 1.1 * burn);
    // charred black in patches, ash between them; turned octaves, so that no square cells show close up
    const float patches = 0.8 * Cloud(world * 1.3 + 71.0, seed * 43.0) + 0.2 * earth.x;
    return float2(burnt, 1.0 - smoothstep(0.28, 0.66, patches));
}

// The rim is no circle: a few lobes, and round a large crater notches about a unit wide. `heading`: from the middle.
float Wobble(float2 heading, float radius, float seed, float pixels)
{
    const float notches = radius / (2.0 + 1.3 * radius);
    return 0.86 + 0.28 * Noise(heading * 1.7 + 9.0, seed * 47.0) +
        0.1 * (Noise(heading * (2.0 + 1.3 * radius) + 3.0, seed * 29.0) - 0.5) * Shown(notches, pixels);
}

// The `place`th mark an entry of neighbours lists: the entry's twelve numbers are marks' places in Marks.
uint Listed(Mark entry, uint place)
{
    const float places[12] = {entry.at.x, entry.at.y, entry.radius, entry.pit, entry.burn, entry.strength,
                              entry.seed, entry.list, entry.low, entry.high, entry.listed, entry.onBurnt};
    return (uint)places[place];
}

// How deep in a mark a point lies: its distance from the middle in the mark's radii, along its wobbling rim; a mark
// that is fading gives its ground up to the others.
float DeepIn(float away, float wobble, float strength)
{
    return away * wobble + MARK_REACH * (1.0 - strength);
}

#define RIM_LEAST 0.81 // no rim's wobble (Wobble) is less, and none more than RIM_MOST
#define RIM_MOST 1.19

#define SEAM 0.1 // of a radius: over this much two marks that meet pass the ground from one to the other
#define JOIN 0.6 // of a radius: a mark that lies this much shallower at a point than the deepest takes no part there
#define JOIN_FALL 3.5 // how fast a mark's part in a common hollow falls with how much shallower it lies

// Whether another mark lies deeper at a point than this one by more than the seam, whatever both rims' wobble: then this
// one has no share of the point. `deepLeast`: how deep this mark lies there at least, `apart`: DeepIn's `away`.
bool SurelyTheirs(float deepLeast, float apart, float strength)
{
    return DeepIn(apart, RIM_MOST, strength) < deepLeast - SEAM;
}

// Wide scorches share a single coat. The middle has more say than the fringe. A fading patch gives up its share.
float ScorchWeight(float2 local, float strength)
{
    const float w = saturate(1.0 - dot(local, local) / (MARK_REACH * MARK_REACH));
    const float cube = w * w * w;
    return strength * cube * cube;
}

// The way from the eye to what the frame shows at a pixel of the target.
float3 SeenFromEye(int2 pixel)
{
    const int2 inView = clamp(pixel - int2(ViewRect.xy), int2(0, 0), int2(ViewRect.zw) - 1);
#ifdef MARK_DEPTH_DIRECT
    const float depth = SceneDepth.Load(int3(int2(ViewRect.xy) + inView, 0));
#else
    const float depth = asfloat(Depth[inView.y * (int)ViewRect.z + inView.x]);
#endif
    const float2 screen = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
    const float4 seen = mul(float4(screen.x * 2.0 - 1.0, 1.0 - screen.y * 2.0, depth, 1.0), InverseViewProjection);
    return seen.xyz / seen.w;
}

// A unit or a building keeps its own look: it stands over the ground a mark on snow lies on.
bool StandsOver(float3 fromEye)
{
    const float3 at = fromEye + Eye.xyz;
    return at.y > FieldHeightAt(at.xz, Field) + Late.y + 0.35 + 0.012 * length(fromEye);
}

#ifdef MARK_BLOCKS
// The pixel of a block whose colour it takes: the snow's, or where that one shows a unit the first that shows none.
int2 BlockPixel(int2 corner, out float3 fromEye)
{
    const int2 first = int2(ViewRect.xy);
    const int2 last = first + int2(ViewRect.zw) - 1;
    const uint2 own = PlaceInBlock(Field.w);
    int2 pixel = clamp(corner + int2(own), first, last);
    fromEye = SeenFromEye(pixel);
    [branch]
    if (Late.x > 0.5 && StandsOver(fromEye)) {
        bool found = false;
        [loop]
        for (uint next = 1u; next < 4u && !found; ++next) {
            pixel = clamp(corner + int2(own ^ uint2(next & 1u, next >> 1u)), first, last);
            fromEye = SeenFromEye(pixel);
            found = !StandsOver(fromEye);
        }
        if (!found) {
            discard;
        }
    }
    return pixel;
}

// The pixels of the block that show no unit, as SV_Coverage has them; `known` is one of them.
uint BlockCovers(int2 corner, int2 known)
{
    uint covers = 15u;
    [branch]
    if (Late.x > 0.5) {
        [loop]
        for (uint each = 0u; each < 4u; ++each) {
            const uint2 place = uint2(each & 1u, each >> 1u);
            const int2 at = corner + int2(place);
            if (any(at != known) && StandsOver(SeenFromEye(at))) {
                covers &= ~CoverOfBlock(place);
            }
        }
    }
    return covers;
}
#endif

// Half of what the lit ground under the mark is multiplied with (GpuBlend::MultiplyDouble).
#ifdef MARK_BLOCKS
float4 MarkPS(MarkVertex input, out uint covers : SV_Coverage) : SV_Target
{
    covers = 15u;
    const bool block = OfABlock(input.position);
    const int2 corner = int2(input.position.xy) - 1; // of a block: its upper left pixel
    int2 pixel = int2(input.position.xy);
    float3 fromEye;
    [branch]
    if (block) {
        pixel = BlockPixel(corner, fromEye);
    } else {
        fromEye = SeenFromEye(pixel);
    }
#else
float4 MarkPS(MarkVertex input) : SV_Target
{
    const int2 pixel = int2(input.position.xy);
    const float3 fromEye = SeenFromEye(pixel);
#endif
    const int2 inView = clamp(pixel - int2(ViewRect.xy), int2(0, 0), int2(ViewRect.zw) - 1);
    const float3 ground = fromEye + Eye.xyz;
    const float radius = input.place.z;
    const float2 plain = (ground.xz - input.place.xy) / radius;
    const float reached = length(plain);
    clip(MARK_REACH - reached);
    const float far = length(fromEye);
#ifdef MARK_BLOCKS
    if (!block && Late.x > 0.5 && StandsOver(fromEye)) {
        discard;
    }
#else
    if (Late.x > 0.5 && StandsOver(fromEye)) {
        discard;
    }
#endif
    const float pit = input.mark.x;
    const float seed = input.mark.w;
    const float pixels = Eye.w / max(far, 0.001);
    const float2 heading = plain / max(reached, 0.05);
    const uint listed = min((uint)input.listed.x, 12u);

    // Burnt ground with no crater (a nuke's, a commander's: their crater is a mark of its own in its middle): soot
    // and ash on the ground as it lies, blackest in the middle where the blast stood. It covers much of a close
    // view, so it takes none of a crater's work.
    [branch]
    if (pit <= 0.0) {
        float share = 1.0;
        if (listed > 0u) {
            const float own = ScorchWeight(plain, input.mark.z);
            float total = own;
            const Mark neighbours = Marks[(uint)input.place.w];
            [loop]
            for (uint place = 0u; place < listed; ++place) {
                const Mark other = Marks[Listed(neighbours, place)];
                total += ScorchWeight((ground.xz - other.at) / other.radius, other.strength);
            }
            share = own / max(total, 1e-7);
            clip(share - 0.004);
        }
#ifdef MARK_BLOCKS
        [branch]
        if (block) {
            covers = BlockCovers(corner, pixel);
        }
#endif
        const float2 lying = plain * radius;
        const float4 grain = Earth(lying, 1.0, pixels, seed * 83.0, 4);
        const float2 burnt = Soot(lying, reached, heading, input.mark.y, seed, grain, min(1.0, 2.5 / radius));
        if (burnt.x <= 0.004) {
            discard;
        }
        // charred patches in the ash, broad lighter and darker stretches, and ash blown outwards in rays
        const float stretches = Cloud(lying * 0.3 + 31.0, seed * 29.0);
        const float rays = Noise(heading * 22.0 + 41.0, seed * 37.0) * smoothstep(0.15, 0.6, reached);
        const float light = lerp(0.66, 0.46, burnt.y) * (1.0 - 0.3 * grain.w) * (0.8 + 0.4 * stretches) *
            (0.92 + 0.2 * rays) * (1.0 - 0.2 * smoothstep(0.9, 0.0, reached));
        float3 ash = light * float3(1.22, 1.14, 1.06);
        if (Late.w > 0.5) {
            // Keep some of the original contrast across a slope. Only the wide soot is limited here: it must not
            // amplify a weak channel (blue on grass). The crater still throws lighter earth over its rim.
            const float3 was = GroundWas(inView);
            ash = lerp(light.xxx, min(Burnt(was, light, float3(1.07, 1.0, 0.9)), 1.0), 0.7);
            ash = GroundHue(was, ash, 0.65 * smoothstep(0.35, 1.5, reached));
        }
        // Like the support commander's scorch, leave gaps in a broad feathered edge while the crater keeps its relief.
        const float fringe = reached + (stretches - 0.5) * 0.7 + 0.18 * grain.x;
        const float cover = smoothstep(1.9, 0.35, fringe) * burnt.x;
        // The draws multiply. Two equal shares must each contribute the square root of the colour factor.
        const float3 coat = lerp(1.0, ash, cover * input.mark.z);
        return float4(0.5 * pow(max(coat, 1e-3), share), 1.0);
    }

#ifdef MARK_OWNER_FIRST
    // Most pixels another crater owns are far inside it: the distances alone tell, without any rim's noise.
    const Mark neighbours = Marks[(uint)input.place.w];
    const float deepLeast = DeepIn(reached, RIM_LEAST, input.mark.z);
    bool theirs = false;
    [loop]
    for (uint first = 0u; first < listed && !theirs; ++first) {
        const Mark other = Marks[Listed(neighbours, first)];
        theirs = SurelyTheirs(deepLeast, length((ground.xz - other.at) / other.radius), other.strength);
    }
    [branch]
    if (theirs) {
        discard;
        return 0.0;
    }
#endif
#ifdef MARK_BLOCKS
    [branch]
    if (block) {
        covers = BlockCovers(corner, pixel);
    }
#endif

    const float wobble = Wobble(heading, radius, seed, pixels);

    // Craters dug into one another are one hollow: every point of the ground belongs to the mark it lies deepest in,
    // and only that one draws it, so no rim runs through a bowl and nothing is burnt twice. Each crater that reaches
    // nearly as deep there takes part in a common depth, lower than any one's own, and in a common way outwards, so
    // a group has one floor and one rim round it and not a bowl a crater.
    float mine = 1.0;
    float parts = 1.0;
    float2 theirWays = 0.0;
    const float deep = DeepIn(reached, wobble, input.mark.z);
    [loop]
    for (uint place = 0u; place < listed; ++place) {
#ifdef MARK_OWNER_FIRST
        const Mark other = Marks[Listed(neighbours, place)];
#else
        const Mark other = Marks[Listed(Marks[(uint)input.place.w], place)];
#endif
        const float2 from = (ground.xz - other.at) / other.radius;
        const float apart = length(from);
        // the rim wobbles between 0.81 and 1.19 of the radius
        if (DeepIn(apart, 0.8, other.strength) > deep + JOIN) {
            continue;
        }
        const float2 theirHeading = from / max(apart, 0.05);
        const float shallower =
            DeepIn(apart, Wobble(theirHeading, other.radius, other.seed, pixels), other.strength) - deep;
        mine = min(mine, smoothstep(-SEAM, SEAM, shallower));
        const float part =
            other.pit > 0.0 ? exp(-JOIN_FALL * shallower) * smoothstep(JOIN, 0.6 * JOIN, shallower) : 0.0;
        parts += part;
        theirWays += part * theirHeading;
    }
    if (mine < 0.004) {
        discard;
    }
    // how much deeper the point lies in the common hollow than in this mark alone, in radii
    const float joined = log(parts) / JOIN_FALL;

    // Depth: the eye's ray is followed from over the rim down into the bowl, so the far wall shows and the near rim
    // hides the floor behind it. Heights in radii over the ground at the pixel, taken as level.
    float2 local = plain;
    const float sunk = Late.z * pit;
    [branch]
    if (sunk > 0.0 && reached * wobble < 1.7) {
        const float2 slide = fromEye.xz / max(-fromEye.y, 0.3 * far); // of the ray along the ground per height lost
        const float top = 0.09 * sunk;
        const float bottom = -0.42 * sunk;
        float above = top;
        float gap = top - Late.z * CraterProfile(max(length(plain - slide * top) * wobble - joined, 0.0), pit);
        [loop]
        for (int n = 1; n <= 10; ++n) {
            const float height = lerp(top, bottom, n * 0.1);
            const float2 at = plain - slide * height;
            const float next = height - Late.z * CraterProfile(max(length(at) * wobble - joined, 0.0), pit);
            if (next <= 0.0) {
                // between the last point over the surface and this one under it
                const float cut = gap / max(gap - next, 1.0e-5);
                local = plain - slide * lerp(above, height, cut);
                break;
            }
            above = height;
            gap = next;
        }
    }

    const float away = length(local);
    const float2 outwards = local / max(away, 0.05);
    const float2 world = local * radius;
    const float alone = away * wobble;
    const float bent = max(alone - joined, 0.0);
    const float height = CraterProfile(bent, pit);
    // craters that face each other across a point cancel: the floor between them is level
    float2 slope = (outwards + theirWays) / parts * (wobble * CraterRise(bent, pit));

    // Broken earth in the bowl, on the rim and thrown past it in heaps, not in a ring; it is as rough close up as
    // from play height, since it reaches down to a few pixels at any distance.
    const float heaps = smoothstep(0.25, 0.7, Noise(outwards * 2.9 + 33.0, seed * 67.0));
    const float past = smoothstep(2.0, 1.15, bent) * (0.25 + 0.75 * heaps);
    const float rough = pit * (bent < 1.0 ? lerp(0.55, 1.0, smoothstep(0.3, 0.9, bent)) : past);
    const float4 earth = Earth(world, clamp(0.4 * radius, 0.3, 1.0), pixels, seed * 83.0, 7);
    slope += 0.6 * earth.yz * rough;

    // Stones in two sizes, each gone before it is smaller than a pixel: a dome that takes the sun, and its shadow
    // on the ground beside it.
    const float level = max(length(Sun.xz), 0.05);
    const float strewn = pit * smoothstep(0.55, 0.95, bent) * smoothstep(2.0, 1.2, bent) * (0.2 + 0.8 * heaps);
    float stoneTint = 1.0;
    [loop]
    for (int kind = 0; kind < 2; ++kind) {
        const float cell = kind == 0 ? 0.3 : 0.11;
        const float stoneShown = saturate(cell * pixels / 9.0 - 1.0) * strewn;
        if (stoneShown <= 0.0) {
            continue;
        }
        const float2 at = world / cell + 5.0 + 9.0 * kind;
        const float4 stone = Stone(at, seed * 13.0 + kind, 0.55);
        const float4 shading = Stone(at + 0.16 * Sun.xz / level, seed * 13.0 + kind, 0.55);
        const float dome = sqrt(max(1.0 - dot(stone.zw, stone.zw), 0.06));
        slope -= stoneShown * stone.x * 0.9 * stone.zw / dome;
        stoneTint *= lerp(1.0, (1.0 + 0.25 * stone.y) * (0.8 + 0.25 * dome), stoneShown * stone.x) *
            (1.0 - 0.45 * stoneShown * shading.x * (1.0 - stone.x));
    }

    // Earth thrown out in rays, some further than others, and fine streaks of it along the blast.
    const float rays = Noise(outwards * (4.0 + 1.1 * radius) + 17.0, seed * 11.0);
    const float streakCount = 16.0 + 9.0 * radius;
    const float streaks = (Noise(outwards * streakCount + 41.0, seed * 37.0) - 0.5) *
        saturate(6.2832 * away * radius * pixels / streakCount / 3.0 - 1.0) * smoothstep(0.75, 1.05, bent) *
        smoothstep(2.0, 1.2, bent) * pit;
    const float thrown =
        smoothstep(0.8, 1.0, bent) * smoothstep(1.15 + 0.7 * rays * rays, 1.0, bent + 0.12 * earth.x) * pit;

    // in a common hollow the soot lies as in a crater's middle: a blot at each middle would show every crater again
    const float2 soot =
        Soot(world, away * saturate(1.0 - 4.0 * joined), outwards, input.mark.y, seed, earth, 1.0);
    const float sun = SunAt(pixel, ViewRect, Sun.w);
    // The rim's own shadow in the bowl on the sun's side: the way to the rim towards the sun against how far the rim
    // stands over this point.
    const float toSun = dot(local * wobble, Sun.xz / level);
    const float toRim = sqrt(max(toSun * toSun + 1.0 - alone * alone, 0.0)) - toSun;
    // this mark's own rim: in a common hollow the rim on the sun's side may be another's, further off
    const float shadowed = alone < 1.0
        ? smoothstep(0.0, 0.22, 1.5 * (0.09 * pit - height) - toRim * Sun.y / level) * saturate(1.0 - 2.5 * joined)
        : 0.0;

    // against flat ground, part of whose light comes from the sky
    const float3 normal = normalize(float3(-1.3 * slope.x, 1.0, -1.3 * slope.y));
    const float lit = 0.5 + 0.5 * saturate(dot(normal, Sun.xyz)) / max(Sun.y, 0.25) * (1.0 - 0.6 * shadowed);
    // lighter and darker than flat ground without a floor or a ceiling that would flatten the lumps into blots
    const float relief = 1.0 + (lit - 1.0) / (1.0 + 0.8 * abs(lit - 1.0));
    const float shade = lerp(1.0, relief, saturate(pit * (0.25 + 0.75 * sun)) * smoothstep(1.95, 1.7, bent));
    // The bowl is the ground that was there, burnt brown, and the soot lies on it as ash and char: both made from
    // the ground's own colour where that is known. The thrown-out earth is paler and browner than what grows round it.
    const float bowl = smoothstep(1.1, 0.4, bent) * (0.35 + 0.65 * pit);
    const float sootLight = lerp(0.56, 0.36, soot.y) * (1.0 - 0.3 * earth.w);
    float3 burntGround = float3(0.74, 0.6, 0.5);
    float3 sooted = sootLight * float3(1.22, 1.14, 1.06);
    float3 earthen = float3(1.22, 1.06, 0.9);
    float3 was = 1.0;
    if (Late.w > 0.5) {
        was = GroundWas(inView);
        burntGround = Burnt(was, 0.66, float3(1.26, 0.95, 0.6));
        sooted = Burnt(was, sootLight, float3(1.07, 1.0, 0.9));
        // dug-up earth is brown whatever grew on it, and a little lighter than the ground it lies on
        const float light = max(dot(was, float3(0.3, 0.55, 0.15)), 1e-4);
        earthen = min(1.18 * light * float3(1.24, 1.0, 0.7) / max(was, 0.05 * light), 2.0);
    }
    // soot never hides the bowl or the rim whole: the burnt ground and the thrown earth show through it
    // and on ground a wider blast burnt already the crater adds little of either: its rim and bowl show by their
    // shape and by the earth it threw out
    const float fresh = 1.0 - 0.8 * input.listed.y;
    const float sootOver = soot.x * (0.9 - 0.3 * pit * smoothstep(1.6, 0.9, bent)) * fresh;
    const float3 whole = lerp(lerp(1.0, burntGround, bowl * fresh), sooted, sootOver) * shade *
        lerp(1.0, earthen, thrown * (0.45 + 0.55 * rays) * (1.0 - 0.6 * soot.x)) *
        // the hollows between lumps are dark, the earth has a grain of its own, and stones lie in it
        (1.0 - 0.4 * saturate(-earth.x) * rough) * (1.0 + 0.3 * earth.w * saturate(1.5 * rough)) *
        (1.0 + 0.3 * streaks) * stoneTint *
        // dug out of burnt ground, the bowl shows the earth under the soot: lighter than the ground round it
        lerp(1.0, 1.5, input.listed.y * smoothstep(1.2, 0.5, bent));
    // where two marks meet each does its part of the seam
    float3 factor = pow(max(whole, 1e-3), mine);
    // Where both coats meet, the thrown soil picks up the local colour towards the rim.
    if (input.listed.y > 0.0 && Late.w > 0.5) {
        factor = GroundHue(was, factor, 0.78 * input.listed.y * smoothstep(0.5, 1.2, bent));
    }

    const float edge = smoothstep(MARK_REACH, MARK_REACH - 0.4, reached);
    return float4(0.5 * lerp(1.0, factor, edge * input.mark.z), 1.0);
}
)hlsl";

  /**
   * Added in our engine implementation (`ren_HitMarksLean`, `ren_HitMarksRate`): the ways the shaders are built.
   */
  enum class HitMarkShaders : std::uint8_t
  {
    Plain,          // as without the switch
    OwnerFirst,     // another crater's pixels are given up before any noise
    DepthInTheDraw, // that, and MarkPS reads the depth target the draw has bound: MarkGroundCS in place of MarkDepthCS
    InBlocks,       // that, and a colour may be for a block of 2x2 pixels of lying snow
  };

  /**
   * The whole HLSL of one of them.
   */
  [[nodiscard]] inline std::string HitMarksSource(
    const HitMarkShaders shaders
  )
  {
    std::string source;
    if (shaders != HitMarkShaders::Plain) {
      source += "#define MARK_OWNER_FIRST 1\n";
    }
    if (shaders == HitMarkShaders::DepthInTheDraw || shaders == HitMarkShaders::InBlocks) {
      source += "#define MARK_DEPTH_DIRECT 1\n";
    }
    if (shaders == HitMarkShaders::InBlocks) {
      source += "#define MARK_BLOCKS 1\n";
    }
    return source + SCFA_SNOW_BLOCKS_HLSL + kGroundPatchShaderSource + kHitMarksShaderSource;
  }

  /**
   * The compute entry that fills the buffer `MarkPS` reads: per pixel of the view, or per block of 8x8 pixels.
   */
  [[nodiscard]] inline const char* HitMarksFillEntry(
    const HitMarkShaders shaders
  )
  {
    return shaders == HitMarkShaders::DepthInTheDraw || shaders == HitMarkShaders::InBlocks ? "MarkGroundCS"
                                                                                            : "MarkDepthCS";
  }
} // namespace moho
