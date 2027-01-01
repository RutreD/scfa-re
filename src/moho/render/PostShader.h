// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for `ren_Sharpen` and `ren_Grade` (PostRenderer), one pass over a copy of the finished world image, after
// FXAA and before the interface:
// - Sharpening: contrast-adaptive sharpening after AMD FidelityFX CAS (MIT licence). Each pixel is pushed away from
//   its four neighbours, less where the 3x3 block already spans most of the range, so edges FXAA softened and
//   texture detail come back without halos on hard outlines, and hardly at all where the picture is grain.
// - Grading: vibrance and a gentle S-curve on contrast. The film grade (ren_Grade 2) instead takes colour from dull
//   tones, scales all colour by ren_GradeColour, calms it near black and white and lifts dark tones a little
//   (ColourGrade.h).
// Alpha holds the glow amount the bloom pass reads next, and the program doesn't write it.
// `ren_OutputDirect` (the source after a `#define POST_DIRECT 1` line): the window's own picture isn't there yet, so
// the copy's alpha is written too, and beside the view the copy holds nothing of this frame, so no read leaves the
// view.

#include "scfa/gal/backends/common/ColourGrade.h"

namespace moho
{
  inline constexpr char kPostShaderSource[] = R"hlsl(
cbuffer PostConstants : register(b0)
{
    float4 Size;   // 1 / width, 1 / height, width, height of the copy
    float4 Params; // sharpening 0..1 (negative: off), vibrance, contrast, film colour (0: not the film grade)
#ifdef POST_DIRECT
    float4 View; // the centres of the view's first and last pixel, 0..1 over the copy
#endif
};

Texture2D<float4> Frame : register(t4);
SamplerState Linear : register(s0);

float3 Tap(float2 uv)
{
#ifdef POST_DIRECT
    uv = clamp(uv, View.xy, View.zw);
#endif
    return Frame.SampleLevel(Linear, uv, 0).rgb;
}
)hlsl" SCFA_COLOUR_GRADE_HLSL R"hlsl(
float4 PostVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PostPS(float4 position : SV_Position) : SV_Target
{
    const float2 texel = Size.xy;
    const float2 uv = position.xy * texel;
    const float4 picture = Frame.SampleLevel(Linear, uv, 0);
    float3 colour = picture.rgb;

    if (Params.x >= 0.0) {
        const float3 n = Tap(uv + float2(0.0, -texel.y));
        const float3 s = Tap(uv + float2(0.0, texel.y));
        const float3 e = Tap(uv + float2(texel.x, 0.0));
        const float3 w = Tap(uv + float2(-texel.x, 0.0));
        const float3 nw = Tap(uv + float2(-texel.x, -texel.y));
        const float3 ne = Tap(uv + float2(texel.x, -texel.y));
        const float3 sw = Tap(uv + float2(-texel.x, texel.y));
        const float3 se = Tap(uv + float2(texel.x, texel.y));

        // CAS: the cross and the whole block's minimum and maximum, added, so the amount is softer than the cross
        // alone would give.
        float3 low = min(min(min(n, s), min(e, w)), colour);
        float3 high = max(max(max(n, s), max(e, w)), colour);
        // Grain, a pixel that stands out from all four neighbours, is mostly left as it is: sharpened, a rough ground
        // texture turns to static. Beside an edge the pixel lies near the middle of its neighbours.
        const float3 standsOut = abs((n + s + e + w) * 0.25 - colour) / max(high - low, 1.0e-3);
        const float3 grain = smoothstep(0.1, 0.45, standsOut);
        low += min(low, min(min(nw, ne), min(sw, se)));
        high += max(high, max(max(nw, ne), max(sw, se)));
        const float3 amount = sqrt(saturate(min(low, 2.0 - high) / max(high, 1.0e-5))) * (1.0 - 0.85 * grain);
        const float peak = -1.0 / lerp(8.0, 5.0, saturate(Params.x));
        const float3 weight = amount * peak;
        colour = saturate(((n + s + e + w) * weight + colour) / (1.0 + 4.0 * weight));
    }

    colour = ColourGrade(colour, Params.y, Params.z, Params.w);
#ifdef POST_DIRECT
    return float4(colour, picture.a);
#else
    return float4(colour, 1.0);
#endif
}
)hlsl";
} // namespace moho
