// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_Upscaler): our own passes around AMD's (Fsr3Upscaler.h).

namespace scfa::gal
{
  /**
   * One value into a texture of floats, or with `#define CLEAR_UINT 1` in front its bits into one of whole numbers.
   */
  inline constexpr char kFsr3ClearSource[] = R"hlsl(
cbuffer ClearConstants : register(b0)
{
    float4 Value;
};
#ifdef CLEAR_UINT
RWTexture2D<uint> Target : register(u0);
#else
RWTexture2D<float4> Target : register(u0);
#endif

[numthreads(8, 8, 1)]
void ClearCS(uint3 id : SV_DispatchThreadID)
{
#ifdef CLEAR_UINT
    Target[id.xy] = asuint(Value.x);
#else
    Target[id.xy] = Value;
#endif
}
)hlsl";

  /**
   * Where the point that each drawn pixel shows was a frame ago, as the way there in parts of the view (x right, y
   * down). Behind kMoversShaderSource.
   */
  inline constexpr char kFsr3MotionSource[] = R"hlsl(
cbuffer MotionConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // this frame's camera without its offset, relative to the eye
    row_major float4x4 ViewProjection;        // the same camera
    row_major float4x4 PrevViewProjection;    // the last frame's
    float4 Size;  // of the drawn world; pixels of the view for one drawn pixel
    float4 Grid;  // ren_TaaMotion: side of a square of UnitTiles, squares in a row, 1 when any unit moved
    float4 Eye;
};
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);
#ifdef __spirv__
[[vk::binding(0, 1)]] [[vk::image_format("rg16f")]]
#endif
RWTexture2D<float2> Motion : register(u2);

[numthreads(8, 8, 1)]
void MotionCS(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)Size.xy)) {
        return;
    }
    const float2 at = (float2(id.xy) + 0.5) / Size.xy;
    const float depth = saturate(SceneDepth.Load(int3(id.xy, 0)));
    const float4 around = mul(float4(at.x * 2.0 - 1.0, 1.0 - at.y * 2.0, depth, 1.0), InverseViewProjection);
    const float3 seen = around.xyz / around.w;
    float3 before = seen;
    if (Grid.z > 0.0) {
        WasOnUnit(seen, uint2((float2(id.xy) + 0.5) * Size.zw), Grid, before);
    }
    // Both ends the same way, so that a camera at rest gives exactly 0.
    const float4 now = mul(float4(seen + Eye.xyz, 1.0), ViewProjection);
    const float4 then = mul(float4(before + Eye.xyz, 1.0), PrevViewProjection);
    Motion[id.xy] = (now.w > 0.0 && then.w > 0.0) ? (then.xy / then.w - now.xy / now.w) * float2(0.5, -0.5) : float2(0.0, 0.0);
}
)hlsl";

  /**
   * FSR's colour and the glow amount into the picture. The glow is blended over frames as TaaCS does it: taken from
   * this frame alone it moves with the offset, and thin glowing lines blink in the bloom.
   */
  inline constexpr char kFsr3FinishSource[] = R"hlsl(
cbuffer FinishConstants : register(b0)
{
    float4 Size;   // of the drawn world, and of the view
    float4 Params; // this frame's offset in drawn pixels (x right, y down), how much of the last frames' glow stays
};
Texture2D<float4> Upscaled : register(t0);
Texture2D<float4> Frame : register(t1);
Texture2D<float2> Motion : register(t2); // of the nearest thing round each drawn pixel
Texture2D<float> GlowBefore : register(t3);
RWTexture2D<unorm float4> Picture : register(u0);
RWTexture2D<float> Glow : register(u1);
SamplerState Smooth : register(s1);

[numthreads(8, 8, 1)]
void FinishCS(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)Size.zw)) {
        return;
    }
    const int2 last = int2(Size.xy) - 1;
    const float2 at = (float2(id.xy) + 0.5) * (Size.xy / Size.zw) + Params.xy;
    const int2 nearest = clamp(int2(floor(at)), int2(0, 0), last);
    const int2 corner = int2(floor(at - 0.5));
    const float2 f = at - 0.5 - float2(corner);
    float glow = 0.0;
    float2 range = float2(1.0e30, -1.0e30);
    [unroll]
    for (int y = -1; y <= 1; ++y) {
        [unroll]
        for (int x = -1; x <= 1; ++x) {
            const int2 cell = nearest + int2(x, y);
            const float sampled = Frame.Load(int3(clamp(cell, int2(0, 0), last), 0)).a;
            range = float2(min(range.x, sampled), max(range.y, sampled));
            const float2 weight = 1.0 - min(abs(float2(cell) - float2(corner) - f), 1.0);
            glow += sampled * weight.x * weight.y;
        }
    }
    const float2 before = (float2(id.xy) + 0.5) / Size.zw + Motion.Load(int3(nearest, 0));
    if (Params.z > 0.0 && all(before >= 0.0) && all(before <= 1.0)) {
        glow = lerp(glow, clamp(GlowBefore.SampleLevel(Smooth, before, 0.0), range.x, range.y), Params.z);
    }
    Glow[id.xy] = glow;
    Picture[id.xy] = float4(Upscaled.Load(int3(id.xy, 0)).rgb, glow);
}
)hlsl";

  /**
   * The picture into the bound target, pixel by pixel.
   */
  inline constexpr char kFsr3DrawSource[] = R"hlsl(
Texture2D<float4> Picture : register(t4);

float4 DrawVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 DrawPS(float4 position : SV_Position) : SV_Target
{
    return Picture.Load(int3(int2(position.xy), 0));
}
)hlsl";
} // namespace scfa::gal
