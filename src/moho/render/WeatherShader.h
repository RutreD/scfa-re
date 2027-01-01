// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for `ren_Weather` (Weather.h): rain, snow and storms drawn by the client.
//  - `PrecipitationVS`/`PS`: instanced quads, one per drop or flake, in a box around the camera. Each particle's
//    place is a hash of its index plus the way all have fallen so far, wrapped into the box, so particles keep their
//    place in the world while the box follows the camera, and when the wind changes. The newest ones fade in. Rain is a
//    streak along the fall over a short exposure time, flakes are soft dots that sway; both keep at least a minimum
//    width in pixels and fade at the box's edges and at strategic zoom. Depth-tested against the scene, so terrain and
//    units hide what lies behind them.
//  - `SurfaceCS` reads the scene depth: the ground's slope from neighbouring depths, its height against the map's
//    heightfield (whether the pixel is ground or a unit), and a noise mask for puddles. It writes one packed colour
//    and opacity per pixel: rain darkens the ground and fills puddles in flat spots with the sky's colour, snow covers
//    upward-facing ground (less on units), a strike of lightning lights the land round it, and rain dims the light. Wet
//    ground is darker and deeper in colour and stays matte, with a soft sheen at most; only puddles, in hollows and on
//    level spots, mirror the sky and the sun. Its slope is the heightfield's; nothing is drawn under the water's
//    surface.
//  - `SurfaceDrawnPS` works out the marked tiles' pixels in the draw itself (`ren_WeatherSurfaceInDraw`), with
//    `WEATHER_SNOW_ALONE` defined, which leaves out the code for rain and lightning.
//  - `SurfaceCompositeVS`/`PS` puts the layers over the frame and adds the reflected light in one draw (premultiplied
//    blending; alpha untouched); `SurfaceSpecularPS` only adds light, for the rain on the water.
//  - `SurfaceMarksCS`, `SurfaceMarkedCS` and `SurfaceTilesVS` are the same surface while snow lies
//    (`ren_WeatherSurfaceTiles`): the first keeps the slope of what stands over the ground, once a pixel, and marks the
//    16x16 tiles that have anything to draw; the others work on the marked tiles alone. Not while a strike lights the
//    land.
// The scene depth is the depth target bound when the dispatch runs (`readBoundDepth`), at t6; on Vulkan binding 10.

#include "moho/render/ExactNoise.h"
#include "moho/render/SceneSlopeHlsl.h"
#include "moho/render/SunShadowHlsl.h"
#include "moho/render/WeatherSnowTone.h"
#include "moho/render/WetHullHlsl.h"

namespace moho
{
  inline constexpr char kWeatherShaderSource[] = SCFA_WEATHER_SNOW_DISPLAY_HLSL R"hlsl(
cbuffer WeatherConstants : register(b0)
{
    row_major float4x4 ViewProjection;        // world to clip, for the particles
    row_major float4x4 InverseViewProjection; // without the camera's position: world = p.xyz / p.w + Eye.xyz
    float4 ViewRect;   // origin and size of the view, in target pixels
    float4 Eye;        // camera position, then how far the particles show at strategic zoom (0..1)
    float4 Box;        // particle box: lowest corner, size; SurfaceCS: water level, ground snow on, HDR curve
    float4 Fall;       // particle velocity (world units per second), then time in seconds
    float4 Particle;   // kind (1 rain, 2 snow), smallest width in pixels, streak time (s), opacity
    float4 Sun;        // direction towards the sun, then the lightning flash (0..1)
    float4 SunColor;   // the sun's light, then wetness (0..1)
    float4 Ambient;    // the ambient light, then snow cover (0..1)
    float4 SkyTint;    // the sky's colour (display values), then how much the rain dims the light (0..1)
    float4 Grid;       // heightfield width and depth, particles that show, the projection's vertical scale
    row_major float4x4 ShadowMatrix; // SurfaceCS: world to the sun's clip space, the effects' ShadowMatrix
    float4 ShadowParams;             // 1 when ShadowMap holds this frame's sun shadow, then the map's shadow fill colour
    float4 ShadowCascades[9];        // the effects' scfa_ShadowCascades (scfa/gal/effects/ShadowCascades.h)
    float4 MapSun;                   // SurfaceCS: the map's sun colour and lighting multiplier, as the terrain gets them
    float4 MapAmbience;              // SurfaceCS: the map's sun ambience, then how hard rain falls now (0..1)
    // The hour's light against the map's own, for the snow, the puddles and the drops, then how much snow units carry
    // (SurfaceCS, 0 none, 1 as much as the ground)
    float4 DayTint;
    // SurfaceCS, wet ground: how much it darkens, how much deeper its colour gets (-1 without SceneColour), the sheen
    // of rough ground, and how far puddles spread. PrecipitationVS: how far the particles have fallen, wrapped into the
    // box, and how many of them fade in
    float4 WetLook;
    // SurfaceCS and WaterRainCS: where lightning struck and how strong its light on the land is now (0 none), the
    // stronger one first
    float4 Strikes[2];
};

RWStructuredBuffer<uint> SurfaceOut : register(u0);
StructuredBuffer<uint> SurfaceIn : register(t0);
StructuredBuffer<uint> TerrainHeights : register(t1); // two 16-bit samples per element, row by row
// One cell per 2 world units: the ground's slope (x, z of its normal) and how far it lies under the land 4 units round
// it, as half floats; built by FieldInfoCS when the heightfield changes.
RWStructuredBuffer<uint2> FieldInfoOut : register(u1);
StructuredBuffer<uint2> FieldInfo : register(t2);
// What SurfaceMarksCS leaves: for each 16x16 tile of the view 1 when it has something to draw, then for each pixel the
// slope the depth shows there where it stands over the ground (PackSlope, an odd number), else 0, or kNothingHere where
// nothing is to be drawn either.
StructuredBuffer<uint> SurfaceMarks : register(t3);
static const uint kNothingHere = 2u;
static const float kPi = 3.14159265;

#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);
// SurfaceCS: the frame so far, for the colour of the ground under the water.
Texture2D<float4> SceneColour : register(t5);
)hlsl" SCFA_MESH_SUN_SEEN_HLSL SCFA_WET_HULL_HLSL R"hlsl(

struct ParticleOut
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

ParticleOut Cull()
{
    ParticleOut o;
    o.position = float4(2.0, 2.0, 2.0, 1.0); // outside the clip volume
    o.uv = 0.0;
    o.color = 0.0;
    return o;
}

ParticleOut PrecipitationVS(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    const float3 seed = Hash3(instanceId);
    const float time = Fall.w;
    const float size = Box.w;
    float3 world = seed * size * 4.0 + WetLook.xyz;
    if (Particle.x > 1.5) {
        // Flakes sway.
        world.x += sin(time * 1.3 + seed.x * 40.0) * 0.4;
        world.z += cos(time * 1.1 + seed.z * 40.0) * 0.4;
    }
    const float3 inBox = frac((world - Box.xyz) / size);
    const float3 p = Box.xyz + inBox * size;
    // Fade near the box's faces, where particles wrap round.
    const float3 edge = min(inBox, 1.0 - inBox);
    const float edgeFade = saturate(min(edge.x, min(edge.y, edge.z)) * 8.0);

    const float4 a = mul(float4(p, 1.0), ViewProjection);
    const float3 tail = (Particle.x > 1.5) ? p : p - Fall.xyz * Particle.z;
    const float4 b = mul(float4(tail, 1.0), ViewProjection);
    if (a.w <= 0.05 || b.w <= 0.05 || edgeFade <= 0.0) {
        return Cull();
    }
    const float2 pixels = ViewRect.zw * 0.5;
    const float2 sa = a.xy / a.w * pixels;
    const float2 sb = b.xy / b.w * pixels;
    float2 along = sb - sa;
    const float length2 = dot(along, along);
    along = length2 > 1.0e-4 ? along * rsqrt(length2) : float2(0.0, 1.0);
    const float2 across = float2(-along.y, along.x);

    // World size of a drop or flake, in pixels at its distance; at least the smallest width.
    // Flakes differ in size, from 0.6 to 1.4 times the usual.
    const float worldWidth = (Particle.x > 1.5) ? 0.035 * (0.6 + 0.8 * seed.y) : 0.02;
    const float projected = worldWidth * pixels.y * Grid.w / a.w;
    const float width = clamp(projected, Particle.y, Particle.x > 1.5 ? 1.0e3 : 2.5); // rain stays thin lines
    const float thin = saturate(projected / Particle.y); // particles thinner than a pixel are fainter

    static const float2 corners[6] = {
        float2(0.0, 0.0), float2(1.0, 0.0), float2(0.0, 1.0),
        float2(0.0, 1.0), float2(1.0, 0.0), float2(1.0, 1.0),
    };
    const float2 c = corners[vertexId % 6];
    float2 screen;
    float depthW;
    float depthZ;
    if (Particle.x > 1.5) {
        // A square flake round its centre.
        screen = sa + (c.x - 0.5) * width * across + (c.y - 0.5) * width * along;
        depthW = a.w;
        depthZ = a.z;
    } else {
        // A streak from the head to the tail, one width wide, and half a width past each end.
        const float2 head = sa - along * width * 0.5;
        const float2 end = sb + along * width * 0.5;
        screen = lerp(head, end, c.y) + (c.x - 0.5) * width * across;
        depthW = lerp(a.w, b.w, c.y);
        depthZ = lerp(a.z, b.z, c.y);
    }
    ParticleOut o;
    o.position = float4(screen / pixels * depthW, depthZ, depthW);
    o.uv = c;
    const float3 kGrey = float3(0.3, 0.59, 0.11);
    float3 lit = Ambient.rgb + SunColor.rgb * 0.6;
    float seen = 1.0;
    if (Particle.x > 1.5) {
        // Flakes read white whatever the sun's tint.
        lit = lerp(lit, dot(lit, kGrey), 0.7);
    } else {
        // Drops show the overcast sky's grey, not the hidden sun's colour, a little darker when the hour is dark.
        const float sky = clamp(dot(SkyTint.rgb, kGrey), 0.35, 0.7) * lerp(1.0, dot(DayTint.rgb, kGrey), 0.6);
        lit = sky * float3(0.95, 0.99, 1.05);
        // Looking along their fall they would cover the ground with long lines: they are fainter there.
        const float steep = dot(normalize(p - Eye.xyz), normalize(Fall.xyz));
        seen = lerp(1.0, 0.35, steep * steep);
    }
    const float flash = Sun.w;
    const float shows = saturate((Grid.z - instanceId) / WetLook.w); // DropShows in WeatherClock.h
    o.color = float4(saturate(lit + flash), Particle.w * edgeFade * Eye.w * lerp(0.35, 1.0, thin) * seen * shows);
    return o;
}

float4 PrecipitationPS(ParticleOut i) : SV_Target
{
    float shape;
    if (Particle.x > 1.5) {
        const float2 d = i.uv * 2.0 - 1.0;
        shape = saturate(1.0 - dot(d, d));
    } else {
        shape = (1.0 - abs(i.uv.x * 2.0 - 1.0)) * saturate(min(i.uv.y, 1.0 - i.uv.y) * 4.0);
    }
    const float alpha = i.color.a * shape;
    if (alpha <= 0.002) {
        discard;
    }
    return float4(i.color.rgb, alpha);
}

// The sim's heightfield: one sample per world unit, raw heights in 1/128 units.
float FieldHeight(int2 cell)
{
    cell = clamp(cell, int2(0, 0), int2(Grid.xy) - 1);
    const uint index = (uint)cell.y * (uint)Grid.x + (uint)cell.x;
    const uint pair = TerrainHeights[index >> 1];
    return (float)(((index & 1) != 0) ? (pair >> 16) : (pair & 0xFFFF)) * 0.0078125;
}

float FieldHeightAt(float2 xz)
{
    const float2 base = floor(xz);
    const float2 f = xz - base;
    const int2 c = int2(base);
    const float over = lerp(FieldHeight(c), FieldHeight(c + int2(1, 0)), f.x);
    const float under = lerp(FieldHeight(c + int2(0, 1)), FieldHeight(c + int2(1, 1)), f.x);
    precise const float height = lerp(over, under, f.y);
    return height;
}

uint2 FieldInfoSize()
{
    return uint2((uint)ceil(Grid.x * 0.5), (uint)ceil(Grid.y * 0.5));
}

[numthreads(8, 8, 1)]
void FieldInfoCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = FieldInfoSize();
    if (id.x >= size.x || id.y >= size.y) {
        return;
    }
    const float2 xz = float2(id.xy) * 2.0;
    const float hx = FieldHeightAt(xz + float2(1.5, 0.0)) - FieldHeightAt(xz - float2(1.5, 0.0));
    const float hz = FieldHeightAt(xz + float2(0.0, 1.5)) - FieldHeightAt(xz - float2(0.0, 1.5));
    const float3 n = normalize(float3(-hx, 3.0, -hz));
    const float centre = FieldHeightAt(xz);
    const float around = (FieldHeightAt(xz + float2(4.0, 0.0)) + FieldHeightAt(xz - float2(4.0, 0.0)) +
                          FieldHeightAt(xz + float2(0.0, 4.0)) + FieldHeightAt(xz - float2(0.0, 4.0))) * 0.25;
    FieldInfoOut[id.y * size.x + id.x] = uint2(f32tof16(n.x) | (f32tof16(n.z) << 16), f32tof16(around - centre));
}

// The ground's normal (xyz) and hollowness (w) at a point, bilinear between the grid's cells.
float4 FieldInfoAt(float2 xz)
{
    const uint2 size = FieldInfoSize();
    const float2 at = xz * 0.5;
    const float2 base = floor(at);
    const float2 f = at - base;
    const int2 c0 = clamp(int2(base), int2(0, 0), int2(size) - 1);
    const int2 c1 = clamp(int2(base) + 1, int2(0, 0), int2(size) - 1);
    const uint2 a = FieldInfo[c0.y * size.x + c0.x];
    const uint2 b = FieldInfo[c0.y * size.x + c1.x];
    const uint2 c = FieldInfo[c1.y * size.x + c0.x];
    const uint2 d = FieldInfo[c1.y * size.x + c1.x];
    const float3 va = float3(f16tof32(a.x), f16tof32(a.x >> 16), f16tof32(a.y));
    const float3 vb = float3(f16tof32(b.x), f16tof32(b.x >> 16), f16tof32(b.y));
    const float3 vc = float3(f16tof32(c.x), f16tof32(c.x >> 16), f16tof32(c.y));
    const float3 vd = float3(f16tof32(d.x), f16tof32(d.x >> 16), f16tof32(d.y));
    const float3 v = lerp(lerp(va, vb, f.x), lerp(vc, vd, f.x), f.y);
    const float y = sqrt(saturate(1.0 - v.x * v.x - v.y * v.y));
    return float4(normalize(float3(v.x, y, v.y)), v.z);
}

float SceneDepthAt(int2 pixel)
{
    return SceneDepth.Load(int3(pixel, 0));
}
)hlsl" SCFA_SCENE_SLOPE_HLSL SCFA_EXACT_NOISE_HLSL R"hlsl(
// The ground snow pass's gradient noise (WeatherSnow.h), so the drift here is the same at the same place.
float SnowGradientNoise(float2 p)
{
    const float2 cell = floor(p);
    const float2 f = p - cell;
    const float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    const float4 a = 4.0 * ExactCorners(cell) - 2.0;
    const float4 g = (1.0 - abs(a)) * (f.x - float4(0, 1, 0, 1)) +
        max(1.0 - abs(a - 1.0), -2.0 - a) * (f.y - float4(0, 0, 1, 1));
    return lerp(lerp(g.x, g.y, u.x), lerp(g.z, g.w, u.x), u.y) * 1.715;
}

float SnowDrift(float2 xz)
{
    const float2 a = float2(dot(xz, float2(0.8, 0.6)), dot(xz, float2(-0.6, 0.8)));
    const float2 b = float2(dot(xz, float2(0.28, -0.96)), dot(xz, float2(0.96, 0.28)));
    return saturate(0.5 + 0.42 * SnowGradientNoise(a / 26.0) + 0.22 * SnowGradientNoise(b / 7.3 + 17.0));
}

uint PackColor(float4 c)
{
    const uint4 v = (uint4)round(saturate(c) * 255.0);
    return v.r | (v.g << 8) | (v.b << 16) | (v.a << 24);
}

float4 UnpackColor(uint v)
{
    return float4(v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, v >> 24) / 255.0;
}

// A direction that looks up or level, in 31 bits over a set lowest one, so it is never 0: its place on the upper half
// of an octahedron, turned by an eighth so the half fills the square.
uint PackSlope(float3 n)
{
    const float2 e = n.xz / (abs(n.x) + abs(n.y) + abs(n.z));
    const uint2 v = (uint2)round(saturate(float2(e.x + e.y, e.x - e.y) * 0.5 + 0.5) * float2(32767.0, 65535.0));
    return 1u | (v.x << 1) | (v.y << 16);
}

float3 UnpackSlope(uint v)
{
    const float2 r = float2((v >> 1) & 0x7FFF, v >> 16) / float2(32767.0, 65535.0) * 2.0 - 1.0;
    const float2 e = float2(r.x + r.y, r.x - r.y) * 0.5;
    return normalize(float3(e.x, max(1.0 - abs(e.x) - abs(e.y), 0.0), e.y));
}

// How many 16x16 tiles the view has across and down.
uint2 SurfaceTiles()
{
    return (uint2(ViewRect.zw) + 15u) >> 4;
}

// Where SurfaceMarks holds the slope of the view's pixel `local`: behind the tiles.
uint SlopePlace(uint2 local)
{
    const uint2 tiles = SurfaceTiles();
    return tiles.x * tiles.y + local.y * (uint)ViewRect.z + local.x;
}

// Layer `rgb` over what is kept so far with opacity `a`.
void Layer(inout float3 add, inout float keep, float3 rgb, float a)
{
    add = add * (1.0 - a) + rgb * a;
    keep *= 1.0 - a;
}

// The water's normal at `xz` under rain. Up close, each half-unit cell gets a drop in some cycles only (a cycle is
// 0.8 to 1.4 s, its own per cell), of its own size; its ring is a short damped wave spreading out and fading, which
// tilts the normal along the ring, so a drop shows as the reflection bending, not as a drawn circle. Further out,
// where a ring is under a pixel, two layers of soft noise drifting slowly in opposite directions roughen the surface
// a little: calm, with no pattern that jumps from frame to frame.
float3 RainyWaterNormal(float2 xz, float near, out float roughness)
{
    float2 tilt = 0.0;
    if (near > 0.0) {
        const float2 cellCoord = xz / 0.55;
        [unroll]
        for (int oy = -1; oy <= 1; ++oy) {
            [unroll]
            for (int ox = -1; ox <= 1; ++ox) {
                const int2 cell = int2(floor(cellCoord)) + int2(ox, oy);
                const float3 r = Hash3((uint)(cell.x * 73856093) ^ (uint)(cell.y * 19349663));
                const float period = 0.8 + r.z * 0.6;
                const float phase = Fall.w / period + r.x;
                const float cycle = floor(phase);
                const float3 q = Hash3((uint)(cell.x * 83492791) ^ (uint)(cell.y * 2654435761u) ^ (uint)cycle * 97u);
                if (q.z < 0.45) {
                    const float age = phase - cycle;
                    const float2 centreAt = (float2(cell) + 0.15 + q.xy * 0.7) * 0.55;
                    const float2 offset = xz - centreAt;
                    const float d = max(length(offset), 1.0e-4);
                    const float x = (d - age * (0.25 + q.x * 0.3)) / 0.04;
                    const float slope = sin(x * 3.0) * exp(-x * x) * (1.0 - age) * (1.0 - age) * 0.6;
                    tilt += offset / d * slope;
                }
            }
        }
        tilt *= near;
    }
    const float2 drift = float2(0.35, 0.2) * Fall.w;
    const float2 soft = float2(Noise2(xz / 0.9 + drift) - Noise2(xz / 0.9 - drift + 23.0),
                               Noise2(xz / 0.9 + drift.yx + 51.0) - Noise2(xz / 0.9 - drift.yx + 7.0));
    tilt += soft * 0.08 * (1.0 - near);
    roughness = lerp(0.05, 0.1, 1.0 - near);
    return normalize(float3(tilt.x, 1.0, tilt.y));
}

// Light the water reflects towards the camera under rain, through the normal `n`: the sky (brighter towards the
// horizon) by Fresnel, and the sun (GGX) as a soft patch that levels off well below white. Rain tilts the surface by
// more than a narrow highlight is wide, so that would break up into hard white shapes.
float3 WaterReflection(float3 n, float3 view)
{
    const float nv = max(dot(n, view), 1.0e-3);
    const float fresnel = 0.02 + 0.98 * pow(1.0 - nv, 5.0);
    const float3 reflected = reflect(-view, n);
    // An overcast sky (the map's horizon colour, greyed), darker towards the zenith.
    const float3 sky = lerp(SkyTint.rgb, dot(SkyTint.rgb, float3(0.3, 0.59, 0.11)), 0.6) * lerp(0.9, 0.5, saturate(reflected.y));
    const float a2 = 0.3 * 0.3 * 0.3 * 0.3;
    const float3 h = normalize(Sun.xyz + view);
    const float nl = saturate(dot(n, Sun.xyz));
    const float nh = saturate(dot(n, h));
    const float d = a2 / (kPi * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0));
    const float sunF = 0.02 + 0.98 * pow(1.0 - saturate(dot(view, h)), 5.0);
    const float bright = d * sunF * nl / max(4.0 * nv, 1.0e-3);
    // the clouds take most of the sun, as they do on wet ground
    const float3 sun = SunColor.rgb * 2.5 * (1.0 - 0.6 * saturate(MapAmbience.w * 1.4));
    return sky * fresnel + sun * (bright / (1.0 + 6.0 * bright));
}

// How far a pixel's ground is lighter (above 0) or darker than the ground a fifth of a unit round it in the frame so
// far: the sand's ripples, clods and stones as the light picks them out. 0 where they are smaller than a pixel.
float GroundRelief(int2 pixel, float brightness, float pixelSize)
{
    const float seen = saturate((0.22 - pixelSize) / 0.12);
    [branch] if (seen <= 0.0) {
        return 0.0;
    }
    const int reach = (int)clamp(0.2 / pixelSize, 1.0, 12.0);
    const int2 low = int2(ViewRect.xy);
    const int2 last = int2(ViewRect.xy + ViewRect.zw) - 1;
    static const int2 kRound[4] = {int2(1, 1), int2(-1, 1), int2(1, -1), int2(-1, -1)};
    float around = 0.0;
    [unroll] for (int i = 0; i < 4; ++i) {
        around += dot(max(SceneColour.Load(int3(clamp(pixel + kRound[i] * reach, low, last), 0)).rgb, 0.0), 0.0833);
    }
    return clamp(brightness / max(around, 1.0e-3) - 1.0, -0.5, 0.5) * seen;
}

// How high water stands at `xz` against the ground, before the amount of rain is taken into account: broad pools with
// smaller ones (left out as `close` falls to 0), more of them where the land is `damp`, their rims broken by the
// ground's own relief.
float PuddleLevel(float2 xz, float hollow, float damp, float relief, float close)
{
    const float2 a = float2(dot(xz, float2(0.8, 0.6)), dot(xz, float2(-0.6, 0.8)));
    const float2 b = float2(dot(xz, float2(0.28, -0.96)), dot(xz, float2(0.96, 0.28)));
    float level = 0.5 + 0.32 * SnowGradientNoise(a / 9.0 + 41.0);
    [branch] if (close > 0.0) {
        level += 0.2 * close * SnowGradientNoise(b / 2.9 + 5.0);
    }
    level += 0.16 * damp - 0.22 * relief;
    // a hollow gathers water; the foot of a cliff counts as one only a little, or a straight strip would line it
    return level + clamp(hollow * 0.9, -0.25, 0.15 * saturate(1.6 - hollow));
}

// Wet ground: rain soaks into it, so it gets darker and deeper in colour, unevenly, and stays matte with a soft sheen.
// Water gathers in hollows and on level spots, and only that water mirrors the sky and the sun.
void WetGround(int2 pixel, float3 p, float3 n, float hollow, float3 view, float distance, float wet, float raining,
               float ground, inout float3 add, inout float keep, inout float3 spec, out float puddle)
{
    const float facing = saturate(n.y);
    const float3 colour = WetLook.y >= 0.0 ? max(SceneColour.Load(int3(pixel, 0)).rgb, 0.0) : 0.5;
    const float strongest = max(colour.r, max(colour.g, colour.b));
    // grass drinks the water: hardly a puddle, no sheen
    const float green = saturate((colour.g - max(colour.r, colour.b)) / max(strongest, 1.0e-3) * 6.0);
    const float pixelSize = distance * 0.0014 / max(dot(n, view), 0.2);
    float relief = 0.0;
    [branch] if (WetLook.y >= 0.0 && any(WetLook.xzw > 0.0)) {
        relief = GroundRelief(pixel, dot(colour, 0.3333), pixelSize);
    }
    // Some stretches of land hold far more water than others, whatever the camera's height.
    const float2 stretch = float2(dot(p.xz, float2(0.6, 0.8)), dot(p.xz, float2(-0.8, 0.6)));
    const float damp = SnowGradientNoise(stretch / 34.0 + 61.0);
    // From the strategic view the land is damp here and there, with no puddle to make out.
    const float high = saturate((Eye.y - p.y - 80.0) / 70.0);
    const float level = PuddleLevel(p.xz, hollow, damp, relief, 1.0 - high) - 0.16 * green;
    const float bar = lerp(1.05, 0.76 - 0.1 * WetLook.w, wet); // the level water reaches; lower as the ground fills
    const float flat = saturate((facing - 0.972) / 0.02) * ground * saturate(WetLook.w * 8.0);
    const float rim = max(0.015, pixelSize * 0.05);
    puddle = smoothstep(0.0, rim, level - bar) * flat;
    puddle *= 1.0 - high;
    const float depth = saturate((level - bar) / 0.07); // shallow at the rim, where the soil still shows
    // the soil next to a puddle is soaked through
    const float soaked = saturate((level - bar + 0.09) / 0.09) * flat * (1.0 - high);

    // Steep ground sheds the water; level ground drinks it in broad uneven patches, and most between its own ripples
    // and clods. Dark soil has little left to lose.
    const float drunk = smoothstep(0.0, 1.0, saturate(0.5 + 0.9 * damp + 0.7 * (level - 0.5)));
    const float patches = lerp(lerp(0.5, 1.45, drunk), 1.0, 0.45 * high) * (1.0 - 0.6 * relief);
    const float soil = lerp(0.5, 1.0, saturate(strongest * 2.5));
    const float nv = max(dot(n, view), 1.0e-3);
    const float above = saturate((nv - 0.65) / 0.25);
    // seen from above a narrow darker rim of soaked soil marks the waterline
    const float waterline = saturate((level - bar + 0.035) / 0.035) * flat * (1.0 - high) * (1.0 - puddle) * above;
    const float lying = lerp(0.55, 1.0, facing * facing) * (1.0 + 0.2 * soaked + 0.45 * waterline);
    const float soak = saturate(WetLook.x * wet * patches * soil * lying);
    // Little light comes back up through standing water, which shows along the ground; from above the sky it mirrors
    // makes up for it, so a puddle is no dark stain there.
    const float close = lerp(1.0, 0.45, saturate((distance - 100.0) / 250.0));
    const float swallowed = lerp(0.1, 0.36, depth) * lerp(1.0, 0.6, above);
    const float dark = 1.0 - (1.0 - soak) * (1.0 - puddle * swallowed * close);
    // The colour's stronger parts keep more of their light than its weaker ones; a grey stays grey.
    const float deepen = saturate(WetLook.y * patches) * wet * lerp(0.6, 1.0, facing);
    const float3 share = pow(saturate(colour / max(strongest, 1.0e-3) + 1.0e-3), deepen);
    const float least = min(share.r, min(share.g, share.b));
    // `least` is what blending can take from every part alike; what the stronger parts keep over it is added back
    add += colour * (share - least) * (1.0 - dark) * ground * keep;
    keep *= lerp(1.0, (1.0 - dark) * least, ground);

    // Water fills the ground's own relief: under it the ripples and clods hardly show.
    const float levelled = lerp(1.0, 1.0 / (1.0 + relief), 0.8 * puddle * depth * ground);
    add += colour * max(levelled - 1.0, 0.0) * keep;
    keep *= min(levelled, 1.0);

    const float grey = OvercastSky();
    // Clouds hide most of the sun while it rains; it comes back over the wet ground after.
    const float3 sun = SunColor.rgb * 2.5 * (1.0 - 0.93 * saturate(raining * 1.4));
    const float3 h = normalize(Sun.xyz + view);
    const float sunF = 0.02 + 0.98 * pow(1.0 - saturate(dot(view, h)), 5.0);

    // The soft sheen of rough wet ground: a broad highlight towards the sun, which the sunny sides of the ground's own
    // ripples and clods catch and the wettest stretches show most, and a trace of sky towards the horizon.
    const float a2 = 0.5 * 0.5 * 0.5 * 0.5;
    const float nh = saturate(dot(n, h));
    const float broad = a2 / (kPi * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0));
    const float3 dim = SunColor.rgb * 2.5 * (1.0 - 0.6 * saturate(raining * 1.4)); // a broad glow comes through clouds
    const float3 sheen = dim * min(2.5 * broad * sunF * saturate(dot(n, Sun.xyz)) / (4.0 * nv), 0.16) +
                         grey * min(0.3 * pow(1.0 - nv, 5.0), 0.06);
    const float caught = saturate(0.5 + 2.5 * relief) * lerp(0.3, 1.0, drunk);
    spec += sheen * WetLook.z * wet * facing * caught * (1.0 - 0.7 * green) * (1.0 - puddle) * ground;

    [branch] if (puddle > 0.0) {
        float roughness;
        const float rings = saturate((40.0 - distance) / 15.0) * saturate(raining * 4.0); // none once the rain is over
        const float3 water = RainyWaterNormal(p.xz, rings, roughness);
        const float wv = max(dot(water, view), 1.0e-3);
        const float3 reflected = reflect(-view, water);
        // An overcast sky with softly lighter and darker clouds in it. The mirror is stronger from above and weaker
        // along the ground than still water's, so a puddle reads as water in the usual view and no far one as a white
        // sheet. On dark or shaded ground it is weaker still, or the puddle would seem to glow.
        const float clouds = 1.0 + lerp(0.3, 0.65, above) * SnowGradientNoise(p.xz / 6.0 + reflected.xz * 1.5 + 3.0);
        const float3 sky = lerp(SkyTint.rgb * DayTint.rgb, grey * float3(0.9, 0.98, 1.1), 0.85) * clouds;
        const float mirror = lerp(0.21, 0.32, pow(1.0 - wv, 3.0)) * lerp(0.6, 1.0, depth) * close *
                             lerp(0.22, 1.0, saturate(strongest * 3.0));
        // The sun in the water once the rain is over: a soft bright patch that levels off well below white. A sharp
        // highlight on the slow swell would break up into hard white shapes. Dark ground mutes it, as it does the
        // mirror.
        const float broken = max(roughness, 0.25);
        const float s2 = broken * broken * broken * broken;
        const float wh = saturate(dot(water, h));
        const float lobe = s2 / (kPi * pow(wh * wh * (s2 - 1.0) + 1.0, 2.0));
        const float bright = lobe * sunF * saturate(dot(water, Sun.xyz)) / (4.0 * wv);
        const float3 glint = sun * bright / (1.0 + 6.0 * bright) * saturate(strongest * 1.6);
        spec += (sky * mirror + glint * saturate((260.0 - distance) / 110.0)) * puddle * wet;
    }
}

// How far the surface at `pixel` strays from a line through the two points two and four pixels off one way.
float BendTowards(int2 pixel, int2 way, float3 p, int2 first, int2 last)
{
    const int2 a = clamp(pixel + way * 2, first, last);
    const int2 b = clamp(pixel + way * 4, first, last);
    const float3 near = ScenePosition(a, SceneDepth.Load(int3(a, 0)));
    const float3 far = ScenePosition(b, SceneDepth.Load(int3(b, 0)));
    return length(near * 2.0 - far - p) / (length(far - p) + 1.0e-4);
}

// How far the depth strays from a plane around `pixel` (two pixels each way), against the span it is measured over,
// the smaller of the two axes: near 0 on ground and hulls, high on cut-out foliage whose depth jumps between needles.
float FoliageAt(int2 pixel, float3 p, int2 last)
{
    const int2 first = int2(ViewRect.xy);
    const int2 l = clamp(pixel - int2(2, 0), first, last);
    const int2 r = clamp(pixel + int2(2, 0), first, last);
    const float3 left = ScenePosition(l, SceneDepth.Load(int3(l, 0)));
    const float3 right = ScenePosition(r, SceneDepth.Load(int3(r, 0)));
    const float bendX = length((left + right) * 0.5 - p) / (length(right - left) + 1.0e-4);
    // one flat axis is enough, and open ground is flat along the first
    [branch] if (bendX <= 0.15) {
        return 0.0;
    }
    const int2 u = clamp(pixel - int2(0, 2), first, last);
    const int2 d = clamp(pixel + int2(0, 2), first, last);
    const float3 up = ScenePosition(u, SceneDepth.Load(int3(u, 0)));
    const float3 down = ScenePosition(d, SceneDepth.Load(int3(d, 0)));
    const float bendY = length((up + down) * 0.5 - p) / (length(down - up) + 1.0e-4);
    const float bend = min(bendX, bendY);
    [branch] if (bend <= 0.15) {
        return 0.0;
    }
    // The outline of a rock or a hull jumps too, and so does the ground just behind it, but there the surface goes on
    // smoothly to one side; between needles it does so to none.
    const float side = min(BendTowards(pixel, int2(-1, 0), p, first, last), BendTowards(pixel, int2(1, 0), p, first, last));
    const float level = min(BendTowards(pixel, int2(0, -1), p, first, last), BendTowards(pixel, int2(0, 1), p, first, last));
    return saturate((bend - 0.15) / 0.25) * saturate((max(side, level) - 0.12) / 0.2);
}

// The slope of a unit, tree or rock averaged over about a third of a world unit round the pixel: snow rounds a corner,
// and lies across the large flat faces of a simple model instead of on some of them whole. An outline's own pixels,
// whose slope the depth can't tell, go by the surface beside them. `marked`: the slopes come from SurfaceMarks.
float3 RoundedNormal(int2 pixel, float depth, float3 p, float3 n, int2 low, int2 last, const bool marked)
{
    precise const float across = length(ScenePosition(pixel + int2(1, 0), depth) - p); // the size of a pixel there
    precise const float reach = clamp(0.35 / max(across, 1.0e-4), 2.0, 16.0);
    precise const float near = reach * across * 2.5;
    static const float2 kRound[12] = {float2(1.0, 0.1), float2(0.42, 0.91), float2(-0.58, 0.82),
                                      float2(-1.0, -0.1), float2(-0.42, -0.91), float2(0.58, -0.82),
                                      float2(0.44, 0.33), float2(-0.07, 0.55), float2(-0.51, 0.21),
                                      float2(-0.44, -0.33), float2(0.07, -0.55), float2(0.51, -0.21)};
    float3 sum = n * 0.5;
    [unroll] for (int k = 0; k < 12; ++k) {
        const int2 at = clamp(pixel + int2(round(kRound[k] * reach)), low, last);
        if (marked) {
            const uint slope = SurfaceMarks[SlopePlace(uint2(at - low))];
            [branch] if ((slope & 1u) != 0u) {
                const float3 q = ScenePosition(at, SceneDepth.Load(int3(at, 0)));
                precise const float away = length(q - p);
                if (away < near) {
                    sum += UnpackSlope(slope);
                }
            }
        } else {
            const float there = SceneDepth.Load(int3(at, 0));
            const float3 q = ScenePosition(at, there);
            precise const float away = length(q - p);
            precise const float over = q.y - FieldHeightAt(q.xz);
            [branch] if (away < near && over > 0.1) {
                sum += DepthNormal(at, there, q, low, last);
            }
        }
    }
    return normalize(sum);
}

// How much of lightning's light a surface gets: from the glowing channel over the place it struck, most close to it.
float StrikeLight(float3 p, float3 n)
{
    float light = 0.0;
    [unroll] for (int k = 0; k < 2; ++k) {
        const float2 off = Strikes[k].xz - p.xz;
        const float r2 = dot(off, off);
        const float near = 1.0 / (1.0 + r2 / 2000.0);
        const float3 towards = normalize(float3(off.x, Strikes[k].y + 24.0 - p.y, off.y));
        const float facing = saturate(dot(n, towards) * 0.8 + 0.2);
        light += Strikes[k].w * near * near * saturate((230.0 - sqrt(r2)) / 90.0) * facing;
    }
    return light;
}

// The place lies on the map, whose heightfield knows the ground there.
bool OnMap(float3 p)
{
    return p.x >= 0.0 && p.z >= 0.0 && p.x <= Grid.x - 1.0 && p.z <= Grid.y - 1.0;
}

// How much of a point on the map, `over` above its heightfield, is ground (1) and not a unit, tree or rock (0). Ground
// is what lies in a band over the heightfield. Near the eye the terrain follows the heightfield closely (tessellated
// relief and snow move it by under 0.3), so the band is narrow there and a factory's low deck counts as a unit top;
// farther out the coarser terrain mesh strays further from the heightfield.
float GroundShare(float3 p, float over)
{
    const float bandFar = saturate((length(Eye.xyz - p) - 60.0) / 190.0);
    return saturate(1.0 - (over - lerp(0.2, 0.4, bandFar)) / lerp(0.4, 2.0, bandFar));
}

// The terrain effect draws the ground (the map's, and the land outside it) this many times as far from the camera as it
// is, so that far land doesn't flicker through the water (TerrainErrorScale in terrain.fx). Seen from 1200 units that is
// 0.6 units lower: ground a little over the water would count as lying under it.
static const float kGroundPushedBack = 1.0005;

// How high a point of the scene lies, where `ground` of it (GroundShare) is ground.
float HeightInWorld(float3 p, float ground)
{
    precise const float y = lerp(p.y, Eye.y + (p.y - Eye.y) / kGroundPushedBack, ground);
    return y;
}

// Whether the ground's own snow pass drew all there is to draw on a pixel with this share of ground: nothing is wet.
// Where trees draw no snow of their own (Box.w 0), one inside the ground band has still to be told from the ground.
bool GroundIsDone(bool inside, float ground)
{
    return inside && ground >= 1.0 && Box.y >= 1.0 && SunColor.w <= 0.0;
}

groupshared uint gTileMark;

// What SurfaceMarks holds, before SurfaceMarkedCS reads it.
[numthreads(16, 16, 1)]
void SurfaceMarksCS(uint3 id : SV_DispatchThreadID, uint3 tile : SV_GroupID, uint member : SV_GroupIndex)
{
    if (member == 0u) {
        gTileMark = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x < (uint)ViewRect.z && id.y < (uint)ViewRect.w) {
        const int2 low = int2(ViewRect.xy);
        const int2 last = int2(ViewRect.xy + ViewRect.zw) - 1;
        const int2 pixel = low + int2(id.xy);
        const float depth = SceneDepth.Load(int3(pixel, 0));
        uint slope = 0u;
        // the rain's dimmer light and the lightning's flash lie over every pixel
        bool draws = SkyTint.w > 0.0 || Sun.w > 0.0;
        if (depth > 0.0 && depth < 1.0) {
            const float3 p = ScenePosition(pixel, depth);
            precise const float over = p.y - FieldHeightAt(p.xz);
            [branch] if (over > 0.1) {
                slope = PackSlope(DepthNormal(pixel, depth, p, low, last));
            }
            const bool inside = OnMap(p);
            // past 300 units the cold haze begins
            draws = draws || length(Eye.xyz - p) > 300.0;
            const float ground = inside ? GroundShare(p, over) : 1.0;
            [branch] if (!draws && HeightInWorld(p, ground) >= Box.x + 0.05) {
                draws = !GroundIsDone(inside, ground);
                [branch] if (!draws && Box.w < 0.5) {
                    draws = FoliageAt(pixel, p, last) > 0.0;
                }
            }
        }
        SurfaceOut[SlopePlace(id.xy)] = draws || slope != 0u ? slope : kNothingHere;
        if (draws) {
            InterlockedOr(gTileMark, 1u);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (member == 0u) {
        SurfaceOut[tile.y * SurfaceTiles().x + tile.x] = gTileMark;
    }
}

// The layers of the view's pixel `id`, their opacity in w, and the added `light`. `marked`: SurfaceMarks is there to
// read, and what can't show is not worked out; the picture is the same.
void SurfaceLayers(uint2 id, const bool marked, out float4 layers, out float3 light)
{
    const int2 pixel = int2(ViewRect.xy) + int2(id.xy);
    const int2 last = int2(ViewRect.xy + ViewRect.zw) - 1;
    const float depth = SceneDepth.Load(int3(pixel, 0));
    const bool sky = depth <= 0.0 || depth >= 1.0;

    float3 add = 0.0;
    float keep = 1.0;
    float3 spec = 0.0; // light the wet surface reflects, added after the layers
    float strike = 0.0; // lightning's light on this pixel
#ifdef WEATHER_SNOW_ALONE
    const float wet = 0.0; // this program leaves out the rain, and lightning below
#else
    const float wet = SunColor.w;
#endif
#ifdef WEATHER_RAIN_ALONE
    const float snow = 0.0; // this program leaves out the snow, and lightning below
#else
    const float snow = Ambient.w;
#endif
    if (!sky) {
        const float3 p = ScenePosition(pixel, depth);
        const bool inside = OnMap(p);
        const float ground = inside ? GroundShare(p, p.y - FieldHeightAt(p.xz)) : 1.0;
        // Water (the sea, lakes) is drawn after this pass, and shows the bed through it: nothing below its surface.
        const float height = HeightInWorld(p, ground);
        const bool dry = height < Box.x + 0.05;
        // Ground takes its slope from the heightfield (smooth across the terrain mesh's triangles, which the depth
        // shows as facets); units keep the depth's, which is worked out only where it counts.
        float3 n = float3(0.0, 1.0, 0.0);
        float4 fieldInfo = float4(0.0, 1.0, 0.0, 0.0);
        [branch] if (!marked || (!dry && (Box.w < 0.5 || !GroundIsDone(inside, ground)))) {
            if (inside) {
                fieldInfo = FieldInfoAt(p.xz);
                n = fieldInfo.xyz;
            }
            [branch] if (!inside || ground < 1.0) {
                uint slope = 0u;
                if (marked) {
                    slope = SurfaceMarks[SlopePlace(id)];
                }
                float3 shown;
                // The streams down wet sides count their columns by the slope from the map's corner, which makes much
                // of its last bits: they get it as the depth shows it.
                [branch] if ((slope & 1u) != 0u && SunColor.w <= 0.0) {
                    shown = UnpackSlope(slope);
                } else {
                    shown = DepthNormal(pixel, depth, p, int2(ViewRect.xy), last);
                }
                n = inside ? normalize(lerp(shown, fieldInfo.xyz, ground)) : shown;
            }
        }
        const float facing = saturate(n.y);
#ifndef WEATHER_RAIN_ALONE
        if (!marked) {
            [branch] if (Strikes[0].w > 0.0) {
                strike = StrikeLight(p, n);
            }
        }
#endif
        const float3 view = normalize(Eye.xyz - p);
        const float distance = length(Eye.xyz - p);

        if (wet > 0.0 && !dry) {
            const float raining = MapAmbience.w;
            float puddle = 0.0;
            // Painted metal hardly soaks up water: a unit darkens a little and takes a gloss.
            Layer(add, keep, 0.0, wet * 0.1 * facing * (1.0 - ground));
            [branch] if (ground < 1.0) {
                spec += WetHullLight(p, n, view, distance, wet, raining) * facing * facing * (1.0 - ground);
            }
            [branch] if (ground > 0.0) {
                WetGround(pixel, p, n, fieldInfo.w, view, distance, wet, raining, ground, add, keep, spec, puddle);
            }

            // While rain falls (MapAmbience.w), near the camera: water runs down the sides of units and buildings in
            // thin streams, and drops burst into small faint rings on the puddles.
            [branch] if (raining > 0.0 && distance < 70.0) {
                const float grey = OvercastSky();
                const float side = (1.0 - ground) * saturate((0.8 - facing) / 0.3) * saturate((70.0 - distance) / 40.0);
                [branch] if (side > 0.01) {
                    float pick;
                    const float run = HullStream(p, n, Fall.w, pick);
                    const float stream = run * step(1.0 - 0.6 * raining, pick) * side;
                    Layer(add, keep, 0.0, stream * 0.12);
                    spec += grey * stream * 0.22 * wet;
                }
                const float open = puddle * saturate((45.0 - distance) / 15.0);
                [branch] if (open > 0.01) {
                    const float2 at = p.xz / 0.7;
                    const int2 cell = int2(floor(at));
                    const float3 r = Hash3((uint)(cell.x * 73856093) ^ (uint)(cell.y * 19349663));
                    const float phase = Fall.w * (3.0 + r.z * 2.0) + r.x * 5.0;
                    const float cycle = floor(phase);
                    const float3 q = Hash3((uint)(cell.x * 83492791) ^ (uint)(cell.y * 2654435761u) ^ (uint)cycle * 131u);
                    if (q.z < 0.5 * raining) {
                        // a crown that opens and thins out within a fraction of a second
                        const float age = phase - cycle;
                        const float d = length(frac(at) - (0.2 + q.xy * 0.6)) * 0.7;
                        const float ring = saturate(1.0 - abs(d - age * 0.16) / 0.04) * (1.0 - age) * (1.0 - age);
                        spec += grey * ring * 0.3 * open * wet;
                    }
                }
            }
        }
        // Snow on what the ground's own snow pass (TWeatherSnow) does not cover: units, the land outside the map, and
        // the ground too when that pass is not there (Box.y 0). The ground pass's drift and melt line at the same place,
        // so a unit carries snow only where the ground beside it does. A unit melts as sunlit ground does (the ground
        // pass thaws sunlit ground a little first), so its top never keeps snow after the ground next to it is bare. On
        // units it covers only what faces nearly straight up (roofs, decks, tops), more of them as the snow deepens.
        // Foliage near the ground (a far pine's crown lies inside the ground band) is still a tree: the ground pass
        // paints only the terrain, so those pixels get their snow here. Smooth terrain measures near 0. Box.w 1: trees
        // and rocks draw their own snow.
        float foliageHere = 0.0;
        [branch] if (snow > 0.0 && !dry && Box.w < 0.5) {
            foliageHere = FoliageAt(pixel, p, last);
        }
        const float groundDrawn = inside ? ground * (1.0 - foliageHere) * Box.y : 0.0;
        if (snow > 0.0 && !dry && groundDrawn < 1.0) {
            const float drift = SnowDrift(p.xz);
            const float onUnit = max(1.0 - ground, foliageHere);
            // A unit stays readable: with less snow (DayTint.w) only its level tops take any, thinly.
            const float hull = onUnit * (1.0 - foliageHere);
            const float unitEdge = lerp(1.0, lerp(0.88, 0.5, DayTint.w), snow);
            const float unitSnow = saturate(DayTint.w * 4.0) * lerp(0.65, 1.0, DayTint.w);
            const float edge = lerp(lerp(1.12, 0.5, snow), unitEdge, onUnit) + (drift - 0.5) * 0.18;
            const float melt = 1.0 - snow;
            // the ground's bare strip along the water (Box.x), as the ground pass leaves it; units keep theirs
            const float bank = height - Box.x - 0.05;
            const float tilt = sqrt(saturate(1.0 - fieldInfo.y * fieldInfo.y)) / max(fieldInfo.y, 0.05);
            const float shore = saturate(1.0 - bank / clamp(3.5 * tilt, 0.2, 1.2)) * (1.0 - onUnit);
            const float patches = saturate((drift * 0.85 + 0.3 - melt * 1.15 - 0.12 * melt * onUnit - shore * 1.3) / 0.2);
            // the most snow the slope could leave here
            const float most = patches * (1.0 - groundDrawn) * lerp(1.0, unitSnow, hull);
            [branch] if (!marked || most > 0.0) {
                float lies = facing;
                [branch] if (inside && onUnit > 0.05 && foliageHere < 0.95) {
                    const float3 rounded = RoundedNormal(pixel, depth, p, n, int2(ViewRect.xy), last, marked);
                    n = normalize(lerp(n, rounded, onUnit * (1.0 - foliageHere)));
                    lies = saturate(n.y);
                    // a ragged edge: the snow breaks off here and there before the slope does. It moves the edge by less
                    // than 0.12, so a slope farther off stays bare whatever the noise is.
                    [branch] if (!marked || foliageHere > 0.0 || lies + 0.1201 * onUnit > edge) {
                        const float ragged =
                            Noise2(p.xz / 0.4 + p.y * 1.3) * 0.6 + Noise2(p.xz / 0.13 - p.y * 2.1) * 0.4;
                        lies += (ragged - 0.5) * 0.24 * onUnit;
                    }
                }
                // Trees: needles give no clean upward faces, so on foliage the snow follows the upward share of the
                // surface and clumps along the branches (a world-space noise), more of them as the snow deepens; the
                // sides and undersides stay dark green.
                const float foliage = foliageHere;
                float onBranch = 0.0;
                [branch] if (!marked || foliage > 0.0) {
                    const float clumps =
                        Noise2(p.xz / 0.55 + p.y * 1.7) * 0.6 + Noise2(p.xz / 0.21 - p.y * 2.3 + 5.0) * 0.4;
                    const float branchEdge = lerp(0.72, 0.4, snow) + (drift - 0.5) * 0.12;
                    onBranch = saturate((facing * 0.35 + clumps * 0.65 - branchEdge) / 0.1);
                }
                const float cover = lerp(saturate((lies - edge) / lerp(0.08, 0.24, onUnit)), onBranch, foliage) *
                    patches * (1.0 - groundDrawn) * lerp(1.0, unitSnow, hull);
                // Lit as the ground pass (TWeatherSnow) lights snow, from the map's own light and shadow fill, against
                // the light level ground gets in the open sun: a sunlit roof is as white as the snow beside it, one in a
                // taller unit's shadow as blue-grey as shaded ground snow. Written as what the HDR pass's curve turns
                // into that colour (Box.z).
                [branch] if (!marked || cover > 0.0) {
                    const float wrap = lerp(0.1, 0.25, saturate(1.0 - distance / 140.0));
                    const float3 sky = MapAmbience.rgb * float3(0.86, 0.93, 1.07);
                    // a tree's crown inside the ground band reads its own shadow, as a unit does
                    const float sunSeen = lerp(MeshSunSeen(p, n), 1.0, ground * (1.0 - foliageHere));
                    const float lit = saturate((dot(n, Sun.xyz) + wrap) / (1.0 + wrap));
                    float3 light = MapSun.rgb * lit * sunSeen + sky;
                    light = MapSun.w * light + ShadowParams.yzw * (1.0 - light);
                    const float openLit = saturate((Sun.y + wrap) / (1.0 + wrap));
                    float3 openSun = MapSun.rgb * openLit + sky;
                    // the fill too, as the light above
                    openSun = MapSun.w * openSun + ShadowParams.yzw * (1.0 - openSun);
                    const float3 relative = min(light / max(openSun, 0.05), 1.15);
                    const float3 snowLight =
                        WeatherSnowDisplay(float3(0.9, 0.92, 0.95) * relative * DayTint.rgb, Box.z);
                    Layer(add, keep, snowLight, cover);
                }
            }
        }
        // A cold haze while it snows: the air in front of far land, growing with the distance, so the strategic view
        // reads as a winter day and not as a painted floor.
        if (snow > 0.0) {
            const float3 cold = lerp(dot(SkyTint.rgb, float3(0.3, 0.59, 0.11)), SkyTint.rgb, 0.35) * float3(0.9, 0.96, 1.08);
            // only past the first 300 units, so a camera high over the battlefield keeps its contrast and the far edge hazes
            const float haze = (1.0 - exp(-max(distance - 300.0, 0.0) / 900.0)) * 0.15 * snow;
            Layer(add, keep, saturate(cold * 1.2 + 0.12), haze);
        }
    }
    // The rain's dimmer light over everything, sky included.
    Layer(add, keep, 0.0, SkyTint.w);
    // Lightning: a strike lights the land round it and, softly, the whole picture. What it lights shows its own colour,
    // so a dark night gives up the ground for a moment instead of turning grey.
#if !defined(WEATHER_RAIN_ALONE) && !defined(WEATHER_SNOW_ALONE)
    [branch] if (Sun.w > 0.0 || Strikes[0].w > 0.0) {
        [branch] if (sky || WetLook.y < 0.0) {
            Layer(add, keep, float3(0.8, 0.86, 1.0), Sun.w * 0.25);
        } else {
            const float3 seen = add + max(SceneColour.Load(int3(pixel, 0)).rgb, 0.0) * keep;
            const float3 own = min(seen / max(DayTint.rgb, 0.12), 1.0) + 0.02;
            spec += own * float3(0.78, 0.87, 1.0) * (1.5 * strike + 0.4 * Sun.w);
        }
    }
#endif

    const float opacity = 1.0 - keep;
    const float3 colour = opacity > 1.0e-4 ? add / opacity : 0.0;
    // The blended colour is kept to 0..1; what lies above (snow written for the HDR curve at a low exposure) goes to
    // the added light, so the two still sum to it.
    const float3 blended = saturate(colour);
    layers = float4(blended, opacity);
    light = spec + (colour - blended) * opacity;
}

// Both of the view's pixel `id` into SurfaceOut.
void SurfacePixel(uint2 id, const bool marked)
{
    float4 layers;
    float3 light;
    SurfaceLayers(id, marked, layers, light);
    const uint index = id.y * (uint)ViewRect.z + id.x;
    SurfaceOut[index * 2] = PackColor(layers);
    // The added light, in halves (0 to 2).
    SurfaceOut[index * 2 + 1] = PackColor(float4(saturate(light * 0.5), 1.0));
}

[numthreads(8, 8, 1)]
void SurfaceCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)ViewRect.z || id.y >= (uint)ViewRect.w) {
        return;
    }
    SurfacePixel(id.xy, false);
}

// SurfaceCS in the marked tiles, but for the pixels where the marks found nothing to draw; the other tiles keep what the
// buffer held, and SurfaceTilesVS leaves them out.
[numthreads(8, 8, 1)]
void SurfaceMarkedCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)ViewRect.z || id.y >= (uint)ViewRect.w) {
        return;
    }
    if (SurfaceMarks[(id.y >> 4) * SurfaceTiles().x + (id.x >> 4)] == 0u) {
        return;
    }
    [branch] if (SurfaceMarks[SlopePlace(id.xy)] == kNothingHere) {
        const uint index = id.y * (uint)ViewRect.z + id.x;
        SurfaceOut[index * 2] = 0u;
        SurfaceOut[index * 2 + 1] = PackColor(float4(0.0, 0.0, 0.0, 1.0));
        return;
    }
    SurfacePixel(id.xy, true);
}

// After the water: where a pixel's view ray meets the water's surface (Box.x) before the scene behind it, the rain's
// ripples and glitter on it, as added light only.
[numthreads(8, 8, 1)]
void WaterRainCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)ViewRect.z || id.y >= (uint)ViewRect.w) {
        return;
    }
    const int2 pixel = int2(ViewRect.xy) + int2(id.xy);
    const float depth = SceneDepth.Load(int3(pixel, 0));
    const bool sky = depth <= 0.0 || depth >= 1.0;
    const float3 target = ScenePosition(pixel, sky ? 0.5 : depth);
    const float3 dir = normalize(target - Eye.xyz);
    float3 light = 0.0;
    if (Box.x > -1.0e8 && dir.y < -1.0e-4 && Eye.y > Box.x) {
        const float tWater = (Box.x - Eye.y) / dir.y;
        // what lies under the water is ground (kGroundPushedBack); a hull's last half unit there shows no ripples
        if (sky || tWater < length(target - Eye.xyz) / kGroundPushedBack) {
            const float3 p = Eye.xyz + dir * tWater;
            const float distance = tWater;
            float roughness;
            const float3 n = RainyWaterNormal(p.xz, saturate((40.0 - distance) / 15.0), roughness);
            const float3 flat = WaterReflection(float3(0.0, 1.0, 0.0), -dir);
            // Only what the rain adds over the calm surface the water shader drew (its own reflection stays).
            light = max(WaterReflection(n, -dir) - flat, 0.0) * SunColor.w * saturate((900.0 - distance) / 400.0);
#ifndef WEATHER_RAIN_ALONE
            // Lightning over the water: its light on the waves, and the channel's own image where the mirrored ray
            // passes it, broken up by the rain's ripples.
            [branch] if (Strikes[0].w > 0.0) {
                const float3 mirrored = reflect(dir, n);
                const float level = max(dot(mirrored.xz, mirrored.xz), 1.0e-4);
                const float fresnel = 0.04 + 0.96 * pow(1.0 - saturate(dot(n, -dir)), 5.0);
                [unroll] for (int k = 0; k < 2; ++k) {
                    const float2 off = Strikes[k].xz - p.xz;
                    const float t = max(dot(off, mirrored.xz) / level, 0.0);
                    const float2 miss = off - mirrored.xz * t;
                    const float wide = 2.5 + 0.06 * t;
                    const float up = mirrored.y * t;
                    const float image = exp(-dot(miss, miss) / (wide * wide)) * saturate((130.0 - up) / 40.0);
                    light += float3(0.75, 0.84, 1.0) * Strikes[k].w * image * min(fresnel * 4.0, 1.0);
                }
                light += float3(0.05, 0.075, 0.1) * StrikeLight(p, n);
            }
#endif
        }
    }
    const uint index = id.y * (uint)ViewRect.z + id.x;
    // Its draw reads the second number alone, but leaving gaps in what is written takes the card longer (a TITAN RTX
    // 0.13 against 0.09 ms).
    SurfaceOut[index * 2] = 0u;
    SurfaceOut[index * 2 + 1] = PackColor(float4(saturate(light * 0.5), 1.0));
}

float4 SurfaceCompositeVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 SurfaceCompositePS(float4 position : SV_Position) : SV_Target
{
    const int2 local = clamp(int2(floor(position.xy) - ViewRect.xy), int2(0, 0), int2(ViewRect.zw) - 1);
    const uint at = (local.y * (uint)ViewRect.z + local.x) * 2;
    const float4 c = UnpackColor(SurfaceIn[at]);
    const float3 light = UnpackColor(SurfaceIn[at + 1]).rgb * 2.0;
    if (max(c.a, max(light.r, max(light.g, light.b))) <= 0.0) {
        discard;
    }
    return float4(c.rgb * c.a + light, c.a);
}

// SurfaceMarkedCS and SurfaceCompositePS in one, over the marked tiles: nothing goes through SurfaceOut. The numbers
// are rounded as they would have been there.
float4 SurfaceDrawnPS(float4 position : SV_Position) : SV_Target
{
    const uint2 local = uint2(clamp(int2(floor(position.xy) - ViewRect.xy), int2(0, 0), int2(ViewRect.zw) - 1));
    [branch] if (SurfaceMarks[SlopePlace(local)] == kNothingHere) {
        discard;
        return 0.0;
    }
    float4 layers;
    float3 light;
    SurfaceLayers(local, true, layers, light);
    const float4 c = UnpackColor(PackColor(layers));
    light = UnpackColor(PackColor(float4(light * 0.5, 1.0))).rgb * 2.0;
    if (max(c.a, max(light.r, max(light.g, light.b))) <= 0.0) {
        discard;
    }
    return float4(c.rgb * c.a + light, c.a);
}

// The rain on the water, additive: the reflected light alone.
float4 SurfaceSpecularPS(float4 position : SV_Position) : SV_Target
{
    const int2 local = clamp(int2(floor(position.xy) - ViewRect.xy), int2(0, 0), int2(ViewRect.zw) - 1);
    const float3 light = UnpackColor(SurfaceIn[(local.y * (uint)ViewRect.z + local.x) * 2 + 1]).rgb * 2.0;
    if (max(light.r, max(light.g, light.b)) <= 0.0) {
        discard;
    }
    return float4(light, 1.0);
}

// Six vertices for each tile of the view, off the screen for the tiles without a mark.
float4 SurfaceTilesVS(uint vertexId : SV_VertexID) : SV_Position
{
    static const uint2 kCorners[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(0, 1), uint2(1, 0), uint2(1, 1)};
    const uint across = SurfaceTiles().x;
    const uint place = vertexId / 6u;
    float4 position = float4(2.0, 2.0, 2.0, 1.0);
    if (SurfaceMarks[place] != 0u) {
        const uint2 corner = uint2(place % across, place / across) + kCorners[vertexId % 6u];
        const float2 at = min(float2(corner * 16u), ViewRect.zw) / ViewRect.zw;
        position = float4(at * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    }
    return position;
}
)hlsl";
} // namespace moho
