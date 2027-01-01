// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL: where snow lies whole on level ground and where a slow drift thins it, for the snow itself (WeatherSnow.h) and
// for the check that finds ground hidden under it (ShadingRateShader.h). After SCFA_EXACT_NOISE_HLSL. A macro, to stand
// between the raw strings of a shader.
#define SCFA_WEATHER_SNOW_DRIFT_HLSL                                                                                   \
  R"hlsl(
// Gradient noise, about -1..1: a random slope at each lattice point, so it has no square cells to show. The slopes (x of
// the four corners, then y) lie all round a square on its tip: as good as a circle here, without a sine.
void WeatherGradients(float2 cell, out float4 gx, out float4 gy)
{
    float4 a = 4.0 * ExactCorners(cell) - 2.0;
    gx = 1.0 - abs(a);
    gy = max(1.0 - abs(a - 1.0), -2.0 - a);
}

float WeatherGradientNoise(float2 p)
{
    float2 cell = floor(p);
    float2 f = p - cell;
    float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float4 gx, gy;
    WeatherGradients(cell, gx, gy);
    float4 g = gx * (f.x - float4(0, 1, 0, 1)) + gy * (f.y - float4(0, 0, 1, 1));
    return lerp(lerp(g.x, g.y, u.x), lerp(g.z, g.w, u.x), u.y) * 1.715;
}

// Gradient noise, each octave turned against the map's grid, so melting leaves round patches and not cells.
float WeatherSnowDrift(float2 xz)
{
    float2 a = float2(dot(xz, float2(0.8, 0.6)), dot(xz, float2(-0.6, 0.8)));
    float2 b = float2(dot(xz, float2(0.28, -0.96)), dot(xz, float2(0.96, 0.28)));
    return saturate(0.5 + 0.42 * WeatherGradientNoise(a / 26.0) + 0.22 * WeatherGradientNoise(b / 7.3 + 17.0));
}

// How far from the water the ground stays bare, and how far above it at most, world units.
static const float WeatherSnowShoreWidth = 3.5;
static const float WeatherSnowShoreBand = 1.2;

// How whole the snow is on level ground: 1 and more where it hides all, 0 and less where the ground is bare. `over` is
// the height over the water, `strip` how far over it the ground stays bare, `melt` what is missing of the full amount.
float WeatherSnowPatch(float over, float strip, float sunlit, float melt, float drift)
{
    float shore = saturate(1.0 - (over - 0.05) / strip);
    return (drift * 0.85 + 0.3 - melt * 1.15 - sunlit * 0.12 * melt - shore * 1.3) / 0.2;
}
)hlsl"
