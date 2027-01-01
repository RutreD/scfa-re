// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/render/GroundPatchShader.h"
#include "moho/render/SceneSlopeHlsl.h"
#include "moho/render/WetHullHlsl.h"

// HLSL for UnitWet: units that come out of the water.
//  - `WetKeepCS` copies the depth and the colour of the frame into a buffer, in the rectangles that hold such units: no
//    draw can read the colour target it is bound with, and not every one the depth.
//  - `WetVS`/`WetPS` draw the far sides of each unit's box once, where the scene lies in front of them, and wet what
//    the depth shows inside the box: darker, deeper in colour, with the gloss and the streams that rain has on hulls
//    (WetHullHlsl.h), from the water's surface up to the line that it reached (unitwet::Wetness).
//  - `DropVS`/`DropPS` draw the water that falls from them, after the water's surface. A drop is worked out from its
//    number and the time alone; the unit's own depth hides those that start inside it.
//  - `DampVS`/`DampPS`, a source of their own, darken the ground that the drops wet.

namespace moho
{
#define SCFA_UNIT_WET_CONSTANTS_HLSL                                                                                   \
  R"hlsl(
cbuffer UnitWetConstants : register(b0)
{
    row_major float4x4 ViewProjection;        // world to clip
    row_major float4x4 InverseViewProjection; // without the camera's position: world - eye = p.xyz / p.w
    float4 ViewRect; // origin and size of the view, in target pixels
    float4 Eye;      // camera position, then pixels per world unit at distance 1
    float4 Field;    // the heightfield copy's samples across and down, world units between them, the first instance
    float4 Sun;      // towards the sun, then the game's time in seconds
    float4 SunColor; // the sun's light, then how strong the gloss is
    float4 SkyTint;  // the sky's colour, then how much darker a wet hull is
    float4 DayTint;  // the hour's light against the map's own, then how much deeper a wet hull's colour is
    float4 Drying;   // seconds a hull takes to dry, how much longer its hollows do, how high lying snow stands, unused
    float4 Drops;    // drops (DampVS: cells along a side) in an instance, seconds they thin out in, seconds they fall
                     // for, the units a drop's speed grows by in a second
    float4 Area;     // WetKeepCS: the first and the last but one pixel of the view to copy
};
)hlsl"

  inline constexpr char kUnitWetShaderSource[] = SCFA_UNIT_WET_CONSTANTS_HLSL R"hlsl(
struct WetUnit
{
    float3 centre;   // of its box
    float water;     // the water's surface there
    float3 right;    // the box's axes, each with half its length along it
    float halfRight;
    float3 up;
    float halfUp;
    float3 ahead;
    float halfAhead;
    float3 origin;   // what its heights count from, along `up`
    float reach;     // how high the water reached
    float3 velocity; // world units per second
    float level;     // how high it stands now
    float topAge;    // seconds since `reach` came out of the water, then since `level` did
    float lowAge;
    float strength;  // how much of the look shows, 0..1
    float whole;     // 1 when the water was over all of it
    float pour;      // how much water it sheds, 0..1
    float drops;     // how many drops it has at the start
    float seed;      // 0..1
    float unused;
};

StructuredBuffer<WetUnit> Units : register(t0);
// For each pixel of the view the depth's bits, then the colour (PackLight).
StructuredBuffer<uint2> Kept : register(t2);
RWStructuredBuffer<uint2> KeptOut : register(u0);
static const float kPi = 3.14159265;

#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);
Texture2D<float4> SceneColour : register(t5); // the frame so far

// A colour's three parts against the power of two over the largest, and that power.
uint PackLight(float3 c)
{
    c = max(c, 0.0);
    const float power = clamp(ceil(log2(max(max(c.r, max(c.g, c.b)), 1.0e-5))), -15.0, 15.0);
    const uint3 v = (uint3)round(saturate(c * exp2(-power)) * 255.0);
    return v.r | (v.g << 8) | (v.b << 16) | ((uint)(power + 15.0) << 24);
}

float3 UnpackLight(uint v)
{
    return float3(v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF) * (exp2((float)(v >> 24) - 15.0) / 255.0);
}

[numthreads(8, 8, 1)]
void WetKeepCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 at = (uint2)Area.xy + id.xy;
    if (any(at >= (uint2)Area.zw)) {
        return;
    }
    const int3 pixel = int3(int2(ViewRect.xy) + int2(at), 0);
    const uint light = PackLight(SceneColour.Load(pixel).rgb);
    KeptOut[at.y * (uint)ViewRect.z + at.x] = uint2(asuint(SceneDepth.Load(pixel)), light);
}

// `pixel` of the target lies in the view.
uint2 KeptAt(int2 pixel)
{
    const uint2 at = (uint2)(pixel - int2(ViewRect.xy));
    return Kept[at.y * (uint)ViewRect.z + at.x];
}

float SceneDepthAt(int2 pixel)
{
    return asfloat(KeptAt(pixel).x);
}
)hlsl" SCFA_WET_HULL_HLSL SCFA_SCENE_SLOPE_HLSL R"hlsl(
struct WetVertex
{
    float4 position : SV_Position;
    nointerpolation uint unit : TEXCOORD0;
};

// The sides of a unit's box that look away from the eye: they cover the box once from anywhere, also from inside.
WetVertex WetVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    static const float2 kCorner[6] = {
        float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1)};
    const WetUnit unit = Units[(uint)Field.w + instance];
    const uint side = vertex / 12;
    const float way = (vertex / 6) % 2 == 0 ? 1.0 : -1.0;
    const float2 corner = kCorner[vertex % 6];
    const float3 outwards = (side == 0 ? unit.right : side == 1 ? unit.up : unit.ahead) * way;
    const float deep = side == 0 ? unit.halfRight : side == 1 ? unit.halfUp : unit.halfAhead;
    const float3 place =
        side == 0 ? float3(way, corner) : side == 1 ? float3(corner.y, way, corner.x) : float3(corner, way);
    WetVertex result;
    result.unit = (uint)Field.w + instance;
    result.position = float4(0.0, 0.0, -2.0, 1.0);
    if (dot(Eye.xyz - unit.centre, outwards) <= deep) {
        const float3 world = unit.centre + unit.right * (place.x * unit.halfRight) + unit.up * (place.y * unit.halfUp) +
            unit.ahead * (place.z * unit.halfAhead);
        result.position = mul(float4(world, 1.0), ViewProjection);
    }
    return result;
}

// What is left of a unit's water, 1 when it has just come out.
float Drip(float age)
{
    return exp(-age / Drops.y) * saturate((Drops.z - age) / 3.0);
}

float4 WetPS(WetVertex input) : SV_Target
{
    const int2 low = int2(ViewRect.xy);
    const int2 last = int2(ViewRect.xy + ViewRect.zw) - 1;
    const int2 pixel = clamp(int2(input.position.xy), low, last);
    const uint2 kept = KeptAt(pixel);
    const float depth = asfloat(kept.x);
    const WetUnit unit = Units[input.unit];
    const float3 p = ScenePosition(pixel, depth);
    const float3 from = p - unit.centre;
    const float3 half3 = float3(unit.halfRight, unit.halfUp, unit.halfAhead);
    const float3 room = half3 - abs(float3(dot(from, unit.right), dot(from, unit.up), dot(from, unit.ahead)));
    const float over = p.y - FieldHeightAt(p.xz, Field) - Drying.z;
    // the sky, what isn't the unit, the ground it stands on and all under the water
    [branch] if (depth <= 0.0 || depth >= 1.0 || any(room <= 0.0) || over <= 0.04 || p.y <= unit.water + 0.01) {
        discard;
        return 0.0;
    }
    const float3 away = p - unit.origin;
    const float3 local = float3(dot(away, unit.right), dot(away, unit.up), dot(away, unit.ahead));
    const float tall = min(2.0 * unit.halfUp, 1.4);
    // The line the water left is no ruler's: it stands higher here and there, and its edge is soft.
    const float uneven = ((Noise2(local.xz * 1.9 + unit.seed * 37.0) - 0.5) * 0.22 +
                          (Noise2(local.xz * 6.3 + local.y * 1.7 + 19.0) - 0.5) * 0.09) * tall;
    const float height = local.y + uneven;
    const float soft = 0.05 * tall + 0.02;
    const float reached = max(smoothstep(0.0, 1.0, (unit.reach + soft - height) / (2.0 * soft)), unit.whole);
    const float up = saturate((height - unit.level) / max(unit.reach - unit.level, 0.02));
    const float age = lerp(unit.lowAge, unit.topAge, up);
    // hollows hold the water longer than what stands out, and what is high up dries first
    const float high = saturate(0.5 + 0.5 * dot(from, unit.up) / unit.halfUp);
    const float hold = lerp(0.6, Drying.y, Noise2(local.xz * 3.1 + local.y * 2.3 + 11.0 + unit.seed * 53.0)) *
        lerp(1.0, 0.62, high);
    const float left = smoothstep(0.0, 1.0, 1.0 - age / (Drying.x * hold));
    // softly out at the box's own sides, which a barrel may reach through, and at the ground
    const float3 inside = saturate(room / (0.04 * half3 + 0.04));
    const float wet = left * reached * unit.strength * inside.x * inside.y * inside.z * saturate((over - 0.04) / 0.14);
    [branch] if (wet <= 0.003) {
        discard;
        return 0.0;
    }
    const float3 toEye = Eye.xyz - p;
    const float distance = length(toEye);
    const float3 view = toEye / max(distance, 1.0e-3);
    float3 n = DepthNormal(pixel, depth, p, low, last);
    n = dot(n, view) < 0.0 ? -n : n;

    // Wet paint is a little darker, and the stronger parts of its colour keep more of their light than the weaker ones.
    const float3 colour = UnpackLight(kept.y);
    const float strongest = max(colour.r, max(colour.g, colour.b));
    const float3 share = pow(saturate(colour / max(strongest, 1.0e-3)) + 1.0e-3, DayTint.w * wet);
    const float least = min(share.r, min(share.g, share.b));
    const float dark = 1.0 - SkyTint.w * wet;
    float3 add = colour * (share - least) * dark;
    float keep = dark * least;
    const float fresh = exp(-age / Drops.y);
    float3 light = WetHullLight(local, n, view, distance, wet, 0.0) * (SunColor.w * (1.0 + 0.4 * fresh));
    // A film of water mirrors the sky on every face that looks up or away, also where the paint under it is dark.
    const float3 mirrored = reflect(-view, n);
    const float glance = 0.05 + 0.6 * pow(1.0 - saturate(dot(n, view)), 4.0);
    light += SkyTint.rgb * DayTint.rgb *
        (0.16 * SunColor.w * glance * smoothstep(-0.35, 0.6, mirrored.y) * wet * (0.6 + 0.4 * fresh));

    // The water runs off: at first as thin uneven sheets, soon as single streams, fewer and fewer of them.
    const float side = saturate((0.8 - n.y) / 0.3) * saturate((0.075 - distance / Eye.w) / 0.045) * wet;
    [branch] if (side > 0.01 && age < Drops.z) {
        const float3 facing = float3(dot(n, unit.right), dot(n, unit.up), dot(n, unit.ahead));
        float pick;
        const float run = HullStream(local, facing, Sun.w * 1.3, pick);
        const float ran = 1.0 - age / Drops.z;
        const float stream = run * saturate((pick - 1.0 + 0.95 * ran * ran) / 0.12);
        const float2 level = float2(-facing.z, facing.x);
        const float along = dot(local.xz, level / max(length(level), 1.0e-3));
        const float sheet = Noise2(float2(along * 3.1, local.y * 1.2 + Sun.w * 2.3)) *
            Noise2(float2(along * 8.7 + 31.0, local.y * 0.8 + Sun.w * 3.1));
        const float water = saturate(stream + 0.8 * fresh * saturate((sheet - 0.2) / 0.3)) * side;
        // a stream is a lens: its one side is dark, the other carries the sky
        add *= 1.0 - 0.3 * water;
        keep *= 1.0 - 0.3 * water;
        light += (OvercastSky() * 0.5 + SunColor.rgb * (0.22 * saturate(dot(n, Sun.xyz)))) * (water * water);
    }
    return float4(add + light, 1.0 - keep);
}

struct DropVertex
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation float2 kind : TEXCOORD1; // 1 a ring on what the drop fell on; 1 a string of drops
    nointerpolation float4 colour : COLOR0;
};

static const float kExposure = 0.03; // seconds of its fall that a drop shows as a streak
static const float kRing = 0.16;     // seconds that the ring of a drop lasts

DropVertex DropVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    static const float2 kCorner[6] = {
        float2(0, 0), float2(1, 0), float2(0, 1), float2(0, 1), float2(1, 0), float2(1, 1)};
    DropVertex result;
    result.position = float4(0.0, 0.0, -2.0, 1.0);
    result.uv = 0.0;
    result.kind = 0.0;
    result.colour = 0.0;
    const uint each = (uint)Drops.x;
    const uint number = instance % each;
    const WetUnit unit = Units[(uint)Field.w + instance / each];
    if ((float)number >= unit.drops) {
        return result;
    }
    // Drop after drop has this number, each from a place of its own; none begins before the last one is down.
    const uint mine = asuint(unit.seed) + number * 7919u;
    const float3 r = Hash3(mine);
    const float tall = 2.0 * unit.halfUp;
    const float turn = (1.0 + 0.5 * r.x) * max(1.1, sqrt(2.0 * tall / Drops.w) + 0.3);
    const float phase = Sun.w / turn + r.y;
    const float cycle = floor(phase);
    const float age = (phase - cycle) * turn;
    // the first numbers go on the longest
    const float flow = Drip(max(unit.lowAge - age, 0.0)) * unit.pour;
    const float shown = saturate((flow - ((float)number + 0.5) / unit.drops) / 0.05);
    if (shown <= 0.0) {
        return result;
    }
    const float3 q = Hash3(mine * 31u + (uint)cycle * 104729u);
    const float3 s = Hash3(mine * 17u + (uint)cycle * 15485863u);
    // most start under the unit's sides, in its lower half
    float2 spread = q.xy * 2.0 - 1.0;
    spread *= lerp(0.3, 0.86, sqrt(q.z)) / max(max(abs(spread.x), abs(spread.y)), 0.05);
    const float high = lerp(0.1, 0.55, s.x * s.x) * tall - unit.halfUp;
    float3 start = unit.centre + unit.right * (spread.x * unit.halfRight) + unit.up * high +
        unit.ahead * (spread.y * unit.halfAhead);
    if (start.y < unit.water + 0.03 || dot(start - unit.origin, unit.up) > unit.reach) {
        return result;
    }
    // It left the unit `age` ago where that was then, and keeps a part of its speed.
    start.xz -= unit.velocity.xz * (0.4 * age);
    const float land = max(FieldHeightAt(start.xz, Field) + Drying.z, unit.water);
    const float fall = sqrt(2.0 * max(start.y - land, 0.0) / Drops.w);
    const float done = (age - fall) / kRing;
    if (fall < 0.05 || done >= 1.0) {
        return result;
    }
    const float2 corner = kCorner[vertex % 6];
    const float2 halfView = ViewRect.zw * 0.5;
    const float distance = length(Eye.xyz - start);
    const float pixel = distance / Eye.w; // world units
    const float size = lerp(0.018, 0.036, s.y);
    const float thin = size / pixel;
    float alpha = 0.8 * shown * saturate((thin - 0.2) / 0.25);
    if (done > 0.0) {
        // a short ring where it fell, fainter on the ground than on the water
        const float wide = lerp(0.02, 0.085, done);
        if (wide < 1.5 * pixel) {
            return result;
        }
        float3 world = float3(start.x, land + 0.015, start.z);
        world.xz += (corner * 2.0 - 1.0) * wide;
        world += (Eye.xyz - world) * (0.02 / max(distance, 1.0));
        result.position = mul(float4(world, 1.0), ViewProjection);
        result.kind = float2(1.0, 0.0);
        alpha *= (1.0 - done) * (land > unit.water ? 0.4 : 0.8);
    } else {
        const float3 head = float3(start.x, start.y - 0.5 * Drops.w * age * age, start.z);
        // at first it pours in strings, later single drops fall
        const bool strung = s.z > 0.75 - 0.5 * flow;
        const float time = min(strung ? 3.5 * kExposure : kExposure, age);
        const float3 tail = head + float3(-0.6 * unit.velocity.x, Drops.w * age, -0.6 * unit.velocity.z) * time;
        const float4 a = mul(float4(head, 1.0), ViewProjection);
        const float4 b = mul(float4(tail, 1.0), ViewProjection);
        if (a.w <= 0.05 || b.w <= 0.05) {
            return result;
        }
        const float2 from = a.xy / a.w * halfView;
        const float2 to = b.xy / b.w * halfView;
        const float2 way = to - from;
        const float2 along = dot(way, way) > 1.0e-4 ? normalize(way) : float2(0.0, 1.0);
        const float width = max(thin, 1.1) * (strung ? 0.8 : 1.0);
        const float2 place = lerp(from - along * width * 0.5, to + along * width * 0.5, corner.y) +
            float2(-along.y, along.x) * ((corner.x - 0.5) * width);
        const float w = lerp(a.w, b.w, corner.y);
        result.position = float4(place / halfView * w, lerp(a.z, b.z, corner.y), w);
        result.kind = float2(0.0, strung ? 1.0 : 0.0);
        alpha *= min(thin, 1.0) * saturate(age / 0.06);
    }
    // A drop shows the sky behind and over it, and more light when it hangs before the sun.
    const float3 view = (Eye.xyz - start) / max(distance, 1.0e-3);
    const float sky = clamp(OvercastSky(), 0.1, 0.62);
    const float before = pow(saturate(-dot(view, Sun.xyz)), 6.0);
    result.colour = float4(sky * float3(0.95, 0.99, 1.05) + SunColor.rgb * (0.08 + 0.3 * before), alpha);
    result.uv = corner;
    return result;
}

float4 DropPS(DropVertex input) : SV_Target
{
    float shape;
    if (input.kind.x > 0.5) {
        shape = saturate(1.0 - abs(length(input.uv * 2.0 - 1.0) - 0.78) / 0.2);
    } else {
        shape = (1.0 - abs(input.uv.x * 2.0 - 1.0)) * saturate(min(input.uv.y, 1.0 - input.uv.y) * 4.0);
        shape *= input.kind.y > 0.5 ? 0.6 + 0.4 * cos(input.uv.y * 25.0) : 1.0;
    }
    const float alpha = input.colour.a * shape;
    if (alpha <= 0.002) {
        discard;
    }
    return float4(input.colour.rgb, alpha);
}
)hlsl";

  inline constexpr char kUnitWetGroundShaderSource[] = SCFA_UNIT_WET_CONSTANTS_HLSL R"hlsl(
struct Spot
{
    float2 at;     // its middle
    float radius;
    float damp;    // how dark it is now, 0..1
    float water;   // the water's surface there
    float seed;    // 0..1
    float2 unused;
};

StructuredBuffer<Spot> Spots : register(t0);

struct DampVertex
{
    float4 position : SV_Position;
    float3 local : TEXCOORD0;                // from the middle in radii, then the height over the water
    nointerpolation float3 spot : TEXCOORD1; // radius, damp, seed
};

DampVertex DampVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    const Spot spot = Spots[(uint)Field.w + instance];
    DampVertex result;
    result.position = float4(0.0, 0.0, -2.0, 1.0);
    result.local = 0.0;
    result.spot = float3(spot.radius, spot.damp, spot.seed);
    float2 xz;
    float3 world;
    if (GroundGrid(vertex, (uint)Drops.x, spot.at, spot.radius, Drying.z, Eye.xyz, Field, xz, world)) {
        result.position = mul(float4(world, 1.0), ViewProjection);
        result.local = float3((xz - spot.at) / spot.radius, world.y - spot.water);
    }
    return result;
}

// Multiplies the lit ground: wet sand is darker and a little warmer. It dries in patches.
float4 DampPS(DampVertex input) : SV_Target
{
    const float2 world = input.local.xy * input.spot.x;
    const float ragged = Cloud(world * 1.7, input.spot.z * 53.0) - 0.5;
    const float middle = smoothstep(0.95, 0.25, length(input.local.xy) + ragged * 0.7);
    const float drops = smoothstep(0.35, 0.6, Cloud(world * 5.0 + 20.0, input.spot.z * 31.0));
    const float damp = input.spot.y * middle * lerp(drops, 1.0, input.spot.y) * saturate(input.local.z / 0.1);
    clip(damp - 0.004);
    return float4(lerp(1.0, float3(0.80, 0.785, 0.76), damp), 1.0);
}
)hlsl";
} // namespace moho
