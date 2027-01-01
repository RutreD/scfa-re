// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

#include "moho/render/lights/LightFieldHistory.h"

/**
 * The HLSL of the light field (LightField.cpp), in pieces that two passes are joined from: FieldCS works out every cell
 * of the window, FieldTilesCS (ren_LightFieldLean) the tiles of a work list (LightFieldPlan.h). What a light and a
 * shadow add to a cell is the same text in both. Tests compile it on their own.
 */
namespace moho::lights
{
  inline constexpr char kFieldConstantsSource[] = R"HLSL(
cbuffer FieldConstants : register(b0)
{
    float4 gOrigin;   // originX, originZ, cellSize, lightCount
    float4 gDims;     // cells, layers, height samples in x, height samples in z
    float4 gLayerH;
    float4 gMap;      // unused, unused, water elevation, water on
    float4 gAbsorb;   // absorption per world unit of water, per channel
    float4 gSun;      // towards the sun, 1 when it is up
    float4 gMisc;     // frame seed, caster count, frames averaged at most, shadows on
    float4 gHist;     // window shift in cells (x, z), history usable, the known sun: 0 march it anew, 1 keep it, 2 an eighth of the tiles anew
#if SCFA_WATER_LEVELS
    float4 gWater;    // water bodies: the word offset of the level table behind the heights, blocks in x, blocks in z
#endif
};

)HLSL";

  inline constexpr char kFieldBuffersSource[] =
    R"HLSL(StructuredBuffer<float4> Lights : register(t0);   // three float4 per light, the data layout of LightGrid.h
StructuredBuffer<uint> Heights : register(t1);    // the map's raw uint16 heights, two to a word
StructuredBuffer<float4> Casters : register(t2);  // four float4 per shadow caster: centre, then three axes with 1 / length squared in w
StructuredBuffer<uint> VisPrev : register(t3);     // KeepFieldVisibility's word per cell, then the sun visibility of the two lowest layers
RWStructuredBuffer<float4> Field : register(u0);
RWStructuredBuffer<uint> VisCur : register(u1);

)HLSL";

  inline constexpr char kFieldSharedSource[] = R"HLSL(#define CHUNK 1024
groupshared uint sList[CHUNK];
groupshared uint sCount;
groupshared uint sAnyRay; // whether a cell of the tile tests its lights against the casters

#define SAMPLES 4

uint Hash(uint v)
{
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// How much of the light a caster (the ellipsoid in its box) takes from the cell: the length of the ray inside it, soft.
float CasterShadow(float3 p, float3 d, float len, uint ci)
{
    float4 c = Casters[ci * 4];
    float4 a0 = Casters[ci * 4 + 1];
    float4 a1 = Casters[ci * 4 + 2];
    float4 a2 = Casters[ci * 4 + 3];
    float3 rel = p - c.xyz;
    float3 x = float3(dot(rel, a0.xyz) * a0.w, dot(rel, a1.xyz) * a1.w, dot(rel, a2.xyz) * a2.w);
    float3 dd = float3(dot(d, a0.xyz) * a0.w, dot(d, a1.xyz) * a1.w, dot(d, a2.xyz) * a2.w);
    float3 xs = x * 1.25;
    float3 ds = dd * 1.25;
    float3 ls = xs + ds;
    float shadow = 1.0;
    if (dot(xs, xs) > 1.0 && dot(ls, ls) > 1.0)
    {
        float a2s = dot(ds, ds);
        float bs = dot(xs, ds);
        float cs = dot(xs, xs) - 1.0;
        float disc = bs * bs - a2s * cs;
        if (disc > 0.0 && a2s > 0.00000001)
        {
            float root = sqrt(disc);
            float tEnter = max((-bs - root) / a2s, 0.0);
            float tExit = min((-bs + root) / a2s, 1.0);
            if (tExit > tEnter)
            {
                float thick = saturate((tExit - tEnter) * sqrt(a2s));
                thick = thick * thick * (3.0 - 2.0 * thick);
                float behind = saturate(tEnter * len / 10.0);
                shadow = 1.0 - 0.6 * thick * (1.0 - 0.6 * behind);
            }
        }
    }
    return shadow;
}

static const float kLH[5] = {0.5, 0.3, 3.0, 10.0, 30.0};

float HeightAt(uint x, uint z)
{
    uint idx = z * (uint)gDims.z + x;
    uint word = Heights[idx >> 1];
    return (float)((idx & 1u) != 0u ? (word >> 16) : (word & 0xFFFFu)) * 0.0078125;
}

// The terrain at a world position, bilinear in the engine's own samples (one sample per world unit).
float GroundAt(float2 xz)
{
    float2 g = clamp(xz, float2(0.0, 0.0), float2(gDims.z - 1.001, gDims.w - 1.001));
    uint2 i = (uint2)g;
    float2 f = g - (float2)i;
    float h00 = HeightAt(i.x, i.y);
    float h10 = HeightAt(i.x + 1, i.y);
    float h01 = HeightAt(i.x, i.y + 1);
    float h11 = HeightAt(i.x + 1, i.y + 1);
    return lerp(lerp(h00, h10, f.x), lerp(h01, h11, f.x), f.y);
}

// SCFA_WATER_LEVELS is defined (to 1, in front of this text) only for a map with water bodies. Without it every line below compiles to what the
// field was before water bodies (the compiler turns the same lines into other instructions once a branch is added, and the last bits of the
// field, and so of the frames, changed).
#if SCFA_WATER_LEVELS
// The level of the water over a world position (-10000: none). A map with water bodies has a level per 2 x 2 block (the water map's texel),
// 16 bits each in the words that follow the heights.
float WaterLevelAt(float2 xz)
{
    int2 b = clamp((int2)floor(xz * 0.5), int2(0, 0), int2((int)gWater.y - 1, (int)gWater.z - 1));
    uint index = (uint)b.y * (uint)gWater.y + (uint)b.x;
    uint word = Heights[(uint)gWater.x + (index >> 1)];
    uint raw = (index & 1u) != 0u ? (word >> 16) : (word & 0xFFFFu);
    return raw == 0xFFFFu ? -10000.0 : (float)raw * 0.0078125;
}
#endif

// What the water between the receiver p and the light point q lets through (red goes first); 1 where the segment is above the surface. The
// surface is the line between the level over p and the level over q (the same level on a map without water bodies).
float3 WaterTransmit(float3 p, float3 q)
{
    if (gMap.w < 0.5)
    {
        return float3(1, 1, 1);
    }
#if SCFA_WATER_LEVELS
    float dp = p.y - WaterLevelAt(p.xz);
    float dq = q.y - WaterLevelAt(q.xz);
#else
    float dp = p.y - gMap.z;
    float dq = q.y - gMap.z;
#endif
    if (dp >= 0.0 && dq >= 0.0)
    {
        return float3(1, 1, 1);
    }
    float below = 1.0;
    if (dp > 0.0 || dq > 0.0)
    {
        below = dp < 0.0 ? (-dp) / (dq - dp) : (-dq) / (dp - dq);
    }
    return exp(-gAbsorb.xyz * (length(q - p) * below));
}

// How much of the sun reaches p: the terrain between p and the sun, marched along the sun's direction with steps that grow with the distance
// (long shadows of a low sun), and a penumbra that widens with it.
float SunVis(float3 p)
{
    float vis = 1.0;
    [loop] for (int i = 0; i < 40; ++i)
    {
        float u = ((float)i + 0.5) / 40.0;
        float t = 0.3 + 500.0 * u * u;
        float3 q = p + gSun.xyz * t;
        float clearance = q.y - GroundAt(q.xz) - 0.15;
        vis = min(vis, saturate(clearance / (0.3 + 0.012 * t)));
    }
    return vis;
}

// The sun visibility of a cell: from one point while the cells are small; from four points around the centre once a cell is two units or more
// (zoomed out), so the edge of a ridge shadow crosses the cell in steps and the filtered field does not show it as stairs.
float SunVisCell(float3 p)
{
    float cs = gOrigin.z;
    if (cs < 1.9)
    {
        return SunVis(p);
    }
    float o = 0.25 * cs;
    float sum = 0.0;
    [unroll] for (int k = 0; k < 4; ++k)
    {
        float2 d = float2((k & 1) != 0 ? o : -o, (k & 2) != 0 ? o : -o);
        float3 q = float3(p.x + d.x, p.y, p.z + d.y);
        q.y = max(q.y, GroundAt(q.xz) + 0.3);
        sum += SunVis(q);
    }
    return 0.25 * sum;
}

// The ridges between the receiver and a light: the ray is marched over the terrain; the visibility falls off as it passes close to the
// ground, with a penumbra that widens along the ray.
float TerrainVis(float3 p, float3 d, float len)
{
    float vis = 1.0;
    [unroll] for (int i = 0; i < 12; ++i)
    {
        float t = ((float)i + 0.5) / 12.0;
        float3 q = p + d * t;
        float clearance = q.y - GroundAt(q.xz) - 0.25;
        vis = min(vis, saturate(clearance / (0.5 + 0.12 * t * len)));
    }
    return vis;
}

)HLSL";

  /**
   * FieldCS up to the list of the lights over its tile.
   */
  inline constexpr char kFieldLightsSource[] = R"HLSL([numthreads(8, 8, 1)]
void FieldCS(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    uint cells = (uint)gDims.x;
    uint layer = gid.z;
    uint2 cell = gid.xy * 8 + tid.xy;
    float cs = gOrigin.z;
    float2 xz = gOrigin.xy + ((float2)cell + 0.5) * cs;
    float ground = GroundAt(xz);
#if SCFA_WATER_LEVELS
    float level = WaterLevelAt(xz);
    float surface = max(ground, level);
#else
    float surface = gMap.w > 0.5 ? max(ground, gMap.z) : ground;
#endif
    float3 p = float3(xz.x, layer == 0 ? ground + kLH[0] : surface + kLH[layer], xz.y);
    float2 tileMin = gOrigin.xy + (float2)(gid.xy * 8) * cs;
    float2 tileMax = tileMin + 8.0 * cs;

    float3 E = float3(0, 0, 0);
    float3 D = float3(0, 0, 0);
    float W = 0.0;
    uint cellId = (layer * cells + cell.y) * cells + cell.x;
    bool shadows = gMisc.w > 0.5;
    // The last frame's cell at this place. The tile's place in the world, not in the window, says whose turn it is: the window moves.
    uint frame = (uint)gMisc.x;
    uint2 tile = (uint2)((int2)round(tileMin / (8.0 * cs)));
    int2 old = (int2)cell + (int2)gHist.xy;
    bool known = gHist.z > 0.5 && old.x >= 0 && old.y >= 0 && old.x < (int)cells && old.y < (int)cells;
    uint oldAt = known ? (uint)old.y * cells + (uint)old.x : 0u;
    uint before = known && shadows ? VisPrev[layer * cells * cells + oldAt] : 0u;
    // Every other tile tests its lights in a frame, the rest keep what they found unless their light changed (FieldTestsNow).
    bool turn = ((tile.x + tile.y + layer + frame) & 1u) == 0u;
    float most = gMisc.z;
    if (index == 0)
    {
        sAnyRay = 0;
    }
    // SAMPLES reservoirs: each ends up holding one light, chosen with probability (luminance x attenuation) / sum: the shadow rays go to those
    uint sel[SAMPLES];
    float wsum = 0.0;
    uint seed = Hash(cellId * 2654435761u + frame * 40503u);
    [unroll] for (uint j0 = 0; j0 < SAMPLES; ++j0)
    {
        sel[j0] = 0xFFFFFFFFu;
    }
    uint total = (uint)gOrigin.w;
    for (uint basis = 0; basis < total; basis += CHUNK)
    {
        if (index == 0)
        {
            sCount = 0;
        }
        GroupMemoryBarrierWithGroupSync();
        uint last = min(basis + CHUNK, total);
        for (uint i = basis + index; i < last; i += 64)
        {
            // the light's footprint (its segment grown by the radius) against the tile, in the ground plane
            float4 a = Lights[i * 3];
            float4 c = Lights[i * 3 + 2];
            float r = max(abs(a.w), 1.5 * gOrigin.z);   // grown to the cells: see the accumulation below
            float3 e = a.w < 0.0 ? a.xyz : c.xyz;   // a spotlight stores its direction in c: its footprint is the circle around the position
            float2 lo = min(a.xz, e.xz) - r;
            float2 hi = max(a.xz, e.xz) + r;
            if (hi.x >= tileMin.x && hi.y >= tileMin.y && lo.x <= tileMax.x && lo.y <= tileMax.y)
            {
                uint slot;
                InterlockedAdd(sCount, 1, slot);
                sList[slot] = i;
            }
        }
)HLSL";

  /**
   * Both passes: the lights of the list, and which of them the shadow rays go to.
   */
  inline constexpr char kFieldLightSumSource[] = R"HLSL(        GroupMemoryBarrierWithGroupSync();
        uint count = sCount;
        for (uint k = 0; k < count; ++k)
        {
            uint li = sList[k];
            float4 a = Lights[li * 3];
            float4 b = Lights[li * 3 + 1];
            float4 c = Lights[li * 3 + 2];
            bool spot = a.w < 0.0;
            float r = max(abs(a.w), 0.001);
            // The cells of the field grow with the zoom (0.5 units close up, 4 to 16 over the whole map): a light smaller than a cell fell between the
            // cell centres and vanished. Its footprint is at least a cell and a half; it keeps the square root of the share of its radius, so a small
            // glow stays a glow when zoomed out (dimmer and wider) instead of going out.
            float rEff = max(r, 1.5 * gOrigin.z);
            float splat = sqrt(r / rEff);
            float3 seg = spot ? float3(0, 0, 0) : c.xyz - a.xyz;
            float t = saturate(dot(p - a.xyz, seg) / max(dot(seg, seg), 0.0001));
            float3 toLight = a.xyz + seg * t - p;
            float atten = saturate(1.0 - dot(toLight, toLight) / (rEff * rEff));
            atten *= 0.35 + 0.65 * atten;
            atten *= splat;
            if (spot)
            {
                float cd = dot(-normalize(toLight), c.xyz);
                atten *= saturate((cd - c.w) / max((1.0 - c.w) * 0.5, 0.0001));
            }
            if (atten > 0.002)
            {
                float3 colour = b.rgb * atten * WaterTransmit(p, a.xyz + seg * t);
                float lum = dot(colour, float3(0.3, 0.59, 0.11));
                float len = length(toLight);
                E += colour;
                D += toLight * (lum / max(len, 0.001));
                W += lum;
                if (shadows && lum > 0.0)
                {
                    wsum += lum;
                    uint2 drawn = uint2(Hash(seed + li * 977u), Hash(seed + li * 977u + 7919u));
                    float4 pick = float4(drawn & 0xFFFFu, drawn >> 16) * (1.0 / 65536.0);
                    [unroll] for (uint j1 = 0; j1 < SAMPLES; ++j1)
                    {
                        if (pick[j1] * wsum < lum)
                        {
                            sel[j1] = li;
                        }
                    }
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
    }

)HLSL";

  inline constexpr char kFieldRaysSource[] =
    R"HLSL(    // Shadows: each reservoir's light is tested against the casters near the tile (in chunks, so no list is cut); the mean transmittance of the
    // samples estimates how much of the light of the cell the casters take (importance sampled: the lights come with probability ~ their light).
    float vis = 1.0;
    uint kept = 0u;
    if (shadows)
    {
        bool test = FieldTestsNow(before, W, turn);
        float3 pToLight[SAMPLES];
        float len[SAMPLES];
        float trans[SAMPLES];
        [unroll] for (uint j2 = 0; j2 < SAMPLES; ++j2)
        {
            trans[j2] = 1.0;
            pToLight[j2] = float3(0, 0, 0);
            len[j2] = 0.0;
            if (test && sel[j2] != 0xFFFFFFFFu)
            {
                float4 a = Lights[sel[j2] * 3];
                float4 c = Lights[sel[j2] * 3 + 2];
                bool spot = a.w < 0.0;
                float3 seg = spot ? float3(0, 0, 0) : c.xyz - a.xyz;
                float t = saturate(dot(p - a.xyz, seg) / max(dot(seg, seg), 0.0001));
                pToLight[j2] = a.xyz + seg * t - p;
                len[j2] = length(pToLight[j2]);
                uint was;
                InterlockedOr(sAnyRay, 1u, was);
            }
        }
)HLSL";

  /**
   * FieldCS: the list of the casters near its tile.
   */
  inline constexpr char kFieldCastersSource[] = R"HLSL(        uint casters = (uint)gMisc.y;
        for (uint cb = 0; cb < casters; cb += CHUNK)
        {
            if (index == 0)
            {
                sCount = 0;
            }
            GroupMemoryBarrierWithGroupSync();
            uint clast = min(cb + CHUNK, casters);
            for (uint ci = sAnyRay != 0u ? cb + index : clast; ci < clast; ci += 64)
            {
                float4 cc = Casters[ci * 4];
                float4 b0 = Casters[ci * 4 + 1];
                float4 b1 = Casters[ci * 4 + 2];
                float4 b2 = Casters[ci * 4 + 3];
                // the sphere around the box (its three half extents are the axes: lengths are 1 / sqrt(w))
                float reach = max(max(rsqrt(b0.w), rsqrt(b1.w)), rsqrt(b2.w)) * 1.8 + 16.0;
                if (cc.x + reach >= tileMin.x && cc.x - reach <= tileMax.x && cc.z + reach >= tileMin.y && cc.z - reach <= tileMax.y)
                {
                    uint slot;
                    InterlockedAdd(sCount, 1, slot);
                    sList[slot] = ci;
                }
            }
)HLSL";

  /**
   * Both passes: how much of the light gets past them.
   */
  inline constexpr char kFieldShadowSource[] = R"HLSL(            GroupMemoryBarrierWithGroupSync();
            uint ccount = sCount;
            for (uint k = 0; k < ccount; ++k)
            {
                [unroll] for (uint j3 = 0; j3 < SAMPLES; ++j3)
                {
                    if (len[j3] > 0.05)
                    {
                        trans[j3] *= CasterShadow(p, pToLight[j3], len[j3], sList[k]);
                    }
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
        [unroll] for (uint j5 = 0; j5 < SAMPLES; ++j5)
        {
            if (len[j5] > 0.05)
            {
                trans[j5] *= TerrainVis(p, pToLight[j5], len[j5]);
            }
        }
        float sum = 0.0;
        float used = 0.0;
        [unroll] for (uint j4 = 0; j4 < SAMPLES; ++j4)
        {
            if (sel[j4] != 0xFFFFFFFFu)
            {
                sum += trans[j4];
                used += 1.0;
            }
        }
        vis = used > 0.0 ? sum / used : 1.0;
        // the shadow, not the light, is averaged over time: the lights of the cell are exact every frame
        kept = test ? KeepFieldVisibility(before, known, vis, W, most) : FieldUntested(before, W);
        vis = FieldKeptVisibility(kept);
    }
)HLSL";

  inline constexpr char kFieldStoreSource[] = R"HLSL(    VisCur[cellId] = kept;
    uint at = cellId * 3;
    Field[at] = float4(E * vis, layer == 0 ? ground : (layer == 1 ? surface : 0.0));
    Field[at + 1] = float4(D * vis, W * vis);
    float sunVis = 1.0;
    if (gSun.w > 0.5 && layer < 2)
    {
        // The march over the ground is the same until the sun or the ground changes: only the cells new in the window need it.
        bool keep = known && FieldKeepsSun(gHist.w, tile, frame);
        uint sunLayer = (uint)gDims.y + layer;
        [branch] if (gSun.w > 1.5)
        {
            sunVis = gSun.w > 2.5 ? 0.0 : (((gid.x + gid.y) & 1u) != 0u ? 0.2 : 1.0); // 2: checker, 3: no sun anywhere (debug)
        }
        else if (keep)
        {
            sunVis = asfloat(VisPrev[sunLayer * cells * cells + oldAt]);
        }
        else
        {
            sunVis = SunVisCell(p);
        }
        VisCur[(sunLayer * cells + cell.y) * cells + cell.x] = asuint(sunVis);
    }
#if SCFA_WATER_LEVELS
    Field[at + 2] = float4(sunVis, level, 0.0, 0.0);
#else
    Field[at + 2] = float4(sunVis, 0.0, 0.0, 0.0);
#endif
}

)HLSL";

  /**
   * The whole field into the atlas.
   */
  inline constexpr char kFieldCopySource[] = R"HLSL(StructuredBuffer<float4> FieldIn : register(t0);

float4 FieldVS(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * 2.0 - 1.0, 0.0, 1.0);
}

float4 FieldCopyPS(float4 position : SV_Position) : SV_Target
{
    uint cells = (uint)gDims.x;
    uint2 p = (uint2)position.xy;
    uint layer = p.x / cells;
    uint cx = p.x - layer * cells;
    uint part = p.y / cells;
    uint cy = p.y - part * cells;
    return FieldIn[((layer * cells + cy) * cells + cx) * 3 + part];
}
)HLSL";

  inline constexpr char kFieldTilesBuffersSource[] =
    R"HLSL(StructuredBuffer<float4> Lights : register(t0);   // three float4 per light, the data layout of LightGrid.h
StructuredBuffer<uint> Heights : register(t1);    // the map's raw uint16 heights, two to a word
StructuredBuffer<float4> Casters : register(t2);  // four float4 per shadow caster: centre, then three axes with 1 / length squared in w
StructuredBuffer<uint> Work : register(t3);       // LightFieldPlan.h: four words a block, a word for each group, then the blocks' lists
RWStructuredBuffer<float4> Field : register(u0);
RWStructuredBuffer<uint> Vis : register(u1);      // as VisPrev, but each cell keeps its place while the window moves; written where the cell is read

)HLSL";

  /**
   * FieldTilesCS, one group for each item of the work list.
   */
  inline constexpr char kFieldTilesLightsSource[] =
    R"HLSL(// Here gHist.xy is the place in Vis, in cells, of the window's first cell.
[numthreads(8, 8, 1)]
void FieldTilesCS(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    uint word = Work[WORK_ITEMS + gid.x];
    uint2 place = uint2(word & 63u, (word >> 6) & 63u); // the tile in the window
    uint layer = (word >> 12) & 7u;
    bool known = ((word >> 15) & 1u) != 0u;
    bool march = ((word >> 16) & 1u) != 0u;
    bool lit = ((word >> 17) & 1u) != 0u;
    // Every other tile tests its lights in a frame, the rest keep what they found unless their light changed (FieldTestsNow).
    bool turn = ((word >> 18) & 1u) != 0u;
    float most = ((word >> 19) & 1u) != 0u ? 255.0 : gMisc.z; // nothing near changes: all its frames count
    uint block = ((place.y >> 2) * 16u + (place.x >> 2)) * 4u;

    uint cells = (uint)gDims.x;
    uint2 cell = place * 8 + tid.xy;
    float cs = gOrigin.z;
    float2 xz = gOrigin.xy + ((float2)cell + 0.5) * cs;
    float ground = GroundAt(xz);
#if SCFA_WATER_LEVELS
    float level = WaterLevelAt(xz);
    float surface = max(ground, level);
#else
    float surface = gMap.w > 0.5 ? max(ground, gMap.z) : ground;
#endif
    float3 p = float3(xz.x, layer == 0 ? ground + kLH[0] : surface + kLH[layer], xz.y);
    float2 tileMin = gOrigin.xy + (float2)(place * 8) * cs;
    float2 tileMax = tileMin + 8.0 * cs;

    float3 E = float3(0, 0, 0);
    float3 D = float3(0, 0, 0);
    float W = 0.0;
    uint cellId = (layer * cells + cell.y) * cells + cell.x;
    bool shadows = gMisc.w > 0.5 && lit;
    uint frame = (uint)gMisc.x;
    uint2 home = (cell + (uint2)gHist.xy) % cells;
    uint visAt = (layer * cells + home.y) * cells + home.x;
    uint before = known && shadows ? Vis[visAt] : 0u;
    if (index == 0)
    {
        sAnyRay = 0;
    }
    // SAMPLES reservoirs: each ends up holding one light, chosen with probability (luminance x attenuation) / sum: the shadow rays go to those
    uint sel[SAMPLES];
    float wsum = 0.0;
    uint seed = Hash(cellId * 2654435761u + frame * 40503u);
    [unroll] for (uint j0 = 0; j0 < SAMPLES; ++j0)
    {
        sel[j0] = 0xFFFFFFFFu;
    }
    uint first = Work[block];
    uint total = lit ? Work[block + 1] : 0u;
    for (uint basis = 0; basis < total; basis += CHUNK)
    {
        if (index == 0)
        {
            sCount = 0;
        }
        GroupMemoryBarrierWithGroupSync();
        uint last = min(basis + CHUNK, total);
        for (uint i = basis + index; i < last; i += 64)
        {
            // a light of the block: its number, and from bit 16 on the layers it is high or low enough to reach
            uint entry = Work[first + i];
            uint li = entry & 0xFFFFu;
            float4 a = Lights[li * 3];
            float4 c = Lights[li * 3 + 2];
            float r = max(abs(a.w), 1.5 * gOrigin.z);
            float3 e = a.w < 0.0 ? a.xyz : c.xyz;
            float2 lo = min(a.xz, e.xz) - r;
            float2 hi = max(a.xz, e.xz) + r;
            if (((entry >> (16u + layer)) & 1u) != 0u && hi.x >= tileMin.x && hi.y >= tileMin.y && lo.x <= tileMax.x && lo.y <= tileMax.y)
            {
                uint slot;
                InterlockedAdd(sCount, 1, slot);
                sList[slot] = li;
            }
        }
)HLSL";

  inline constexpr char kFieldTilesCastersSource[] = R"HLSL(        uint casterList = Work[block + 2];
        uint casters = Work[block + 3];
        for (uint cb = 0; cb < casters; cb += CHUNK)
        {
            if (index == 0)
            {
                sCount = 0;
            }
            GroupMemoryBarrierWithGroupSync();
            uint clast = min(cb + CHUNK, casters);
            for (uint ci = sAnyRay != 0u ? cb + index : clast; ci < clast; ci += 64)
            {
                uint caster = Work[casterList + ci];
                float4 cc = Casters[caster * 4];
                float4 b0 = Casters[caster * 4 + 1];
                float4 b1 = Casters[caster * 4 + 2];
                float4 b2 = Casters[caster * 4 + 3];
                // the sphere around the box (its three half extents are the axes: lengths are 1 / sqrt(w))
                float reach = max(max(rsqrt(b0.w), rsqrt(b1.w)), rsqrt(b2.w)) * 1.8 + 16.0;
                if (cc.x + reach >= tileMin.x && cc.x - reach <= tileMax.x && cc.z + reach >= tileMin.y && cc.z - reach <= tileMax.y)
                {
                    uint slot;
                    InterlockedAdd(sCount, 1, slot);
                    sList[slot] = caster;
                }
            }
)HLSL";

  inline constexpr char kFieldTilesStoreSource[] = R"HLSL(    if (shadows)
    {
        Vis[visAt] = kept;
    }
    uint at = cellId * 3;
    Field[at] = float4(E * vis, layer == 0 ? ground : (layer == 1 ? surface : 0.0));
    Field[at + 1] = float4(D * vis, W * vis);
    [branch] if (layer < 2) // the third part is read of the two lowest layers alone
    {
        float sunVis = 1.0;
        [branch] if (gSun.w > 1.5)
        {
            sunVis = gSun.w > 2.5 ? 0.0 : (((place.x + place.y) & 1u) != 0u ? 0.2 : 1.0); // 2: checker, 3: no sun anywhere (debug)
        }
        else if (gSun.w > 0.5)
        {
            uint sunAt = (((uint)gDims.y + layer) * cells + home.y) * cells + home.x;
            [branch] if (march)
            {
                sunVis = SunVisCell(p);
                Vis[sunAt] = asuint(sunVis);
            }
            else
            {
                sunVis = asfloat(Vis[sunAt]);
            }
        }
#if SCFA_WATER_LEVELS
        Field[at + 2] = float4(sunVis, level, 0.0, 0.0);
#else
        Field[at + 2] = float4(sunVis, 0.0, 0.0, 0.0);
#endif
    }
}
)HLSL";

  /**
   * The tiles of the work list into the atlas.
   */
  inline constexpr char kFieldTilesCopySource[] = R"HLSL(StructuredBuffer<float4> FieldIn : register(t0);
StructuredBuffer<uint> CopyWork : register(t1);

// Three squares of 8 x 8 texels for each group of the work list. The edges lie a quarter of a texel before the texels', so the same texels are
// covered whether or not the device draws half a texel further on, as Direct3D 9 does.
float4 FieldTilesVS(uint id : SV_VertexID, uint item : SV_InstanceID) : SV_Position
{
    uint word = CopyWork[WORK_ITEMS + item];
    uint layer = (word >> 12) & 7u;
    uint part = id / 6u;
    uint corner = id % 6u;
    corner = corner < 3u ? corner : 6u - corner; // 0 1 2, then 3 2 1
    uint2 texel = (uint2(word & 63u, (word >> 6) & 63u) + uint2(corner & 1u, corner >> 1)) * 8u;
    texel += uint2(layer, part) * (uint)gDims.x;
    float2 uv = ((float2)texel - 0.25) / (gDims.x * float2(gDims.y, 3.0));
    // the third part of the upper layers is never read: no square
    return part == 2u && layer > 1u ? float4(0.0, 0.0, 0.0, 1.0) : float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}

float4 FieldCopyPS(float4 position : SV_Position) : SV_Target
{
    uint cells = (uint)gDims.x;
    uint2 p = (uint2)position.xy;
    uint layer = p.x / cells;
    uint cx = p.x - layer * cells;
    uint part = p.y / cells;
    uint cy = p.y - part * cells;
    return FieldIn[((layer * cells + cy) * cells + cx) * 3 + part];
}
)HLSL";

  /**
   * FieldCS and its copy (FieldVS, FieldCopyPS); `levels`: for a map with water bodies.
   */
  [[nodiscard]] inline std::string FieldSource(
    const bool levels
  )
  {
    return std::string(levels ? "#define SCFA_WATER_LEVELS 1\n" : "") + kFieldHistorySource + kFieldConstantsSource +
      kFieldBuffersSource + kFieldSharedSource + kFieldLightsSource + kFieldLightSumSource + kFieldRaysSource +
      kFieldCastersSource + kFieldShadowSource + kFieldStoreSource + kFieldCopySource;
  }

  /**
   * FieldTilesCS; `items`: the word of the work list its first item is in (kFieldWorkItems).
   */
  [[nodiscard]] inline std::string FieldTilesSource(
    const bool levels,
    const unsigned items
  )
  {
    return std::string(levels ? "#define SCFA_WATER_LEVELS 1\n" : "") + "#define WORK_ITEMS " + std::to_string(items) +
      "u\n" + kFieldHistorySource + kFieldConstantsSource + kFieldTilesBuffersSource + kFieldSharedSource +
      kFieldTilesLightsSource + kFieldLightSumSource + kFieldRaysSource + kFieldTilesCastersSource +
      kFieldShadowSource + kFieldTilesStoreSource;
  }

  /**
   * Its copy (FieldTilesVS, FieldCopyPS).
   */
  [[nodiscard]] inline std::string FieldTilesCopySource(
    const unsigned items
  )
  {
    return "#define WORK_ITEMS " + std::to_string(items) + "u\n" + kFieldConstantsSource + kFieldTilesCopySource;
  }
} // namespace moho::lights
