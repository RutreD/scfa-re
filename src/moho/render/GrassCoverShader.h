// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/render/ExactNoise.h"

// Added in our engine implementation.
//
// HLSL for `ren_Grass` (GrassCover): tufts of grass blades near the camera, one instanced draw whose instance list a
// compute pass builds each frame.
//
// `GrassClearCS` sets the draw's arguments to no tufts. `GrassCullCS` runs once per cell of a square of world cells
// round the camera (the cells stay with the ground as the camera moves). A cell keeps a tuft when its foot, on the
// sim's heightfield, is in view, is the ground the frame drew there (not a unit or building in front of it, so the
// grass stays out from under what stands on it), lies above the water and on gentle ground, and the lit ground under
// it reads as grass by its colour; then it appends the tuft with that colour. `GrassVS`/`GrassPS` draw each tuft as a
// few bent blades, coloured from the ground under them (darker at the root, lighter toward the tip), swaying in the
// wind; they test and write depth and leave alpha (the glow amount and the water mask) alone.
//
// The scene depth is the depth target bound when the dispatch runs (t6, Vulkan binding 10); the frame so far is the
// colour target itself (ren_GrassFrameDirect) or a copy of it (t4).
//
// Decals (resource markers, pads, scorch marks) keep the ground bare: `GrassDecalMaskCS` compares copies of the frame
// taken just before and just after the terrain's decals draw, before any light falls on it, and marks at half
// resolution where they differ; the cull keeps no tuft on a mark and fewer within a few pixels of one.
//
// Past the tufts (too small on screen to read, or the camera above their reach) `GrassCarpetCS` shades the grassy
// ground itself as the meadow the tufts make near by: the same lush and dry patches, and a grain of clumps that fades
// where it would be smaller than a few pixels. It writes a tint, its amount and the depth per 2x2 pixels, and
// `GrassCarpetVS`/`GrassCarpetPS` add short blades per pixel (GrassBladeField) and multiply the frame by the result.
// `GrassCarpetTilesCS` and `GrassCarpetTilesVS` stand in for the first two with ren_GrassCarpetTiles: 16x16 pixels
// without any carpet are not drawn.

namespace moho
{
  inline constexpr char kGrassCoverShaderSource[] = R"hlsl(
cbuffer GrassConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position: world = p.xyz / p.w + Eye.xyz
    row_major float4x4 ViewProjection;        // world to clip
    float4 ViewRect;   // origin and size of the view, in target pixels
    float4 Eye;        // camera position, then pixels per world unit at distance 1
    float4 Grid;       // first cell's x and z (in cells), cells a side, a cell's size in world units
                       // (GrassCarpetCS: x 1 when GrassCarpetGroundCS ran before the tufts; y the rows of a band
                       // of CarpetWithout)
    float4 Field;      // the heightfield copy's samples across and down, water level (very low without water), tuft capacity
    float4 Tuft;       // tallest tuft (world units), density (0..1 of the cells), reach (camera distance), time (s)
    float4 Wind;       // wind direction x and z, sway strength, smallest tuft height in pixels before it fades out
    float4 Look;       // 1: tufts drawn magenta (ren_GrassDebug); this ring's inner and outer radius, its number
                       // (GrassCarpetCS: y the carpet's strength; GrassDecalMaskCS: x 1 when AfterDecals is the target)
    float4 Rings;      // the nearest ring's cell size (each further ring doubles it), the outermost ring's radius,
                       // 1 when DecalMask holds this frame's decals, world units between TerrainHeights' samples
    float4 Strata;     // 1 when StratumMaskA/B hold the map's layer masks, the map's width and depth in world units,
                       // the strata the shader reads through saturate(2m - 1) (bit k: stratum k + 1)
    float4 Layers[3];  // how much each layer is grass: the lower layer, then strata 1-8 (1 a plant layer, 0 rock,
                       // sand, dirt and the like, 2 snow and ice, between 0 and 1 how green the texture of a layer is
                       // whose name doesn't tell, -1 a layer without a texture, which counts for nothing);
                       // Layers[2].y: 1 when the eighth stratum is a layer (the 1xx and 2xx shaders read it as roughness);
                       // Layers[2].z: 1 when StratumMaskB holds the second mask (strata 5-8 are empty without it)
    float4 Sun;        // the map's sun direction (towards it), then what else is drawn: 1 stones and blocks of ice,
                       // 2 plants, 3 both
    float4 Memory;     // how far a cell's memory moves towards what it sees this frame (0..1), the rings that have one
    float4 Shade;      // what the sun's shadow leaves of open ground's light, per colour; 1 when SunOnGround is there
    float4 Stony[3];   // how thick stones lie on each layer (as Layers: 0 none, 2 the most), 4 more on sand, by the
                       // layer's name and its texture's own colour; Stony[2].yzw: the sand layers' colour, brightest 1
    float4 Hour;       // level ground's light at this hour of the day against the map's own, per colour (1 by day)
    float4 SnowShade;  // as Shade, for the weather's snow, which is lit in its own way
    float4 CarpetWithout[16]; // two bands of rows each, from the view's top: the columns from the first number up to the
                              // second show no ground far enough for the carpet (GrassCoverBounds.h)
};

struct GrassTuft
{
    float3 foot;   // world position of the tuft's root
    float height;  // world units
    float3 colour; // the lit ground under it
    float seed;    // 0..1, the tuft's own turn and lean
};

RWByteAddressBuffer GrassArgs : register(u1);
RWStructuredBuffer<GrassTuft> GrassOut : register(u0);
RWStructuredBuffer<float> DecalMaskOut : register(u0);
StructuredBuffer<GrassTuft> GrassTufts : register(t0);
StructuredBuffer<uint> TerrainHeights : register(t1); // two 16-bit samples per element, row by row
StructuredBuffer<float> DecalMask : register(t2);     // GrassDecalMaskCS's marks, half resolution, row by row
StructuredBuffer<float4> SunOnGround : register(t3);   // per 2x2 pixels: how much the clouds' shadows darkened the
                                                      // ground (0..1), whether the sun's shadow map leaves it lit
RWStructuredBuffer<uint> CarpetOut : register(u0);    // GrassCarpetCS: per block its tint and how much of it
                                                      // (RGBA8 packed), then the depth at its middle; behind them
                                                      // GrassCarpetTilesCS's marks (GrassCarpetTiles)
StructuredBuffer<uint> Carpet : register(t0);         // GrassCarpetPS: the same pairs
Texture2D<float4> SceneColour : register(t4);
Texture2D<float4> AfterDecals : register(t5);
Texture2D<float4> StratumMaskA : register(t5); // GrassCullCS: strata 1-4 in red, green, blue, alpha
#ifdef __spirv__
[[vk::binding(12, 0)]]
#endif
Texture2D<float4> StratumMaskB : register(t8); // strata 5-8
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);

// The blades of one tuft, the triangles of one blade (a lower quad, an upper quad, the tip), and its vertices.
#define GRASS_BLADES 6
#define GRASS_BLADE_VERTS 15
// Where the tufts' draw arguments lie, in bytes, behind the others: an indexed draw reads five numbers.
#define GRASS_TUFT_ARGS 144
// The stones' room in the list, behind the tufts' (Field.w): first those small on screen, then the near ones, with the
// rows of triangles a face of each is cut in (GroundStonesShader.h).
#define STONE_FAR_CAPACITY 57344
#define STONE_NEAR_CAPACITY 8192
#define STONE_FAR_CUTS 2
#define STONE_NEAR_CUTS 6
#define STONE_FAR_VERTS (60 * STONE_FAR_CUTS * STONE_FAR_CUTS)
#define STONE_NEAR_VERTS (60 * STONE_NEAR_CUTS * STONE_NEAR_CUTS)
// The plants' room behind the stones': two lists of this many, leaves and stalks (GroundPlantsShader.h), their kinds,
// and the cards of one plant with the steps each is bent in.
#define PLANT_CAPACITY 16384
// A ring's cells across and down in the memory behind the plants (GrassRemember): as many as the ring is wide.
#define GRASS_MEMORY_SIDE 512
#define PLANT_LEAFY 0
#define PLANT_FERN 1
#define PLANT_SPIKY 2
#define PLANT_DRY 3
#define PLANT_FLOWER 4
#define PLANT_CARDS 6
#define PLANT_STEPS 4

)hlsl" SCFA_EXACT_NOISE_HLSL R"hlsl(
// Whole numbers too, for places that are no lattice: takes multiples of 0.01.
uint2 GrassBits(float2 p)
{
    uint2 v = asuint(int2(floor(p * 100.0 + 0.5))) * 1664525u + 1013904223u;
    v.x += v.y * 1664525u;
    v.y += v.x * 1664525u;
    v ^= v >> 16u;
    v.x += v.y * 1664525u;
    v.y += v.x * 1664525u;
    v ^= v >> 16u;
    v.x += v.y * 1664525u; // the x half has a faint pattern without this
    return uint2(v.x ^ (v.x >> 16u), v.y);
}

float GrassHash(float2 p)
{
    return float(GrassBits(p).y >> 8u) * (1.0 / 16777216.0);
}

// Smooth value noise over the ground (0..1), for the meadow's patches.
float GrassPatchNoise(float2 p)
{
    const float2 i = floor(p);
    const float2 f = p - i;
    const float2 u = f * f * (3.0 - 2.0 * f);
    const float4 h = ExactCorners(i);
    return lerp(lerp(h.x, h.y, u.x), lerp(h.z, h.w, u.x), u.y);
}

// The sim's heightfield, every Rings.w-th sample (one per world unit at 1), raw heights in 1/128 units.
float GrassFieldHeight(int2 cell)
{
    cell = clamp(cell, int2(0, 0), int2(Field.xy) - 1);
    const uint index = (uint)cell.y * (uint)Field.x + (uint)cell.x;
    const uint pair = TerrainHeights[index >> 1];
    return (float)(((index & 1) != 0) ? (pair >> 16) : (pair & 0xFFFF)) * 0.0078125;
}

float GrassFieldHeightAt(float2 world)
{
    const float2 xz = world / Rings.w;
    const float2 base = floor(xz);
    const float2 f = xz - base;
    const int2 c = int2(base);
    return lerp(lerp(GrassFieldHeight(c), GrassFieldHeight(c + int2(1, 0)), f.x),
                lerp(GrassFieldHeight(c + int2(0, 1)), GrassFieldHeight(c + int2(1, 1)), f.x), f.y);
}

float3 GrassWorldAt(int2 pixel, float depth)
{
    const float2 local = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
    const float4 world = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, depth, 1.0), InverseViewProjection);
    return world.xyz / world.w + Eye.xyz;
}

// The clouds' darkening of the ground at a pixel and the share of the sun its shadow map lets through.
float2 GrassSunAt(int2 pixel)
{
    if (Shade.w < 0.5) {
        return float2(0.0, 1.0);
    }
    const int2 size = int2(ceil(ViewRect.zw * 0.5));
    const int2 cell = clamp((pixel - int2(ViewRect.xy)) / 2, int2(0, 0), size - 1);
    return SunOnGround[cell.y * size.x + cell.x].xy;
}

// The sky's part of the light the ground at a pixel has, per colour: all of it in a shadow, more of it under a cloud,
// where the sun's part (the rest) is weaker. A shadow that falls there leaves just this. `snow`: how much of the ground
// there is the weather's snow.
float3 GrassSkyPart(int2 pixel, float snow)
{
    const float2 sun = GrassSunAt(pixel);
    const float3 shade = lerp(Shade.rgb, SnowShade.rgb, snow);
    // fainter under a cloud, as the shadows of units and trees (SkySim::CloudsOverShadowMap)
    const float share = 1.0 - dot(shade, float3(0.3, 0.59, 0.11));
    const float3 dark = lerp(shade, 1.0, 0.7 * saturate(sun.x / max(0.22 * share, 1.0e-3)));
    return lerp(1.0, dark, sun.y);
}

float3 GrassSkyPart(int2 pixel)
{
    return GrassSkyPart(pixel, 0.0);
}

// How much the lit ground colour reads as grass: green to yellow-green, not grey, white (snow), black or blue.
float GrassLikeness(float3 c)
{
    const float high = max(c.r, max(c.g, c.b));
    const float low = min(c.r, min(c.g, c.b));
    if (high <= 0.015) {
        return 0.0;
    }
    const float saturation = (high - low) / high;
    // green must lead blue and not trail red by much: grass runs from yellow-green to blue-green
    const float green = saturate((c.g - c.b) / (high * 0.18)) * saturate((c.g - c.r * 0.8) / (high * 0.12));
    return green * saturate((saturation - 0.12) / 0.12);
}

// How much the lit ground reads as snow: bright and grey, or blue over green (snow in shade is blue-grey).
float GrassSnowLikeness(float3 c)
{
    const float high = max(c.r, max(c.g, c.b));
    const float low = min(c.r, min(c.g, c.b));
    if (high <= 0.25) {
        return 0.0;
    }
    const float saturation = (high - low) / high;
    const float grey = saturate((0.2 - saturation) / 0.1) * saturate((high - 0.45) / 0.15);
    const float blue = saturate((c.b - c.g) / (high * 0.06));
    return max(grey, blue);
}

float4 GrassMaskAt(Texture2D<float4> mask, float2 uv)
{
    uint width;
    uint height;
    mask.GetDimensions(width, height);
    const float2 p = uv * float2(width, height) - 0.5;
    const int2 base = int2(floor(p));
    const float2 f = p - floor(p);
    const int2 top = int2(width, height) - 1;
    const float4 a = mask.Load(int3(clamp(base, int2(0, 0), top), 0));
    const float4 b = mask.Load(int3(clamp(base + int2(1, 0), int2(0, 0), top), 0));
    const float4 c = mask.Load(int3(clamp(base + int2(0, 1), int2(0, 0), top), 0));
    const float4 d = mask.Load(int3(clamp(base + int2(1, 1), int2(0, 0), top), 0));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// How much the ground at xz is grass, from the map's layers and not the light on them, so a shadow passing over a
// meadow takes no grass away: each layer covers the ones under it by its mask, as the terrain blends them. A layer
// whose name doesn't tell counts by how green its texture is; one without a texture (Layers -1) counts for nothing,
// as the map draws nothing there: a light's colour on the ground never takes the grass away.
// `white`: how much the lit ground reads as snow where snow can lie (GrassWhite).
// `snow`: the share of layers that are snow or ice (Layers 2). `stony`, `sand`: how thick stones lie there and how much
// of it is sand, from the map's layers alone (Stony).
float GrassMaterialUnder(float2 xz, float white, out float stony, out float sand, out float snow)
{
    const float2 uv = saturate(xz / max(Strata.yz, 1.0));
    const float4 a = GrassMaskAt(StratumMaskA, uv);
    const float4 b = Layers[2].z > 0.5 ? GrassMaskAt(StratumMaskB, uv) : float4(0.0, 0.0, 0.0, 0.0);
    float masks[8] = {a.r, a.g, a.b, a.a, b.r, b.g, b.b, b.a};
    // as the map's terrain shader reads them (TERRAIN_RemappedStrata)
    const uint remapped = (uint)Strata.w;
    [unroll] for (int s = 0; s < 8; ++s) {
        masks[s] = ((remapped >> (uint)s) & 1u) != 0u ? saturate(masks[s] * 2.0 - 1.0) : saturate(masks[s]);
    }
    if (Layers[2].y < 0.5) {
        masks[7] = 0.0;
    }
    float left = 1.0;
    float known = 0.0;
    stony = 0.0;
    sand = 0.0;
    snow = 0.0;
    [unroll] for (int i = 7; i >= -1; --i) {
        const float weight = (i >= 0 ? masks[max(i, 0)] : 1.0) * left;
        const uint k = (uint)(i + 1);
        const float grass = Layers[k >> 2][k & 3];
        if (grass < 0.0) {
            continue; // no texture: the map draws nothing there, whatever its mask holds
        }
        if (grass > 1.5) {
            snow += weight;
        } else {
            known += weight * grass;
        }
        const float stones = Stony[k >> 2][k & 3];
        stony += weight * (stones >= 4.0 ? stones - 4.0 : stones);
        sand += stones >= 4.0 ? weight : 0.0;
        if (i >= 0) {
            left *= 1.0 - masks[i];
        }
    }
    return saturate(known * (1.0 - white));
}

// Layers[2].w: whether snow can lie (a snowy map, or the weather's snow)
float GrassWhite(float3 colour)
{
    return Layers[2].w * GrassSnowLikeness(colour);
}

float GrassMaterial(float2 xz, float3 colour, out float stony, out float sand, out float snow)
{
    return GrassMaterialUnder(xz, GrassWhite(colour), stony, sand, snow);
}

// One mark per 2x2 pixels of the view: how much the decals changed the ground there (the cull looks a few pixels
// round a tuft's foot, which keeps a margin).
[numthreads(8, 8, 1)]
void GrassDecalMaskCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = (uint2(ViewRect.zw) + 1) / 2;
    if (id.x >= size.x || id.y >= size.y) {
        return;
    }
    const int2 low = int2(ViewRect.xy);
    const int2 high = low + int2(ViewRect.zw) - 1;
    float change = 0.0;
    [unroll] for (int y = 0; y <= 1; ++y) {
        [unroll] for (int x = 0; x <= 1; ++x) {
            const int3 at = int3(clamp(low + int2(id.xy) * 2 + int2(x, y), low, high), 0);
            const float3 before = SceneColour.Load(at).rgb;
            float3 after = AfterDecals.Load(at).rgb;
            if (Look.x > 0.5) {
                after = floor(saturate(after) * 255.0 + 0.5) / 255.0; // rounded as the copy before the decals is
            }
            change = max(change, length(after - before) / max(max(before.r, max(before.g, before.b)), 0.08));
        }
    }
    // Only a decal that plainly changes the ground keeps it bare (markers, pads, scorch marks); a map's painted ground
    // decals that shade the grass a little keep their grass.
    DecalMaskOut[id.y * size.x + id.x] = saturate((change - 0.2) / 0.15);
}

float GrassDecalAt(int2 pixel)
{
    const int2 size = (int2(ViewRect.zw) + 1) / 2;
    const int2 cell = clamp((pixel - int2(ViewRect.xy)) / 2, int2(0, 0), size - 1);
    return DecalMask[cell.y * size.x + cell.x];
}

// What a cell knows of its ground: the lit colour, how clear of things in front of it (0..1), how much a decal covers it
// (0..1) and how far the drawn ground lies over the heightfield.
struct GrassMemory
{
    float3 colour;
    float open;
    float decal;
    float lift;
};

// Two values of 0..1 in one float, exactly, 12 and 11 bits.
float GrassPackPair(float a, float b)
{
    return round(saturate(a) * 4095.0) * 2048.0 + round(saturate(b) * 2047.0);
}

float2 GrassUnpackPair(float packed)
{
    const float a = floor(packed / 2048.0);
    return float2(a / 4095.0, (packed - a * 2048.0) / 2047.0);
}

// `kept` moved a step towards `now`, but only by what lies past `slack`: a value that trembles by less stands still.
float3 GrassFollow(float3 kept, float3 now, float slack, float step)
{
    const float3 off = now - kept;
    return kept + (off - clamp(off, -slack, slack)) * step;
}

// Moves the cell's memory a step towards `here`, what this frame shows of it, and returns the memory in it; false when
// nothing is known of the cell yet and something stands in front of it, or the memory says it has been covered. Each
// ring has a square of cells that wraps round as the eye moves, a cell known by its place; two cells share one element.
bool GrassRemember(float2 cell, inout GrassMemory here)
{
    const uint ring = (uint)Look.w;
    if (ring >= (uint)Memory.y) {
        return here.open > 0.0;
    }
    const uint2 at = uint2(int2(cell) & (GRASS_MEMORY_SIDE - 1));
    const uint slot = (ring * GRASS_MEMORY_SIDE + at.y) * GRASS_MEMORY_SIDE + at.x;
    const uint element = (uint)Field.w + STONE_FAR_CAPACITY + STONE_NEAR_CAPACITY + 2 * PLANT_CAPACITY + (slot >> 1);
    const bool second = (slot & 1u) != 0u;
    const int2 place = int2(cell) & 4095;
    const float tag = (float)(place.y * 4096 + place.x) + 1.0;
    float4 kept;
    if (second) {
        kept = float4(GrassOut[element].colour, GrassOut[element].seed);
    } else {
        kept = float4(GrassOut[element].foot, GrassOut[element].height);
    }
    if (kept.w == tag) {
        const float2 rg = GrassUnpackPair(kept.x);
        const float2 bo = GrassUnpackPair(kept.y);
        const float2 dl = GrassUnpackPair(kept.z);
        const float step = Memory.x * here.open; // a covered foot shows another thing's colour
        // At the edge of a shadow or a ditch the picture's shift alone moves what the foot shows, and near its chance a
        // plant's size follows every bit of it: that much is not followed at all.
        const float3 colour = float3(rg * rg, bo.x * bo.x) * 8.0;
        here.colour = GrassFollow(colour, here.colour, 0.06 * max(max(colour.r, max(colour.g, colour.b)), 0.02), step);
        here.decal = GrassFollow(dl.xxx, here.decal.xxx, 0.06, step).x;
        here.lift = GrassFollow((dl.y * 4.0 - 2.0).xxx, here.lift.xxx, 0.02, step).x;
        here.open = GrassFollow(bo.yyy, here.open.xxx, 0.15, Memory.x).x;
    } else if (here.open <= 0.0) {
        return false;
    }
    const float3 root = sqrt(saturate(here.colour / 8.0));
    kept = float4(GrassPackPair(root.r, root.g), GrassPackPair(root.b, here.open), GrassPackPair(here.decal, here.lift * 0.25 + 0.5), tag);
    if (second) {
        GrassOut[element].colour = kept.xyz;
        GrassOut[element].seed = kept.w;
    } else {
        GrassOut[element].foot = kept.xyz;
        GrassOut[element].height = kept.w;
    }
    return here.open > 0.02;
}

[numthreads(1, 1, 1)]
void GrassClearCS()
{
    GrassArgs.Store4(GRASS_TUFT_ARGS, uint4(GRASS_BLADES * GRASS_BLADE_VERTS, 0u, 0u, 0u));
    GrassArgs.Store(GRASS_TUFT_ARGS + 16, 0u);
    // the stones and their shadows, small on screen, then near
    GrassArgs.Store4(16, uint4(STONE_FAR_VERTS, 0u, 0u, 0u));
    GrassArgs.Store4(32, uint4(6u, 0u, 0u, 0u));
    GrassArgs.Store4(48, uint4(STONE_NEAR_VERTS, 0u, 0u, 0u));
    GrassArgs.Store4(64, uint4(6u, 0u, 0u, 0u));
    // the plants and their shadows, leaves, then stalks
    GrassArgs.Store4(80, uint4(PLANT_CARDS * PLANT_STEPS * 6, 0u, 0u, 0u));
    GrassArgs.Store4(96, uint4(6u, 0u, 0u, 0u));
    GrassArgs.Store4(112, uint4(PLANT_CARDS * PLANT_STEPS * 6, 0u, 0u, 0u));
    GrassArgs.Store4(128, uint4(6u, 0u, 0u, 0u));
}

// Which plant, if any, a cell of the meadow holds in place of its tuft (-1 none), and in `size` how large it is. Each
// kind has patches of its own; `share` is how many of the nearest ring's cells this ring's cell covers, so a plant is
// as common far off as near. As with the stones, one just inside its chance is small, and so never blinks.
int GrassPlantAt(float2 cell, float2 xz, float share, bool meadow, out float size)
{
    const float dry = smoothstep(0.35, 0.8, GrassPatchNoise(xz * 0.25));
    float chance[5];
    chance[PLANT_LEAFY] = 0.0010 + 0.010 * smoothstep(0.55, 0.75, GrassPatchNoise(xz * 0.31 + 19.0));
    chance[PLANT_FERN] = 0.012 * smoothstep(0.6, 0.78, GrassPatchNoise(xz * 0.17 + 57.0)) * (1.0 - dry);
    chance[PLANT_SPIKY] = 0.0008 + 0.005 * smoothstep(0.6, 0.8, GrassPatchNoise(xz * 0.23 + 87.0));
    chance[PLANT_DRY] = 0.0008 + 0.008 * dry;
    chance[PLANT_FLOWER] = 0.0006 + 0.09 * smoothstep(0.6, 0.75, GrassPatchNoise(xz * 0.13 + 131.0)) *
        smoothstep(0.35, 0.6, GrassPatchNoise(xz * 0.9 + 7.0));
    if (!meadow) {
        // on sand and dry earth only straw, in a few places
        chance[PLANT_LEAFY] = chance[PLANT_FERN] = chance[PLANT_SPIKY] = chance[PLANT_FLOWER] = 0.0;
        chance[PLANT_DRY] = 0.006 * smoothstep(0.6, 0.8, GrassPatchNoise(xz * 0.21 + 23.0));
    }
    float pick = GrassHash(cell + 83.9);
    size = 0.0;
    [unroll] for (int kind = 0; kind < 5; ++kind) {
        const float here = min(chance[kind] * share, 0.18);
        if (pick < here) {
            size = saturate((here - pick) / (0.2 * here));
            return kind;
        }
        pick -= here;
    }
    return -1;
}

[numthreads(8, 8, 1)]
void GrassCullCS(uint3 id : SV_DispatchThreadID)
{
    const uint side = (uint)Grid.z;
    if (id.x >= side || id.y >= side) {
        return;
    }
    const float2 cell = Grid.xy + float2(id.xy);
    const float seed = GrassHash(cell);
    const float pick = GrassHash(cell + 17.31);
    if (pick >= Tuft.y) {
        return;
    }
    const float2 jitter = float2(GrassHash(cell + 3.7), GrassHash(cell + 9.2));
    const float2 xz = (cell + jitter) * Grid.w;
    if (xz.x < 1.0 || xz.y < 1.0 || xz.x > (Field.x - 2.0) * Rings.w || xz.y > (Field.y - 2.0) * Rings.w) {
        return;
    }
    // This ring's cells: between the ring inside it and its own edge, overlapping each neighbour over 30 % of the
    // inner radius, where this ring's tufts come in as the inner ring's go out (no seam where the cells double).
    const float across = length(xz - Eye.xz);
    if (across < Look.y * 0.7 || across >= Look.z) {
        return;
    }
    const float fadeIn = Look.y > 0.0 ? saturate((across - Look.y * 0.7) / (Look.y * 0.3)) : 1.0;
    const float fadeOut = Look.z < Rings.y - 0.001 ? 1.0 - saturate((across - Look.z * 0.7) / (Look.z * 0.3)) : 1.0;

    const float h = GrassFieldHeightAt(xz);
    if (h <= Field.z + 0.02) {
        return;
    }
    // gentle ground only: rock faces and cliffs stay bare
    const float dx = GrassFieldHeightAt(xz + float2(0.5, 0.0)) - GrassFieldHeightAt(xz - float2(0.5, 0.0));
    const float dz = GrassFieldHeightAt(xz + float2(0.0, 0.5)) - GrassFieldHeightAt(xz - float2(0.0, 0.5));
    const float steep = length(float2(dx, dz));
    if (steep > 0.75) {
        return;
    }

    float3 foot = float3(xz.x, h, xz.y);
    const float distance = length(foot - Eye.xyz);
    if (distance > Tuft.z) {
        return;
    }
    // a tuft whose full height covers fewer than Wind.w pixels is gone; it grows in over the next pixel and a half
    const float pixels = Tuft.x * Eye.w / max(distance, 0.001);
    const float grow = saturate((pixels - Wind.w) / 1.5);
    if (grow <= 0.0) {
        return;
    }

    const float4 clip = mul(float4(foot, 1.0), ViewProjection);
    if (clip.w <= 0.0) {
        return;
    }
    const float2 ndc = clip.xy / clip.w;
    // a little past the edges: a tuft rooted just below the view still reaches into it
    if (abs(ndc.x) > 1.02 || ndc.y < -1.08 || ndc.y > 1.02) {
        return;
    }
    const int2 pixel = int2(ViewRect.xy + float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5) * ViewRect.zw);
    const int2 low = int2(ViewRect.xy);
    const int2 high = low + int2(ViewRect.zw) - 1;
    const int2 at = clamp(pixel, low, high);
    const float depth = SceneDepth.Load(int3(at, 0));
    const float3 seen = GrassWorldAt(at, depth);
    // The drawn ground (its mesh is coarser than the field far off) must be where the foot is: something nearer is
    // a unit, a building or a prop standing there, and the grass stays out from under it.
    // Seen along the ground one pixel covers a long stretch of it, by up to which the depth moves with the
    // anti-aliasing's offset; near its limit a plant shrinks, so none comes and goes.
    const float along = min(distance / max(Eye.w, 1.0) * distance / max(Eye.y - foot.y, 0.1), 1.0);
    const float tolerance = 0.12 + distance * 0.004 + along;
    const float open = saturate((tolerance - abs(length(seen - Eye.xyz) - distance)) / (tolerance * 0.4));
    if (any(pixel != at)) {
        return;
    }
    // on the drawn surface: its height at the pixel, carried along the slope to the foot, as the pixel lies up to half a
    // pixel off it, elsewhere every frame with the anti-aliasing's offset
    GrassMemory here;
    here.lift = seen.y - GrassFieldHeightAt(seen.xz);
    here.open = open;
    // The lit ground round the foot, not one pixel of it, and none on a decal, fewer within a few pixels of one, so a
    // marker keeps a clean edge from every side.
    here.colour = SceneColour.Load(int3(at, 0)).rgb;
    static const int2 kRound[8] = {int2(-4, -4), int2(0, -5), int2(4, -4), int2(-5, 0), int2(5, 0), int2(-4, 4), int2(0, 5), int2(4, 4)};
    [unroll] for (int tap = 0; tap < 8; ++tap) {
        here.colour += SceneColour.Load(int3(clamp(at + kRound[tap], low, high), 0)).rgb;
    }
    here.colour /= 9.0;
    here.decal = 0.0;
    if (Rings.z > 0.5) {
        here.decal = GrassDecalAt(at);
        [unroll] for (int k = 0; k < 4; ++k) {
            const int2 step = int2(k == 0 ? 4 : (k == 1 ? -4 : 0), k == 2 ? 4 : (k == 3 ? -4 : 0));
            here.decal = max(here.decal, GrassDecalAt(at + step) * 0.6);
        }
    }
    // All of that comes from this frame's picture, which the anti-aliasing shifts by part of a pixel every frame. What
    // grows here, and how large, is told by what the cell remembers of the last frames, so it stands still.
    if (!GrassRemember(cell, here)) {
        return;
    }
    foot.y = h + here.lift;
    const float decal = here.decal;
    // what grows where is told by the ground's colour without the clouds' shadows, or it would change as they pass
    const float3 lit = here.colour;
    const float3 colour = lit / ((1.0 - min(GrassSunAt(at).x, 0.9)) * max(Hour.rgb, 0.02));
    if (decal > 0.85) {
        return;
    }
    float stony = 0.0;
    float sand = 0.0;
    float snowLayer = 0.0;
    const float grassy = (Strata.x > 0.5 ? GrassMaterial(xz, colour, stony, sand, snowLayer) : GrassLikeness(colour)) * (1.0 - decal);
    // The meadow grows in clumps a few units across with thin grass and gaps between, turned off the map's grid.
    const float2 turned = float2(dot(xz, float2(0.8, 0.6)), dot(xz, float2(-0.6, 0.8)));
    const float meadow = GrassPatchNoise(turned / 2.6) * 0.7 + GrassPatchNoise(turned / 0.9 + 13.0) * 0.3;
    const float clump = saturate((meadow - 0.3) / 0.35);
    // Fewer (and, in GrassVS, wider) tufts as they shrink on screen: far meadow reads as soft clumps, not specks.
    const float lod = smoothstep(4.0, 14.0, pixels);
    // A cell may hold a stone on bare ground, or on the map's own snow and ice a stone or a block of ice: far sparser
    // than tufts, in clusters of their own (a list of their own, GroundStonesShader.h), a few in a hundred cells, else
    // sand and dry soil read as a scree. Where one lies, its kind, size and shape come from the map's layers alone, never
    // from the ground's colour: falling snow whitens a stone and leaves it where it is. Whatever lies just inside its
    // chance is small, down to nothing, so nothing blinks as the camera moves.
    float kind = 0.0;
    float cover = 0.0; // how much of a stone the snow covers
    float size;
    int plant = -1;
    const float share = (Grid.w / Rings.x) * (Grid.w / Rings.x);
    const bool plants = Sun.w > 1.5 && pixels > 3.0;
    const float stoneChance = (0.045 * stony + 0.018 * snowLayer) * saturate((GrassPatchNoise(turned / 3.3 + 41.0) - 0.4) / 0.3) *
        (1.0 - decal) * fadeIn * fadeOut * lerp(0.4, 1.0, lod) * step(0.5, fmod(Sun.w, 2.0));
    const float pickStone = GrassHash(cell + 29.7);
    // what grows beside a stone's place is small near its chance: no cell changes from one to the other
    const float beside = saturate((pickStone - stoneChance) / 0.004);
    const float grassChance = Tuft.y * grassy * fadeIn * fadeOut * lerp(0.12, 1.0, clump) * lerp(0.4, 1.0, lod);
    if (pickStone < stoneChance) {
        // gravel, never as wide as the smallest boulder a map has to reclaim (0.25), so none is taken for one
        cover = max(GrassSnowLikeness(colour), snowLayer) * (1.0 - decal);
        const float larger = GrassHash(cell + 63.1);
        const bool ice = GrassHash(cell + 51.3) < 0.25 * saturate(snowLayer * 1.5 - 0.5);
        kind = ice ? 2.0 : 1.0;
        size = ice ? 0.05 + 0.045 * larger * larger
                   : lerp(0.025, 0.04, snowLayer) + 0.03 * larger * larger + 0.02 * pow(larger, 16.0);
        size *= saturate((stoneChance - pickStone) / (0.2 * max(stoneChance, 1.0e-5))) / max(Tuft.x, 0.01);
        // one under the smallest drawn size on screen (the tuft's own test used a full tuft's height) is left out
        if (pixels * size < Wind.w * 0.5) {
            return;
        }
    } else if (pick < grassChance) {
        // tallest in the middle of a clump, short in the thin grass between, lower where the ground is less grassy
        size = lerp(0.55, 1.0, seed) * lerp(0.45, 1.0, clump) * lerp(0.6, 1.0, grassy) *
            saturate((grassChance - pick) / (0.1 * Tuft.y)) * beside;
        float plantSize = 0.0;
        plant = plants ? GrassPlantAt(cell, xz, share, true, plantSize) : -1;
        if (plant >= 0) {
            // small beside a tank: ferns and spiky clumps reach over the grass, weeds and flowers stand in it; each at its
            // own age
            static const float kSizes[5] = {0.5, 0.75, 0.75, 0.75, 0.5};
            size = kSizes[plant] * lerp(0.6, 1.3, seed * seed) *
                plantSize * saturate((grassChance - pick) / (0.1 * Tuft.y)) * smoothstep(3.0, 7.0, pixels) * beside;
        }
    } else {
        // straw on sand and dry earth: warm ground, yellower than red desert or grey dust, none under snow
        const float white = max(GrassSnowLikeness(colour), snowLayer);
        const float warm = saturate((colour.r - colour.b) / (max(colour.r, 0.02) * 0.3) - 0.5) *
            saturate((colour.g - colour.r * 0.66) / (max(colour.r, 0.02) * 0.1)) * step(colour.g, colour.r);
        const float straw = smoothstep(0.3, 0.7, warm * (1.0 - white) * (1.0 - decal));
        float plantSize = 0.0;
        if (plants && straw > 0.0 && steep < 0.4) {
            plant = GrassPlantAt(cell, xz, share, false, plantSize);
        }
        if (plant < 0) {
            return;
        }
        // small where a little more grass would take the cell
        const float apart = saturate((pick - grassChance) / (0.1 * Tuft.y));
        size = 0.7 * lerp(0.6, 1.3, seed * seed) * plantSize * straw * apart * beside * smoothstep(3.0, 7.0, pixels) * fadeIn * fadeOut;
        if (pixels * size < Wind.w * 0.5) {
            return;
        }
    }

    uint slot;
    if (plant >= 0) {
        if (size < 0.05) {
            return;
        }
        const bool stalks = plant >= PLANT_SPIKY;
        uint shadows;
        if (stalks) {
            GrassArgs.InterlockedAdd(116, 1u, slot);
            GrassArgs.InterlockedAdd(132, 1u, shadows);
        } else {
            GrassArgs.InterlockedAdd(84, 1u, slot);
            GrassArgs.InterlockedAdd(100, 1u, shadows);
        }
        if (slot >= PLANT_CAPACITY) {
            return;
        }
        slot += (uint)Field.w + STONE_FAR_CAPACITY + STONE_NEAR_CAPACITY + (stalks ? PLANT_CAPACITY : 0);
        kind = (float)plant;
        cover = 0.0;
    } else if (kind > 0.5) {
        const bool near = pixels * size > 12.0;
        uint shadows;
        if (near) {
            GrassArgs.InterlockedAdd(52, 1u, slot);
            GrassArgs.InterlockedAdd(68, 1u, shadows);
        } else {
            GrassArgs.InterlockedAdd(20, 1u, slot);
            GrassArgs.InterlockedAdd(36, 1u, shadows);
        }
        if (slot >= (near ? STONE_NEAR_CAPACITY : STONE_FAR_CAPACITY)) {
            return;
        }
        slot += (uint)Field.w + (near ? STONE_FAR_CAPACITY : 0);
    } else {
        GrassArgs.InterlockedAdd(GRASS_TUFT_ARGS + 4, 1u, slot);
        if (slot >= (uint)Field.w) {
            return;
        }
    }
    GrassTuft tuft;
    tuft.foot = foot;
    tuft.height = Tuft.x * grow * size * smoothstep(0.0, 0.5, here.open);
    tuft.colour = lit;
    // the whole part: the ring's number, the kind sixteen rings apart, then a stone's snow in sixteen steps and whether it
    // is sandstone; a stone's seed in few enough bits that it stays the same under any of them
    tuft.seed = seed + Look.w + kind * 16.0;
    if (plant < 0 && kind > 0.5) {
        tuft.seed = floor(seed * 4096.0) / 4096.0 + Look.w + kind * 16.0 + round(cover * 15.0) * 64.0 + (sand > 0.5 ? 1024.0 : 0.0);
    }
    GrassOut[slot] = tuft;
}

struct GrassVertex
{
    float4 position : SV_Position;
    float3 colour : COLOR0;
    float3 leaf : TEXCOORD0; // across the blade (-1..1), along it (0 root, 1 tip), the blade's own seed
};

GrassVertex GrassVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    GrassVertex result;
    result.position = float4(0.0, 0.0, -2.0, 1.0);
    result.colour = 0.0;
    result.leaf = float3(0.0, -1.0, 0.0);
    if (instance >= (uint)Field.w) {
        return result; // past the list's capacity: the count can run over it, the tufts can't
    }
    GrassTuft tuft = GrassTufts[instance];
    // a tuft spreads over its cell: wider in the rings further out, where the cells are larger
    const float spread = Rings.x * exp2(floor(tuft.seed));
    tuft.seed = frac(tuft.seed);
    const uint blade = vertex / GRASS_BLADE_VERTS;
    const uint corner = vertex % GRASS_BLADE_VERTS;

    // Triangle list: lower quad (0-5), upper quad (6-11), tip (12-14). Each corner is a height step and a side; an
    // indexed draw asks for the first corner of each such pair alone (GrassBlades.h).
    static const uint kStep[GRASS_BLADE_VERTS] = {0, 0, 1, 1, 0, 1, 1, 1, 2, 2, 1, 2, 2, 2, 3};
    static const float kSide[GRASS_BLADE_VERTS] = {-1, 1, -1, -1, 1, 1, -1, 1, -1, -1, 1, 1, -1, 1, 0};
    const uint step = kStep[corner];
    const float along = (float)step / 3.0;

    const float bladeSeed = frac(tuft.seed * 7.13 + (float)blade * 0.618);
    const float turn = (tuft.seed + (float)blade / GRASS_BLADES) * 6.2831853 + bladeSeed * 1.3;
    float2 facing;
    sincos(turn, facing.y, facing.x);
    const float2 across = float2(-facing.y, facing.x);
    // Three kinds of tuft: grass; broad-leaf weeds in clusters of their own (a few wide, short leaves lying outward,
    // darker green); dry stalks, mostly in the dry patches (thin, tall and nearly straight, straw with a seed head).
    const float2 xz = tuft.foot.xz;
    const float dry = smoothstep(0.35, 0.8, GrassPatchNoise(xz * 0.25));
    const float kindPick = frac(tuft.seed * 41.3);
    // (no weeds of blades where real plants are drawn)
    const bool weed = Sun.w < 1.5 && kindPick < 0.04 + 0.4 * smoothstep(0.58, 0.72, GrassPatchNoise(xz * 0.7 + 113.0));
    const bool stalk = !weed && kindPick > 0.94 - 0.3 * dry;
    const float height = tuft.height * lerp(0.65, 1.0, bladeSeed) * (weed ? 0.55 : (stalk ? 1.35 : 1.0));
    // the blades spread from a root as wide as a third of the tuft's height (or its cell) and lean out, curving more
    // toward the tip: a bush that reads from above, not a needle
    const float2 root = facing * max(spread * 0.45, height * 0.3) * lerp(0.3, 1.0, bladeSeed) * (stalk ? 0.4 : 1.0);
    // leaning well over, so the blades show from the game's steep camera and not only as dots
    const float lean = lerp(0.3, 0.8, frac(bladeSeed * 3.7)) * height * (weed ? 1.6 : (stalk ? 0.3 : 1.0));
    float2 offset = root + facing * lean * along * along;

    // Wind: a slow, broad gust over the ground plus a gentle stir of the blade's own; more toward the tip. Kept slow:
    // a fast flutter turns thin blades edge-on and back each few frames, which reads as blinking.
    const float gust = sin(Tuft.w * 0.6 + dot(xz, Wind.xy) * 0.35) * 0.5 + 0.5;
    const float flutter = sin(Tuft.w * 1.7 + bladeSeed * 6.28 + xz.x * 1.3);
    offset += Wind.xy * (gust * 0.85 + flutter * 0.15) * Wind.z * height * along * along;
    const float rise = height * along * (1.0 - 0.2 * along * along);

    // A blade a fifth as wide as it is tall at the root, and never under about a pixel, tapering to the tip; up to
    // 2.5 times wider as the tuft shrinks on screen (the cull pass keeps fewer of them there).
    const float distance = length(tuft.foot - Eye.xyz);
    const float pixelSize = distance / max(Eye.w, 1.0);
    const float tuftPixels = tuft.height / max(pixelSize, 1e-5);
    const float lod = smoothstep(4.0, 14.0, tuftPixels);
    const float contrast = smoothstep(2.0, 10.0, tuftPixels);
    // Flowers in a few clumps: some blades carry a white or yellow head on their top third, once a tuft is tall
    // enough on screen that a head is more than a speck; a head's top stays wide instead of tapering to a point.
    const float clump = smoothstep(0.62, 0.7, GrassPatchNoise(xz * 0.45 + 71.0));
    const float flowerSeed = frac(bladeSeed * 13.7 + tuft.seed * 5.3);
    const bool flower = !weed && !stalk && clump * contrast > 0.3 && flowerSeed < 0.3;
    // a weed's leaf is widest in its middle and rounded at the tip; a stalk's seed head is its widest part
    const float leaf = step == 1 ? 1.0 : (step == 2 ? 0.75 : 0.0);
    const float taper = (flower || stalk) && step >= 2 ? 0.55 : (weed ? leaf : 1.0 - along * 0.85);
    const float bladeWidth = height * (weed ? 0.55 : (stalk ? 0.08 : 0.2));
    const float width = max(bladeWidth, pixelSize * 1.2) * lerp(2.5, 1.0, lod) * taper;
    offset += across * width * 0.5 * kSide[corner];

    const float3 world = tuft.foot + float3(offset.x, rise, offset.y);
    result.position = mul(float4(world, 1.0), ViewProjection);
    // Dark at the root (the blades shade each other and the ground under them), the tip lit and yellower, as a
    // sunlit blade is against the ground it grows from; each blade a little lighter or darker than its neighbours.
    // A tuft only a few pixels tall keeps the ground's own colour (else its bright tip is a speck and the meadow
    // turns to noise from a player's height); the root's shade and the tip's light come in as it grows on screen.
    const float lift = along * along * (3.0 - 2.0 * along);
    const float shade = lerp(1.0, lerp(0.3, 1.9, lift) * lerp(0.8, 1.2, bladeSeed), contrast);
    // the tips more saturated and yellower than the ground: the lit blade, not the soil between
    const float grey = dot(tuft.colour, float3(0.3, 0.59, 0.11));
    const float3 vivid = max(lerp(grey.xxx, tuft.colour, 1.0 + 0.7 * lift * contrast), 0.0);
    const float3 tint = lerp(1.0, lerp(float3(0.95, 1.0, 0.92), float3(1.15, 1.1, 0.7), lift), contrast);
    // Meadow patches a few units across, drier and yellower or lusher and darker than the ground's colour: broad
    // enough to read from the play view as a meadow and not as noise, so they show at any size on screen.
    const float lush = GrassPatchNoise(xz * 0.6 + 31.0);
    const float3 patch = lerp(float3(0.82, 0.95, 0.74) * lerp(0.82, 1.05, lush), float3(1.12, 1.05, 0.8), dry);
    float3 colour = vivid * shade * tint * lerp(1.0, patch, lerp(0.7, 1.0, contrast));
    // a weed's leaves deeper and bluer green, a stalk straw-coloured with a brown seed head (both from the ground's
    // light, so they sit in its shadow and sun); kept to the ground's colour while the tuft is a speck on screen
    if (weed) {
        colour = lerp(colour, colour * float3(0.72, 0.92, 0.78), contrast);
    } else if (stalk) {
        // at most about one and a half times the ground's brightness at the tip: brighter reads as frost
        const float3 hue = step >= 2 ? float3(0.85, 0.62, 0.4) : float3(1.25, 1.05, 0.65);
        const float3 straw = grey * lerp(0.55, 1.2, lift) * hue;
        colour = lerp(colour, straw, contrast);
    }
    // a flower's head is lit as the ground it grows from is
    if (flower && step >= 2) {
        const float light = grey * 1.7;
        colour = light * (flowerSeed < 0.15 ? float3(0.95, 0.95, 0.9) : float3(1.0, 0.85, 0.25));
    }
    result.colour = Look.x > 0.5 ? float3(1.0, 0.0, 1.0) : colour;
    result.leaf = float3(kSide[corner], along, Look.x > 0.5 ? -1.0 : bladeSeed);
    return result;
}

// A blade's leaf: a lighter midrib, faint parallel veins, darker rolled edges and a drier tip. Each detail fades out
// where it would be finer than about a pixel (fwidth), so a far blade keeps its plain colour instead of shimmering.
float4 GrassPS(GrassVertex input) : SV_Target
{
    float3 colour = input.colour;
    if (input.leaf.y >= 0.0 && input.leaf.z >= 0.0) {
        const float across = abs(input.leaf.x);
        const float pixel = max(fwidth(input.leaf.x), 1.0e-4);
        // folded along the midrib, one half turned to the light: still reads on a blade three pixels wide
        const float fold = clamp(input.leaf.x / max(pixel, 0.12), -1.0, 1.0) * saturate(1.7 - pixel);
        const float rib = (1.0 - smoothstep(0.05, 0.05 + pixel * 1.5, across)) * saturate(1.6 - pixel * 1.6);
        const float veins = (0.5 + 0.5 * cos(across * 18.85)) * saturate(1.0 - pixel * 7.0);
        const float edge = smoothstep(0.6, 1.0, across) * saturate(1.4 - pixel * 2.0);
        const float lengthPixel = max(fwidth(input.leaf.y), 1.0e-4);
        const float streak = sin(input.leaf.y * 23.0 + input.leaf.z * 40.0) * saturate(1.0 - lengthPixel * 12.0);
        colour *= 1.0 + 0.24 * fold + 0.35 * rib - 0.14 * veins - 0.2 * edge + 0.06 * streak;
        const float dryTip = smoothstep(0.82, 1.0, input.leaf.y) * (0.25 + 0.35 * frac(input.leaf.z * 7.7));
        colour = lerp(colour, colour * float3(1.08, 0.92, 0.62), dryTip);
    }
    return float4(colour, 1.0);
}

// The meadow's tint at xz as GrassVS tints a full-size tuft, held at 1 at most (the carpet only multiplies): drier
// and yellower or lusher and darker patches a few units across.
float3 GrassCarpetPatch(float2 xz)
{
    const float dry = smoothstep(0.35, 0.8, GrassPatchNoise(xz * 0.25));
    const float lush = GrassPatchNoise(xz * 0.6 + 31.0);
    const float3 patch = lerp(float3(0.82, 0.95, 0.74) * lerp(0.82, 1.05, lush), float3(1.12, 1.05, 0.8), dry);
    return min(patch / 1.05, 1.0);
}

uint GrassPackFactor(float3 f, float amount)
{
    const uint4 q = (uint4)round(saturate(float4(f, amount)) * 255.0);
    return q.r | (q.g << 8) | (q.b << 16) | (q.a << 24);
}

#define TUFT_PIXELS 7.0
// the carpet begins and is full at these shares of the tufts' reach (GrassCover.cpp's kCarpetFrom is the first)
#define CARPET_FROM 0.2
#define CARPET_FULL 0.3

// Four numbers of a cell's own, each 0..1
float4 GrassHash4(float2 p)
{
    const uint2 v = GrassBits(p);
    return float4(v.x >> 16u, v.x & 65535u, v.y >> 16u, v.y & 65535u) * (1.0 / 65536.0);
}

// One blade seen from above: how light it is `from` its middle, lying along `way` and `reach` long each side, its
// width between the squared distances `thin` and `thick`.
float GrassBlade(float2 from, float2 way, float reach, float thin, float thick, float lightness)
{
    const float2 off = from - way * clamp(dot(from, way), -reach, reach);
    return (1.0 - smoothstep(thin, thick, dot(off, off))) * (0.5 + 0.5 * lightness);
}

// One layer of blades at p (in cells, a pixel being `pixel` cells wide): x is the lightness of the blade over p (0
// between blades), y how yellow it is. A cell holds two short blades, each with its own place, direction, length
// and colour, and both keep inside it, so only p's own cell is looked at.
float2 GrassBladeCells(float2 p, float pixel)
{
    const float2 cell = floor(p);
    const float2 middle = p - cell - 0.5;
    // a blade is about a pixel wide whatever the height (squared distances)
    const float thin = 0.12 * pixel * pixel;
    const float thick = pixel * pixel;
    const float4 own = GrassHash4(cell);
    const float4 more = frac(own.wzyx * 7.31 + 0.37);
    const float first = GrassBlade(middle - 0.36 * (own.xy - 0.5), normalize(own.zw - 0.5 + 1e-4),
                                   0.14 + 0.14 * more.x, thin, thick, more.y);
    const float second = GrassBlade(middle - 0.36 * (more.zw - 0.5), normalize(float2(more.y, own.x) - 0.5 + 1e-4),
                                    0.14 + 0.14 * own.z, thin, thick, more.x);
    return first > second ? float2(first, own.w) : float2(second, more.z);
}

// The meadow seen from above at xz, where a pixel covers `pixelSize` world units: a dense field of short light
// blades in every direction over darker gaps, in two layers of cells that never line up. A blade is never under a
// few pixels long (TUFT_PIXELS a cell), so the meadow keeps its texture from any height; the tint averages about 1.
float3 GrassBladeField(float2 xz, float pixelSize)
{
    const float level = log2(max(TUFT_PIXELS * pixelSize / 0.12, 1.0));
    const float whole = floor(level);
    // one size of blades most of the way; the next takes over in the middle of the step
    const float part = smoothstep(0.3, 0.7, level - whole);
    // turned off the map's grid, so no rows show
    const float2 turned = float2(dot(xz, float2(0.82, -0.57)), dot(xz, float2(0.57, 0.82)));
    const float2 other = float2(dot(xz, float2(0.39, 0.92)), dot(xz, float2(-0.92, 0.39)));
    float2 blades = 0.0;
    for (int n = 0; n < 2; ++n) {
        const float weight = n == 0 ? 1.0 - part : part;
        if (weight > 0.0) {
            const float cellSize = 0.12 * exp2(whole + n);
            const float2 one = GrassBladeCells(turned / cellSize + 11.0 * (whole + n), pixelSize / cellSize);
            const float2 two =
                GrassBladeCells(other / (cellSize * 1.31) + 23.0 * (whole + n), pixelSize / (cellSize * 1.31));
            blades += (one.x > two.x ? one : two) * weight;
        }
    }
    const float3 blade = lerp(float3(1.12, 1.26, 0.98), float3(1.36, 1.32, 0.98), blades.y);
    // The larger the ground a pixel covers, the more real blades it holds and the fainter one drawn over it stands out:
    // at full strength a blade metres long read as a scribble on the meadow.
    const float strength = lerp(1.0, 0.35, saturate(0.5 * log2(max(pixelSize / 0.035, 1.0))));
    const float3 lit = lerp(1.0, lerp(float3(0.86, 0.88, 0.86), blade, blades.x), strength);
    // from the highest views a pixel holds whole tufts: there the meadow is plain again
    return lerp(1.0, lit, saturate(2.0 - pixelSize / 0.6));
}

// Half resolution: a tint and its amount per 2x2 block of pixels, from the block's middle (the patches and the
// clumps are broad), and the depth there; GrassCarpetPS adds the blades per pixel.
uint2 GrassCarpetSize()
{
    return (uint2(ViewRect.zw) + 1) / 2;
}

#define GRASS_CARPET_BANDS 32

float2 GrassCarpetWithout(uint band)
{
    const float4 two = CarpetWithout[band >> 1];
    return (band & 1u) != 0u ? two.zw : two.xy;
}

// Whether no pixel GrassCarpetVS draws reads the block with this pixel in its middle.
bool GrassCarpetUnread(int2 pixel)
{
    const float2 at = float2(pixel) - ViewRect.xy;
    const float last = GRASS_CARPET_BANDS - 1;
    const float2 above = GrassCarpetWithout((uint)clamp(floor((at.y - 3.0) / Grid.y), 0.0, last));
    const float2 below = GrassCarpetWithout((uint)clamp(floor((at.y + 3.0) / Grid.y), 0.0, last));
    // nothing is drawn past the view's sides
    const float first = max(above.x, below.x);
    const float end = min(above.y, below.y);
    return at.x >= (first > 0.0 ? first + 3.0 : 0.0) && at.x < (end < ViewRect.z ? end - 3.0 : ViewRect.z);
}

// The pixel in the middle of a block.
int2 GrassCarpetPixel(uint2 block)
{
    return int2(ViewRect.xy) + int2(min(block * 2 + 1, uint2(ViewRect.zw) - 1));
}

// What the carpet needs of the lit ground's colour at a pixel: how white it is over the map's layers, else how much it
// reads as grass.
float GrassCarpetGround(int2 pixel)
{
    const float3 colour =
        SceneColour.Load(int3(pixel, 0)).rgb / ((1.0 - min(GrassSunAt(pixel).x, 0.9)) * max(Hour.rgb, 0.02));
    return Strata.x > 0.5 ? GrassWhite(colour) : GrassLikeness(colour);
}

// Keeps that for GrassCarpetCS where the frame itself is read and not a copy: the tufts are drawn over it in between.
[numthreads(8, 8, 1)]
void GrassCarpetGroundCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = GrassCarpetSize();
    if (id.x >= size.x || id.y >= size.y) {
        return;
    }
    const int2 pixel = GrassCarpetPixel(id.xy);
    if (GrassCarpetUnread(pixel)) {
        return;
    }
    CarpetOut[(id.y * size.x + id.x) * 2] = asuint(GrassCarpetGround(pixel));
}

// A block's tint and how much of it, packed, and the depth at its middle; `kept` is what GrassCarpetGroundCS left there.
// `whiteFirst`: ground that snow whitens all over is known before its height and layers are read.
uint GrassCarpetOf(int2 pixel, uint kept, const bool whiteFirst, out float depth)
{
    const uint none = GrassPackFactor(float3(1.0, 1.0, 1.0), 0.0);
    depth = SceneDepth.Load(int3(pixel, 0));
    if (depth >= 1.0) {
        return none; // the sky
    }
    const float3 seen = GrassWorldAt(pixel, depth);
    const float2 xz = seen.xz;
    if (xz.x < 1.0 || xz.y < 1.0 || xz.x > (Field.x - 2.0) * Rings.w || xz.y > (Field.y - 2.0) * Rings.w) {
        return none;
    }
    // Where the tufts are tall enough to read they are the grass, and the carpet leaves the ground to them: it
    // comes in over the far part of their reach (Tuft.z, where a tuft is down to its smallest size).
    const float distance = length(seen - Eye.xyz);
    const float past = smoothstep(CARPET_FROM, CARPET_FULL, distance / max(Tuft.z, 1.0));
    if (past <= 0.0) {
        return none;
    }
    float ground = asfloat(kept);
    bool known = Grid.x > 0.5;
    [branch] if (whiteFirst && Strata.x > 0.5 && Layers[2].w > 0.0) {
        if (!known) {
            ground = GrassCarpetGround(pixel);
            known = true;
        }
        if (ground > 0.991) {
            return none; // at most a hundredth of it is grass, whatever the layers are
        }
    }
    const float h = GrassFieldHeightAt(xz);
    // the ground itself above the water, not a unit, building or tuft standing on it (the drawn mesh is coarser than
    // the field far off)
    if (h <= Field.z + 0.02 || abs(seen.y - h) > 0.25 + distance * 0.004) {
        return none;
    }
    const float2 slope = float2(GrassFieldHeightAt(xz + float2(0.5, 0.0)) - GrassFieldHeightAt(xz - float2(0.5, 0.0)),
                                GrassFieldHeightAt(xz + float2(0.0, 0.5)) - GrassFieldHeightAt(xz - float2(0.0, 0.5)));
    const float steep = smoothstep(0.75, 0.5, length(slope));
    if (steep <= 0.0) {
        return none;
    }
    const float decal = Rings.z > 0.5 ? GrassDecalAt(pixel) : 0.0;
    if (!known) {
        ground = GrassCarpetGround(pixel);
    }
    float stony;
    float sand;
    float snow;
    const float cover = Strata.x > 0.5 ? GrassMaterialUnder(xz, ground, stony, sand, snow) : ground;
    const float grassy = cover * steep * (1.0 - decal);
    if (grassy <= 0.01) {
        return none;
    }
    const float pixelSize = distance / max(Eye.w, 1.0);
    const float amount = grassy * Look.y * past;
    // clumps of the cull's meadow (2.6 and 0.9 units, turned off the map's grid): each fades out where it falls under
    // about six pixels (three samples of this half-resolution grid)
    const float2 turned = float2(dot(xz, float2(0.8, 0.6)), dot(xz, float2(-0.6, 0.8)));
    const float w0 = saturate(2.6 / pixelSize / 6.0 - 1.0);
    const float w1 = saturate(0.9 / pixelSize / 6.0 - 1.0);
    float grain = (GrassPatchNoise(turned / 2.6) - 0.5) * 0.6 * w0;
    if (w1 > 0.0) {
        grain += (GrassPatchNoise(turned / 0.9 + 13.0) - 0.5) * 0.5 * w1;
    }
    float3 tint = GrassCarpetPatch(xz) * (0.9 + 0.22 * grain);
    if (Look.x > 0.5) {
        tint = float3(1.0, 0.0, 1.0); // ren_GrassDebug: where the carpet lies
    }
    return GrassPackFactor(min(tint, 1.0), amount);
}

[numthreads(8, 8, 1)]
void GrassCarpetCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = GrassCarpetSize();
    if (id.x >= size.x || id.y >= size.y) {
        return;
    }
    const int2 pixel = GrassCarpetPixel(id.xy);
    if (GrassCarpetUnread(pixel)) {
        return;
    }
    const uint index = (id.y * size.x + id.x) * 2;
    float depth;
    CarpetOut[index] = GrassCarpetOf(pixel, CarpetOut[index], false, depth);
    CarpetOut[index + 1] = asuint(depth);
}

// The view in tiles of 8x8 blocks, one group of GrassCarpetTilesCS each; their marks lie behind the blocks.
uint2 GrassCarpetTiles()
{
    return (GrassCarpetSize() + 7) / 8;
}

groupshared uint gCarpetMark;

// GrassCarpetCS, and for each tile 1 when any of its blocks has some carpet. A block without says so everywhere, also
// where GrassCarpetVS would not draw, as its neighbours' pixels read it; its depth is never read.
[numthreads(8, 8, 1)]
void GrassCarpetTilesCS(uint3 id : SV_DispatchThreadID, uint3 tile : SV_GroupID, uint member : SV_GroupIndex)
{
    if (member == 0u) {
        gCarpetMark = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const uint2 size = GrassCarpetSize();
    if (id.x < size.x && id.y < size.y) {
        const int2 pixel = GrassCarpetPixel(id.xy);
        const uint index = (id.y * size.x + id.x) * 2;
        uint factor = 0u;
        float depth = 1.0;
        [branch] if (!GrassCarpetUnread(pixel)) {
            factor = GrassCarpetOf(pixel, CarpetOut[index], true, depth);
        }
        CarpetOut[index] = factor;
        [branch] if ((factor >> 24) != 0u) {
            CarpetOut[index + 1] = asuint(depth);
            InterlockedOr(gCarpetMark, 1u);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (member == 0u) {
        CarpetOut[size.x * size.y * 2 + tile.y * GrassCarpetTiles().x + tile.x] = gCarpetMark;
    }
}

// Six vertices for each tile: marked ones side by side are one rectangle, drawn by the first of them, so a meadow that
// fills the view is not cut into thousands. Off the screen for the others.
float4 GrassCarpetTilesVS(uint vertex : SV_VertexID) : SV_Position
{
    static const uint2 kCorners[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint2 size = GrassCarpetSize();
    const uint across = GrassCarpetTiles().x;
    const uint marks = size.x * size.y * 2;
    const uint place = vertex / 6;
    const uint2 tile = uint2(place % across, place / across);
    if (Carpet[marks + place] == 0u || (tile.x > 0u && Carpet[marks + place - 1u] != 0u)) {
        return float4(2.0, 2.0, 2.0, 1.0);
    }
    uint past = tile.x + 1u;
    [loop] while (past < across && Carpet[marks + tile.y * across + past] != 0u) {
        ++past;
    }
    const uint2 side = kCorners[vertex % 6];
    const uint2 corner = uint2(side.x == 0u ? tile.x : past, tile.y + side.y);
    const float2 at = min(float2(corner * 16), ViewRect.zw) / ViewRect.zw;
    return float4(at * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// Per band of rows a rectangle left and one right of the columns without carpet, each two triangles.
float4 GrassCarpetVS(uint vertex : SV_VertexID) : SV_Position
{
    const uint band = min(vertex / 12, GRASS_CARPET_BANDS - 1);
    const uint corner = vertex % 6;
    const float2 without = GrassCarpetWithout(band);
    const bool second = vertex % 12 >= 6;
    const bool right = corner == 1 || corner == 3 || corner == 4;
    const bool low = corner == 2 || corner == 4 || corner == 5;
    const float across = second ? (right ? ViewRect.z : without.y) : (right ? without.x : 0.0);
    const float down = min((float)(band + (low ? 1 : 0)) * Grid.y, ViewRect.w);
    return float4(across / ViewRect.z * 2.0 - 1.0, 1.0 - down / ViewRect.w * 2.0, 0.0, 1.0);
}

uint GrassCarpetBlock(int2 cell, uint2 size)
{
    return ((uint)clamp(cell.y, 0, (int)size.y - 1) * size.x + (uint)clamp(cell.x, 0, (int)size.x - 1)) * 2;
}

float4 GrassCarpetPS(float4 position : SV_Position) : SV_Target
{
    const float2 local = position.xy - ViewRect.xy;
    if (any(local < 0.0) || any(local >= ViewRect.zw)) {
        discard;
    }
    // The four blocks round the pixel (a block's values are those of its middle). Only where all four are meadow:
    // the edge of a unit or a tree keeps a thin gap of plain ground instead of a speckled rim.
    const uint2 size = GrassCarpetSize();
    const float2 at = (local - 1.5) * 0.5;
    const int2 first = int2(floor(at));
    const float2 part = at - first;
    const int2 nearest = first + int2(part.x < 0.5 ? 0 : 1, part.y < 0.5 ? 0 : 1);
    const uint own = Carpet[GrassCarpetBlock(nearest, size)];
    // nothing of the carpet here (the common case near the eye, where the tufts stand): one read and out
    if ((own >> 24) == 0u) {
        discard;
    }
    const uint4 block = uint4(GrassCarpetBlock(first, size), GrassCarpetBlock(first + int2(1, 0), size),
                              GrassCarpetBlock(first + int2(0, 1), size), GrassCarpetBlock(first + int2(1, 1), size));
    const uint4 amounts = uint4(Carpet[block.x], Carpet[block.y], Carpet[block.z], Carpet[block.w]) >> 24;
    const float amount = min(min(amounts.x, amounts.y), min(amounts.z, amounts.w)) / 255.0;
    if (amount <= 0.004) {
        discard;
    }
    // the ground is a plane between the blocks, and depth runs straight over a plane on screen
    const float depth =
        lerp(lerp(asfloat(Carpet[block.x + 1]), asfloat(Carpet[block.y + 1]), part.x),
             lerp(asfloat(Carpet[block.z + 1]), asfloat(Carpet[block.w + 1]), part.x), part.y);
    const float2 screen = local / ViewRect.zw;
    const float4 world = mul(float4(screen.x * 2.0 - 1.0, 1.0 - screen.y * 2.0, depth, 1.0), InverseViewProjection);
    const float3 fromEye = world.xyz / world.w;
    const float3 tint = float3(own & 255u, (own >> 8) & 255u, (own >> 16) & 255u) / 255.0;
    const float3 blades = GrassBladeField(fromEye.xz + Eye.xz, length(fromEye) / max(Eye.w, 1.0));
    // half of the factor (GpuBlend::MultiplyDouble): a blade in the sun is lighter than the ground under it, and the
    // patches (1 at most) are lifted and evened out so that the meadow is as bright with the carpet as without
    return float4(0.5 * lerp(1.0, (0.27 + 0.95 * tint) * blades, amount), 1.0);
}
)hlsl";
} // namespace moho
