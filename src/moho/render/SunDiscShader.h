// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: HLSL for SunDisc (ren_SunDisc).
//  - `SCFA_SUN_DISC_HLSL`: the faces of the sun and the moon, for the computed sky's `SkyPS` too, which draws the disc
//    itself so that its clouds cover it.
//  - `DiscVS`/`DiscPS`: the disc on the classic sky dome, before the map's sky decals and cloud layers.
//  - `SunShareCS`: how much of the disc the frame's depth leaves open to the sky, into a buffer of one element.
//  - `HaloVS`/`HaloPS`: the corona and the halo on the open sky alone, weaker by what hides the disc. They fill the
//    room between the sky and white (GpuBlend::Screen), so the sky round the sun never clips.

namespace moho
{
#define SCFA_SUN_DISC_HLSL                                                                                             \
  R"hlsl(
// How bright the sun's face is at `rim`, 0 its middle and 1 its edge.
float SunLimb(float rim)
{
    return 1.0 - 0.6 * (1.0 - sqrt(max(0.0, 1.0 - rim * rim)));
}

// How much of a pixel at `rim` the disc covers.
float SunCover(float rim)
{
    return 1.0 - smoothstep(0.94, 1.0, rim);
}

// The full moon's face in linear light: grey plains on a cool white. `off` is the way from its middle, `radius` both in
// radians; `towards` the middle.
float3 MoonFace(float3 off, float3 towards, float radius)
{
    static const float3 kPlains[6] = {
        float3(-0.38, 0.34, 0.34), float3(-0.12, 0.58, 0.22), float3(0.24, 0.36, 0.26),
        float3(0.44, 0.06, 0.24), float3(-0.50, -0.14, 0.30), float3(-0.20, -0.46, 0.20)};
    const float3 side = normalize(cross(float3(0.0, 1.0, 0.0), towards));
    const float2 at = float2(dot(off, side), dot(off, cross(towards, side))) / radius;
    float dark = 0.0;
    [unroll]
    for (int i = 0; i < 6; ++i) {
        const float away = length(at - kPlains[i].xy) + 0.05 * sin(at.x * 17.0 + i) * cos(at.y * 13.0 - i);
        dark = max(dark, 1.0 - smoothstep(0.45 * kPlains[i].z, kPlains[i].z, away));
    }
    const float edge = saturate(dot(at, at));
    return float3(0.62, 0.72, 0.86) * ((1.0 - 0.42 * dark) * (1.0 - 0.3 * edge * edge));
}
)hlsl"

  inline constexpr char kSunDiscShaderSource[] = SCFA_SUN_DISC_HLSL R"hlsl(
cbuffer SunDiscConstants : register(b0)
{
    row_major float4x4 ViewProjection; // world to clip
    float4 ViewRect;  // origin and size of the view, in target pixels
    float4 Disc;      // towards its middle (y up), then its radius in radians
    float4 DiscLook;  // 1 on a float frame; 1 the moon; how much of the disc shows; half the quad's side, as a tangent
    float4 DiscLight; // the disc's colour in linear light
    float4 Corona;    // its colour as display values, then how much of the room to white it fills at the rim
    float4 Halo;      // the same in the halo's middle
    float4 Reach;     // the angle the corona falls off over, the halo's radius, light that clouds let through, unused
};

StructuredBuffer<float4> Share : register(t0);
RWStructuredBuffer<float4> ShareOut : register(u0);
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);

struct SunVertex
{
    float4 position : SV_Position;
    float3 dir : TEXCOORD0;
    nointerpolation float share : TEXCOORD1;
};

// A square that faces the eye round the disc's middle, as far away as the depth goes: what is drawn hides it.
SunVertex SunQuad(uint vertex, float share)
{
    static const float2 kCorner[6] = {
        float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1)};
    const float2 corner = kCorner[vertex] * DiscLook.w;
    const float3 side = normalize(cross(float3(0.0, 1.0, 0.0), Disc.xyz));
    SunVertex result;
    result.dir = Disc.xyz + side * corner.x + cross(Disc.xyz, side) * corner.y;
    result.position = mul(float4(result.dir, 0.0), ViewProjection).xyww;
    result.share = share;
    return result;
}

// Below the horizon is the void past the map's edge, which the sky leaves dark.
float OverHorizon(float3 dir)
{
    return saturate(1.0 + dir.y / 0.05);
}

SunVertex DiscVS(uint vertex : SV_VertexID)
{
    return SunQuad(vertex, 1.0);
}

float4 DiscPS(SunVertex input) : SV_Target
{
    const float3 dir = normalize(input.dir);
    const float rim = length(dir - Disc.xyz) / Disc.w;
    if (rim >= 1.0) {
        discard;
    }
    const float cover = SunCover(rim) * DiscLook.z * OverHorizon(dir);
    // The sun is eight times white, so it stays white under any tone curve and the bloom catches it by the alpha.
    const float3 light =
        DiscLook.y > 0.5 ? MoonFace(dir - Disc.xyz, Disc.xyz, Disc.w) : DiscLight.rgb * (8.0 * SunLimb(rim));
    const float3 shown = pow(max(DiscLook.x > 0.5 ? light : saturate(light), 0.0), 1.0 / 2.2);
    return float4(shown * cover, cover);
}

[numthreads(1, 1, 1)]
void SunShareCS()
{
    static const int kPoints = 48;
    const float3 side = normalize(cross(float3(0.0, 1.0, 0.0), Disc.xyz));
    const float3 up = cross(Disc.xyz, side);
    float open = 0.0;
    [loop]
    for (int i = 0; i < kPoints; ++i) {
        // spread evenly over the disc and a little past it, so a hill's edge takes the glow away softly
        const float away = sqrt((i + 0.5) / kPoints) * 1.6 * Disc.w;
        const float turn = i * 2.3999632;
        const float4 clip = mul(float4(Disc.xyz + (side * cos(turn) + up * sin(turn)) * away, 0.0), ViewProjection);
        // A disc just outside the view counts by the edge of the view nearest to it.
        const float2 local = clip.xy / max(clip.w, 1.0e-4) * float2(0.5, -0.5) + 0.5;
        const float2 pixel = clamp(floor(local * ViewRect.zw), 0.0, ViewRect.zw - 1.0);
        const float depth = SceneDepth.Load(int3(int2(ViewRect.xy + pixel), 0));
        open += (depth <= 0.0 || depth >= 1.0) ? 1.0 / kPoints : 0.0; // cleared depth is the sky
    }
    ShareOut[0] = float4(open, 0.0, 0.0, 0.0);
}

SunVertex HaloVS(uint vertex : SV_VertexID)
{
    return SunQuad(vertex, saturate(Share[0].x));
}

float4 HaloPS(SunVertex input) : SV_Target
{
    const float3 dir = normalize(input.dir);
    const float angle = 2.0 * asin(saturate(0.5 * length(dir - Disc.xyz)));
    const float fade = saturate(1.0 - angle / Reach.y);
    if (fade <= 0.0 || input.share <= 0.0) {
        discard;
    }
    const float corona = Corona.w * exp(-max(angle - 0.85 * Disc.w, 0.0) / Reach.x) * smoothstep(0.0, 0.5, fade);
    const float halo = Halo.w * fade * fade;
    // A cloud in front of the disc takes the corona with it and leaves some of the glow round itself.
    float3 light = Corona.rgb * (corona * Reach.z) + Halo.rgb * (halo * (0.35 + 0.65 * Reach.z));
    light *= input.share * OverHorizon(dir);
    // half a step of noise, or the wide fall-off shows rings on an 8-bit frame
    const float noise = frac(52.9829189 * frac(dot(floor(input.position.xy), float2(0.06711056, 0.00583715)))) - 0.5;
    return float4(clamp(light + noise / 255.0, 0.0, 0.85), 0.0);
}
)hlsl";
} // namespace moho
