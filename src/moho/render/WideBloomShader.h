// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for `ren_BloomWide` (WideBloomRenderer): the glow the original bloom pass made (half the head's size, already
// blurred by frame.fx), above a threshold, is halved four times (a 4x4 box from four bilinear taps), then each level
// is added into the
// next larger one through a 3x3 tent, and the largest is added onto the head. The sum of the levels is a glow that
// falls off smoothly over a large part of the screen, around lights, explosions and shields, where the original
// blur reaches a few pixels.
// `ren_BloomLean` 2 (the source after a `#define WIDE_JOINED 1` line): the last step adds the original bloom as well
// (t5), which then has no pass of its own onto the head.

namespace moho
{
  inline constexpr char kWideBloomShaderSource[] = R"hlsl(
cbuffer WideBloomConstants : register(b0)
{
    float4 Source; // 1 / width, 1 / height, width, height of the texture read
    float4 Target; // 1 / width, 1 / height, width, height of the target drawn
    float4 Params; // x: weight of the added glow; y: threshold of the first halving (0 on the others); z: RoomPS,
                   // the most of the room up to white the glow fills
};

Texture2D<float4> Glow : register(t4);
#ifdef WIDE_JOINED
Texture2D<float4> Bloom : register(t5);
#endif
SamplerState Linear : register(s0);

float3 Tap(float2 uv)
{
    return Glow.SampleLevel(Linear, uv, 0).rgb;
}

float4 WideVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 DownPS(float4 position : SV_Position) : SV_Target
{
    const float2 uv = position.xy * Target.xy;
    const float2 d = Source.xy;
    float3 sum = (Tap(uv + float2(-d.x, -d.y)) + Tap(uv + float2(d.x, -d.y)) + Tap(uv + float2(-d.x, d.y))
        + Tap(uv + float2(d.x, d.y))) * 0.25;
    if (Params.y > 0.0) {
        // The bloom's glow also holds a faint copy of the whole scene (the map's bloom bias in frame.fx's
        // CopyGlowingPS); only what stands above it, ramped in over one threshold's width, spreads wide. Measured on
        // the weakest channel, so near-white glow (lights, explosion cores, the map border) spreads and strongly
        // coloured glow (green build ghosts and markers) keeps only the original bloom.
        const float whiteness = min(min(sum.r, sum.g), sum.b);
        sum *= saturate((whiteness - Params.y) / Params.y);
    }
    return float4(sum, 1.0);
}

// HdrRenderer's bloom, the first halving of the floating-point frame (ren_Hdr): the linear light above white
// (Params.y), ramped in over as much again, spreads; the rest of the frame does not. Light, not the display value.
float4 DownHdrPS(float4 position : SV_Position) : SV_Target
{
    const float2 uv = position.xy * Target.xy;
    const float2 d = Source.xy;
    float3 sum = float3(0.0, 0.0, 0.0);
    float weights = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const float2 at = uv + float2((k & 1) != 0 ? d.x : -d.x, (k & 2) != 0 ? d.y : -d.y);
        // clamped first: an infinite pixel would come out of the weighing as no number and light the whole block
        const float3 light = pow(clamp(Glow.SampleLevel(Linear, at, 0).rgb, 0.0, 64.0), 2.2);
        const float peak = max(light.r, max(light.g, light.b));
        const float3 spread = light * saturate((peak - Params.y) / max(Params.y, 1.0e-3));
        // each tap weighed down by its own brightness: a lone bright pixel (a spark, a glint under a pixel wide
        // that comes and goes as the view moves) can't outweigh the block and blink the glow on and off
        const float weight = 1.0 / (1.0 + max(spread.r, max(spread.g, spread.b)));
        sum += spread * weight;
        weights += weight;
    }
    // a few bright pixels must not flood the screen
    return float4(min(sum / weights, 16.0), 1.0);
}

float3 Tent(float2 position)
{
    const float2 uv = position * Target.xy;
    const float2 d = Source.xy;
    float3 sum = Tap(uv) * 4.0;
    sum += (Tap(uv + float2(-d.x, 0.0)) + Tap(uv + float2(d.x, 0.0)) + Tap(uv + float2(0.0, -d.y)) + Tap(uv + float2(0.0, d.y))) * 2.0;
    sum += Tap(uv + float2(-d.x, -d.y)) + Tap(uv + float2(d.x, -d.y)) + Tap(uv + float2(-d.x, d.y)) + Tap(uv + float2(d.x, d.y));
    return sum / 16.0;
}

float4 UpPS(float4 position : SV_Position) : SV_Target
{
#ifdef WIDE_JOINED
    const float4 bloom = Bloom.SampleLevel(Linear, position.xy * Target.xy, 0); // GpuBlend::Sum
    return float4(Tent(position.xy) * Params.x + bloom.rgb, bloom.a);
#else
    return float4(Tent(position.xy), Params.x);
#endif
}

// A glow that fills at most Params.z of the room up to white, its hue kept.
float3 Held(float3 glow)
{
    const float top = max(glow.r, max(glow.g, glow.b));
    const float room = max(Params.z, 1.0e-3);
    return glow * (room * (1.0 - exp(-top / room)) / max(top, 1.0e-4));
}

// The last step over a frame the HDR pass mapped (GpuBlend::Screen): the glow, held to Params.z with its hue kept, fills
// that much of the room between the pixel and white.
float4 RoomPS(float4 position : SV_Position) : SV_Target
{
    const float3 glow = Held(Tent(position.xy) * Params.x);
#ifdef WIDE_JOINED
    // First the bloom into the room, then this into what it left: one blend with what both leave free together.
    const float3 bloom = Held(Bloom.SampleLevel(Linear, position.xy * Target.xy, 0).rgb);
    return float4(1.0 - (1.0 - bloom) * (1.0 - glow), 1.0);
#else
    return float4(glow, 1.0);
#endif
}
)hlsl";
} // namespace moho
