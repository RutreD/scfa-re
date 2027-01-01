// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL for `ren_Hdr` (HdrRenderer): the pass that maps the first world view's floating-point frame into the head.
// The game's shaders work on display (gamma-encoded) values, so the pass decodes with a 2.2 power, applies the
// exposure and the tone curve on linear light, and encodes again. Alpha is the glow amount the bloom reads and the
// water mask; it is passed through, clamped to 0..1 as the 8-bit head would have stored it.
//
// Curves (Params.y):
// 0: clamp, the picture the 8-bit head gives (exposure still applies).
// 1: the ACES filmic fit (Krzysztof Narkowicz, "ACES Filmic Tone Mapping Curve", 2016), per channel. It changes
//    mid tones too, so the interface drawn inside the world view (selection brackets, range rings) shifts colour.
// 2 (the default): roll-off: linear light below the knee (Params.w) is kept as it is, and what lies above it is
//    compressed smoothly towards white, so the map's mid tones are unchanged and only highlights gain range.
// Params.z = 1 is a measuring view: white where any channel of the frame is above 1, black elsewhere.
//
// Automatic exposure (Mask.y = 1): `ExposureCS` meters the frame before the tone map, a log average of linear
// luminance over 4096 points weighted toward the middle of the view (the interface's pixels left out, and with
// Params.x = 1 the points outside the map's outline in Area: the dark past a map's edge from far out), and keeps one
// exposure in a one-element buffer across frames: the key divided by that average, within Auto.y..Auto.z, eased
// toward each frame's value (brightening at Auto.w, darkening at Mask.w per frame). `HdrPS` multiplies the light by
// it; the interface's pixels keep the exposure without it.
//
// Bloom (Auto.x > 0 in HdrPS): HdrRenderer halves the float frame five times keeping only the light above white
// (WideBloomShader.h, DownHdrPS), adds the levels back up, and HdrPS adds the result (t7, half the head's size) to the
// light before the curve, so a bright explosion glows in light, not in the display value. With Auto.w above 0 it fills
// at most that share of the room between the pixel and white, so bright ground beside a blast does not turn white.
//
// The interface drawn in the world (playable boundary, selection brackets, range rings) uses colours at and near
// white, which curves 1 and 2 would change. `HdrMaskPS` runs right after that pass: it compares the frame with a copy
// taken just before it (t5, 8-bit) and writes how much the pass changed each pixel, full from 24 levels on. Where
// Mask.x is 1 the tone map blends towards the clamp curve by that amount, so the interface keeps the 8-bit picture's
// colours and faint edges of it (small changes) stay on the curve, with no bright rim on bright ground. The mask's
// other three channels hold, per colour channel, the factor that cuts a changed pixel to 1 (1 elsewhere);
// `HdrClampPS` multiplies the frame by them, so the passes after the interface (the fog of war darkens it) start from
// the values the 8-bit head would have held there.

namespace moho
{
  inline constexpr char kHdrShaderSource[] = R"hlsl(
cbuffer HdrConstants : register(b0)
{
    float4 Params; // exposure, curve, debug view, roll-off knee (linear); ExposureCS: meter inside Area only, how far
                   // the exposure settles at 1, the darkest and the brightest share the average leaves out
    float4 Mask;   // 1 when t5 holds this frame's interface mask, automatic exposure on, restart it, darkening blend;
                   // HdrPS: z and w the contrast and the colour strength, each less 1
    float4 View;   // the view's left, top, width, height in pixels
    float4 Auto;   // ExposureCS: key (linear luminance), lowest exposure, highest exposure, brightening blend;
                   // HdrPS: the bloom's strength (0: none), 1 / the head's width, 1 / its height, the share of the
                   // room up to white it may fill (0: added without a limit)
    float4 Area[4]; // ExposureCS with Params.x = 1: the map's four corners in order round it, head pixels times w, and w
};

// Whether pixel p shows a point inside the outline Area holds. The corners are not divided by w, so this holds with
// some of them behind the camera.
bool InsideMeterArea(float2 p)
{
    bool inside = true;
    [unroll] for (int k = 0; k < 4; ++k) {
        inside = inside && dot(cross(Area[k].xyz, Area[(k + 1) & 3].xyz), float3(p, 1.0)) >= 0.0;
    }
    return inside;
}

Texture2D<float4> Scene : register(t4);
Texture2D<float4> Second : register(t5); // HdrMaskPS: the frame before the interface pass; HdrPS: the mask
SamplerState Linear : register(s0);
RWStructuredBuffer<float4> ExposureState : register(u0); // ExposureCS: exposure, average, target, 1 once written
StructuredBuffer<float4> Exposure : register(t0);        // HdrPS: the same buffer
#ifdef __spirv__
[[vk::binding(11, 0)]]
#endif
Texture2D<float4> Bloom : register(t7); // HdrPS: the light above white, spread (HdrRenderer::Bloom)

groupshared float2 gMeter[256];
// How much of the metered frame lies at each quarter stop of brightness, from 2^-10 up: what the average leaves
// out at either end is counted off here.
groupshared uint gShare[64];

[numthreads(16, 16, 1)]
void ExposureCS(uint3 thread : SV_GroupThreadID, uint index : SV_GroupIndex)
{
    if (index < 64) {
        gShare[index] = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    float2 sum = float2(0.0, 0.0);
    for (uint j = 0; j < 4; ++j) {
        for (uint i = 0; i < 4; ++i) {
            const float2 uv = (float2(thread.xy) + (float2(i, j) + 0.5) / 4.0) / 16.0;
            const int3 at = int3(int2(View.xy + uv * View.zw), 0);
            if (Mask.x > 0.5 && Second.Load(at).r > 0.0) {
                continue;
            }
            if (Params.x > 0.5 && !InsideMeterArea(float2(at.xy) + 0.5)) {
                continue;
            }
            const float3 light = pow(clamp(Scene.Load(at).rgb, 0.0, 64.0), 2.2);
            const float luminance = dot(light, float3(0.2126, 0.7152, 0.0722));
            const float2 off = (uv - 0.5) * float2(1.6, 2.0);
            const float weight = lerp(1.0, 0.35, saturate(dot(off, off)));
            const float stops = log2(luminance + 1.0e-3);
            sum += float2(weight * stops, weight);
            InterlockedAdd(gShare[uint(clamp((stops + 10.0) * 4.0, 0.0, 63.0))], uint(weight * 64.0 + 0.5));
        }
    }
    gMeter[index] = sum;
    GroupMemoryBarrierWithGroupSync();
    for (uint stride = 128; stride > 0; stride >>= 1) {
        if (index < stride) {
            gMeter[index] += gMeter[index + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (index == 0) {
        float average = gMeter[0].y > 0.0 ? exp2(gMeter[0].x / gMeter[0].y) : Auto.x;
        if (Params.z > 0.0 || Params.w > 0.0) {
            // The average of what lies between the two shares left out, by the count at each quarter stop: a blast
            // or a strip of black does not move it.
            float total = 0.0;
            for (uint k = 0; k < 64; ++k) {
                total += float(gShare[k]);
            }
            const float from = total * Params.z;
            const float to = total * (1.0 - Params.w);
            float seen = 0.0;
            float2 kept = float2(0.0, 0.0);
            for (uint m = 0; m < 64; ++m) {
                const float count = float(gShare[m]);
                const float part = max(min(seen + count, to) - max(seen, from), 0.0);
                kept += float2(part * ((float(m) + 0.5) * 0.25 - 10.0), part);
                seen += count;
            }
            if (kept.y > 0.0) {
                average = exp2(kept.x / kept.y);
            }
        }
        const float target = lerp(clamp(Auto.x / max(average, 1.0e-4), Auto.y, Auto.z), 1.0, Params.y);
        const float4 last = ExposureState[0];
        float exposure = target;
        // a value this buffer did not get from here (a new buffer, or limits changed) restarts at the target
        if (Mask.z < 0.5 && last.w == 1.0 && last.x >= Auto.y && last.x <= Auto.z) {
            exposure = lerp(last.x, target, target > last.x ? Auto.w : Mask.w);
        }
        ExposureState[0] = float4(exposure, average, target, 1.0);
    }
}

float4 HdrVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// A film curve half way between the usual one (the ACES fit at 1.1 times the light) and the roll-off below: it keeps the
// punch of the middle tones without pressing the shade to black.
float3 FilmCurve(float3 x)
{
    return saturate(x * (8.7364 * x + 0.6491) / (x * (8.4619 * x + 2.0395) + 1.0));
}

float3 RollOff(float3 x, float knee)
{
    const float span = max(1.0 - knee, 1.0e-3);
    const float3 over = max(x - knee, 0.0);
    return min(x, knee) + span * (1.0 - exp(-over / span));
}

float4 HdrPS(float4 position : SV_Position) : SV_Target
{
    const float4 frame = Scene.Load(int3(int2(position.xy), 0));
    // max() also turns a NaN from any pass into 0, as the 8-bit head would have stored it.
    const float3 display = max(frame.rgb, 0.0);
    const float alpha = saturate(frame.a);

    if (Params.z > 0.5) {
        const float peak = max(display.r, max(display.g, display.b));
        return float4((peak > 1.0 ? 1.0 : 0.0).xxx, alpha);
    }

    // The interface (below) keeps the picture without bloom or metered exposure.
    const float3 plain = pow(display, 2.2) * Params.x;
    const float metered = Mask.y > 0.5 ? Exposure[0].x : 1.0;
    float3 light = plain * metered;
    if (Auto.x > 0.0) {
        float3 glow = Bloom.SampleLevel(Linear, position.xy * Auto.yz, 0).rgb * (Auto.x * Params.x * metered);
        if (Auto.w > 0.0) {
            const float top = max(glow.r, max(glow.g, glow.b));
            const float room = Auto.w * max(1.0 - max(light.r, max(light.g, light.b)), 0.0);
            glow *= room * (1.0 - exp(-top / max(room, 1.0e-4))) / max(top, 1.0e-4);
        }
        light += glow;
    }
    float3 mapped;
    if (Params.y < 0.5) {
        mapped = saturate(light);
    } else if (Params.y < 1.5) {
        mapped = FilmCurve(light);
    } else {
        mapped = saturate(RollOff(light, Params.w));
    }
    if (Mask.z != 0.0 || Mask.w != 0.0) {
        // The player's colour strength, then contrast about middle grey: black and middle grey stay where they are.
        const float grey = dot(mapped, float3(0.2126, 0.7152, 0.0722));
        mapped = max(lerp(grey.xxx, mapped, 1.0 + Mask.w), 0.0);
        mapped = saturate(0.18 * pow(mapped / 0.18, 1.0 + Mask.z));
    }
    if (Mask.x > 0.5) {
        mapped = lerp(mapped, saturate(plain), Second.Load(int3(int2(position.xy), 0)).r);
    }
    return float4(pow(mapped, 1.0 / 2.2), alpha);
}

float4 HdrMaskPS(float4 position : SV_Position) : SV_Target
{
    const int3 at = int3(int2(position.xy), 0);
    const float3 now = round(saturate(Scene.Load(at).rgb) * 255.0);
    const float3 before = round(saturate(Second.Load(at).rgb) * 255.0);
    const float3 change = abs(now - before);
    const float most = max(change.r, max(change.g, change.b));
    // Rounded down, so a cut value never ends above 1 (it lands at most a level under it).
    const float3 cut = (most > 0.5) ? floor(255.0 / max(Scene.Load(at).rgb, 1.0)) / 255.0 : 1.0;
    return float4(saturate(most / 24.0), cut);
}

// A later interface pass of the same frame: its strength added to the mask's red (GpuBlend::Additive, red only);
// its cut factors are written by HdrMaskPS with only green, blue and alpha written.
float4 HdrMaskAddPS(float4 position : SV_Position) : SV_Target
{
    const int3 at = int3(int2(position.xy), 0);
    const float3 change = abs(round(saturate(Scene.Load(at).rgb) * 255.0) - round(saturate(Second.Load(at).rgb) * 255.0));
    return float4(saturate(max(change.r, max(change.g, change.b)) / 24.0), 0.0, 0.0, 1.0);
}

// Multiplied into the float frame's colour (GpuBlend::Multiply, alpha kept): the mask's cut factors (t4).
float4 HdrClampPS(float4 position : SV_Position) : SV_Target
{
    return float4(Scene.Load(int3(int2(position.xy), 0)).gba, 1.0);
}

// As HdrClampPS for a later moment of the frame: the factor that cuts each pixel of the interface's mask (t5, red) to 1,
// from a copy of the frame as it is now (t4). 1 elsewhere.
float4 HdrRecutPS(float4 position : SV_Position) : SV_Target
{
    const int3 at = int3(int2(position.xy), 0);
    const float3 cut = floor(255.0 / max(Scene.Load(at).rgb, 1.0)) / 255.0;
    return float4(Second.Load(at).r > 0.0 ? cut : float3(1.0, 1.0, 1.0), 1.0);
}

// ren_HdrUiCut: HdrClampPS without reading or writing the pixels it leaves alone, 1 drawn with GpuBlend::Darken where
// the mask (t4) holds a factor under 1.
float4 HdrClampDarkenPS(float4 position : SV_Position) : SV_Target
{
    const float3 cut = Scene.Load(int3(int2(position.xy), 0)).gba;
    if (min(cut.r, min(cut.g, cut.b)) >= 1.0) {
        discard;
    }
    return float4(1.0, 1.0, 1.0, 1.0);
}

// ren_HdrUiCut: HdrRecutPS without a copy of the frame, 1 drawn with GpuBlend::Darken where the mask (t4) is above 0.
float4 HdrRecutDarkenPS(float4 position : SV_Position) : SV_Target
{
    if (Scene.Load(int3(int2(position.xy), 0)).r <= 0.0) {
        discard;
    }
    return float4(1.0, 1.0, 1.0, 1.0);
}
)hlsl";
} // namespace moho
