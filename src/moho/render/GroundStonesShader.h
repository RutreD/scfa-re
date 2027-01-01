// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/render/ExactNoise.h"

// Added in our engine implementation (`ren_GrassStones`): the stones on bare ground and the snowed stones and blocks of
// ice on snow (GrassCover).
//
// HLSL that follows GrassCoverShader.h's in one source: `GrassCullCS` lists them behind the tufts in the same buffer,
// first those small on screen, then the near ones, which get more triangles. A stone is a ball cut by a dozen planes
// that differ from stone to stone, its edges broken, squashed, turned and sunk into the ground; a block of ice is a
// slab cut the same way, tilted. The vertices only give the outline: `StonePS` takes the normal from the shape itself,
// so a stone shades the same however few triangles it has.
//
// The materials are the game's own rock and snow textures laid on from three sides (nothing stretches, no seam between
// triangles), their light and dark also read as relief: grey rock, sandstone in the ground's own hue on sand and red
// earth, and snow over what looks up. Ice is clear and blue-green, frosted along its edges, with cracks inside that
// move against its surface as the camera does. All light comes from the lit ground under the stone, so it sits in the
// map's own light.
//
// `StoneShadowVS`/`StoneShadowPS` darken the ground first: where the way to the sun runs through the stone (taken as an
// ellipsoid), down to the light the map leaves in its shadows, softer the further it falls; under a cloud there is less
// sun to take away, in another shadow none. A dark foot goes with it. On lying snow a stone and its shadow take what
// the snow's own light leaves in the shade, not the ground's: under the modern lighting that is a bright blue on white.

namespace moho
{
  inline constexpr char kGroundStonesShaderSource[] = R"hlsl(
Texture2D<float4> RockTexture : register(t4);
Texture2D<float4> SandstoneTexture : register(t5);
#ifdef __spirv__
[[vk::binding(12, 0)]]
#endif
Texture2D<float4> SnowTexture : register(t8);
SamplerState StoneSampler : register(s0);

struct StoneVertex
{
    float4 position : SV_Position;
    float4 ground : COLOR0;     // the lit ground's colour, then the kind (1 a stone, 2 ice)
    float4 local : TEXCOORD0;   // the point on the shape before it is squashed and turned, then the stone's seed
    float4 size : TEXCOORD1;    // height over the ground, the stone's size, the size of a pixel there, all world units;
                                // 1 for sandstone
    float4 world : TEXCOORD2;   // from the camera; how much of it the snow covers
};

)hlsl" SCFA_EXACT_NOISE_HLSL R"hlsl(
// The same stone from every compilation, as GrassBits. Takes steps of 1 / 1024.
float StoneHash(float3 p)
{
    uint3 v = asuint(int3(floor(p * 1024.0 + 0.5))) * 1664525u + 1013904223u;
    v += v.yzx * v.zxy;
    v ^= v >> 16u;
    v += v.yzx * v.zxy;
    return float(v.x >> 8u) * (1.0 / 16777216.0);
}

float StoneNoise(float3 p)
{
    const float3 i = floor(p);
    const float3 f = p - i;
    const float3 u = f * f * (3.0 - 2.0 * f);
    float4 low, high;
    ExactCorners3(i, low, high);
    const float4 x = lerp(low, high, u.z);
    const float2 y = lerp(x.xy, x.zw, u.y);
    return lerp(y.x, y.y, u.x);
}

// How far the shape reaches along the unit direction `d`: where the smooth maximum of its planes' distances is 1.
// `normal` is the shape's there, `edge` 1 where two planes meet and 0 in the middle of a face.
float StoneShape(float3 d, float seed, bool ice, out float3 normal, out float edge)
{
    static const float3 kPlanes[12] = {
        float3(0.0, 0.92, 0.4), float3(0.68, 0.75, -0.3), float3(-0.7, 0.7, -0.1), float3(0.1, 0.55, -0.85),
        float3(0.97, 0.2, 0.3), float3(0.35, 0.15, 0.95), float3(-0.6, 0.2, 0.8), float3(-0.98, -0.05, -0.25),
        float3(-0.4, 0.05, -0.95), float3(0.75, -0.1, -0.7), float3(0.3, -0.9, 0.3), float3(-0.45, -0.85, -0.2)};
    // how sharp the edges are: worn stones and freshly broken ones, ice sharper than either
    const float power = ice ? 40.0 : lerp(12.0, 26.0, frac(seed * 19.7));
    float total = 0.0;
    float first = 0.0;
    float second = 0.0;
    normal = 0.0;
    [unroll] for (int i = 0; i < 12; ++i) {
        const float4 pick = float4(StoneHash(float3(i, seed * 91.7, 1.0)), StoneHash(float3(i, seed * 57.3, 2.0)),
                                   StoneHash(float3(i, seed * 73.9, 3.0)), StoneHash(float3(i, seed * 37.1, 4.0)));
        float3 n = normalize(kPlanes[i] + (pick.xyz - 0.5) * 0.9);
        float reach = lerp(0.66, 1.0, pick.w);
        if (ice) {
            // a slab: a flat top and bottom, the other planes stand round it nearly upright
            float2 round;
            sincos((float(i) + pick.x * 0.8) * 0.6283, round.y, round.x);
            n = i < 2 ? normalize(float3((pick.x - 0.5) * 0.25, i == 0 ? 1.0 : -1.0, (pick.y - 0.5) * 0.25))
                      : normalize(float3(round.x, (pick.y - 0.5) * 0.7, round.y));
            reach = i < 2 ? lerp(0.34, 0.5, pick.w) : lerp(0.72, 1.05, pick.w);
        }
        const float t = max(dot(d, n), 0.0) / reach;
        const float steep = pow(t + 1.0e-4, power - 1.0);
        total += steep * t;
        normal += n * (steep / reach);
        second = max(second, min(first, t));
        first = max(first, t);
    }
    normal = normalize(normal + d * 1.0e-4);
    edge = 1.0 - saturate((first - second) / max(first, 1.0e-3) * 14.0);
    return pow(max(total, 1.0e-12), -1.0 / power);
}

// The outline's small knocks and hollows, as a share of the shape's reach.
float StoneKnocks(float3 local, float seed)
{
    const float3 p = local + seed * 31.0;
    return (StoneNoise(p * 3.1) - 0.5) * 0.16 + (StoneNoise(p * 7.3 + 5.0) - 0.5) * 0.07;
}

// The stone's squash along its own axes, and its turn: about the vertical, ice first tipped out of the level.
float3 StoneSquash(float seed, bool ice)
{
    return ice ? float3(1.0, 1.0, lerp(0.6, 0.95, frac(seed * 11.3)))
               : float3(1.0, lerp(0.55, 0.85, frac(seed * 5.7)), lerp(0.7, 1.0, frac(seed * 11.3)));
}

// How high a stone's middle sits over its foot, in its sizes, and in `shown` how much of a shadow it throws. It is sunk
// by a good third, so it lies in the ground and not on it; a pebble's top would then be within the few centimetres
// the foot's height can be off by, and the pebble under the ground with its shadow left: such a one rests on the
// ground, and one too small even for that throws less shadow.
float StoneRest(float3 squash, bool ice, float height, out float shown)
{
    const float sunk = ice ? 0.16 : squash.y * 0.25;
    const float half = ice ? 0.42 : squash.y;
    shown = saturate(height * half * 2.0 / 0.03);
    return min(max(sunk, 0.035 / max(height, 1.0e-4) - half), half);
}

float3 StoneTurn(float3 p, float seed, bool ice)
{
    float2 r;
    if (ice) {
        const float tip = frac(seed * 43.7);
        sincos(tip * tip * 0.9 + 0.08, r.y, r.x);
        p = float3(p.x * r.x - p.y * r.y, p.x * r.y + p.y * r.x, p.z);
    }
    sincos(seed * 6.2831853, r.y, r.x);
    return float3(p.x * r.x - p.z * r.y, p.y, p.x * r.y + p.z * r.x);
}

// A ball of an icosahedron's 20 faces, each cut into `cuts` rows of triangles, pulled onto the stone's shape.
StoneVertex StoneCorner(uint vertex, uint index, uint cuts)
{
    static const float3 kCorner[12] = {
        float3(-0.5257, 0.8507, 0.0), float3(0.5257, 0.8507, 0.0), float3(-0.5257, -0.8507, 0.0), float3(0.5257, -0.8507, 0.0),
        float3(0.0, -0.5257, 0.8507), float3(0.0, 0.5257, 0.8507), float3(0.0, -0.5257, -0.8507), float3(0.0, 0.5257, -0.8507),
        float3(0.8507, 0.0, -0.5257), float3(0.8507, 0.0, 0.5257), float3(-0.8507, 0.0, -0.5257), float3(-0.8507, 0.0, 0.5257)};
    static const uint3 kFace[20] = {
        uint3(0, 11, 5), uint3(0, 5, 1), uint3(0, 1, 7), uint3(0, 7, 10), uint3(0, 10, 11), uint3(1, 5, 9), uint3(5, 11, 4),
        uint3(11, 10, 2), uint3(10, 7, 6), uint3(7, 1, 8), uint3(3, 9, 4), uint3(3, 4, 2), uint3(3, 2, 6), uint3(3, 6, 8),
        uint3(3, 8, 9), uint3(4, 9, 5), uint3(2, 4, 11), uint3(6, 2, 10), uint3(8, 6, 7), uint3(9, 8, 1)};

    const GrassTuft stone = GrassTufts[(uint)Field.w + index];
    const float seed = frac(stone.seed);
    const float cover = floor(fmod(stone.seed, 1024.0) / 64.0) / 15.0;
    const float kind = floor(fmod(stone.seed, 64.0) / 16.0);
    const bool ice = kind > 1.5;
    // row r of a face holds 2r + 1 triangles, every other one standing on its tip
    const uint each = cuts * cuts;
    const uint3 face = kFace[(vertex / 3) / each];
    const uint triangleAt = (vertex / 3) % each;
    const uint row = (uint)(sqrt((float)triangleAt + 0.5));
    const uint inRow = triangleAt - row * row;
    const uint left = inRow >> 1;
    const uint corner = vertex % 3;
    uint2 at; // rows down from the first corner, steps along the row
    if ((inRow & 1u) == 0u) {
        at = corner == 0 ? uint2(row, left) : (corner == 1 ? uint2(row + 1, left) : uint2(row + 1, left + 1));
    } else {
        at = corner == 0 ? uint2(row, left) : (corner == 1 ? uint2(row + 1, left + 1) : uint2(row, left + 1));
    }
    const float3 weight = float3((float)(cuts - at.x), (float)(at.x - at.y), (float)at.y) / (float)cuts;
    const float3 d = normalize(kCorner[face.x] * weight.x + kCorner[face.y] * weight.y + kCorner[face.z] * weight.z);
    float3 normal;
    float edge;
    float3 local = d * StoneShape(d, seed, ice, normal, edge);
    local *= 1.0 + StoneKnocks(local, seed) * (ice ? 0.35 : 1.0);
    const float3 squash = StoneSquash(seed, ice);
    float3 offset = StoneTurn(local * squash, seed, ice) * stone.height;
    float shown;
    offset.y += stone.height * StoneRest(squash, ice, stone.height, shown);
    // the snow on it has thickness
    offset.y += cover * stone.height * 0.07 * saturate(StoneTurn(normal / squash, seed, ice).y * 2.0 - 1.0);

    StoneVertex result;
    result.position = mul(float4(stone.foot + offset, 1.0), ViewProjection);
    result.ground = float4(stone.colour, kind);
    result.local = float4(local, seed);
    result.world = float4(stone.foot + offset - Eye.xyz, cover);
    result.size = float4(offset.y, stone.height, length(result.world.xyz) / max(Eye.w, 1.0), stone.seed >= 1024.0 ? 1.0 : 0.0);
    return result;
}

StoneVertex StoneNone()
{
    StoneVertex result = (StoneVertex)0;
    result.position = float4(0.0, 0.0, -2.0, 1.0);
    return result;
}

// The count can run over the list's room, the stones can't.
StoneVertex StoneVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    if (instance >= STONE_FAR_CAPACITY || vertex >= STONE_FAR_VERTS) {
        return StoneNone();
    }
    return StoneCorner(vertex, instance, STONE_FAR_CUTS);
}

StoneVertex StoneNearVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    if (instance >= STONE_NEAR_CAPACITY || vertex >= STONE_NEAR_VERTS) {
        return StoneNone();
    }
    return StoneCorner(vertex, STONE_FAR_CAPACITY + instance, STONE_NEAR_CUTS);
}

// A texture on the stone from its three sides by the shape's normal: its colour over its own average, and in `slope`
// how its brightness rises along the stone's axes, for relief. The gradients are the caller's, so a side that adds
// nothing can be left out.
float3 StoneTexture(Texture2D<float4> map, float3 p, float3 n, float3 dx, float3 dy, out float3 slope)
{
    float3 side = pow(abs(n), 5.0);
    side /= side.x + side.y + side.z;
    const float3 average = max(map.SampleLevel(StoneSampler, float2(0.5, 0.5), 20.0).rgb, 0.02);
    const float grey = dot(average, float3(0.3, 0.59, 0.11));
    const float tap = max(length(dx) + length(dy), 0.004); // the step of the relief: about a pixel, or two texels
    float3 colour = 0.0;
    slope = 0.0;
    [unroll] for (int k = 0; k < 3; ++k) {
        const float share = k == 0 ? side.x : (k == 1 ? side.y : side.z);
        [branch] if (share > 0.03) {
            const float2 uv = k == 0 ? p.zy : (k == 1 ? p.xz : p.xy);
            const float2 ux = k == 0 ? dx.zy : (k == 1 ? dx.xz : dx.xy);
            const float2 uy = k == 0 ? dy.zy : (k == 1 ? dy.xz : dy.xy);
            const float3 here = map.SampleGrad(StoneSampler, uv, ux, uy).rgb;
            const float across = dot(map.SampleGrad(StoneSampler, uv + float2(tap, 0.0), ux, uy).rgb - here, float3(0.3, 0.59, 0.11));
            const float up = dot(map.SampleGrad(StoneSampler, uv + float2(0.0, tap), ux, uy).rgb - here, float3(0.3, 0.59, 0.11));
            const float2 rise = float2(across, up) / grey * share;
            colour += here * share;
            slope += k == 0 ? float3(0.0, rise.y, rise.x) : (k == 1 ? float3(rise.x, 0.0, rise.y) : float3(rise.x, rise.y, 0.0));
        }
    }
    return colour / grey;
}

float4 StonePS(StoneVertex input) : SV_Target
{
    if (Look.x > 0.5) {
        return float4(0.0, 1.0, 1.0, 1.0); // ren_GrassDebug
    }
    const float seed = input.local.w;
    const float size = input.size.y;
    const float3 ground = input.ground.rgb;
    const bool ice = input.ground.a > 1.5;
    const float cover = input.world.w;
    const float grey = dot(ground, float3(0.3, 0.59, 0.11));
    const float3 squash = StoneSquash(seed, ice);
    const float3 toEye = -normalize(input.world.xyz);
    const float3 toSun = normalize(Sun.xyz);
    float3 shape;
    float edge;
    StoneShape(normalize(input.local.xyz), seed, ice, shape, edge);
    // the knocks' slope tips the shape's normal
    const float knock = StoneKnocks(input.local.xyz, seed);
    const float3 knocked = float3(StoneKnocks(input.local.xyz + float3(0.05, 0, 0), seed), StoneKnocks(input.local.xyz + float3(0, 0.05, 0), seed),
                                  StoneKnocks(input.local.xyz + float3(0, 0, 0.05), seed)) - knock;
    shape = normalize(shape - knocked * (ice ? 5.0 : 14.0));

    // The textures' own space: world units, a little larger on small stones, so a pebble still shows grain.
    const float3 solid = input.local.xyz * squash * size;
    const float3 p = solid / clamp(size * 3.2, 0.32, 1.1) + seed * 7.0;
    const float3 dx = ddx(p);
    const float3 dy = ddy(p);
    const float foot = smoothstep(0.0, 0.4, input.size.x / max(size, 1.0e-4));

    float3 colour;
    float3 normal; // in the stone's space, then in the world's
    float3 light = 1.0;
    float gloss = 0.0;
    // the ground's hue, and the map's sand's where snow hides it: the stone keeps its colour
    const float3 sandHue = Stony[2].yzw / max(dot(Stony[2].yzw, float3(0.3, 0.59, 0.11)), 1.0e-3);
    const float3 hue = lerp(ground / max(grey, 1.0e-3), sandHue, input.size.w > 0.5 ? saturate(cover * 1.5) : 0.0);
    if (ice) {
        // Clear ice, seen into: cracks and cloudy layers lie behind the surface, so they are read a little way along
        // the view; thicker ice is deeper blue-green, the edges are frosted, and the sun comes through from behind.
        normal = shape;
        float3 slope;
        const float3 frost = StoneTexture(SnowTexture, p * 0.8, shape, dx * 0.8, dy * 0.8, slope);
        normal = normalize(normal - slope * 0.35);
        const float3 n = normalize(StoneTurn(normal / squash, seed, true));
        const float facing = saturate(dot(n, toEye));
        const float3 inside = input.local.xyz - toEye * 0.35 * facing;
        const float layer = StoneNoise(inside * float3(1.6, 4.5, 1.6) + seed * 13.0) * 0.65 + StoneNoise(inside * 9.0 + 5.0) * 0.35;
        // fractures: flat sheets through the block that break off here and there, each at its own depth
        float cracks = 0.0;
        [unroll] for (int c = 0; c < 4; ++c) {
            const float3 sheet = normalize(float3(StoneHash(float3(c, seed * 61.0, 7.0)), StoneHash(float3(c, seed * 47.0, 8.0)),
                                                  StoneHash(float3(c, seed * 83.0, 9.0))) - 0.5);
            const float3 deep = input.local.xyz - toEye * 0.12 * (float)(c + 1) * facing;
            const float away = abs(dot(deep, sheet) - (StoneHash(float3(c, seed * 29.0, 6.0)) - 0.5) * 0.9 + (StoneNoise(deep * 4.0 + (float)c * 9.0) - 0.5) * 0.12);
            const float width = 0.008 + input.size.z / max(size, 1.0e-4) * 0.6;
            cracks += saturate(1.0 - away / width) * smoothstep(0.45, 0.65, StoneNoise(deep * 3.0 + (float)c * 17.0));
            // the sheet itself, seen flat: a faint haze on one side of the fracture
            cracks += 0.10 * smoothstep(0.22, 0.0, away) * smoothstep(0.5, 0.8, StoneNoise(deep * 6.0 + (float)c * 23.0));
        }
        const float through = pow(saturate(dot(toSun, -toEye) * 0.5 + 0.5), 3.0) + 0.45 * saturate(toSun.y);
        const float clear = saturate(layer * 1.1 + 0.3 * foot + 0.3 * through - 0.35);
        float3 body = lerp(float3(0.03, 0.25, 0.31), float3(0.36, 0.76, 0.78), clear * clear);
        body = lerp(body, float3(0.8, 0.93, 0.95), saturate(cracks) * 0.75);
        const float rime = saturate(edge * edge * 0.8 + (frost.g - 0.95) * 1.6 * edge + smoothstep(0.62, 0.8, layer) * 0.25 + 0.3 * (1.0 - foot));
        body = lerp(body, float3(0.84, 0.92, 0.95), rime * 0.75);
        light = 0.62 + 0.5 * saturate(dot(n, toSun)) + 0.1 * n.y;
        colour = body * grey;
        const float fresnel = 0.04 + 0.75 * pow(1.0 - facing, 4.0);
        colour = lerp(colour, float3(0.78, 0.88, 1.0) * grey, fresnel);
        gloss = pow(saturate(dot(n, normalize(toSun + toEye))), 160.0) * 1.4;
        normal = n;
    } else {
        float3 slope;
        const float sandy = input.size.w;
        const float3 rock = sandy > 0.5 ? StoneTexture(SandstoneTexture, p * 0.7, shape, dx * 0.7, dy * 0.7, slope)
                                        : StoneTexture(RockTexture, p, shape, dx, dy, slope);
        normal = normalize(StoneTurn(normalize(shape - slope * 1.1) / squash, seed, false));
        // grey rock warm or cool by the stone; sandstone in the ground's hue; both paler where the edges are worn
        const float detail = pow(max(dot(rock, float3(0.3, 0.59, 0.11)), 0.0), 1.25);
        const float3 cast = lerp(float3(0.94, 0.98, 1.05), float3(1.09, 1.0, 0.89), frac(seed * 17.9)) * lerp(0.78, 1.1, frac(seed * 23.1));
        const float3 grain = rock / max(dot(rock, float3(0.3, 0.59, 0.11)), 1.0e-3);
        colour = sandy > 0.5 ? lerp(1.0, hue, 0.85) * lerp(1.0, grain, 0.35) * detail * lerp(0.85, 1.15, frac(seed * 23.1))
                             : lerp(cast, cast * grain, 0.6) * detail * 0.92;
        colour *= 1.0 + 0.3 * edge;
        colour = lerp(colour * lerp(hue, 1.0, 0.35), colour, foot) * grey * lerp(1.0, 0.55, cover);
    }

    if (cover > 0.05) {
        // Snow on what looks up, held longer in the hollows, with a ragged edge; its crust is the texture's, with a grain
        // of its own up close and glints of single flakes. Some blocks of ice stay bare.
        const float3 up = normalize(StoneTurn(shape / squash, seed, ice));
        const float ragged = (StoneNoise(p * 7.0 + 3.0) - 0.5) * 0.5 + (StoneNoise(p * 23.0) - 0.5) * 0.25;
        const float bare = (ice && frac(seed * 71.3) < 0.35 ? 1.0 : 0.0) + 0.5 * (1.0 - cover);
        const float lies = smoothstep(0.5, 0.6, up.y + ragged * 0.55 - knock * 1.2 - bare);
        [branch] if (lies > 0.0) {
            float3 slope;
            const float3 crust = StoneTexture(SnowTexture, p * 0.45, shape, dx * 0.45, dy * 0.45, slope);
            const float close = saturate(0.004 / max(input.size.z, 1.0e-5) - 0.3);
            const float grain = lerp(0.5, StoneNoise(solid * 190.0) * 0.6 + StoneNoise(solid.zxy * 77.0 + 3.0) * 0.4, close);
            const float3 white = normalize(lerp(up, float3(0.0, 1.0, 0.0), 0.35) - StoneTurn(slope, seed, ice) * 1.2);
            // as white as the snow round it, a little whiter where the ground was read in its hollows
            const float3 snow = ground * 1.1 * lerp(0.9, 1.05, saturate(crust.g * 0.9 - 0.4)) * (1.0 + (grain - 0.5) * 0.35);
            normal = normalize(lerp(normal, white, lies));
            // the edge of the snow throws a thin shadow on what it lies on
            colour = lerp(colour * (1.0 - 0.45 * lies), snow, smoothstep(0.35, 0.75, lies));
            const float3 cell = solid * 120.0;
            const float flake = step(0.985, StoneHash(floor(cell) + 11.0)) * smoothstep(0.45, 0.1, length(frac(cell) - 0.5));
            gloss = lerp(gloss, flake * close * 0.6 * pow(saturate(dot(white, normalize(toSun + toEye))), 6.0), lies);
            light = lerp(light, 1.0, lies);
        }
    }
    if (!ice || cover > 0.05) {
        // what falls on a slope against what falls on the level ground: the sky, the sun, and the ground's own light
        // thrown back on the sides; ice under its snow keeps its own
        const float3 skyPart = GrassSkyPart(int2(input.position.xy), cover);
        const float3 sky = max(skyPart, 0.22) * (0.72 + 0.28 * normal.y + 0.25 * saturate(0.4 - normal.y) * (1.0 + 1.5 * cover));
        const float3 sun = (1.0 - skyPart) * saturate(dot(normal, toSun)) / max(toSun.y, 0.35);
        const float3 lit = min(sky + sun, 1.7);
        light = ice ? lerp(light, lit, saturate(normal.y * 2.0 - 1.0)) : lit;
    }
    // dark where it meets the ground
    light *= lerp(0.6, 1.0, foot);
    return float4(colour * light + gloss * grey, 1.0);
}

struct StoneShadowVertex
{
    float4 position : SV_Position;
    float3 at : TEXCOORD0;                      // from the ellipsoid's middle, in stone sizes
    nointerpolation float3 reach : TEXCOORD1;   // the ellipsoid's radii, in stone sizes
    nointerpolation float3 turn : TEXCOORD2;    // its turn about the vertical, sine and cosine; how much shadow
    nointerpolation float snow : TEXCOORD3;     // how much of the ground it falls on is snow
};

// The ground a body's shadow can fall on, from its near side to where the shadow of its top ends; the quad follows the
// slope of the ground. `middle` is the body's height over its foot.
StoneShadowVertex StoneShadowOf(uint vertex, GrassTuft body, float3 radii, float middle, float turn)
{
    static const float2 kQuad[6] = {float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1)};
    const float3 toSun = normalize(Sun.xyz);
    const float level = length(toSun.xz);
    const float2 away = level > 1.0e-3 ? -toSun.xz / level : float2(1.0, 0.0);
    const float widest = max(radii.x, radii.z) * 1.35;
    const float reach = min((middle + radii.y) * level / max(toSun.y, 0.12), 6.0);
    const float2 corner = kQuad[vertex % 6];
    const float along = lerp(-widest, reach + widest, corner.x);
    const float across = lerp(-widest, widest, corner.y);
    const float2 offset = (away * along + float2(-away.y, away.x) * across) * body.height;
    const float2 xz = body.foot.xz + offset;
    // the drawn ground may lie off the field by as much here as at the foot
    const float3 ground = float3(xz.x, GrassFieldHeightAt(xz) + body.foot.y - GrassFieldHeightAt(body.foot.xz), xz.y);
    // Held off the ground towards the eye, which moves nothing in the picture: the quad is flat and the ground under
    // it is not, so nearer the ground parts of it sink in, and which parts changes with the least move of the camera.
    const float3 world = ground + normalize(Eye.xyz - ground) * (0.10 + 0.0075 * length(Eye.xyz - ground));
    StoneShadowVertex result;
    result.position = mul(float4(world, 1.0), ViewProjection);
    result.at = (ground - body.foot) / max(body.height, 1.0e-4) - float3(0.0, middle, 0.0);
    result.reach = radii;
    sincos(turn, result.turn.x, result.turn.y);
    result.turn.z = 1.0;
    result.snow = 0.0;
    return result;
}

// How much of the sun the body takes from the ground there (0..1): how near the way to the sun passes its middle, the
// edge softer the further from the body.
float StoneShadowAt(StoneShadowVertex input)
{
    const float3 toSun = normalize(Sun.xyz);
    const float2 r = input.turn.xy;
    const float3 from = float3(input.at.x * r.y + input.at.z * r.x, input.at.y, input.at.z * r.y - input.at.x * r.x) / input.reach;
    const float3 way = float3(toSun.x * r.y + toSun.z * r.x, toSun.y, toSun.z * r.y - toSun.x * r.x) / input.reach;
    const float along = max(-dot(from, way) / dot(way, way), 0.0);
    const float past = length(from + way * along);
    const float soft = 0.06 + 0.12 * along + max(fwidth(past), 0.0);
    return 1.0 - smoothstep(1.0 - soft * 0.5, 1.0 + soft, past);
}

StoneShadowVertex StoneShadowCorner(uint vertex, uint index)
{
    const GrassTuft stone = GrassTufts[(uint)Field.w + index];
    const float seed = frac(stone.seed);
    const bool ice = fmod(stone.seed, 64.0) >= 32.0;
    const float3 squash = StoneSquash(seed, ice);
    const float3 radii = ice ? float3(0.9, 0.42, 0.8) : squash * 0.88;
    float shown;
    const float middle = StoneRest(squash, ice, stone.height, shown);
    StoneShadowVertex result = StoneShadowOf(vertex, stone, radii, middle, seed * 6.2831853);
    result.turn.z = shown;
    result.snow = floor(fmod(stone.seed, 1024.0) / 64.0) / 15.0;
    return result;
}

StoneShadowVertex StoneShadowVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    if (instance >= STONE_FAR_CAPACITY) {
        StoneShadowVertex none = (StoneShadowVertex)0;
        none.position = float4(0.0, 0.0, -2.0, 1.0);
        return none;
    }
    return StoneShadowCorner(vertex, instance);
}

StoneShadowVertex StoneShadowNearVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    if (instance >= STONE_NEAR_CAPACITY) {
        StoneShadowVertex none = (StoneShadowVertex)0;
        none.position = float4(0.0, 0.0, -2.0, 1.0);
        return none;
    }
    return StoneShadowCorner(vertex, STONE_FAR_CAPACITY + instance);
}

float4 StoneShadowPS(StoneShadowVertex input) : SV_Target
{
    const float3 skyPart = GrassSkyPart(int2(input.position.xy), input.snow);
    // close round its foot a stone also hides some of the sky; snow throws most of that light back
    const float foot = length(input.at.xz / max(input.reach.x, input.reach.z));
    const float under = 0.35 * (1.0 - 0.85 * input.snow) * (1.0 - smoothstep(0.75, 1.3, foot));
    return float4(lerp(1.0, skyPart, StoneShadowAt(input) * input.turn.z) * (1.0 - under * input.turn.z), 1.0);
}
)hlsl";
} // namespace moho
