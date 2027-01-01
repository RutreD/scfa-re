// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Snow on the ground for `ren_Weather` (Weather.h), appended to FAF's terrain.fx on every renderer: `TWeatherSnow`
// draws on the terrain mesh after the ground and its decals, so it covers the whole map at every zoom. The snow is lit
// like the ground (the map's sun, ambience, shadow fill and shadow map, the ground's own normal map), with a cold sky
// in the shade and a soft top so sunlit snow keeps its relief. It lies where the ground faces up; as the amount falls
// it melts off slopes and sunlit ground first and stays longest in hollows and shade, along a line a slow drift moves.
#include <string_view>

#include "moho/render/ExactNoise.h"
#include "moho/render/WeatherSnowDrift.h"
#include "moho/render/WeatherSnowTone.h"

namespace moho
{
  /**
   * What `kWeatherSnowSource` takes from terrain.fx. A backend compiles the whole effect as one program, so a name the
   * file no longer has would break every ground shader, not only the snow: the pass is appended only when all are
   * there.
   */
  inline constexpr std::string_view kWeatherSnowNeeds[] = {
    "struct VS_OUTPUT",
    "mPos",
    "mTexWT",
    "mTexSS",
    "mShadow",
    "VS_OUTPUT TerrainVS(",
    "float4 SampleScreen(",
    "float ComputeShadow(",
    "NormalSampler",
    "ShadowsEnabled",
    "WaterElevation",
    "SunDirection",
    "SunColor",
    "SunAmbience",
    "LightingMultiplier",
    "ShadowFillColor",
    "CameraPosition",
  };

  /**
   * The effect's text has every name the snow pass uses.
   */
  [[nodiscard]] inline bool WeatherSnowFits(
    const std::string_view effect
  )
  {
    for (const std::string_view need : kWeatherSnowNeeds) {
      if (effect.find(need) == std::string_view::npos) {
        return false;
      }
    }
    return true;
  }

  inline constexpr char kWeatherSnowSource[] = SCFA_WEATHER_SNOW_DISPLAY_HLSL R"FX(
// Wetness, snow, lightning flash and how much the rain dims the light, 0..1 each.
float4 WeatherGround;
// The debug view (0 off, 1 the ground's normal as colour, 2 green where it is used, red where the facet is), the wind's
// direction over the ground (x, z), and when the HDR pass's curve follows its number x 1000 plus the exposure x 100 plus
// the roll-off's knee (else 0).
float4 WeatherSnowParams;
// The hour's light against the map's own, a colour: the snow is a display colour and takes the day from it.
float4 WeatherSnowTint = float4(1, 1, 1, 0);

)FX" SCFA_EXACT_NOISE_HLSL SCFA_WEATHER_SNOW_DRIFT_HLSL R"FX(
// A random number of a lattice point (whole numbers), 0..1.
float WeatherHash(float2 c)
{
    return ExactCorners(c).x;
}

// Smooth lattice noise, 0..1: each corner its own hash, blended with a smooth step.
float WeatherNoise(float2 p)
{
    float2 cell = floor(p);
    float2 f = p - cell;
    float2 w = f * f * (3.0 - 2.0 * f);
    float4 h = ExactCorners(cell);
    return lerp(lerp(h.x, h.y, w.x), lerp(h.z, h.w, w.x), w.y);
}

// WeatherGradientNoise with its slope (d/dp) worked out alongside, so the snow's normal needs one evaluation and not
// three.
float WeatherGradientNoiseD(float2 p, out float2 slope)
{
    float2 cell = floor(p);
    float2 f = p - cell;
    float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float4 gx, gy;
    WeatherGradients(cell, gx, gy);
    float4 g = gx * (f.x - float4(0, 1, 0, 1)) + gy * (f.y - float4(0, 0, 1, 1));
    float4 weight = float4((1.0 - u.x) * (1.0 - u.y), u.x * (1.0 - u.y), (1.0 - u.x) * u.y, u.x * u.y);
    float k = g.x - g.y - g.z + g.w;
    slope = (float2(dot(gx, weight), dot(gy, weight)) + du * float2(g.y - g.x + k * u.y, g.z - g.x + k * u.x)) * 1.715;
    return dot(g, weight) * 1.715;
}

// How much of a pattern repeating every `period` world units shows in the slope when a pixel covers `grainScale` units:
// all of it while the pixel is under a quarter of the period, none past half, so a pattern finer than the pixels does
// not shimmer in the light.
float WeatherSlopeFade(float period, float grainScale)
{
    return saturate((period * 0.5 - grainScale) / (period * 0.25));
}

// The ridges' slope along the wind and across it, from the ridge noise (`noise`) and the slopes of it and of the finer
// ridges' noise.
float2 WeatherSnowRidgeSlope(float noise, float2 dn, float2 fineSlope, float grainScale)
{
    // A rounded crest: with abs() the slope flips along a line, a hard edge between light and shade across the snow.
    float crest = sqrt(noise * noise + 0.04);
    float ridge = 1.2 - crest;
    // Each axis of the stretched ridge noise has its own period, so each fades on its own.
    float2 ridgeQ = -(noise / crest) * dn * float2(0.12 * WeatherSlopeFade(1.0 / 0.12, grainScale),
                                                   0.55 * WeatherSlopeFade(1.0 / 0.55, grainScale));
    float2 fineR = fineSlope * float2(0.35 * WeatherSlopeFade(1.0 / 0.35, grainScale),
                                      1.4 * WeatherSlopeFade(1.0 / 1.4, grainScale));
    float2 fineQ = fineR.x * float2(0.96, 0.28) + fineR.y * float2(-0.28, 0.96);
    return 2.0 * ridge * 0.16 * ridgeQ + 0.035 * fineQ;
}

// The packed lumps (0..1) and their slope in their own turned axes, from the values and slopes (x; y, z) of the large
// and the small lumps' noise.
float2 WeatherSnowLumpSlope(float3 large, float3 small, float grainScale, out float lumps)
{
    float raw = 0.5 + 0.55 * (large.x * 0.65 + small.x * 0.35);
    lumps = saturate(raw);
    float inside = (raw > 0.0 && raw < 1.0) ? 1.0 : 0.0;
    return 0.55 * (large.yz * 1.3 * 0.65 * WeatherSlopeFade(1.0 / 1.3, grainScale) +
                   small.yz * 3.1 * 0.35 * WeatherSlopeFade(1.0 / 3.1, grainScale)) * inside * 0.03;
}

// How strong the faint grain's two noises are: gone well before they are finer than the pixels.
float2 WeatherSnowGrain(float grainScale)
{
    return float2(saturate((0.05 - grainScale) / 0.03) * 0.004, saturate((0.015 - grainScale) / 0.01) * 0.0012);
}

// The snow's surface over the ground at xz (world units over it): a slow swell, near the camera (`near` 0..1) ridges the
// wind drew out along its direction with finer ones turned a little against them, soft lumps of packed snow (`lumps` 1
// on a top, 0 in a hollow, 0.5 away from the camera) and a faint grain that fades before it is smaller than a pixel
// (`grainScale`: world units a pixel). `slope` is its slope along x and z, worked out with the height.
float WeatherSnowSurfaceD(float2 xz, float near, float grainScale, out float lumps, out float2 slope)
{
    float2 wind = WeatherSnowParams.yz;
    float2 across = float2(-wind.y, wind.x);
    float2 q = float2(dot(xz, wind), dot(xz, across));
    float2 dn;
    float ridgeNoise = WeatherGradientNoiseD(q * float2(0.12, 0.55), dn);
    float ridge = 1.2 - sqrt(ridgeNoise * ridgeNoise + 0.04);
    float2 r = float2(dot(q, float2(0.96, 0.28)), dot(q, float2(-0.28, 0.96)));
    float2 dnFine;
    float ridgeFine = WeatherGradientNoiseD(r * float2(0.35, 1.4) + 7.0, dnFine);
    float2 heightQ = WeatherSnowRidgeSlope(ridgeNoise, dn, dnFine, grainScale) * near;
    float2 swellSlope;
    float swell = WeatherGradientNoiseD(xz * 0.03 + 3.0, swellSlope);
    swellSlope *= 0.03;
    float swell2 = WeatherGradientNoiseD(xz * 0.071 + 11.0, dn);
    swell += 0.5 * swell2;
    swellSlope += 0.5 * 0.071 * dn;
    float height = swell * 0.7 + (ridge * ridge * 0.16 + ridgeFine * 0.035) * near;
    slope = swellSlope * 0.7 + heightQ.x * wind + heightQ.y * across;

    lumps = 0.5;
    if (near > 0.0) {
        float2 q2 = float2(dot(xz, float2(0.6, 0.8)), dot(xz, float2(-0.8, 0.6)));
        float2 d1;
        float2 d2;
        float large = WeatherGradientNoiseD(q2 * 1.3, d1);
        float small = WeatherGradientNoiseD(q2 * 3.1 + 11.0, d2);
        float2 lumpsQ = WeatherSnowLumpSlope(float3(large, d1), float3(small, d2), grainScale, lumps);
        float2 grain = WeatherSnowGrain(grainScale);
        float2 d3;
        float2 d4;
        float fine = WeatherGradientNoiseD(q2 * 7.0, d3) * grain.x +
                     WeatherGradientNoiseD(q2 * 17.0 + 5.0, d4) * grain.y;
        float2 surfQ = lumpsQ * near + d3 * 7.0 * grain.x + d4 * 17.0 * grain.y;
        height += (lumps - 0.5) * 0.03 * near + fine;
        slope += surfQ.x * float2(0.6, 0.8) + surfQ.y * float2(-0.8, 0.6);
    }
    return height;
}

// The snow's surface height alone (the tessellated snow raises its vertices by it).
float WeatherSnowSurface(float2 xz, float near, float grainScale, out float lumps)
{
    float2 unusedSlope;
    return WeatherSnowSurfaceD(xz, near, grainScale, lumps, unusedSlope);
}

// How much of the ground at p (x, height, z) with normal n lies under snow, for a snow amount (0..1); `ramp` is how
// wide the edge on a slope is, `drift` the slow drift there (0..1, WeatherSnowDrift). Slopes lose it first; on level
// ground it thins in patches from the first moment it melts (and gathers in them as it falls), sunlit ground before
// shade. The strip
// the waves wash stays bare, breaking up in the same patches, so the snow does not end at the waterline as a white wall.
float WeatherSnowCoverAt(float3 p, float3 n, float sunlit, float amount, float ramp, float drift, out float fringe)
{
    float melt = 1.0 - amount;
    float edge = lerp(1.12, 0.5, amount) + (drift - 0.5) * 0.18;
    float slopeRaw = (n.y - edge) / ramp;
    float tilt = sqrt(saturate(1.0 - n.y * n.y)) / max(n.y, 0.05);
    float patchRaw = WeatherSnowPatch(p.y - WaterElevation, clamp(WeatherSnowShoreWidth * tilt, 0.2, WeatherSnowShoreBand),
                                      sunlit, melt, drift);
    float above = step(WaterElevation + 0.05, p.y);
    float cover = saturate(slopeRaw) * saturate(patchRaw) * above;
    // Bare ground just outside the edge: 1 at the edge, 0 a short way out. Any wider and it darkens spots where no snow
    // lies yet, which from far away look like smoke.
    fringe = saturate(1.0 + min(slopeRaw, patchRaw) * 4.0) * (1.0 - cover) * above * step(0.02, amount);
    return cover;
}

float WeatherSnowCover(float3 p, float3 n, float sunlit, float amount, float ramp, out float drift, out float fringe)
{
    drift = WeatherSnowDrift(p.xz);
    return WeatherSnowCoverAt(p, n, sunlit, amount, ramp, drift, fringe);
}

// Where the snow has a second pass that must come to the same numbers (TWeatherSnowLean).
#if defined(DIRECT3D12) || defined(VULKAN)
#define WEATHER_PRECISE precise
#else
#define WEATHER_PRECISE
#endif

// What the snow lies on at a pixel: the ground's normal there softened for the light (`ground`) and as the land the snow
// lies by (`laid`). True when the terrain renderer's normal map had one, `mapped` as read.
bool WeatherSnowGround(float3 p, float4 screen, float near, out float3 ground, out float3 laid, out float3 mapped)
{
    // Precise: on an upright face the last bit decides which way it is turned, and the two passes must agree on it.
    WEATHER_PRECISE float3 facet = normalize(cross(ddy(p), ddx(p)));
    facet *= sign(facet.y);
    // The ground's normal map where the terrain renderer drew one this frame; otherwise (nothing there, or no normal)
    // the mesh's facet, flattened towards up and with a wider edge, so its triangles do not show. A face the map calls
    // sheer, or leaning over once the layers' own ripples are added, keeps the map's normal levelled to the horizon,
    // and one the layers' maps average short (a texture stretched down a steep face) leans to up as it shortens: the
    // facet in their place drew the mesh's triangles on steep hilltops.
    mapped = SampleScreen(NormalSampler, screen).xyz * 2 - 1;
    float mappedLength = dot(mapped, mapped);
    bool hasMap = mappedLength > 0.02 && mappedLength < 1.5;
    float3 mappedUp = normalize(float3(mapped.x, max(mapped.y, 0.02) + 2.0 * saturate(0.3 - mappedLength), mapped.z));
    // Snow lies over the ground's relief and softens it near the camera; from far away the hills keep their light and
    // shade, which is what shows the land's shape under the snow.
    float soften = lerp(0.15, 0.45, near);
    ground = hasMap ? normalize(lerp(mappedUp, float3(0, 1, 0), soften))
                    : normalize(lerp(facet, float3(0, 1, 0), soften + 0.1));
    // What the snow lies on is the land, not a decal's relief: a crater's rim painted on level ground whitens with the
    // ground round it and does not stay bare as a ring. Only on ground whose mesh is near level, and only for more tilt
    // than the layers' own ripples have, so slopes and rock keep their snow line and no triangle shows.
    float relief = max(facet.y - ground.y, 0.0);
    laid = ground;
    laid.y += relief * saturate((relief - 0.05) / 0.08) * saturate((facet.y - 0.92) / 0.06);
    return hasMap;
}

// World units a pixel, from the distance and how steeply the view meets the ground: the screen derivatives of the
// position jump where a 2x2 pixel block straddles a triangle edge, which drew thin lines along the edges.
float WeatherSnowGrainScale(float3 p, float3 ground, float distanceToEye)
{
    return distanceToEye * 0.0014 / max(abs(dot(normalize(CameraPosition - p), ground)), 0.25);
}

// The snow's colour and opacity at a pixel, from its cover and the slope of its surface. `skip`: leave out the glitter
// where it adds nothing.
float4 WeatherSnowLight(float3 p, float3 ground, float2 slope, float lumps, float near, float grainScale, float shadow,
                        float cover, float drift, float fringe, const bool skip)
{
    // The snow's surface, turned into a normal from its slope in world space, worked out with the height, so the normal
    // does not depend on the screen derivatives (they jump where a 2x2 pixel block straddles a triangle edge of the
    // ground mesh, and drew dotted lines along the edges). The slope is capped at a tilt of about 30 degrees.
    slope *= min(1.0, 0.58 / max(length(slope), 1e-4));
    float3 n = normalize(ground - float3(slope.x, 0, slope.y));
    float3 view = normalize(CameraPosition - p);
    // Diffuse: the map's light, wrapped a little past the shadow line as light carries inside snow, with a cold sky in
    // the shade.
    // Less wrap from far away, so sunlit and shaded slopes stay apart.
    float wrap = lerp(0.1, 0.25, near);
    float lit = saturate((dot(SunDirection, n) + wrap) / (1.0 + wrap));
    float3 light = SunColor * lit * shadow + SunAmbience * float3(0.86, 0.93, 1.07);
    light = LightingMultiplier * light + ShadowFillColor * (1 - light);
    // Measured against the light level ground gets in the open sun, not taken as it is: the maps' light is well above 1,
    // which put nearly every slope at white and left the snow without relief. Level sunlit snow gives the albedo; hills
    // and drifts turned towards the sun go a little brighter, those turned away and the shade darker.
    float openLit = saturate((SunDirection.y + wrap) / (1.0 + wrap));
    // with the shadow fill as the light above gets it: maps with a strong fill put level sunlit snow at white
    float3 openSun = SunColor * openLit + SunAmbience * float3(0.86, 0.93, 1.07);
    openSun = LightingMultiplier * openSun + ShadowFillColor * (1 - openSun);
    float3 relative = min(light / max(openSun, 0.05), 1.15);
    // Bright blue-white snow; in the hollows a touch darker and bluer, as light lost inside the snow.
    float cavity = lerp(0.9, 1.0, saturate(lumps * 1.6 - 0.1));
    float3 c = float3(0.9, 0.92, 0.95) * cavity * lerp(float3(0.95, 0.98, 1.04), 1.0, cavity) * relative;
    c *= WeatherSnowTint.rgb;
    // Written as what the HDR pass's curve turns into this colour, when one follows (w).
    c = WeatherSnowDisplay(c, WeatherSnowParams.w);
#ifdef SCFA_DYN_LIGHTS_TERRAIN
    // The dynamic lights (weapons, explosions, engines) over the snow as over the bare ground under it, which the
    // snow covers: without them a shot lit the ground beside a drift and left the drift dark.
    // By night a light may take it up to its look at noon, which is its own colour: its light is measured against the
    // open sun's, not taken as it is.
    float3 ownSnow = float3(0.9, 0.92, 0.95) * cavity;
    float3 noonSnow = min(ownSnow * dynGroundBright.yzw, WeatherSnowDisplay(ownSnow, WeatherSnowParams.w));
    c = DynLightsOver(c, ownSnow, DynLightTerrainFew(p, n), noonSnow);
#endif
    // Specular: snow measured as roughness 0.5 and an index of refraction of 1.31 (F0 0.018), the soft sheen it has
    // towards a low sun.
    float3 h = normalize(view + SunDirection);
    float nl = saturate(dot(n, SunDirection));
    float nv = max(dot(n, view), 1e-3);
    float nh = saturate(dot(n, h));
    float fresnel = 0.018 + 0.982 * pow(1.0 - saturate(dot(view, h)), 5.0);
    float a2 = 0.5 * 0.5 * 0.5 * 0.5;
    float lobe = a2 / (3.14159265 * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0));
    float visibility = 0.5 / max(nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2), 1e-4);
    c += SunColor * LightingMultiplier * (lobe * visibility * fresnel * nl * shadow);
    // Glitter: ice grains, each tilted its own way with a sharp lobe, flash where the sun meets the eye, brighter than
    // white so the HDR glow catches them; gone where a grain is smaller than a pixel, so far snow does not shimmer.
    float grainPixels = grainScale * 12.0;
    float resolved = saturate((0.8 - grainPixels) / 0.4);
    if (!skip || resolved * shadow > 0.0) {
        float2 grainAt = p.xz * 12.0;
        float2 grainCell = floor(grainAt);
        float grain = WeatherHash(grainCell + 91.0);
        float2 tiltAngle = float2(WeatherHash(grainCell + 17.0), WeatherHash(grainCell + 53.0)) * 2.0 - 1.0;
        float3 facetNormal = normalize(n + float3(tiltAngle.x, 0, tiltAngle.y) * 0.35);
        float grainShape = saturate(1.0 - length(frac(grainAt) - 0.5) * 2.6);
        float sparkle = pow(saturate(dot(facetNormal, h)), 350.0);
        c += SunColor * LightingMultiplier * (step(0.7, grain) * grainShape * sparkle * shadow * resolved * 5.0);
    }
    // Where the drift is thin a little of the ground shows through; just outside the edge, a soft dark band where the
    // snow's depth shades the bare ground beside it.
    float coverAlpha = cover * lerp(0.85, 1.0, saturate(drift * 1.6 - 0.2));
    float alpha = coverAlpha + fringe * 0.32 * (1.0 - coverAlpha);
    return float4(c * (coverAlpha / max(alpha, 1e-4)), alpha);
}

float4 WeatherSnowPS(VS_OUTPUT input) : COLOR
{
    float3 p = input.mTexWT.xzy;
    // One return only: Direct3D 9's effect compiler refuses a shader that returns early from an if.
    bool debugView = WeatherSnowParams.x > 0.5;
    float distanceToEye = distance(p, CameraPosition);
    float near = saturate(1.0 - distanceToEye / 140.0);
    float3 ground;
    float3 laid;
    float3 mapped;
    bool hasMap = WeatherSnowGround(p, input.mTexSS, near, ground, laid, mapped);
    float shadow = (1 == ShadowsEnabled) ? ComputeShadow(input.mShadow) : 1;
    float drift;
    float fringe;
    float cover = WeatherSnowCover(p, laid, saturate(dot(SunDirection, ground)) * shadow, WeatherGround.y,
                                   hasMap ? 0.1 : 0.25, drift, fringe);
    clip(debugView ? 1.0 : max(cover, fringe) - 0.004);
    float grainScale = WeatherSnowGrainScale(p, ground, distanceToEye);
    float lumps;
    float2 slope;
    WeatherSnowSurfaceD(p.xz, near, grainScale, lumps, slope);
    float4 result = WeatherSnowLight(p, ground, slope, lumps, near, grainScale, shadow, cover, drift, fringe, false);
    if (debugView) {
        float3 which = hasMap ? float3(0, 1, 0) : float3(1, 0, 0);
        result = float4(WeatherSnowParams.x < 1.5 ? mapped * 0.5 + 0.5 : which, 1);
    }
    return result;
}

technique TWeatherSnow
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Enable_LessEqual_Write_None )
        AlphaTestEnable = false;
        VertexShader = compile vs_3_0 TerrainVS(true);
        PixelShader = compile ps_3_0 WeatherSnowPS();
    }
}
)FX";

  /**
   * TWeatherSnowLean: the same snow from less work (ren_WeatherSnowQuads), for the renderers with shader model 6. Goes
   * after kQuadShareShaderHelpers and the text above.
   *
   * Eight slow noises make the snow at a pixel. Here each pixel of a 2x2 block works out two of them at the block's
   * middle, with their slopes and how those bend, and the block shares them: over the half pixel from the middle the
   * noise is that curve to well under a level of the picture. Blocks whose pixels lie too far apart for that work out
   * every noise at every pixel, as TWeatherSnow does.
   */
  inline constexpr char kWeatherSnowLeanSource[] = R"FX(
// Where a colour is worked out for a block of 2x2 pixels (ren_WeatherSnowRate, SnowBlocks.h): how far the pixel whose
// colour it is lies from the block's middle, in sides of the block.
float4 WeatherSnowPlace = float4(0, 0, 0, 0);

// How far from its block's middle a pixel may lie, world units squared, for the slow noises to be shared (the drift and
// the swell), and for the ridges and lumps near the camera, times their strength: less where the glitter shows, whose
// sharp points follow the smallest change of the normal.
static const float WeatherSnowSlowReach = 0.03;
static const float WeatherSnowNearReach = 0.0005;
static const float WeatherSnowGlitterReach = 0.00006;

// What the four pixels of a block add up to; whole numbers add up exactly.
float4 WeatherSnowBlockSum(float4 mine, float2 turn)
{
    float4 row = mine + QuadBeside(mine, turn);
    return row + QuadUnder(row, turn);
}

// WeatherGradientNoiseD (value and slope in `level`) with how the slope changes as well: along x, across, along y.
void WeatherGradientNoiseBend(float2 p, out float3 level, out float3 bend)
{
    float2 cell = floor(p);
    float2 f = p - cell;
    float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float2 ddu = 60.0 * f * (f * (2.0 * f - 3.0) + 1.0);
    float4 gx, gy;
    WeatherGradients(cell, gx, gy);
    float4 g = gx * (f.x - float4(0, 1, 0, 1)) + gy * (f.y - float4(0, 0, 1, 1));
    // The blend of the corners, each as its value and slope: a + b u.x + c u.y + k u.x u.y
    float3 a = float3(g.x, gx.x, gy.x);
    float3 b = float3(g.y, gx.y, gy.y) - a;
    float3 c = float3(g.z, gx.z, gy.z) - a;
    float3 k = float3(g.w, gx.w, gy.w) - a - b - c;
    float3 along = b + k * u.y;
    float3 up = c + k * u.x;
    level = (a + b * u.x + up * u.y + float3(0, du.x * along.x, du.y * up.x)) * 1.715;
    bend = float3(2.0 * du.x * along.y + ddu.x * along.x,
                  du.y * up.y + du.x * along.z + du.x * du.y * k.x,
                  2.0 * du.y * up.z + ddu.y * up.x) * 1.715;
}

// Value and slope `d` away from where `level` and `bend` were worked out.
float3 WeatherNoiseAt(float3 level, float3 bend, float2 d)
{
    float2 turned = float2(dot(bend.xy, d), dot(bend.yz, d));
    return float3(level.x + dot(level.yz + 0.5 * turned, d), level.yz + turned);
}

float4 WeatherSnowLeanPS(VS_OUTPUT input) : COLOR
{
    // How many pixels this colour is for, across and down. For a block, everything is taken at the place of one of its
    // pixels, on the same triangle: the shadow, the ground's normal and the noises are that pixel's own.
    float2 side = max(abs(float2(ddx_fine(input.mPos.x), ddy_fine(input.mPos.y))), 1.0);
    if (side.x > 1.5) {
        float2 from = WeatherSnowPlace.xy;
        input.mTexWT += from.x * ddx(input.mTexWT) + from.y * ddy(input.mTexWT);
        input.mTexSS += from.x * ddx(input.mTexSS) + from.y * ddy(input.mTexSS);
        input.mShadow += from.x * ddx(input.mShadow) + from.y * ddy(input.mShadow);
    }
    float3 p = input.mTexWT.xzy;
    bool debugView = WeatherSnowParams.x > 0.5;
    float distanceToEye = distance(p, CameraPosition);
    float near = saturate(1.0 - distanceToEye / 140.0);
    float3 ground;
    float3 laid;
    float3 mapped;
    bool hasMap = WeatherSnowGround(p, input.mTexSS, near, ground, laid, mapped);

    // Every branch around a trade is taken by the whole block: it goes by what the block adds up to.
    uint2 place = uint2(input.mPos.xy / side) & 1u;
    float2 turn = QuadTurn(place);
    float2 middle = 0.25 * WeatherSnowBlockSum(float4(p.xz, 0, 0), turn).xy;
    float2 off = p.xz - middle;
    float reach = dot(off, off);
    float grainScale = WeatherSnowGrainScale(p, ground, distanceToEye);
    float nearReach = grainScale * 12.0 < 0.8 ? WeatherSnowGlitterReach : WeatherSnowNearReach;
    float4 block = WeatherSnowBlockSum(float4(p.y >= WaterElevation + 0.05 ? 1.0 : 0.0,
                                              reach <= WeatherSnowSlowReach ? 0.0 : 1.0,
                                              near > 0.0 ? 1.0 : 0.0,
                                              reach * near <= nearReach ? 0.0 : 1.0), turn);
    float shadow = 1.0;
    float drift = 0.5;
    float fringe = 0.0;
    float cover = 0.0;
    float2 slope = 0.0;
    [branch] if (block.x > 0.0) {
        if (1 == ShadowsEnabled) {
            shadow = ComputeShadow(input.mShadow);
        }
        [branch] if (block.y == 0.0) {
            // The drift's two noises to the upper pixels, the swell's two to the lower ones.
            float4 rows = place.x ? float4(0.28, -0.96, 0.96, 0.28) / 7.3 : float4(0.8, 0.6, -0.6, 0.8) / 26.0;
            float swellScale = place.x ? 0.071 : 0.03;
            float shift = place.x ? 17.0 : 0.0;
            if (place.y) {
                rows = float4(swellScale, 0, 0, swellScale);
                shift = place.x ? 11.0 : 3.0;
            }
            float3 level;
            float3 bend;
            WeatherGradientNoiseBend(float2(dot(middle, rows.xy), dot(middle, rows.zw)) + shift, level, bend);
            float2 world = level.y * rows.xy + level.z * rows.zw;
            float driftShare = place.y ? 0.0 : (place.x ? 0.22 : 0.42);
            float swellShare = place.y ? (place.x ? 0.35 : 0.7) : 0.0;
            float4 one = WeatherSnowBlockSum(float4(float3(level.x, world) * driftShare, 0), turn);
            float4 two = WeatherSnowBlockSum(float4(world, bend.xy * swellScale * swellScale) * swellShare, turn);
            float last = WeatherSnowBlockSum(bend.z * swellScale * swellScale * swellShare, turn).x;
            drift = saturate(0.5 + one.x + dot(one.yz, off));
            slope = two.xy + float2(dot(two.zw, off), dot(float2(two.w, last), off));
        } else {
            drift = WeatherSnowDrift(p.xz);
            float2 wide;
            float2 fine;
            WeatherGradientNoiseD(p.xz * 0.03 + 3.0, wide);
            WeatherGradientNoiseD(p.xz * 0.071 + 11.0, fine);
            slope = (wide * 0.03 + 0.5 * 0.071 * fine) * 0.7;
        }
        cover = WeatherSnowCoverAt(p, laid, saturate(dot(SunDirection, ground)) * shadow, WeatherGround.y,
                                   hasMap ? 0.1 : 0.25, drift, fringe);
    }
    float shown = max(cover, fringe) - 0.004;
    float4 result = 0.0;
    [branch] if (WeatherSnowBlockSum(shown >= 0.0 ? 1.0 : 0.0, turn).x > 0.0) {
        float lumps = 0.5;
        [branch] if (block.z > 0.0) {
            // The axes of the four noises near the camera (WeatherSnowSurfaceD): along the wind and across it for the
            // ridges, turned by a fixed angle for the lumps.
            float2 wind = WeatherSnowParams.yz;
            float2 across = float2(-wind.y, wind.x);
            float4 ridgeRows = float4(wind * 0.12, across * 0.55);
            float4 fineRows = float4((0.96 * wind + 0.28 * across) * 0.35, (0.96 * across - 0.28 * wind) * 1.4);
            float4 lumpRows = float4(0.6, 0.8, -0.8, 0.6);
            float3 ridge;
            float3 fine;
            float3 large;
            float3 small;
            [branch] if (block.w == 0.0) {
                float4 rows = place.y ? lumpRows * (place.x ? 3.1 : 1.3) : (place.x ? fineRows : ridgeRows);
                float shift = place.x ? (place.y ? 11.0 : 7.0) : 0.0;
                float3 level;
                float3 bend;
                WeatherGradientNoiseBend(float2(dot(middle, rows.xy), dot(middle, rows.zw)) + shift, level, bend);
                // The left and the right pixel's noise of this row, then of the upper and the lower row.
                float2 back = float2(place);
                float3 levelStep = ddx_fine(level);
                float3 bendStep = ddx_fine(bend);
                float3 leftLevel = level - levelStep * back.x;
                float3 leftBend = bend - bendStep * back.x;
                float3 rightLevel = leftLevel + levelStep;
                float3 rightBend = leftBend + bendStep;
                float3 leftLevelStep = ddy_fine(leftLevel);
                float3 leftBendStep = ddy_fine(leftBend);
                float3 rightLevelStep = ddy_fine(rightLevel);
                float3 rightBendStep = ddy_fine(rightBend);
                leftLevel -= leftLevelStep * back.y;
                leftBend -= leftBendStep * back.y;
                rightLevel -= rightLevelStep * back.y;
                rightBend -= rightBendStep * back.y;
                float2 offRidge = float2(dot(off, ridgeRows.xy), dot(off, ridgeRows.zw));
                float2 offFine = float2(dot(off, fineRows.xy), dot(off, fineRows.zw));
                float2 offLumps = float2(dot(off, lumpRows.xy), dot(off, lumpRows.zw));
                ridge = WeatherNoiseAt(leftLevel, leftBend, offRidge);
                fine = WeatherNoiseAt(rightLevel, rightBend, offFine);
                large = WeatherNoiseAt(leftLevel + leftLevelStep, leftBend + leftBendStep, offLumps * 1.3);
                small = WeatherNoiseAt(rightLevel + rightLevelStep, rightBend + rightBendStep, offLumps * 3.1);
            } else {
                float2 q = float2(dot(p.xz, lumpRows.xy), dot(p.xz, lumpRows.zw));
                float2 d;
                ridge.x = WeatherGradientNoiseD(float2(dot(p.xz, ridgeRows.xy), dot(p.xz, ridgeRows.zw)), d);
                ridge.yz = d;
                fine.x = WeatherGradientNoiseD(float2(dot(p.xz, fineRows.xy), dot(p.xz, fineRows.zw)) + 7.0, d);
                fine.yz = d;
                large.x = WeatherGradientNoiseD(q * 1.3, d);
                large.yz = d;
                small.x = WeatherGradientNoiseD(q * 3.1 + 11.0, d);
                small.yz = d;
            }
            if (near > 0.0) {
                float2 along = WeatherSnowRidgeSlope(ridge.x, ridge.yz, fine.yz, grainScale) * near;
                float2 turned = WeatherSnowLumpSlope(large, small, grainScale, lumps) * near;
                float2 grain = WeatherSnowGrain(grainScale);
                float2 q = float2(dot(p.xz, lumpRows.xy), dot(p.xz, lumpRows.zw));
                float2 d;
                [branch] if (grain.x > 0.0) {
                    WeatherGradientNoiseD(q * 7.0, d);
                    turned += d * 7.0 * grain.x;
                }
                [branch] if (grain.y > 0.0) {
                    WeatherGradientNoiseD(q * 17.0 + 5.0, d);
                    turned += d * 17.0 * grain.y;
                }
                slope += along.x * wind + along.y * across + turned.x * lumpRows.xy + turned.y * lumpRows.zw;
            }
        }
        result = WeatherSnowLight(p, ground, slope, lumps, near, grainScale, shadow, cover, drift, fringe, true);
    }
    clip(debugView ? 1.0 : shown);
    if (debugView) {
        float3 which = hasMap ? float3(0, 1, 0) : float3(1, 0, 0);
        result = float4(WeatherSnowParams.x < 1.5 ? mapped * 0.5 + 0.5 : which, 1);
    }
    return result;
}

technique TWeatherSnowLean
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Enable_LessEqual_Write_None )
        AlphaTestEnable = false;
        VertexShader = compile vs_3_0 TerrainVS(true);
        PixelShader = compile ps_3_0 WeatherSnowLeanPS();
    }
}
)FX";

  /**
   * TWeatherSnowLean on tessellated ground, after kWeatherSnowTessSource.
   */
  inline constexpr char kWeatherSnowLeanTessSource[] = R"FX(
technique TWeatherSnowLeanTess
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Enable )
        AlphaTestEnable = false;
        VertexShader = compile vs_1_1 TerrainTessVS();
        HullShader = compile hs_5_0 TerrainTessFactors();
        DomainShader = compile ds_5_0 WeatherSnowTessDS();
        PixelShader = compile ps_3_0 WeatherSnowLeanPS();
    }
}
)FX";

  /**
   * What the snow's tessellated twin reads from terrain_tess.fx, which goes before it in the tessellated build.
   */
  inline constexpr std::string_view kWeatherSnowTessNeeds[] = {
    "struct TERRAIN_TESS_POINT",
    "TERRAIN_TESS_POINT TerrainTessVS(",
    "float4 TerrainTessFactors(",
    "float4 TerrainTessSurface(",
    "float TerrainTessFade(",
    "float3 TerrainTessWorld(",
    "TerrainTessFadeEnd",
    "nearScales",
    "farScales",
    "calculateHomogenousCoordinate",
    "ShadowMatrix",
    "VS_OUTPUT",
    "Stratum0AlbedoTile",
    "Stratum0NormalTile",
    "Stratum1AlbedoTile",
    "Stratum1NormalTile",
    "Stratum2AlbedoTile",
    "Stratum2NormalTile",
    "Stratum3AlbedoTile",
    "Stratum3NormalTile",
  };

  /**
   * `effect` (terrain.fx with terrain_tess.fx and the snow pass on its end) has every name the twin reads.
   */
  [[nodiscard]] inline bool WeatherSnowTessFits(
    const std::string_view effect
  )
  {
    for (const std::string_view need : kWeatherSnowTessNeeds) {
      if (effect.find(need) == std::string_view::npos) {
        return false;
      }
    }
    return true;
  }

  /**
   * Added in our engine implementation (ren_Weather with ren_TerrainTessellation, Direct3D 12 and Vulkan): the snow
   * pass's tessellated twin, TWeatherSnowTess, drawn instead of TWeatherSnow while the terrain is tessellated. The
   * domain shader raises the snow over the original ground by its depth (deeper in the drifts, filling the cracks the
   * tessellated ground sinks into), and the pass writes depth: drawn after the units, the snow covers their feet where
   * it lies deeper, and the ambient occlusion that follows sees its rims.
   */
  inline constexpr char kWeatherSnowTessSource[] = R"FX(
// Snow depth, world units: the least over covered ground, the most in a full drift, and the lumps' share near the camera.
static const float WeatherSnowTessThin = 0.04;
static const float WeatherSnowTessDrift = 0.1;
// How far a patch within the tessellation's reach is pulled towards the camera, in clip depth a unit of w: a few steps
// of the depth buffer. More would put far snow in front of the stones and unit feet standing on it.
static const float WeatherSnowTessHair = 0.0000005;

// How deep the snow lies at `world`, from the place alone: two triangles that share an edge must raise it alike, or a
// hairline of bare ground opens between them. Level ground stands in for the slope (the pixel shader takes the snow
// off slopes), and the sunlit share is taken as half.
float WeatherSnowDepthAt(float3 world)
{
    float drift;
    float fringe;
    float cover = WeatherSnowCover(world, float3(0, 1, 0), 0.5, WeatherGround.y, 0.1, drift, fringe);
    float distanceToEye = distance(world, CameraPosition.xyz);
    float near = saturate(1.0 - distanceToEye / 140.0);
    float lumps;
    WeatherSnowSurface(world.xz, near, 1.0, lumps);
    float depth = cover * (WeatherSnowTessThin + WeatherSnowTessDrift * drift * drift) + cover * near * (lumps - 0.5) * 0.03;
    return max(depth, 0.0) * TerrainTessFade(distanceToEye);
}

// 1 when some point of the patch a, b, c may lie within the tessellation's reach: no point of a triangle is farther
// from its nearest corner than the longest side. Such a patch's snow rises by less than the depth buffer can tell
// from the ground where the reach ends, so the whole patch gets the hair; the others equal the ground bit for bit.
float WeatherSnowTessInReach(TERRAIN_TESS_POINT a, TERRAIN_TESS_POINT b, TERRAIN_TESS_POINT c)
{
    float3 worldA = TerrainTessWorld(a.mPosition);
    float3 worldB = TerrainTessWorld(b.mPosition);
    float3 worldC = TerrainTessWorld(c.mPosition);
    float nearest = min(distance(worldA, CameraPosition.xyz),
                        min(distance(worldB, CameraPosition.xyz), distance(worldC, CameraPosition.xyz)));
    float longest = max(distance(worldA, worldB), max(distance(worldB, worldC), distance(worldC, worldA)));
    return (nearest - longest < TerrainTessFadeEnd) ? 1.0 : 0.0;
}

VS_OUTPUT WeatherSnowTessDS(float3 weights, TERRAIN_TESS_POINT a, TERRAIN_TESS_POINT b, TERRAIN_TESS_POINT c)
{
    float4 surface = TerrainTessSurface(weights, a, b, c);
    float4 position = surface;
    position.y += WeatherSnowDepthAt(surface.xyz);

    VS_OUTPUT result;
    result.nearScales = float4(Stratum0AlbedoTile.x, Stratum1AlbedoTile.x, Stratum2AlbedoTile.x, Stratum3AlbedoTile.x);
    result.farScales = float4(Stratum0NormalTile.x, Stratum1NormalTile.x, Stratum2NormalTile.x, Stratum3NormalTile.x);
    result.mPos = calculateHomogenousCoordinate(position);
    result.mTexWT = position.xzyw;
    result.mTexSS = result.mPos;
    result.mTexDecal = float4(0, 0, 0, 0);
    result.mViewDirection = normalize(position.xyz - CameraPosition.xyz);
    if (1 == ShadowsEnabled) {
        // the shadow map holds the original ground: the snow's top looks it up there, a little above
        result.mShadow = mul(surface, ShadowMatrix);
        result.mShadow.x = (+result.mShadow.x + result.mShadow.w) * 0.5;
        result.mShadow.y = (-result.mShadow.y + result.mShadow.w) * 0.5;
        result.mShadow.z -= 0.01f;
    } else {
        result.mShadow = float4(0, 0, 0, 1);
    }
    // A hair towards the camera where the reach ends: rounding alone would drop triangles of snow there.
    result.mPos.z -= WeatherSnowTessHair * WeatherSnowTessInReach(a, b, c) * result.mPos.w;
    return result;
}

technique TWeatherSnowTess
{
    pass P0
    {
        AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
        DepthState( Depth_Enable )
        AlphaTestEnable = false;
        VertexShader = compile vs_1_1 TerrainTessVS();
        HullShader = compile hs_5_0 TerrainTessFactors();
        DomainShader = compile ds_5_0 WeatherSnowTessDS();
        PixelShader = compile ps_3_0 WeatherSnowPS();
    }
}
)FX";
} // namespace moho
