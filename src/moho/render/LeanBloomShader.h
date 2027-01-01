// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// `ren_BloomLean` (LeanBloom.h): frame.fx's bloom with a pass and 12 of its 28 reads less, for the same picture.
// - The glowing parts are taken from the window's picture itself, whose filtered read at half its size is the mean the
//   copy of that size held (Direct3D 11's copy holds one pixel of the four). The copy also rounded it to 8 bits, which
//   the shader does here: the four blurs multiply what they are given by 1.5 each, so a mean that isn't rounded would
//   come out several steps apart.
// - Each blur reads four of frame.fx's seven texels a pixel. The seven of a pixel and the seven of the one beside it
//   are eight texels together: each of the two reads four, weighs them for both and takes the other's sum from the
//   screen derivatives (QuadShare.h, which goes in front). Two texels to a filtered read would do as well, but a card
//   places such a read to a 256th of a texel only, and four blurs make two steps of 255 of that.
// frame.fx's reads lie on the middles of texels, and its targets start at the corner, so the blocks the card shades do.

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>

namespace moho::leanbloom
{
  /**
   * Whether `frame` (frame.fx's text) makes the bloom this stands in for; a mod's own keeps its passes.
   */
  [[nodiscard]] inline bool KnowsFrame(
    std::string_view frame
  )
  {
    std::string text(frame);
    std::erase_if(text, [](const char c) {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    });
    const std::initializer_list<std::string_view> parts{
      "floatBlurKernel[]={-3,-2,-1,0,1,2,3,};",
      "floatBlurWeight[]={0.102734,0.120985,0.176033,0.199471,0.176033,0.120985,0.102734,};",
      "floatMinimumGlow=0.02;",
      "{float4c=tex2D(FrameSamplerLinear1,Tex1);c.a=saturate((c.a-MinimumGlow)*GlowCopyScale+GlowCopyAdd);c=c*c.a;"
      "returnc;}",
      "Color+=BlurWeight[i]*tex2D(FrameSamplerLinear1,Tex1+float2(BlurKernel[i]/framewidth,0));Color*=BlurScale;"
      "returnColor;}",
      "Color+=BlurWeight[i]*tex2D(FrameSamplerLinear1,Tex1+float2(0,BlurKernel[i]/frameheight));Color*=BlurScale;"
      "returnColor;}",
      "float4AddPS(float4Pos:POSITION,float2Tex1:TEXCOORD0,float2Tex2:TEXCOORD1):COLOR{"
      "returntex2D(FrameSamplerLinear1,Tex1);",
      "techniqueTFrameAdd{passP0{AlphaState(AlphaBlend_One_One)",
    };
    return std::ranges::all_of(parts, [&text](const std::string_view part) {
      return text.find(part) != std::string::npos;
    });
  }

  inline constexpr char kShaderSource[] = R"hlsl(
cbuffer LeanBloomConstants : register(b0)
{
    float4 Target;  // 1 / the drawn target's width and height; z: 1 where LeanBlurPS runs down the columns
    float4 Glow;    // x, y: the glow amount's scale and bias; z: what a blur multiplies by
    float4 Weights; // frame.fx's BlurWeight, from the middle outwards
};

Texture2D<float4> Picture : register(t4);
SamplerState Linear : register(s0);

float4 LeanVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

// The window's picture at half its size, times how much each place glows.
float4 LeanExtractPS(float4 position : SV_Position) : SV_Target
{
    float4 c = Picture.SampleLevel(Linear, position.xy * Target.xy, 0);
    c = floor(c * 255.0 + 0.5) / 255.0; // as a copy of 8 bits a channel holds it
    c.a = saturate((c.a - 0.02) * Glow.x + Glow.y);
    return c * c.a;
}

float4 LeanBlurPS(float4 position : SV_Position) : SV_Target
{
    const float2 uv = position.xy * Target.xy;
    const float2 turn = QuadTurn(uint2(position.xy) & 1);
    const bool down = Target.z > 0.0;
    // One texel towards the other pixel of the pair.
    const float2 towards = down ? float2(0.0, turn.y * Target.y) : float2(turn.x * Target.x, 0.0);
    const float4 behind3 = Picture.SampleLevel(Linear, uv - 3.0 * towards, 0);
    const float4 behind1 = Picture.SampleLevel(Linear, uv - towards, 0);
    const float4 other = Picture.SampleLevel(Linear, uv + towards, 0);
    const float4 beyond3 = Picture.SampleLevel(Linear, uv + 3.0 * towards, 0);
    const float4 own = Weights.w * (behind3 + beyond3) + Weights.y * (behind1 + other);
    const float4 forOther = Weights.x * other + Weights.z * (behind1 + beyond3);
    const float4 across = QuadBeside(forOther, turn);
    const float4 along = QuadUnder(forOther, turn);
    return (own + (down ? along : across)) * Glow.z;
}
)hlsl";
} // namespace moho::leanbloom
