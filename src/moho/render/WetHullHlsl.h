// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: how water looks on the hull of a unit, as HLSL text for the rain on units
// (WeatherShader.h) and for units that come out of the water (UnitWetShader.h). The including source declares kPi and,
// in its constants, Sun, SunColor, SkyTint and DayTint as WeatherShader.h describes them.
#define SCFA_WET_HULL_HLSL                                                                                             \
  R"hlsl(
float3 Hash3(uint n)
{
    uint3 v = uint3(n * 1664525u + 1013904223u, n * 22695477u + 1u, n * 1103515245u + 12345u);
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    v ^= v >> 16;
    return float3(v & 0xFFFFFFu) / 16777216.0;
}

float Noise2(float2 p)
{
    const float2 base = floor(p);
    const float2 f = p - base;
    const float2 w = f * f * (3.0 - 2.0 * f);
    const int2 c = int2(base);
    const float a = Hash3((uint)(c.x * 73856093) ^ (uint)(c.y * 19349663)).x;
    const float b = Hash3((uint)((c.x + 1) * 73856093) ^ (uint)(c.y * 19349663)).x;
    const float d = Hash3((uint)(c.x * 73856093) ^ (uint)((c.y + 1) * 19349663)).x;
    const float e = Hash3((uint)((c.x + 1) * 73856093) ^ (uint)((c.y + 1) * 19349663)).x;
    return lerp(lerp(a, b, w.x), lerp(d, e, w.x), w.y);
}

// The brightness of the overcast sky that wet surfaces mirror: the map's sky at its hour of the day.
float OvercastSky()
{
    return dot(SkyTint.rgb * DayTint.rgb, float3(0.3, 0.59, 0.11));
}

// A water film on a hull (GGX, a water F0 of 0.02): the sky by Fresnel and the sun's highlight, broken by fine bumps
// so it glistens instead of lying as one sheet. The bumps fade out where they would be smaller than a pixel.
float3 WetHullLight(float3 p, float3 n, float3 view, float distance, float wet, float raining)
{
    const float roughness = lerp(0.6, 0.3, wet);
    const float bumpReach = saturate((120.0 - distance) / 60.0);
    const float2 bump = float2(Noise2(p.xz / 0.35) - 0.5, Noise2(p.xz / 0.35 + 13.0) - 0.5) * 0.4 * bumpReach;
    const float3 nm = normalize(float3(n.x + bump.x, n.y, n.z + bump.y));
    const float a2 = roughness * roughness * roughness * roughness;
    const float3 h = normalize(Sun.xyz + view);
    const float nl = saturate(dot(nm, Sun.xyz));
    const float nv = max(dot(nm, view), 1.0e-3);
    const float nh = saturate(dot(nm, h));
    const float vh = saturate(dot(view, h));
    const float d = a2 / (kPi * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0));
    const float k = roughness * roughness * 0.5;
    const float g = (nl / (nl * (1.0 - k) + k)) * (nv / (nv * (1.0 - k) + k));
    const float f = 0.02 + 0.98 * pow(1.0 - vh, 5.0);
    // clouds hide most of the sun while it rains, and no hull, stone or cliff flashes white
    const float3 sun = SunColor.rgb * 2.5 * (1.0 - 0.7 * saturate(raining * 1.4));
    const float3 sunSpec = sun * min(d * g * f / max(4.0 * nv, 1.0e-3), 0.3);
    // The mirror of the sky is capped and fades past 150 units. Under rain that sky is overcast grey.
    const float far = saturate((260.0 - distance) / 110.0);
    const float envF = min((0.02 + 0.98 * pow(1.0 - nv, 5.0)) * (1.0 - roughness), 0.2);
    const float3 overcast = OvercastSky() * 0.7;
    return (sunSpec * far + overcast * envF * lerp(0.1, 1.0, far)) * wet;
}

// How much of a thin stream of water runs over the point `p` of an upright face with the normal `n`, 0..1. Columns
// across the face, each of them with its drops: every drop runs down at its own pace and leaves a trail that thins out
// above it. `pick`, 0..1, is the column's own number, for a face that has streams in some of them only.
float HullStream(float3 p, float3 n, float time, out float pick)
{
    const float2 level = float2(-n.z, n.x);
    const float along = dot(p.xz, level / max(length(level), 1.0e-3)) / 0.12;
    const float column = floor(along);
    const float3 r = Hash3((uint)(int)column * 2654435761u);
    const float wobble = (Noise2(float2(column * 7.3, p.y / 0.35)) - 0.5) * 0.5;
    const float thin = saturate(1.0 - abs(frac(along) - 0.5 - wobble) / 0.25);
    const float run = frac(p.y / (1.2 + r.y) + time * (0.5 + r.z * 0.7) + r.x * 7.0);
    pick = r.x;
    return thin * pow(1.0 - run, 3.0);
}
)hlsl"
