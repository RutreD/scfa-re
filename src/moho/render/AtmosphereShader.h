// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Added in our engine implementation (`ren_Atmosphere`, Atmosphere.h): height fog lit by the sun, with shafts where
// hills block it.
//  - `SunHeightCS` bakes, once per map and sun direction, the height above each cell where the sun's light starts:
//    the highest of the ground there and of every point towards the sun less the sun's rise to it. A point in the
//    air below that height is in a hill's shadow, one read and no march per step.
//  - `SunBoundsCS` then keeps the highest and the lowest of them per tile of 8x8 cells (`ren_AtmosphereSunTiles`):
//    a step that far over or under them is all lit or all in shadow, and reads no cell.
//  - `AtmosphereCS` runs at half resolution: it marches from the camera to the scene's depth (or to the water's
//    surface, or the far reach for the sky) through the layer where the fog is (its density falls off with height
//    above the base), and sums the light the air scatters towards the camera: the sun's (by a Henyey-Greenstein
//    phase, zero in a hill's shadow) and the ambient. It writes {scattered light, opacity} and the distance. The
//    fog comes in past the camera's focus (Range), so the ground being looked at stays clear: it shows in the
//    distance and in the valleys, as aerial perspective does.
//  - `AtmosphereCompositeVS`/`PS` blur those over 4x4 samples, weighted by how close their distance is, and blend
//    them over the colour (alpha blending: colour * (1 - opacity) + scattered light; alpha untouched).
// The opacity is capped (Ambient.w), so the fog never hides units.
// `ren_AtmospherePack`: `AtmospherePackedCS` keeps the same terms as four 16-bit floats and the distance, 12 bytes a
// sample instead of 32, and `AtmosphereCompositePackedPS` blurs them with one read a sample instead of two
// (`AtmosphereCompositePackedInQuadsPS` where the pixels of a 2x2 block share the samples,
// `AtmosphereCompositePackedByRowsPS` with `ren_LightFuse`).
// `ren_AtmosphereLean`: `AtmosphereLeanCS` and `AtmospherePackedLeanCS` march the same steps with less work in each
// (`SampleTermsLean`).
// Both write their terms through `AddHaze`, which adds the distance haze: land well beyond the camera's focus
// fades towards the computed sky's colour just over the horizon in its direction (`HorizonLight`, SkySim.h), behind
// the fog, up to Haze.w; the sky itself is left alone.
//
// With `ren_AtmosphereVolume` the per-pixel march is replaced by a fog volume: a grid of cells aligned with the view
// (Volume.xyz cells across, down and deep; depth slices spaced by the square of their index from where the fog starts
// to its reach).
//  - `FroxelCS` fills each cell with its fog density (the same height fall-off, with a slow drifting noise) and the
//    light it scatters: the sun's (zero in a hill's shadow), the ambient, and the dynamic lights near it (Lights).
//  - `FroxelIntegrateCS` sums each column front to back: per cell, the light reaching the camera from in front of
//    its far side and the share of light let through.
//  - `FroxelApplyCS` writes the same half-resolution terms as `AtmosphereCS`, read from the summed volume at each
//    sample's distance, so the same composite blends them.
//
// The scene depth is the depth target bound when the dispatch runs (`GpuBindings::readBoundDepth`), at t6; on
// Vulkan that is binding 10.

namespace moho
{
  /**
   * Whether any sample can show fog or haze: not when the haze is out and the fog's reach ends before its clear zone
   * (Range.x) or before the top of its layer straight below the camera.
   */
  [[nodiscard]] constexpr bool AtmosphereShows(
    const float hazeDensity,
    const float hazeMost,
    const float fogStart,
    const float eyeHeight,
    const float fogTop,
    const float reach
  ) noexcept
  {
    return (hazeDensity > 0.0f && hazeMost > 0.0f) || (fogStart < reach && eyeHeight - fogTop < reach);
  }

  /**
   * Whether the lean march (`ren_AtmosphereLean`) may take the fog's fall-off from step to step: not where it is a
   * number too large for a float at the lowest ground, `heightRange` at most under the fog's base.
   */
  [[nodiscard]] constexpr bool AtmosphereFallFits(
    const float heightRange,
    const float fogHeight
  ) noexcept
  {
    return heightRange < 80.0f * fogHeight;
  }

  inline constexpr char kAtmosphereShaderSource[] = R"hlsl(
cbuffer AtmosphereConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position: world = p.xyz / p.w + Eye.xyz (EyeRelative.h)
    float4 ViewRect;   // origin and size of the view, in target pixels
    float4 BufferSize; // samples across and down, then the samples from one row of the buffer to the next
    float4 Eye;        // camera position, then the farthest the march goes (the sky)
    float4 Sun;        // direction towards the sun, then the shafts' strength (0: no sun scattering)
    float4 SunColor;   // the sun's light, then the phase function's g
    float4 Ambient;    // the ambient light, then the most opacity a pixel takes
    float4 Fog;        // density per world unit at the base, base height, height over which it falls to 1/e, top of the layer
    float4 Grid;       // heightfield width and depth, field cells per sun-height cell, the map's height range
    float4 GridSize;   // sun-height cells across and down, water surface height (-1e9: none), steps per pixel
    float4 Range;      // distance from the camera where the fog starts, the distance over which it comes in, time (s), drift
    float4 Volume;     // fog volume: cells across, down, deep, then the number of lights
    float4 Haze;       // distance haze: density per world unit past its start, 1 when HorizonLight holds the sky,
                       // the distance it starts at (the camera's focus), the most it takes
    float4 HazeColor;  // the haze's colour (display values) when the computed sky is off; w: the brightest light the
                       // composite writes (1, or more when the view is HDR and keeps values over 1)
    float4 Lights[64]; // per light: position and radius, then colour
};

RWStructuredBuffer<float4> AtmosphereTerms : register(u0); // two per sample: {light, opacity}, {distance, 0, 0, 0}
RWStructuredBuffer<float> SunHeightOut : register(u1);
StructuredBuffer<float4> AtmosphereInput : register(t0);
StructuredBuffer<uint> TerrainHeights : register(t1); // two 16-bit samples per element, row by row
StructuredBuffer<float> SunHeight : register(t2);
RWStructuredBuffer<float2> SunBoundsOut : register(u1);
StructuredBuffer<float2> SunBounds : register(t0); // the highest and the lowest sun height a place in the tile can have
StructuredBuffer<float4> HorizonLight : register(t3); // the sky just over the horizon in 32 directions (SkySim.h)
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);

// The sky's colour just over the horizon in the direction `dir` looks (SkySim's ring: the first of 32 along +x,
// turning towards +z), blended between the two nearest.
float3 HorizonAt(float3 dir)
{
    const float turn = frac(atan2(dir.z, dir.x) / 6.28318531 + 1.0) * 32.0 - 0.5;
    const float first = floor(turn);
    const uint a = (uint)((int)first + 32) % 32u;
    const uint b = (a + 1u) % 32u;
    return lerp(HorizonLight[a].rgb, HorizonLight[b].rgb, turn - first);
}

// Fog scatters most of the sun's light forward, so towards a low sun it would outshine the sky behind it and wash the
// land out. In an HDR view, where nothing else limits it, its light keeps its colour and stays under the brightness
// the sky has there, and under white; without HDR the composite's limit does that.
float3 UnderSky(float3 light, float3 dir)
{
    if (HazeColor.w <= 1.0) {
        return light;
    }
    float most = 1.0;
    [branch]
    if (Haze.y > 0.5) {
        const float3 sky = HorizonAt(dir);
        most = min(max(max(sky.r, sky.g), sky.b), 1.0);
    }
    return light * min(1.0, most / max(max(max(light.r, light.g), light.b), 1.0e-4));
}

// ren_AtmospherePack: a sample's terms, the first four as 16-bit floats.
struct PackedTerm
{
    uint redGreen;
    uint blueOpacity;
    float distance;
};
RWStructuredBuffer<PackedTerm> PackedTermsOut : register(u0);
StructuredBuffer<PackedTerm> PackedTermsIn : register(t0);

// Adds the distance haze to a sample's terms: land farther than the camera's focus fades towards the
// sky's colour at the horizon in its direction (aerial perspective), behind the low fog. The sky itself is left.
void AddHaze(inout float3 light, inout float opacity, float3 dir, float distance, bool sky)
{
    if (Haze.x > 0.0 && !sky) {
        const float haze = (1.0 - exp(-max(distance - Haze.z, 0.0) * Haze.x)) * Haze.w;
        float3 colour = HazeColor.rgb;
        [branch]
        if (Haze.y > 0.5) {
            colour = HorizonAt(dir);
        }
        light += (1.0 - opacity) * haze * colour;
        opacity = 1.0 - (1.0 - opacity) * (1.0 - haze);
    }
}

void WriteTerms(uint index, float3 light, float opacity, float3 dir, float distance, bool sky, float3 glow)
{
    AddHaze(light, opacity, dir, distance, sky);
    AtmosphereTerms[index * 2] = float4(light, opacity);
    AtmosphereTerms[index * 2 + 1] = float4(distance, glow);
}

float3 WorldPosition(int2 pixel, float depth)
{
    const float2 local = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
    const float4 world = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, depth, 1.0), InverseViewProjection);
    return world.xyz / world.w + Eye.xyz;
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
    return lerp(lerp(FieldHeight(c), FieldHeight(c + int2(1, 0)), f.x), lerp(FieldHeight(c + int2(0, 1)), FieldHeight(c + int2(1, 1)), f.x), f.y);
}

// A point (xz, h) sees the sun when for every t > 0, h + Sun.y * t clears the ground at xz + Sun.xz * t: the
// lowest such h is the highest of (ground there - Sun.y * t). The march stops once the sun has risen past the
// map's whole height range.
[numthreads(8, 8, 1)]
void SunHeightCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)GridSize.x || id.y >= (uint)GridSize.y) {
        return;
    }
    const float2 xz = (float2(id.xy) + 0.5) * Grid.z;
    float top = FieldHeightAt(xz);
    if (Sun.y <= 0.01) {
        top = 1.0e6; // the sun is down: everything is in shadow
    } else if (dot(Sun.xz, Sun.xz) > 1.0e-8) {
        float t = 0.5;
        [loop]
        for (int i = 0; i < 256; ++i) {
            t += 0.5 + t * 0.03;
            const float2 q = xz + Sun.xz * t;
            if (q.x < 0.0 || q.y < 0.0 || q.x > Grid.x - 1.0 || q.y > Grid.y - 1.0 || Sun.y * t > Grid.w) {
                break;
            }
            top = max(top, FieldHeightAt(q) - Sun.y * t);
        }
    }
    SunHeightOut[id.y * (uint)GridSize.x + id.x] = top;
}

static const int kSunTile = 8; // cells across and down

uint SunTilesAcross()
{
    return ((uint)GridSize.x + (uint)kSunTile - 1u) / (uint)kSunTile;
}

// A place lies between four cells, the last of which can be the next tile's first.
[numthreads(8, 8, 1)]
void SunBoundsCS(uint3 id : SV_DispatchThreadID)
{
    const uint across = SunTilesAcross();
    const int2 size = int2(GridSize.xy);
    const int2 first = int2(id.xy) * kSunTile;
    if (id.x >= across || first.y >= size.y) {
        return;
    }
    float2 bounds = SunHeight[first.y * size.x + first.x];
    [loop]
    for (int y = 0; y <= kSunTile; ++y) {
        [loop]
        for (int x = 0; x <= kSunTile; ++x) {
            const int2 cell = min(first + int2(x, y), size - 1);
            const float height = SunHeight[cell.y * size.x + cell.x];
            bounds = float2(max(bounds.x, height), min(bounds.y, height));
        }
    }
    SunBoundsOut[id.y * across + id.x] = bounds;
}

// The tile of SunBounds that holds every cell SunHeightAt reads for `xz`.
int SunTileAt(float2 xz)
{
    const int2 cell = clamp(int2(floor(xz / Grid.z - 0.5)), int2(0, 0), int2(GridSize.xy) - 1);
    return (cell.y / kSunTile) * (int)SunTilesAcross() + cell.x / kSunTile;
}

float SunHeightAt(float2 xz)
{
    const float2 at = xz / Grid.z - 0.5;
    const float2 base = floor(at);
    const float2 f = at - base;
    const int2 size = int2(GridSize.xy);
    const int2 c0 = clamp(int2(base), int2(0, 0), size - 1);
    const int2 c1 = clamp(int2(base) + 1, int2(0, 0), size - 1);
    return lerp(lerp(SunHeight[c0.y * size.x + c0.x], SunHeight[c0.y * size.x + c1.x], f.x),
                lerp(SunHeight[c1.y * size.x + c0.x], SunHeight[c1.y * size.x + c1.x], f.x), f.y);
}

// The fog and the haze one sample sees: its light, its opacity and how far away it is. `tiles` (a literal): the sun
// heights are read only where SunBounds leaves it open whether a step is lit.
void SampleTerms(uint2 id, const bool tiles, out float3 light, out float opacity, out float distance)
{
    light = 0.0;
    opacity = 0.0;
    const int2 pixel = int2(ViewRect.xy) + int2(id.xy) * 2;
    const float depth = SceneDepth.Load(int3(pixel, 0));

    // Cleared depth is the sky; 0 is what a backend without a readable depth target returns.
    const bool sky = depth <= 0.0 || depth >= 1.0;
    const float3 target = WorldPosition(pixel, sky ? 0.5 : depth);
    const float3 toTarget = target - Eye.xyz;
    const float3 dir = normalize(toTarget);
    float tEnd = sky ? Eye.w : min(length(toTarget), Eye.w);
    if (GridSize.z > -1.0e8 && dir.y < -1.0e-4 && Eye.y > GridSize.z) {
        tEnd = min(tEnd, (GridSize.z - Eye.y) / dir.y); // the water's surface hides what lies under it
    }
    // Only the layer under Fog.w holds fog worth marching.
    float tStart = 0.0;
    if (Eye.y > Fog.w) {
        tStart = (dir.y < -1.0e-4) ? (Fog.w - Eye.y) / dir.y : tEnd;
    } else if (dir.y > 1.0e-4) {
        tEnd = min(tEnd, (Fog.w - Eye.y) / dir.y);
    }
    tStart = max(tStart, Range.x);
    distance = sky ? 1.0e9 : length(toTarget);
    if (tStart >= tEnd) {
        AddHaze(light, opacity, dir, distance, sky);
        return;
    }

    // Henyey-Greenstein, scaled so its mean over the sphere is 1: light travels along -Sun and leaves along -dir.
    const float g = SunColor.w;
    const float c = dot(Sun.xyz, dir);
    const float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * c, 1.0e-4), 1.5);

    // Interleaved gradient noise offsets the steps per sample; the composite blur averages it out.
    const float jitter = frac(52.9829189 * frac(dot(float2(id.xy), float2(0.06711056, 0.00583715))));
    const int steps = (int)GridSize.w;
    const float dt = (tEnd - tStart) / steps;
    const float3 shaded = UnderSky(Ambient.rgb, dir);
    const float3 sunlit = UnderSky(Ambient.rgb + SunColor.rgb * (phase * Sun.w), dir);
    float transmittance = 1.0;
    int tile = -1;
    float2 bounds = 0.0;
    [loop]
    for (int i = 0; i < steps; ++i) {
        const float3 p = Eye.xyz + dir * (tStart + (i + jitter) * dt);
        const float t = tStart + (i + jitter) * dt;
        // Off the map the fog fades out over 20 units, so the dark border stays dark.
        const float inside = min(min(p.x, p.z), min(Grid.x - 1.0 - p.x, Grid.y - 1.0 - p.z));
        const float density = Fog.x * exp(-max(p.y - Fog.y, 0.0) / Fog.z) * saturate((t - Range.x) / Range.y) * saturate(1.0 + inside / 20.0);
        float lit = 0.0;
        if (tiles) {
            [branch]
            if (Sun.w > 0.0 && density > 0.0) {
                const int at = SunTileAt(p.xz);
                [branch]
                if (at != tile) {
                    bounds = SunBounds[at];
                    tile = at;
                }
                // Light fades over one unit either way; a hair more covers the rounding of the blend of four cells.
                lit = (p.y >= bounds.x + 1.01) ? 1.0 : 0.0;
                [branch]
                if (p.y < bounds.x + 1.01 && p.y > bounds.y - 1.01) {
                    lit = saturate((p.y - SunHeightAt(p.xz)) * 0.5 + 0.5);
                }
            }
        } else {
            lit = (Sun.w > 0.0) ? saturate((p.y - SunHeightAt(p.xz)) * 0.5 + 0.5) : 0.0;
        }
        const float absorbed = 1.0 - exp(-density * dt);
        light += transmittance * absorbed * lerp(shaded, sunlit, lit);
        transmittance *= 1.0 - absorbed;
    }
    const float whole = 1.0 - transmittance;
    opacity = min(whole, Ambient.w);
    light *= (whole > 1.0e-5) ? opacity / whole : 0.0;
    AddHaze(light, opacity, dir, distance, sky);
}

// ren_AtmosphereLean: SampleTerms by tiles with what a ray's steps share worked out once.
//  - The fog's fall-off with height is the same factor from one step to the next.
//  - The light let through after a step is the product of the steps' shares, so what a step takes away is the
//    difference of two of them, and all steps together what the first had less what the last left. Only the sunlit
//    part of that is summed, as one number: the light is `shaded` times the whole and what the sun adds times this.
//  - The sky's colour at the horizon is looked up once for the fog's two lights and the haze.
void SampleTermsLean(uint2 id, out float3 light, out float opacity, out float distance)
{
    light = 0.0;
    opacity = 0.0;
    const int2 pixel = int2(ViewRect.xy) + int2(id) * 2;
    const float depth = SceneDepth.Load(int3(pixel, 0));
    const bool sky = depth <= 0.0 || depth >= 1.0;
    const float3 toTarget = WorldPosition(pixel, sky ? 0.5 : depth) - Eye.xyz;
    const float reach = length(toTarget);
    const float3 dir = normalize(toTarget);
    distance = sky ? 1.0e9 : reach;
    float tEnd = sky ? Eye.w : min(reach, Eye.w);
    if (GridSize.z > -1.0e8 && dir.y < -1.0e-4 && Eye.y > GridSize.z) {
        tEnd = min(tEnd, (GridSize.z - Eye.y) / dir.y); // the water's surface hides what lies under it
    }
    float tStart = 0.0;
    if (Eye.y > Fog.w) {
        tStart = (dir.y < -1.0e-4) ? (Fog.w - Eye.y) / dir.y : tEnd;
    } else if (dir.y > 1.0e-4) {
        tEnd = min(tEnd, (Fog.w - Eye.y) / dir.y);
    }
    tStart = max(tStart, Range.x);

    const bool foggy = tStart < tEnd;
    const bool hazy = Haze.x > 0.0 && !sky;
    float3 horizon = HazeColor.rgb;
    [branch]
    if (Haze.y > 0.5 && (hazy || (foggy && HazeColor.w > 1.0))) {
        horizon = HorizonAt(dir);
    }
    [branch]
    if (foggy) {
        const float g = SunColor.w;
        const float c = dot(Sun.xyz, dir);
        const float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * c, 1.0e-4), 1.5);
        float3 shaded = Ambient.rgb;
        float3 sunlit = Ambient.rgb + SunColor.rgb * (phase * Sun.w);
        if (HazeColor.w > 1.0) { // UnderSky
            const float most = Haze.y > 0.5 ? min(max(max(horizon.r, horizon.g), horizon.b), 1.0) : 1.0;
            shaded *= min(1.0, most / max(max(max(shaded.r, shaded.g), shaded.b), 1.0e-4));
            sunlit *= min(1.0, most / max(max(max(sunlit.r, sunlit.g), sunlit.b), 1.0e-4));
        }

        const float jitter = frac(52.9829189 * frac(dot(float2(id), float2(0.06711056, 0.00583715))));
        const float dt = (tEnd - tStart) / GridSize.w;
        const float first = tStart + jitter * dt;
        const float3 from = Eye.xyz + dir * first;
        const float3 stride = dir * dt;
        float fall = exp((Fog.y - from.y) / Fog.z); // over 1 under the base, where the density stays the base's
        const float fallStep = exp(-stride.y / Fog.z);
        const float comesFrom = (first - Range.x) / Range.y;
        const float comesStep = dt / Range.y;
        const float perCell = 1.0 / Grid.z;
        const uint2 lastCell = uint2(GridSize.xy) - 1u;
        const uint tilesAcross = SunTilesAcross();
        float through = 1.0;
        float sunny = 0.0;
        uint tile = 0xFFFFFFFFu;
        float2 bounds = 0.0;
        [loop]
        for (float i = 0.0; i < GridSize.w; i += 1.0) {
            const float3 p = from + stride * i;
            const float inside = min(min(p.x, p.z), min(Grid.x - 1.0 - p.x, Grid.y - 1.0 - p.z));
            const float density =
                Fog.x * min(fall, 1.0) * saturate(comesFrom + comesStep * i) * saturate(1.0 + inside * 0.05);
            fall *= fallStep;
            const float left = through * exp(-density * dt);
            [branch]
            if (Sun.w > 0.0 && density > 0.0) {
                const uint2 cell = min(uint2(max(p.xz * perCell - 0.5, 0.0)), lastCell); // SunTileAt
                const uint at = (cell.y / (uint)kSunTile) * tilesAcross + cell.x / (uint)kSunTile;
                [branch]
                if (at != tile) {
                    bounds = SunBounds[at];
                    tile = at;
                }
                float lit = (p.y >= bounds.x + 1.01) ? 1.0 : 0.0;
                [branch]
                if (p.y < bounds.x + 1.01 && p.y > bounds.y - 1.01) {
                    lit = saturate((p.y - SunHeightAt(p.xz)) * 0.5 + 0.5);
                }
                sunny += lit * (through - left);
            }
            through = left;
        }
        const float whole = 1.0 - through;
        opacity = min(whole, Ambient.w);
        light = (shaded * whole + (sunlit - shaded) * sunny) * ((whole > 1.0e-5) ? opacity / whole : 0.0);
    }
    if (hazy) { // AddHaze
        const float haze = (1.0 - exp(-max(distance - Haze.z, 0.0) * Haze.x)) * Haze.w;
        light += (1.0 - opacity) * haze * horizon;
        opacity = 1.0 - (1.0 - opacity) * (1.0 - haze);
    }
}

void WideTerms(uint2 id, const bool tiles, const bool lean)
{
    if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) {
        return;
    }
    const uint index = id.y * (uint)BufferSize.z + id.x;
    float3 light;
    float opacity;
    float distance;
    if (lean) {
        SampleTermsLean(id, light, opacity, distance);
    } else {
        SampleTerms(id, tiles, light, opacity, distance);
    }
    AtmosphereTerms[index * 2] = float4(light, opacity);
    AtmosphereTerms[index * 2 + 1] = float4(distance, 0.0, 0.0, 0.0);
}

void PackedTerms(uint2 id, const bool tiles, const bool lean)
{
    if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) {
        return;
    }
    float3 light;
    float opacity;
    PackedTerm term;
    if (lean) {
        SampleTermsLean(id, light, opacity, term.distance);
    } else {
        SampleTerms(id, tiles, light, opacity, term.distance);
    }
    term.redGreen = f32tof16(light.r) | (f32tof16(light.g) << 16);
    term.blueOpacity = f32tof16(light.b) | (f32tof16(opacity) << 16);
    PackedTermsOut[id.y * (uint)BufferSize.z + id.x] = term;
}

[numthreads(8, 8, 1)]
void AtmosphereCS(uint3 id : SV_DispatchThreadID)
{
    WideTerms(id.xy, false, false);
}

[numthreads(8, 8, 1)]
void AtmosphereTilesCS(uint3 id : SV_DispatchThreadID)
{
    WideTerms(id.xy, true, false);
}

[numthreads(8, 8, 1)]
void AtmospherePackedCS(uint3 id : SV_DispatchThreadID)
{
    PackedTerms(id.xy, false, false);
}

[numthreads(8, 8, 1)]
void AtmospherePackedTilesCS(uint3 id : SV_DispatchThreadID)
{
    PackedTerms(id.xy, true, false);
}

[numthreads(8, 8, 1)]
void AtmosphereLeanCS(uint3 id : SV_DispatchThreadID)
{
    WideTerms(id.xy, true, true);
}

[numthreads(8, 8, 1)]
void AtmospherePackedLeanCS(uint3 id : SV_DispatchThreadID)
{
    PackedTerms(id.xy, true, true);
}

float VolumeHash(int3 c)
{
    uint h = (uint)c.x * 73856093u ^ (uint)c.y * 19349663u ^ (uint)c.z * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (h & 0xFFFFu) / 65535.0;
}

float VolumeNoise(float3 p)
{
    const float3 base = floor(p);
    const float3 f = p - base;
    const float3 w = f * f * (3.0 - 2.0 * f);
    const int3 c = int3(base);
    const float a = lerp(VolumeHash(c), VolumeHash(c + int3(1, 0, 0)), w.x);
    const float b = lerp(VolumeHash(c + int3(0, 1, 0)), VolumeHash(c + int3(1, 1, 0)), w.x);
    const float d = lerp(VolumeHash(c + int3(0, 0, 1)), VolumeHash(c + int3(1, 0, 1)), w.x);
    const float e = lerp(VolumeHash(c + int3(0, 1, 1)), VolumeHash(c + int3(1, 1, 1)), w.x);
    return lerp(lerp(a, b, w.y), lerp(d, e, w.y), w.z);
}

// Distance from the camera of the far side of depth slice `slice` (slice -1's far side is where the fog starts).
float SliceDistance(float slice)
{
    const float share = saturate((slice + 1.0) / Volume.z);
    return Range.x + (Eye.w - Range.x) * share * share;
}

uint CellIndex(uint3 cell)
{
    return (cell.z * (uint)Volume.y + cell.y) * (uint)Volume.x + cell.x;
}

float3 VolumeDirection(float2 uv)
{
    const float4 world = mul(float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.5, 1.0), InverseViewProjection);
    return normalize(world.xyz / world.w);
}

[numthreads(8, 8, 1)]
void FroxelCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)Volume.x || id.y >= (uint)Volume.y || id.z >= (uint)Volume.z) {
        return;
    }
    const float3 dir = VolumeDirection((float2(id.xy) + 0.5) / Volume.xy);
    const float tNear = SliceDistance(id.z - 1.0);
    const float tFar = SliceDistance(id.z);
    const float t = (tNear + tFar) * 0.5;
    const float3 p = Eye.xyz + dir * t;

    const float inside = min(min(p.x, p.z), min(Grid.x - 1.0 - p.x, Grid.y - 1.0 - p.z));
    const float underWater = (GridSize.z > -1.0e8 && p.y < GridSize.z) ? 0.0 : 1.0;
    const float3 wind = float3(0.6, 0.05, 0.3) * Range.z;
    const float drift = 1.0 + Range.w * (VolumeNoise((p + wind) / 28.0) * 1.4 - 0.7);
    // The height fog's density, then the same without the clear zone round the camera's focus: the dynamic lights
    // glow in that one, adding light but no opacity, so an explosion at the focus lights the air round it while the
    // ground and the units there stay clear.
    const float layer = Fog.x * exp(-max(p.y - Fog.y, 0.0) / Fog.z) * saturate(1.0 + inside / 20.0) * underWater *
                        max(drift, 0.0) * (p.y < Fog.w ? 1.0 : 0.0);
    const float density = layer * saturate((t - Range.x) / Range.y);

    const float g = SunColor.w;
    const float c = dot(Sun.xyz, dir);
    const float phase = (1.0 - g * g) / pow(max(1.0 + g * g - 2.0 * g * c, 1.0e-4), 1.5);
    const float lit = (Sun.w > 0.0) ? saturate((p.y - SunHeightAt(p.xz)) * 0.5 + 0.5) : 0.0;
    const float3 light = UnderSky(Ambient.rgb + SunColor.rgb * (phase * lit * Sun.w), dir);
    // {light scattered per unit, extinction per unit}; the dynamic lights' glow is added per sample (FroxelApplyCS).
    AtmosphereTerms[CellIndex(id)] = float4(light * density, density);
}

[numthreads(8, 8, 1)]
void FroxelIntegrateCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)Volume.x || id.y >= (uint)Volume.y) {
        return;
    }
    float3 light = 0.0;
    float transmittance = 1.0;
    const int depth = (int)Volume.z;
    [loop]
    for (int z = 0; z < depth; ++z) {
        const uint index = CellIndex(uint3(id.xy, z));
        const float4 cell = AtmosphereInput[index];
        const float dt = SliceDistance(z) - SliceDistance(z - 1.0);
        const float stepT = exp(-cell.a * dt);
        light += transmittance * (cell.a > 1.0e-7 ? cell.rgb / cell.a * (1.0 - stepT) : cell.rgb * dt);
        transmittance *= stepT;
        AtmosphereTerms[index] = float4(light, transmittance);
    }
}

// The summed volume at one cell column and a slice position (slice -1 is where the fog starts: nothing yet).
float4 VolumeColumn(int2 cell, float slice)
{
    const int last = (int)Volume.z - 1;
    const float s = clamp(slice, -1.0, (float)last);
    const int z0 = (int)floor(s);
    const float f = s - z0;
    const float4 nothing = float4(0.0, 0.0, 0.0, 1.0);
    const float4 a = z0 < 0 ? nothing : AtmosphereInput[CellIndex(uint3(cell, max(z0, 0)))];
    const float4 b = AtmosphereInput[CellIndex(uint3(cell, min(z0 + 1, last)))];
    return lerp(a, b, f);
}

[numthreads(8, 8, 1)]
void FroxelApplyCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) {
        return;
    }
    const uint index = id.y * (uint)BufferSize.z + id.x;
    const int2 pixel = int2(ViewRect.xy) + int2(id.xy) * 2;
    const float depth = SceneDepth.Load(int3(pixel, 0));
    const bool sky = depth <= 0.0 || depth >= 1.0;
    const float3 target = WorldPosition(pixel, sky ? 0.5 : depth);
    const float3 toTarget = target - Eye.xyz;
    const float3 dir = normalize(toTarget);
    float tEnd = sky ? Eye.w : min(length(toTarget), Eye.w);
    if (GridSize.z > -1.0e8 && dir.y < -1.0e-4 && Eye.y > GridSize.z) {
        tEnd = min(tEnd, (GridSize.z - Eye.y) / dir.y); // the water's surface hides what lies under it
    }
    const float distance = sky ? 1.0e9 : length(toTarget);
    // Nearer than the fog starts there is no fog (the slice below is -1), but the lights still glow: leaving here cut
    // their glow off along a hard line.
    if (tEnd <= Range.x && Volume.w < 0.5) {
        WriteTerms(index, 0.0, 0.0, dir, distance, sky, 0.0);
        return;
    }
    // Slice position of tEnd: the inverse of SliceDistance.
    const float share = sqrt(saturate((tEnd - Range.x) / max(Eye.w - Range.x, 1.0e-3)));
    const float slice = share * Volume.z - 1.0;
    const float2 local = (float2(pixel) + 1.0 - ViewRect.xy) / ViewRect.zw * Volume.xy - 0.5;
    const float2 base = floor(local);
    const float2 f = local - base;
    const int2 size = int2(Volume.xy);
    const int2 c0 = clamp(int2(base), int2(0, 0), size - 1);
    const int2 c1 = clamp(int2(base) + 1, int2(0, 0), size - 1);
    const float4 sum = lerp(lerp(VolumeColumn(c0, slice), VolumeColumn(int2(c1.x, c0.y), slice), f.x),
                            lerp(VolumeColumn(int2(c0.x, c1.y), slice), VolumeColumn(c1, slice), f.x), f.y);
    const float opacity = 1.0 - sum.a;
    const float capped = min(opacity, Ambient.w);
    const float3 light = sum.rgb * ((opacity > 1.0e-5) ? capped / opacity : 0.0);

    // The dynamic lights' glow along the ray up to the scene, in a haze of at least 30 % of the fog's base density
    // (the fog lies on the low ground; round an explosion on high ground the haze is its own dust and smoke). Each
    // light is a sphere whose glow falls off as (1 - r / radius)^2; the ray's chord through it is sampled at four
    // points. Added by the glow composite, not blended, so lit ground round an explosion still brightens.
    float3 glow = 0.0;
    const int count = (int)Volume.w;
    [loop]
    for (int i = 0; i < count; ++i) {
        const float4 at = Lights[i * 2];
        const float radius = max(at.w, 0.01);
        const float3 toLight = at.xyz - Eye.xyz;
        const float tc = dot(toLight, dir);
        const float3 closest = Eye.xyz + dir * tc;
        const float miss = length(at.xyz - closest);
        if (miss < radius) {
            const float chord = sqrt(radius * radius - miss * miss);
            const float t0 = max(tc - chord, 0.0);
            const float t1 = min(tc + chord, tEnd);
            if (t1 > t0) {
                const float stepLength = (t1 - t0) / 4.0;
                float sum = 0.0;
                [unroll]
                for (int k = 0; k < 4; ++k) {
                    const float3 q = Eye.xyz + dir * (t0 + (k + 0.5) * stepLength);
                    const float near = saturate(1.0 - length(q - at.xyz) / radius);
                    const float haze = max(Fog.x * exp(-max(q.y - Fog.y, 0.0) / Fog.z), Fog.x * 0.3);
                    sum += near * near * haze * stepLength;
                }
                glow += Lights[i * 2 + 1].rgb * sum * 4.0;
            }
        }
    }
    WriteTerms(index, light, capped, dir, distance, sky, glow);
}

// ren_AtmosphereVolume: the glow of FroxelApplyCS's second terms, blurred as the composite blurs the fog and added.
float4 AtmosphereGlowPS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const float2 at = (floor(position.xy) - ViewRect.xy) * 0.5;
    const int2 nearest = clamp(int2(at), int2(0, 0), size - 1);
    const float reference = AtmosphereInput[(nearest.y * (int)BufferSize.z + nearest.x) * 2 + 1].x;
    float3 total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(int2(floor(at)) + int2(x, y), int2(0, 0), size - 1);
            const float4 term = AtmosphereInput[(cell.y * (int)BufferSize.z + cell.x) * 2 + 1];
            const float2 d = at - float2(cell);
            const float near = saturate(1.0 - abs(term.x - reference) / (min(reference, 1.0e6) * 0.03 + 0.05));
            const float w = exp(-0.5 * dot(d, d)) * near + 1.0e-4;
            total += term.yzw * w;
            weight += w;
        }
    }
    const float3 glow = total / weight;
    if (max(glow.r, max(glow.g, glow.b)) <= 1.0e-3) {
        discard;
    }
    return float4(glow, 1.0);
}

float4 AtmosphereCompositeVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 AtmosphereCompositePS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const float2 local = floor(position.xy) - ViewRect.xy;
    const float2 at = local * 0.5;
    const int2 nearest = clamp(int2(at), int2(0, 0), size - 1);
    const float reference = AtmosphereInput[(nearest.y * (int)BufferSize.z + nearest.x) * 2 + 1].x;

    float4 total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(int2(floor(at)) + int2(x, y), int2(0, 0), size - 1);
            const uint slot = (cell.y * (int)BufferSize.z + cell.x) * 2;
            const float4 term = AtmosphereInput[slot];
            const float far = AtmosphereInput[slot + 1].x;
            const float2 d = at - float2(cell);
            const float near = saturate(1.0 - abs(far - reference) / (min(reference, 1.0e6) * 0.03 + 0.05));
            const float w = exp(-0.5 * dot(d, d)) * near + 1.0e-4;
            total += term * w;
            weight += w;
        }
    }
    const float4 sum = total / weight;
    if (sum.a <= 1.0e-4) {
        discard;
    }
    // Alpha blending gives colour * (1 - a) + rgb * a: the scattered light is rgb * a.
    return float4(clamp(sum.rgb / sum.a, 0.0, HazeColor.w), sum.a);
}

// AtmosphereCompositePS over packed terms: the same sixteen samples and weights, each sample read once, the Gaussian as
// the product of its two axes.
float4 AtmosphereCompositePackedPS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const float2 at = (floor(position.xy) - ViewRect.xy) * 0.5;
    const int2 base = int2(floor(at));
    int2 cells[4];
    float2 gauss[4];
    [unroll]
    for (int i = 0; i < 4; ++i) {
        cells[i] = clamp(base + i - 1, int2(0, 0), size - 1);
        const float2 d = at - float2(cells[i]);
        gauss[i] = exp(-0.5 * d * d);
    }
    // the sample the pixel lies in decides how far away it is
    const float reference = PackedTermsIn[cells[1].y * (int)BufferSize.z + cells[1].x].distance;
    const float perUnit = 1.0 / (min(reference, 1.0e6) * 0.03 + 0.05);
    float4 total = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = 0; y < 4; ++y) {
        [unroll]
        for (int x = 0; x < 4; ++x) {
            const PackedTerm term = PackedTermsIn[cells[y].y * (int)BufferSize.z + cells[x].x];
            const float near = saturate(1.0 - abs(term.distance - reference) * perUnit);
            const float w = gauss[x].x * gauss[y].y * near + 1.0e-4;
            total += f16tof32(uint4(term.redGreen, term.redGreen >> 16, term.blueOpacity, term.blueOpacity >> 16)) * w;
            weight += w;
        }
    }
    const float4 sum = total / weight;
    if (sum.a <= 1.0e-4) {
        discard;
    }
    return float4(clamp(sum.rgb / sum.a, 0.0, HazeColor.w), sum.a);
}
)hlsl";

  /**
   * ren_AtmosphereQuads: goes after QuadShare.h's helpers and the source above.
   */
  inline constexpr char kAtmosphereQuadsShaderSource[] = R"hlsl(
// AtmosphereCompositePS for a view at even pixels: the sixteen samples are the same for a block of 2x2 pixels, so each
// pixel reads four of them, weighs them for the whole block, and the block adds up.
float4 AtmosphereCompositeInQuadsPS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const uint2 place = uint2(position.xy) & 1u;
    const float2 turn = QuadTurn(place);
    // the sample the block's four pixels lie in decides how far away they are; read by each, as the sky's is too large
    // to trade
    const int2 base = (int2(position.xy) - int2(ViewRect.xy)) >> 1;
    const int2 nearest = clamp(base, int2(0, 0), size - 1);
    const float reference = AtmosphereInput[(nearest.y * (int)BufferSize.z + nearest.x) * 2 + 1].x;
    const float perUnit = 1.0 / (min(reference, 1.0e6) * 0.03 + 0.05);

    const int2 first = base - 1 + int2(place) * 2;
    const int2 columns = clamp(first.x + int2(0, 1), 0, size.x - 1);
    const int2 rows = clamp(first.y + int2(0, 1), 0, size.y - 1);
    // what each counts by its distance from the block's two columns and two rows of pixels, this pixel's own first
    float2 byColumn[2];
    float2 byRow[2];
    [unroll]
    for (uint side = 0; side < 2; ++side) {
        const float2 at = float2(base) + float2(place ^ side) * 0.5;
        const float2 dx = at.x - float2(columns);
        const float2 dy = at.y - float2(rows);
        byColumn[side] = exp(-0.5 * dx * dx);
        byRow[side] = exp(-0.5 * dy * dy);
    }

    float4 sums[4];
    float4 weights = 0.0; // in QuadTotal's order
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        sums[k] = 0.0;
    }
    [unroll]
    for (uint y = 0; y < 2; ++y) {
        [unroll]
        for (uint x = 0; x < 2; ++x) {
            const uint slot = (rows[y] * (int)BufferSize.z + columns[x]) * 2;
            const float4 term = AtmosphereInput[slot];
            const float near = saturate(1.0 - abs(AtmosphereInput[slot + 1].x - reference) * perUnit);
            [unroll]
            for (uint to = 0; to < 4; ++to) {
                const float w = byColumn[to & 1][x] * byRow[to >> 1][y] * near + 1.0e-4;
                sums[to] += term * w;
                weights[to] += w;
            }
        }
    }
    const float4 total = QuadTotal(sums, turn);
    const float2 upright = weights.xy + QuadUnder(weights.zwzw, turn).xy;
    const float weight = upright.x + QuadBeside(upright.yyyy, turn).x;
    const float4 sum = total / weight;
    if (sum.a <= 1.0e-4) {
        discard;
    }
    return float4(clamp(sum.rgb / sum.a, 0.0, HazeColor.w), sum.a);
}

float4 UnpackedTerm(PackedTerm term)
{
    return f16tof32(uint4(term.redGreen, term.redGreen >> 16, term.blueOpacity, term.blueOpacity >> 16));
}

// The same over packed terms. A sample counts for a pixel by its column times its row, so each row is added up for the
// block's two columns first, and the two rows then for its four pixels.
float4 AtmosphereCompositePackedInQuadsPS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const uint2 place = uint2(position.xy) & 1u;
    const float2 turn = QuadTurn(place);
    const int2 base = (int2(position.xy) - int2(ViewRect.xy)) >> 1;
    const int2 nearest = clamp(base, int2(0, 0), size - 1);
    const float reference = PackedTermsIn[nearest.y * (int)BufferSize.z + nearest.x].distance;
    const float perUnit = 1.0 / (min(reference, 1.0e6) * 0.03 + 0.05);

    const int2 first = base - 1 + int2(place) * 2;
    const int2 columns = clamp(first.x + int2(0, 1), 0, size.x - 1);
    const int2 rows = clamp(first.y + int2(0, 1), 0, size.y - 1);
    const float4 at = float2(base).xyxy + float4(float2(place), float2(place ^ 1u)) * 0.5; // this pixel's, the others'
    float4 dx = at.xxzz - float2(columns).xyxy;
    float4 dy = at.yyww - float2(rows).xyxy;
    dx = exp(-0.5 * dx * dx);
    dy = exp(-0.5 * dy * dy);

    float4 own[2];    // a row's sum for this pixel's column, and for the column beside it
    float4 beside[2];
    float4 weights[2];
    float4 every = 0.0;
    [unroll]
    for (uint y = 0; y < 2; ++y) {
        const PackedTerm left = PackedTermsIn[rows[y] * (int)BufferSize.z + columns.x];
        const PackedTerm right = PackedTermsIn[rows[y] * (int)BufferSize.z + columns.y];
        const float4 a = UnpackedTerm(left);
        const float4 b = UnpackedTerm(right);
        const float2 near = saturate(1.0 - abs(float2(left.distance, right.distance) - reference) * perUnit);
        const float4 w = dx * near.xyxy;
        own[y] = a * w.x + b * w.y;
        beside[y] = a * w.z + b * w.w;
        weights[y] = float4(w.x + w.y, w.z + w.w, 0.0, 0.0);
        every += a + b;
    }
    every *= 1.0e-4; // what a sample at another distance counts, so the weights are never all 0
    float4 sums[4];
    sums[0] = own[0] * dy.x + own[1] * dy.y + every;
    sums[1] = beside[0] * dy.x + beside[1] * dy.y + every;
    sums[2] = own[0] * dy.z + own[1] * dy.w + every;
    sums[3] = beside[0] * dy.z + beside[1] * dy.w + every;
    const float4 weight4 =
        float4(weights[0].xy * dy.x + weights[1].xy * dy.y, weights[0].xy * dy.z + weights[1].xy * dy.w) + 4.0e-4;

    const float4 total = QuadTotal(sums, turn);
    const float2 upright = weight4.xy + QuadUnder(weight4.zwzw, turn).xy;
    const float weight = upright.x + QuadBeside(upright.yyyy, turn).x;
    const float4 sum = total / weight;
    if (sum.a <= 1.0e-4) {
        discard;
    }
    return float4(clamp(sum.rgb / sum.a, 0.0, HazeColor.w), sum.a);
}

// exp(-0.5 * d * d) for a pixel's own two columns (or rows) of samples, then for those two seen from the pixel beside
// it: from the block's first pixel they lie 1 and 0 samples away, from its second 0.5 and 1.5.
float4 RowWeights(uint place, int base, int2 cells, int count)
{
    float4 weights = place == 0u ? float4(0.60653066, 1.0, 0.32465247, 0.88249690)
                                 : float4(0.88249690, 0.32465247, 0.60653066, 0.13533528);
    [branch]
    if (base < 1 || base > count - 3) { // the view's edge: a sample past it is the last one again
        const float2 at = float(base) + float2(place, place ^ 1u) * 0.5;
        const float4 d = at.xxyy - float2(cells).xyxy;
        weights = exp(-0.5 * d * d);
    }
    return weights;
}

// ren_LightFuse: AtmosphereCompositePackedInQuadsPS with the weights of the view's inside known beforehand, and whole
// rows traded across a block before they are added up, so a sum changes hands three times in place of six. The sample
// the block lies in always counts, so the others need no least weight.
float4 AtmosphereCompositePackedByRowsPS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(BufferSize.xy);
    const uint2 place = uint2(position.xy) & 1u;
    const float2 turn = QuadTurn(place);
    const int2 base = (int2(position.xy) - int2(ViewRect.xy)) >> 1;
    const int2 nearest = clamp(base, int2(0, 0), size - 1);
    const float reference = PackedTermsIn[nearest.y * (int)BufferSize.z + nearest.x].distance;
    const float perUnit = 1.0 / (min(reference, 1.0e6) * 0.03 + 0.05);

    const int2 first = base - 1 + int2(place) * 2;
    const int2 columns = clamp(first.x + int2(0, 1), 0, size.x - 1);
    const int2 rows = clamp(first.y + int2(0, 1), 0, size.y - 1);
    const float4 dx = RowWeights(place.x, base.x, columns, size.x);
    const float4 dy = RowWeights(place.y, base.y, rows, size.y);

    float4 row[2]; // all four samples of this pixel's two rows, for its own column
    float2 rowWeights = 0.0;
    [unroll]
    for (uint y = 0; y < 2; ++y) {
        const PackedTerm left = PackedTermsIn[rows[y] * (int)BufferSize.z + columns.x];
        const PackedTerm right = PackedTermsIn[rows[y] * (int)BufferSize.z + columns.y];
        const float4 a = UnpackedTerm(left);
        const float4 b = UnpackedTerm(right);
        const float2 near = saturate(1.0 - abs(float2(left.distance, right.distance) - reference) * perUnit);
        const float4 w = dx * near.xyxy;
        row[y] = a * w.x + b * w.y + QuadBeside(a * w.z + b * w.w, turn);
        rowWeights[y] = w.x + w.y + QuadBeside((w.z + w.w).xxxx, turn).x;
    }
    const float4 total = row[0] * dy.x + row[1] * dy.y + QuadUnder(row[0] * dy.z + row[1] * dy.w, turn);
    const float weight = dot(rowWeights, dy.xy) + QuadUnder(dot(rowWeights, dy.zw).xxxx, turn).x;
    const float4 sum = total / weight;
    if (sum.a <= 1.0e-4) {
        discard;
    }
    return float4(clamp(sum.rgb / sum.a, 0.0, HazeColor.w), sum.a);
}
)hlsl";
} // namespace moho
