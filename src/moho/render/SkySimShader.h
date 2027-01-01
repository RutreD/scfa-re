// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for `ren_SkySim` (SkySim.h): a computed sky. Light scattered by air (Rayleigh), haze (Mie) and absorbed by
// ozone, in the look-up-table form of S. Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering
// Technique" (EGSR 2020), with the transmittance mapping of E. Bruneton, "Precomputed Atmospheric Scattering"
// (2008). Distances are in kilometres on an Earth-sized planet; the camera stands a fixed height over the ground.
//  - `TransmittanceCS` (once per device): light left after a straight path from a height to the top of the air,
//    per height and zenith angle.
//  - `MultiScatterCS` (once per device): the light that reaches a point after scattering more than once, per height
//    and sun zenith angle, as the geometric series of the second order (Hillaire's isotropic approximation).
//  - `SkyViewCS` (when the sun moves): the sky's light per view zenith angle and azimuth from the sun, marched once.
//  - `HorizonCS` (when the light changes, every 50 ms under clouds): the sky just over the horizon in 32
//    directions, as `SkyPS` shows it, for the atmosphere's distance haze.
//  - `SkyVS`/`SkyPS`: per pixel, the sky-view table along the pixel's direction, the sun's disc, a brightness that
//    puts the zenith at the map's own sky colour, and a tint towards the map's sky and horizon colours.
// Tables are structured buffers of float4 read with manual bilinear filtering.

#include "moho/render/SunDiscShader.h"
#include "moho/render/SunShadowHlsl.h"

namespace moho
{
  inline constexpr char kSkySimShaderSource[] = R"hlsl(
cbuffer SkySimConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position (EyeRelative.h)
    float4 ViewRect;    // origin and size of the view, in target pixels
    float4 Sun;         // direction towards the sun (y up), then the sun's angular radius (radians)
    float4 SkyColor;    // the map's zenith colour (display values), then the tint towards the map's colours (0..1)
    float4 HorizonColor;// the map's horizon colour (display values), then the brightness multiplier
    float4 Output;      // 1: the frame is floating point (ren_Hdr); clouds on; time in seconds; cloud coverage
    float4 Clouds;      // cloud steps, density per km, layer bottom and top over the ground (km)
    float4 World;       // the camera's place on the map in km (x, z), so the clouds stay put as it moves; its height in
                        // world units; the cloud shadows' strength (0..1)
    float4 SunTint;     // the map's sun colour, brightest channel 1, for the clouds' sunlit side; 1 when places without
                        // cloud are left out (ren_CloudsSkipEmpty)
    row_major float4x4 ShadowMatrix; // cloud shadows: world to the sun's clip space, the effects' ShadowMatrix
    float4 ShadowParams;             // 1 when ShadowMap holds this frame's sun shadow; the sun's share of the light on
                                     // open level ground (0..1); unused, unused
    float4 ShadowCascades[9];        // the effects' scfa_ShadowCascades (scfa/gal/effects/ShadowCascades.h)
    float4 Eye;                      // the camera's world position, then unused
    float4 Disc;     // where the sun's disc is drawn (ren_SunDisc: lower than the sun stands), how much of it shows
    float4 DiscLook; // what to add to a direction's height for the air the disc's light came through; 0 the plain disc,
                     // 1 ren_SunDisc's sun, 2 its moon; how far the clouds open round it (0..1); unused
};

RWStructuredBuffer<float4> Out0 : register(u0);
RWStructuredBuffer<float4> Out1 : register(u1);
StructuredBuffer<float4> TransmittanceTable : register(t0);
StructuredBuffer<float4> MultiScatterTable : register(t1);
StructuredBuffer<float4> SkyViewTable : register(t2);
StructuredBuffer<float4> NoiseVolume : register(t3); // kNoiseSize^3: shape, detail, most shape in the cell, unused
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6); // the bound depth, for the cloud shadows
)hlsl" SCFA_MESH_SUN_SEEN_HLSL SCFA_SUN_DISC_HLSL R"hlsl(

static const float kPi = 3.14159265;
static const float kBottom = 6360.0;     // planet radius, km
static const float kTop = 6460.0;        // top of the air, km
static const float kCameraHeight = 0.5;  // km over the ground
static const float3 kRayleighScattering = float3(5.802, 13.558, 33.1) * 1.0e-3;
static const float kRayleighHeight = 8.0;
static const float kMieScattering = 3.996e-3;
static const float kMieExtinction = 4.40e-3;
static const float kMieHeight = 1.2;
static const float kMieG = 0.8;
static const float3 kOzoneAbsorption = float3(0.650, 1.881, 0.085) * 1.0e-3;
static const float3 kGroundAlbedo = float3(0.3, 0.3, 0.3);

static const uint2 kTransmittanceSize = uint2(256, 64);
static const uint2 kMultiScatterSize = uint2(32, 32);
static const uint2 kSkyViewSize = uint2(192, 108);
static const uint kNoiseSize = 64;

struct Medium
{
    float3 scattering; // Rayleigh + Mie
    float3 extinction;
    float3 rayleigh;
    float mie;
};

Medium SampleMedium(float height)
{
    Medium m;
    const float rayleighDensity = exp(-height / kRayleighHeight);
    const float mieDensity = exp(-height / kMieHeight);
    const float ozoneDensity = max(0.0, 1.0 - abs(height - 25.0) / 15.0);
    m.rayleigh = kRayleighScattering * rayleighDensity;
    m.mie = kMieScattering * mieDensity;
    m.scattering = m.rayleigh + m.mie;
    m.extinction = m.rayleigh + kMieExtinction * mieDensity + kOzoneAbsorption * ozoneDensity;
    return m;
}

// Distance along a ray from `origin` (relative to the planet's centre) to a sphere of `radius`: the nearer hit in
// front, or -1.
float RaySphere(float3 origin, float3 dir, float radius)
{
    const float b = dot(origin, dir);
    const float c = dot(origin, origin) - radius * radius;
    const float d = b * b - c;
    if (d < 0.0) {
        return -1.0;
    }
    const float s = sqrt(d);
    const float t0 = -b - s;
    const float t1 = -b + s;
    if (t0 >= 0.0) {
        return t0;
    }
    return t1 >= 0.0 ? t1 : -1.0;
}

float4 TableBilinear(StructuredBuffer<float4> table, uint2 size, float2 uv)
{
    const float2 at = clamp(uv, 0.0, 1.0) * float2(size - 1);
    const uint2 c0 = min(uint2(at), size - 1);
    const uint2 c1 = min(c0 + 1, size - 1);
    const float2 f = at - float2(c0);
    const float4 a = table[c0.y * size.x + c0.x];
    const float4 b = table[c0.y * size.x + c1.x];
    const float4 c = table[c1.y * size.x + c0.x];
    const float4 d = table[c1.y * size.x + c1.x];
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Bruneton's mapping of (radius, cos zenith) to the transmittance table.
float2 TransmittanceUv(float r, float mu)
{
    const float h = sqrt(kTop * kTop - kBottom * kBottom);
    const float rho = sqrt(max(0.0, r * r - kBottom * kBottom));
    const float disc = r * r * (mu * mu - 1.0) + kTop * kTop;
    const float d = max(0.0, -r * mu + sqrt(max(disc, 0.0)));
    const float dMin = kTop - r;
    const float dMax = rho + h;
    return float2((d - dMin) / (dMax - dMin), rho / h);
}

void TransmittanceParams(float2 uv, out float r, out float mu)
{
    const float h = sqrt(kTop * kTop - kBottom * kBottom);
    const float rho = h * uv.y;
    r = sqrt(rho * rho + kBottom * kBottom);
    const float dMin = kTop - r;
    const float dMax = rho + h;
    const float d = dMin + uv.x * (dMax - dMin);
    mu = d == 0.0 ? 1.0 : (h * h - rho * rho - d * d) / (2.0 * r * d);
    mu = clamp(mu, -1.0, 1.0);
}

float3 Transmittance(float r, float mu)
{
    return TableBilinear(TransmittanceTable, kTransmittanceSize, TransmittanceUv(r, mu)).rgb;
}

float3 MultiScatter(float r, float mu)
{
    const float2 uv = float2(mu * 0.5 + 0.5, (r - kBottom) / (kTop - kBottom));
    return TableBilinear(MultiScatterTable, kMultiScatterSize, uv).rgb;
}

float RayleighPhase(float c)
{
    return 3.0 / (16.0 * kPi) * (1.0 + c * c);
}

float MiePhase(float c)
{
    // Cornette-Shanks.
    const float g = kMieG;
    const float k = 3.0 / (8.0 * kPi) * (1.0 - g * g) / (2.0 + g * g);
    return k * (1.0 + c * c) / pow(max(1.0 + g * g - 2.0 * g * c, 1.0e-4), 1.5);
}

[numthreads(8, 8, 1)]
void TransmittanceCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kTransmittanceSize.x || id.y >= kTransmittanceSize.y) {
        return;
    }
    const float2 uv = float2(id.xy) / float2(kTransmittanceSize - 1);
    float r;
    float mu;
    TransmittanceParams(uv, r, mu);
    const float3 origin = float3(0.0, r, 0.0);
    const float3 dir = float3(sqrt(max(0.0, 1.0 - mu * mu)), mu, 0.0);
    const float end = max(RaySphere(origin, dir, kTop), 0.0);
    const int steps = 40;
    const float dt = end / steps;
    float3 depth = 0.0;
    for (int i = 0; i < steps; ++i) {
        const float3 p = origin + dir * ((i + 0.5) * dt);
        depth += SampleMedium(length(p) - kBottom).extinction * dt;
    }
    Out0[id.y * kTransmittanceSize.x + id.x] = float4(exp(-depth), 1.0);
}

// Second-order light and the share of light scattered again, over 64 directions, for one height and sun angle.
[numthreads(8, 8, 1)]
void MultiScatterCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kMultiScatterSize.x || id.y >= kMultiScatterSize.y) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5) / float2(kMultiScatterSize);
    const float sunMu = uv.x * 2.0 - 1.0;
    const float r = kBottom + max(uv.y * (kTop - kBottom), 0.01);
    const float3 origin = float3(0.0, r, 0.0);
    const float3 sun = float3(sqrt(max(0.0, 1.0 - sunMu * sunMu)), sunMu, 0.0);
    const float isotropic = 1.0 / (4.0 * kPi);

    float3 second = 0.0;
    float3 share = 0.0;
    const int rows = 8;
    for (int i = 0; i < rows * rows; ++i) {
        const float a = ((i % rows) + 0.5) / rows;
        const float b = ((i / rows) + 0.5) / rows;
        const float theta = acos(1.0 - 2.0 * b);
        const float phi = 2.0 * kPi * a;
        const float3 dir = float3(sin(theta) * cos(phi), cos(theta), sin(theta) * sin(phi));

        const float ground = RaySphere(origin, dir, kBottom);
        const float top = RaySphere(origin, dir, kTop);
        const float end = ground > 0.0 ? ground : max(top, 0.0);
        const int steps = 20;
        const float dt = end / steps;
        float3 throughput = 1.0;
        float3 light = 0.0;
        float3 scattered = 0.0;
        for (int s = 0; s < steps; ++s) {
            const float3 p = origin + dir * ((s + 0.5) * dt);
            const float pr = length(p);
            const Medium m = SampleMedium(pr - kBottom);
            const float3 up = p / pr;
            const float3 toSun = Transmittance(pr, dot(up, sun));
            const float shadow = RaySphere(p, sun, kBottom) > 0.0 ? 0.0 : 1.0;
            const float3 stepT = exp(-m.extinction * dt);
            const float3 integral = (1.0 - stepT) / max(m.extinction, 1.0e-7);
            light += throughput * integral * m.scattering * toSun * shadow * isotropic;
            scattered += throughput * integral * m.scattering;
            throughput *= stepT;
        }
        if (ground > 0.0) {
            const float3 p = origin + dir * ground;
            const float3 up = normalize(p);
            const float3 toSun = Transmittance(kBottom, dot(up, sun));
            light += throughput * toSun * saturate(dot(up, sun)) * kGroundAlbedo / kPi;
        }
        second += light / (rows * rows);
        share += scattered * isotropic * 4.0 * kPi / (rows * rows);
    }
    Out1[id.y * kMultiScatterSize.x + id.x] = float4(second / (1.0 - min(share, 0.99)), 1.0);
}

// The sky-view table: rows are view zenith angles, packed towards the horizon; columns the azimuth away from the
// sun, 0 to pi (the sky is symmetric about the sun's vertical plane), packed towards the sun.
float2 SkyViewAngles(float2 uv)
{
    const float r = kBottom + kCameraHeight;
    const float horizonCos = sqrt(r * r - kBottom * kBottom) / r;
    const float beta = acos(horizonCos);
    const float horizonAngle = kPi - beta;
    float zenith;
    if (uv.y < 0.5) {
        const float a = 1.0 - 2.0 * uv.y;
        zenith = horizonAngle * (1.0 - a * a);
    } else {
        const float c = 2.0 * uv.y - 1.0;
        zenith = horizonAngle + beta * c * c;
    }
    return float2(zenith, kPi * uv.x * uv.x);
}

float2 SkyViewUv(float3 dir, float3 sun)
{
    const float r = kBottom + kCameraHeight;
    const float horizonCos = sqrt(r * r - kBottom * kBottom) / r;
    const float beta = acos(horizonCos);
    const float horizonAngle = kPi - beta;
    const float zenith = acos(clamp(dir.y, -1.0, 1.0));
    float v;
    if (zenith < horizonAngle) {
        v = (1.0 - sqrt(max(0.0, 1.0 - zenith / horizonAngle))) * 0.5;
    } else {
        v = (sqrt(saturate((zenith - horizonAngle) / beta)) + 1.0) * 0.5;
    }
    const float2 flatDir = dir.xz;
    const float2 flatSun = sun.xz;
    const float lengths = length(flatDir) * length(flatSun);
    const float cosAzimuth = lengths > 1.0e-6 ? clamp(dot(flatDir, flatSun) / lengths, -1.0, 1.0) : 1.0;
    const float u = sqrt(acos(cosAzimuth) / kPi);
    return float2(u, v);
}

[numthreads(8, 8, 1)]
void SkyViewCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kSkyViewSize.x || id.y >= kSkyViewSize.y) {
        return;
    }
    const float2 uv = float2(id.xy) / float2(kSkyViewSize - 1);
    const float2 angles = SkyViewAngles(uv);
    const float r = kBottom + kCameraHeight;
    const float3 origin = float3(0.0, r, 0.0);
    const float sunMu = clamp(Sun.y, -1.0, 1.0);
    const float3 sun = float3(sqrt(max(0.0, 1.0 - sunMu * sunMu)), sunMu, 0.0);
    const float3 dir = float3(sin(angles.x) * cos(angles.y), cos(angles.x), sin(angles.x) * sin(angles.y));

    const float ground = RaySphere(origin, dir, kBottom);
    const float top = RaySphere(origin, dir, kTop);
    const float end = ground > 0.0 ? ground : max(top, 0.0);
    const float c = dot(dir, sun);
    const float rayleighPhase = RayleighPhase(c);
    const float miePhase = MiePhase(c);
    const int steps = 32;
    float3 throughput = 1.0;
    float3 light = 0.0;
    float previous = 0.0;
    for (int s = 0; s < steps; ++s) {
        // Steps grow with distance: the near air matters most.
        const float tNext = end * ((s + 1.0) / steps) * ((s + 1.0) / steps);
        const float t = (previous + tNext) * 0.5;
        const float dt = tNext - previous;
        previous = tNext;
        const float3 p = origin + dir * t;
        const float pr = length(p);
        const Medium m = SampleMedium(pr - kBottom);
        const float3 up = p / pr;
        const float upSun = dot(up, sun);
        const float3 toSun = Transmittance(pr, upSun);
        const float shadow = RaySphere(p, sun, kBottom) > 0.0 ? 0.0 : 1.0;
        const float3 source = toSun * shadow * (m.rayleigh * rayleighPhase + m.mie * miePhase) +
                              MultiScatter(pr, upSun) * m.scattering;
        const float3 stepT = exp(-m.extinction * dt);
        light += throughput * source * (1.0 - stepT) / max(m.extinction, 1.0e-7);
        throughput *= stepT;
    }
    Out0[id.y * kSkyViewSize.x + id.x] = float4(light, 1.0);
}

// A tiling value-noise volume: hash of the lattice point wrapped to the period, smoothly interpolated.
float LatticeHash(uint3 c, uint period)
{
    c %= period;
    uint h = c.x * 73856093u ^ c.y * 19349663u ^ c.z * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return (h & 0xFFFFu) / 65535.0;
}

float ValueNoise(float3 p, uint period)
{
    const float3 base = floor(p);
    const float3 f = p - base;
    const float3 w = f * f * (3.0 - 2.0 * f);
    const uint3 c = uint3(base);
    const float a = lerp(LatticeHash(c, period), LatticeHash(c + uint3(1, 0, 0), period), w.x);
    const float b = lerp(LatticeHash(c + uint3(0, 1, 0), period), LatticeHash(c + uint3(1, 1, 0), period), w.x);
    const float d = lerp(LatticeHash(c + uint3(0, 0, 1), period), LatticeHash(c + uint3(1, 0, 1), period), w.x);
    const float e = lerp(LatticeHash(c + uint3(0, 1, 1), period), LatticeHash(c + uint3(1, 1, 1), period), w.x);
    return lerp(lerp(a, b, w.y), lerp(d, e, w.y), w.z);
}

float Fbm(float3 p, uint period, int octaves)
{
    float sum = 0.0;
    float amplitude = 0.5;
    float total = 0.0;
    for (int i = 0; i < octaves; ++i) {
        sum += ValueNoise(p, period) * amplitude;
        total += amplitude;
        amplitude *= 0.5;
        p *= 2.0;
        period *= 2;
    }
    return sum / total;
}

// Once per device: the noise volume the clouds read (u1). Shape: value noise from 4 cells across, mixed with a
// billowy layer (1 - |2n - 1|) from 8; detail: 3 octaves from 16 cells across.
[numthreads(4, 4, 4)]
void NoiseCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kNoiseSize || id.y >= kNoiseSize || id.z >= kNoiseSize) {
        return;
    }
    const float3 p = float3(id) / kNoiseSize;
    const float shape = Fbm(p * 4.0, 4, 4);
    const float billow = 1.0 - abs(2.0 * Fbm(p * 8.0, 8, 3) - 1.0);
    const float detail = Fbm(p * 16.0, 16, 3);
    Out1[(id.z * kNoiseSize + id.y) * kNoiseSize + id.x] = float4(lerp(shape, billow, 0.35), detail, 0.0, 0.0);
}

// Once per device, after NoiseCS (u1): the most shape at the eight corners of the cell that starts at each point.
[numthreads(4, 4, 4)]
void NoiseCellsCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kNoiseSize || id.y >= kNoiseSize || id.z >= kNoiseSize) {
        return;
    }
    float most = 0.0;
    [unroll]
    for (uint corner = 0; corner < 8; ++corner) {
        const uint3 c = (id + uint3(corner & 1u, (corner >> 1) & 1u, corner >> 2)) % kNoiseSize;
        most = max(most, Out1[(c.z * kNoiseSize + c.y) * kNoiseSize + c.x].x);
    }
    Out1[(id.z * kNoiseSize + id.y) * kNoiseSize + id.x].z = most;
}

float4 NoiseTexel(uint3 c)
{
    return NoiseVolume[(c.z * kNoiseSize + c.y) * kNoiseSize + c.x];
}

// p in volume periods; trilinear over the wrapped volume.
float4 NoiseAt(float3 p)
{
    const float3 at = frac(p) * kNoiseSize;
    const uint3 c0 = min(uint3(at), kNoiseSize - 1);
    const uint3 c1 = (c0 + 1) % kNoiseSize;
    const float3 f = at - float3(c0);
    const float4 a = lerp(NoiseTexel(c0), NoiseTexel(uint3(c1.x, c0.y, c0.z)), f.x);
    const float4 b = lerp(NoiseTexel(uint3(c0.x, c1.y, c0.z)), NoiseTexel(uint3(c1.x, c1.y, c0.z)), f.x);
    const float4 d = lerp(NoiseTexel(uint3(c0.x, c0.y, c1.z)), NoiseTexel(uint3(c1.x, c0.y, c1.z)), f.x);
    const float4 e = lerp(NoiseTexel(uint3(c0.x, c1.y, c1.z)), NoiseTexel(c1), f.x);
    return lerp(lerp(a, b, f.y), lerp(d, e, f.y), f.z);
}

// The noise is read through a fixed rotation (and squashed vertically): value noise has planes of lattice
// points, and a horizontal plane seen edge-on from a low camera showed as stripes along the horizon.
static const float3x3 kTurn = float3x3(0.8660, 0.3536, -0.3536, -0.2500, 0.9186, 0.3062, 0.4330, -0.1768, 0.8839);

float3 CloudWind()
{
    return float3(0.012, 0.0, 0.006) * Output.z; // km per second
}

// How much of the noise counts at a height (km over the ground): less near the layer's bottom and top.
float CloudProfile(float height)
{
    const float heightShare = saturate((height - Clouds.z) / max(Clouds.w - Clouds.z, 0.01));
    return saturate(heightShare * 5.0) * saturate((1.0 - heightShare) * 2.5);
}

float3 CloudNoisePlace(float3 p)
{
    const float3 q = mul(kTurn, (p + CloudWind()) * float3(1.0, 2.0, 1.0));
    return q / 14.0;
}

// How far a point (km; y over the ground) lies inside a cloud's shape: under 0 outside, over 1 deep in it.
float CloudShape(float3 p)
{
    const float4 n = NoiseAt(CloudNoisePlace(p));
    const float coverage = saturate(Output.w);
    return (n.x * CloudProfile(p.y) - (1.0 - coverage)) / max(coverage, 0.05);
}

// ren_CloudsSkipEmpty: whether noise of at most `most` makes no cloud at a height (a little over it, for rounding).
bool CloudIsNone(float most, float height)
{
    return most * CloudProfile(height) * 1.0001 <= 1.0 - saturate(Output.w);
}

// How much thinner the clouds are along the ray being marched, for the opening round the sun.
static float gOpening = 0.0;

// Cloud density per km at a point; the detail erodes only where the shape has density.
float CloudDensity(float3 p, bool detail)
{
    [branch]
    if (SunTint.w > 0.5) {
        if (CloudIsNone(1.0, p.y)) {
            return 0.0;
        }
        if (CloudIsNone(NoiseTexel(min(uint3(frac(CloudNoisePlace(p)) * kNoiseSize), kNoiseSize - 1)).z, p.y)) {
            return 0.0;
        }
    }
    float shape = saturate(CloudShape(p) - gOpening);
    if (detail) {
        if (shape > 0.0) {
            const float4 fine = NoiseAt(mul(kTurn, p + CloudWind() * 1.6) / 3.0);
            shape = saturate(shape - (1.0 - shape) * fine.y * 0.6);
        }
    }
    return shape * Clouds.y;
}

float HenyeyGreenstein(float c, float g)
{
    return (1.0 - g * g) / (4.0 * kPi * pow(max(1.0 + g * g - 2.0 * g * c, 1.0e-4), 1.5));
}

// The clouds along `dir` from the camera: rgb the light scattered towards the camera, w the light let through.
float4 MarchClouds(float3 dir, float3 sun, float3 sunLight, float3 ambient, float2 pixel)
{
    if (dir.y < 0.02) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float tEnter = (Clouds.z - kCameraHeight) / dir.y;
    const float reach = 60.0;
    if (tEnter > reach) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }
    const float tExit = min((Clouds.w - kCameraHeight) / dir.y, min(tEnter + 15.0, reach));
    // ren_SunDiscGap: the clouds wear thin towards the disc, whole again 14 degrees from it.
    const float fromDisc = length(dir - normalize(Disc.xyz));
    gOpening = 1.3 * DiscLook.z * (1.0 - smoothstep(0.05, 0.25, fromDisc));
    const int steps = clamp((int)Clouds.x, 4, 64);
    const float dt = (tExit - tEnter) / steps;
    // A 4x4 ordered offset per pixel: even steps show as stripes along the layer, random ones as grain.
    static const float kBayer[16] = { 0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0 };
    const uint2 cell = uint2(pixel) & 3u;
    const float jitter = (kBayer[cell.y * 4u + cell.x] + 0.5) / 16.0;
    const float c = dot(dir, sun);
    const float phase = lerp(HenyeyGreenstein(c, -0.25), HenyeyGreenstein(c, 0.65), 0.6);
    float transmittance = 1.0;
    float3 light = 0.0;
    [loop]
    for (int i = 0; i < steps; ++i) {
        const float t = tEnter + (i + jitter) * dt;
        const float3 p = float3(World.x, kCameraHeight, World.y) + dir * t;
        const float density = CloudDensity(p, true);
        if (density > 0.0) {
            // The sun's light reaching the sample: four steps towards the sun, growing.
            float towardsSun = 0.0;
            [unroll]
            for (int j = 1; j <= 4; ++j) {
                towardsSun += CloudDensity(p + sun * (0.12 * j * j), false) * 0.12 * (2 * j - 1);
            }
            const float sunShare = exp(-towardsSun) * (1.0 - 0.5 * exp(-2.0 * density * dt)); // with a powder term
            const float heightShare = saturate((p.y - Clouds.z) / max(Clouds.w - Clouds.z, 0.01));
            const float3 source = sunLight * phase * sunShare * 4.0 + ambient * (0.35 + 0.65 * heightShare);
            const float stepT = exp(-density * dt);
            light += transmittance * (1.0 - stepT) * source;
            transmittance *= stepT;
            if (transmittance < 0.01) {
                break;
            }
        }
    }
    // Far clouds fade into the sky's haze.
    const float haze = exp(-tEnter / 35.0);
    return float4(light * haze, lerp(1.0, transmittance, haze));
}

float4 SkyVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float Luma(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

// Without the float frame: light above the knee is compressed towards white (Reinhard on the part above it), so
// sunlit cloud tops, two to four times white, keep their shading instead of all clipping to one value.
float3 RollOff(float3 x)
{
    const float knee = 0.55;
    const float span = 1.0 - knee;
    const float3 t = max(x - knee, 0.0) / span;
    return min(x, knee) + span * t / (1.0 + t);
}

struct SkyLook
{
    float3 dir;
    float3 sun;
    float3 light;      // the sky's light along dir, at the map's brightness and tint
    float3 sunLight;   // the sun's light at the cloud layer, at the same brightness
    float3 ambient;    // the sky's light on the clouds
};

SkyLook LookAlong(float3 dir)
{
    SkyLook look;
    look.dir = dir;
    look.sun = normalize(Sun.xyz);

    const float3 sky = TableBilinear(SkyViewTable, kSkyViewSize, SkyViewUv(look.dir, look.sun)).rgb;
    const float3 zenith = TableBilinear(SkyViewTable, kSkyViewSize, SkyViewUv(float3(0.0, 1.0, 0.0), look.sun)).rgb;

    // Brightness: 20 degrees over the horizon, at right angles to the sun (where a low camera mostly looks), the
    // sky lands on the map's own colour there; then a tint towards the map's colours by height.
    const float3 mapSky = pow(max(SkyColor.rgb, 0.0), 2.2);
    const float3 mapHorizon = pow(max(HorizonColor.rgb, 0.0), 2.2);
    const float2 side = length(look.sun.xz) > 1.0e-4 ? normalize(float2(-look.sun.z, look.sun.x)) : float2(1.0, 0.0);
    const float3 reference = float3(side.x * 0.9397, 0.3420, side.y * 0.9397);
    const float3 referenceSky = TableBilinear(SkyViewTable, kSkyViewSize, SkyViewUv(reference, look.sun)).rgb;
    const float3 referenceMap = lerp(mapHorizon, mapSky, saturate(reference.y * 6.0));
    const float scale = Luma(referenceMap) / max(Luma(referenceSky), 1.0e-6) * HorizonColor.w;
    const float3 gradient = lerp(mapHorizon, mapSky, saturate(look.dir.y * 6.0)); // the horizon colour near it only
    const float3 chroma = gradient / max(Luma(gradient), 1.0e-4);
    look.light = lerp(sky * scale, Luma(sky * scale) * chroma, saturate(SkyColor.w));

    look.sunLight = Transmittance(kBottom + Clouds.z, look.sun.y) * SunTint.rgb * scale * 2.5;
    const float3 zenithLight = zenith * scale;
    look.ambient = lerp(zenithLight, Luma(zenithLight) * mapSky / max(Luma(mapSky), 1.0e-4), saturate(SkyColor.w)) * 2.0;
    return look;
}

SkyLook LookAt(float4 position)
{
    const float2 local = (floor(position.xy) + 0.5 - ViewRect.xy) / ViewRect.zw;
    const float4 far = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, 0.5, 1.0), InverseViewProjection);
    return LookAlong(normalize(far.xyz / far.w));
}

// Display values for the target: kept above white on the float frame, compressed towards it otherwise.
float3 Encode(float3 light)
{
    const float3 encoded = Output.x > 0.5 ? light : RollOff(light);
    return pow(max(encoded, 0.0), 1.0 / 2.2);
}

// The sky just over the horizon all round, as the sky and cloud passes show it (display values), for the distance
// haze (Atmosphere.cpp): kHorizonBins directions, the first along +x, turning towards +z.
static const uint kHorizonBins = 32;

[numthreads(32, 1, 1)]
void HorizonCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= kHorizonBins) {
        return;
    }
    const float angle = (id.x + 0.5) * (2.0 * kPi / kHorizonBins);
    const float3 dir = normalize(float3(cos(angle), 0.05, sin(angle))); // about three degrees over the horizon
    const SkyLook look = LookAlong(dir);
    float3 colour = Encode(look.light);
    if (Output.y > 0.5) {
        // The clouds over it, blended as the cloud pass blends them.
        const float4 clouds = MarchClouds(look.dir, look.sun, look.sunLight, look.ambient, float2(id.x, 0.0));
        const float opacity = 1.0 - clouds.w;
        if (opacity > 1.0e-3) {
            colour = lerp(colour, Encode(clouds.rgb / opacity), opacity);
        }
    }
    Out0[id.x] = float4(colour, 1.0);
}

float4 SkyPS(float4 position : SV_Position) : SV_Target
{
    const SkyLook look = LookAt(position);
    float3 light = look.light;

    // The sun's disc, dimmed towards its rim and by the air in front of it: eight times white, so it stays white
    // under any tone curve and the bloom catches it. The clouds, drawn after, cover it.
    const float3 discAt = normalize(Disc.xyz);
    const float angle = acos(clamp(dot(look.dir, discAt), -1.0, 1.0));
    float glow = 0.0;
    if (angle < Sun.w && look.dir.y > -0.02) {
        const float rim = angle / Sun.w;
        const float limb = SunLimb(rim);
        // The clouds drawn next cover the disc's colour; its glow (alpha, which they leave) is dimmed here by the
        // light they let through along the same ray, or the bloom would light the sun up behind them.
        float through = 1.0;
        if (Output.y > 0.5) {
            through = MarchClouds(look.dir, look.sun, look.sunLight, look.ambient, floor(position.xy)).w;
        }
        if (DiscLook.y < 0.5) {
            light += Transmittance(kBottom + kCameraHeight, look.dir.y) * limb * 8.0 * HorizonColor.w;
            glow = limb * through;
        } else {
            const float cover = SunCover(rim) * Disc.w;
            if (DiscLook.y > 1.5) {
                light += MoonFace(look.dir - discAt, discAt, Sun.w) * cover; // it doesn't glow
            } else {
                const float3 air = Transmittance(kBottom + kCameraHeight, saturate(look.dir.y + DiscLook.x));
                light += air * SunTint.rgb * (limb * 8.0 * cover);
                glow = limb * cover * through;
            }
        }
    }

    // Below the horizon is the void past the map's edge: dark, as the sky dome leaves it.
    light *= saturate(1.0 + look.dir.y / 0.05);
    // Alpha is the glow amount the bloom reads: the sun's disc glows, the rest of the sky does not (as the dome,
    // which leaves alpha at the clear's 0).
    return float4(Encode(light), glow);
}

// ren_SkySimRows: what `SkyPS` gives where every direction points well below the horizon, without its tables.
float4 SkyDarkPS(float4 position : SV_Position) : SV_Target
{
    return float4(0.0, 0.0, 0.0, 0.0);
}

// The clouds, drawn after the map's sky decals and blended over everything so far (alpha blending with the share of
// light they stop), so the sun's disc, planets and glare are hidden behind them.
float4 CloudsPS(float4 position : SV_Position) : SV_Target
{
    const SkyLook look = LookAt(position);
    const float4 clouds = MarchClouds(look.dir, look.sun, look.sunLight, look.ambient, floor(position.xy));
    const float opacity = 1.0 - clouds.w;
    if (opacity <= 1.0e-3) {
        discard;
    }
    return float4(Encode(clouds.rgb / opacity), opacity);
}

// ren_CloudsHalf: the clouds for every second pixel across and down (u0: {light, light let through} per sample),
// marched from the centre of each 2x2 block, then blended up by `CloudsUpPS` with a bilinear read. The clouds are
// soft, so a quarter of the samples look the same and cost a quarter.
[numthreads(8, 8, 1)]
void CloudsHalfCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = uint2((uint)ceil(ViewRect.z * 0.5), (uint)ceil(ViewRect.w * 0.5));
    if (id.x >= size.x || id.y >= size.y) {
        return;
    }
    const float4 position = float4(ViewRect.xy + float2(id.xy) * 2.0 + 0.5, 0.0, 1.0);
    const SkyLook look = LookAt(position);
    // The dither runs over the samples themselves, so the blend up averages it out.
    Out0[id.y * size.x + id.x] = MarchClouds(look.dir, look.sun, look.sunLight, look.ambient, float2(id.xy));
}

// The half-resolution clouds (t1 here) blended over the sky: a soft 4x4 filter round the pixel's place among the
// samples (a Gaussian of about one sample), which also averages out the march's ordered dither.
float4 CloudsUpPS(float4 position : SV_Position) : SV_Target
{
    const uint2 size = uint2((uint)ceil(ViewRect.z * 0.5), (uint)ceil(ViewRect.w * 0.5));
    const float2 at = (floor(position.xy) - ViewRect.xy) * 0.5;
    const int2 base = int2(floor(at));
    float4 sum = 0.0;
    float weight = 0.0;
    [unroll]
    for (int y = -1; y <= 2; ++y) {
        [unroll]
        for (int x = -1; x <= 2; ++x) {
            const int2 cell = clamp(base + int2(x, y), int2(0, 0), int2(size) - 1);
            const float2 d = at - float2(base + int2(x, y));
            const float w = exp(-0.7 * dot(d, d));
            sum += MultiScatterTable[cell.y * size.x + cell.x] * w;
            weight += w;
        }
    }
    const float4 clouds = sum / weight;
    const float opacity = 1.0 - clouds.w;
    if (opacity <= 1.0e-3) {
        discard;
    }
    return float4(Encode(clouds.rgb / opacity), opacity);
}

// ren_CloudShadows: per half-resolution sample, the world point the depth shows, then the cloud along the sun's ray
// from it, four samples through the layer (in km, a world unit taken as 20 m as for the clouds): {darkening, whether the
// sun's shadow map leaves the ground lit, the factor on the frame, 0}. The stones and plants (GrassCover) read it for their own shadows.
[numthreads(8, 8, 1)]
void CloudShadowCS(uint3 id : SV_DispatchThreadID)
{
    const uint2 size = uint2((uint)ceil(ViewRect.z * 0.5), (uint)ceil(ViewRect.w * 0.5));
    if (id.x >= size.x || id.y >= size.y) {
        return;
    }
    const int2 pixel = int2(ViewRect.xy) + int2(id.xy) * 2;
    const float depth = SceneDepth.Load(int3(pixel, 0));
    float shade = 0.0;
    float seen = 1.0;
    float factor = 1.0;
    const float3 sun = normalize(Sun.xyz);
    if (depth > 0.0 && depth < 1.0 && sun.y > 0.05) {
        const float2 local = (float2(pixel) + 0.5 - ViewRect.xy) / ViewRect.zw;
        const float4 rel = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, depth, 1.0), InverseViewProjection);
        const float3 offset = rel.xyz / rel.w; // world units from the camera
        seen = MeshSunSeen(offset + Eye.xyz, float3(0.0, 1.0, 0.0));
        // The point in the clouds' frame: km on the map, at ground height.
        const float3 p = float3(World.x + offset.x * 0.02, kCameraHeight, World.y + offset.z * 0.02);
        const float tEnter = (Clouds.z - kCameraHeight) / sun.y;
        const float tExit = (Clouds.w - kCameraHeight) / sun.y;
        const float dt = (tExit - tEnter) / 4.0;
        float optical = 0.0;
        [branch] if (World.w > 0.0) {
            [unroll] for (int i = 0; i < 4; ++i) {
                optical += CloudDensity(p + sun * (tEnter + (i + 0.5) * dt), false) * dt;
            }
        }
        // A cloud takes away the sun's light only: the sky's light stays.
        shade = (1.0 - exp(-optical)) * World.w * ShadowParams.y;
        factor = 1.0 - shade;
    }
    Out0[id.y * size.x + id.x] = float4(shade, seen, factor, 0.0);
}

// The shadows over the frame (a factor on its colour, alpha untouched): bilinear between the samples (t1). A unit's or
// tree's own shadow takes the same factor: under a cloud it was drawn fainter already (SkySim::CloudsOverShadowMap).
float4 CloudShadowPS(float4 position : SV_Position) : SV_Target
{
    const uint2 size = uint2((uint)ceil(ViewRect.z * 0.5), (uint)ceil(ViewRect.w * 0.5));
    const float2 at = (floor(position.xy) - ViewRect.xy) * 0.5;
    const float2 base = floor(at);
    const float2 f = at - base;
    const int2 c0 = clamp(int2(base), int2(0, 0), int2(size) - 1);
    const int2 c1 = clamp(int2(base) + 1, int2(0, 0), int2(size) - 1);
    const float factor = lerp(lerp(MultiScatterTable[c0.y * size.x + c0.x].z, MultiScatterTable[c0.y * size.x + c1.x].z, f.x),
                              lerp(MultiScatterTable[c1.y * size.x + c0.x].z, MultiScatterTable[c1.y * size.x + c1.x].z, f.x), f.y);
    if (abs(factor - 1.0) <= 1.0e-3) {
        discard;
    }
    return float4(factor.xxx, 1.0);
}
)hlsl";

  /**
   * `CloudsUpPS` with its samples shared by a 2x2 block of pixels; goes after QuadShare.h's helpers and the source.
   */
  inline constexpr char kSkySimQuadsShaderSource[] = R"hlsl(
// ren_CloudsQuads: `CloudsUpPS` where the four pixels of a block lie between the same samples (QuadShare.h): each reads
// four of the sixteen and weighs them for all four.
float4 CloudsUpInQuadsPS(float4 position : SV_Position) : SV_Target
{
    const int2 size = int2(ceil(ViewRect.zw * 0.5));
    const uint2 place = uint2(position.xy) & 1u;
    const float2 turn = QuadTurn(place);
    const int2 base = (int2(position.xy) - int2(ViewRect.xy)) >> 1;
    const int2 first = int2(place) * 2 - 1; // this pixel's two columns and two rows, from `base`
    // what they count by their distance from the block's two columns and two rows of pixels, this pixel's own first
    float2 byColumn[2];
    float2 byRow[2];
    [unroll]
    for (uint side = 0; side < 2; ++side) {
        const float2 at = float2(place ^ side) * 0.5;
        const float2 dx = at.x - float2(first.x, first.x + 1);
        const float2 dy = at.y - float2(first.y, first.y + 1);
        byColumn[side] = exp(-0.7 * dx * dx);
        byRow[side] = exp(-0.7 * dy * dy);
    }
    float4 sums[4]; // in QuadTotal's order
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        sums[k] = 0.0;
    }
    [unroll]
    for (int y = 0; y < 2; ++y) {
        [unroll]
        for (int x = 0; x < 2; ++x) {
            const int2 cell = clamp(base + first + int2(x, y), int2(0, 0), size - 1);
            const float4 clouds = MultiScatterTable[cell.y * size.x + cell.x];
            [unroll]
            for (uint to = 0; to < 4; ++to) {
                sums[to] += clouds * (byColumn[to & 1][x] * byRow[to >> 1][y]);
            }
        }
    }
    const float4 total = QuadTotal(sums, turn);
    // all sixteen weights: the four columns' sum times the four rows'
    const float4 steps = float4(-1.0, 0.0, 1.0, 2.0);
    const float4 across = float(place.x) * 0.5 - steps;
    const float4 down = float(place.y) * 0.5 - steps;
    const float weight = dot(exp(-0.7 * across * across), 1.0) * dot(exp(-0.7 * down * down), 1.0);
    const float4 clouds = total / weight;
    const float opacity = 1.0 - clouds.w;
    if (opacity <= 1.0e-3) {
        discard;
    }
    return float4(Encode(max(clouds.rgb, 0.0) / opacity), opacity);
}
)hlsl";
} // namespace moho
