// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the blur behind the interface's glass (UiBackdrop.cpp) in three passes, where
// frame.fx takes six for the same picture. The screen goes to a quarter of its size in one pass, whose four filtered
// reads are the mean of the same 16 pixels as two halvings. frame.fx's 7-tap blur, twice across and twice down, is one
// pass across and one down with the kernel blurred by itself, 13 texels wide; a filtered read between two texels takes
// both, so 7 reads do. That is 18 reads for each pixel of the quarter in place of 28 and the halvings.
// tests/renderscale/GlassBlurTests.cpp holds both against each other.

#include <array>
#include <cstddef>

namespace moho::glass
{
  /**
   * frame.fx's BlurWeight, from the middle outwards.
   */
  constexpr std::array<double, 4> kFrameBlurWeights{0.199471, 0.176033, 0.120985, 0.102734};

  /**
   * The reads of the blur's pass on one side of the middle, in texels from it, and their weights.
   */
  struct Reads
  {
    double middle = 0;
    std::array<double, 3> offset{};
    std::array<double, 3> weight{};
  };

  /**
   * frame.fx's kernel blurred by itself, two neighbouring texels to a read.
   */
  [[nodiscard]] constexpr Reads BlurReads()
  {
    const auto weightAt = [](const int texel) {
      const int distance = texel < 0 ? -texel : texel;
      return distance < 4 ? kFrameBlurWeights[static_cast<std::size_t>(distance)] : 0.0;
    };
    const auto twice = [&weightAt](const int texel) {
      double sum = 0;
      for (int at = -3; at <= 3; ++at) {
        sum += weightAt(at) * weightAt(texel - at);
      }
      return sum;
    };
    Reads reads;
    reads.middle = twice(0);
    for (int pair = 0; pair < 3; ++pair) {
      const double nearer = twice(2 * pair + 1);
      const double farther = twice(2 * pair + 2);
      reads.weight[static_cast<std::size_t>(pair)] = nearer + farther;
      reads.offset[static_cast<std::size_t>(pair)] = 2 * pair + 1 + (farther / (nearer + farther));
    }
    return reads;
  }

  /**
   * The part of a picture that `GlassQuarterPS` reads: its share of the picture's width and height, and the last place
   * in it, the middle of its last pixels. The whole picture ends with the sampler's own clamp.
   */
  struct PicturePart
  {
    std::array<float, 2> share{1.0f, 1.0f};
    std::array<float, 2> last{1.0f, 1.0f};
  };

  /**
   * The top left `width` x `height` pixels of a picture of `fullWidth` x `fullHeight`.
   */
  [[nodiscard]] constexpr PicturePart TopLeftPart(
    const int width,
    const int height,
    const int fullWidth,
    const int fullHeight
  )
  {
    const auto of = [](const float pixels, const int full) {
      return pixels / static_cast<float>(full);
    };
    const auto right = static_cast<float>(width);
    const auto bottom = static_cast<float>(height);
    return {
      {of(right, fullWidth), of(bottom, fullHeight)}, {of(right - 0.5f, fullWidth), of(bottom - 0.5f, fullHeight)}
    };
  }

  /**
   * Entry points: `GlassVS` (one full-screen triangle), `GlassQuarterPS` and `GlassBlurPS`.
   */
  inline constexpr char kGlassSource[] = R"hlsl(
cbuffer GlassConstants : register(b0)
{
    float4 uSize;    // 1 / the drawn target's width and height
    float4 uTexel;   // one texel of the picture that is read: for GlassBlurPS along the pass alone
    float4 uOffsets; // GlassBlurPS's reads beside the middle, in texels; for GlassQuarterPS the part of the picture that is
                     // read: xy its share of the width and height, zw the last place inside it
    float4 uWeights; // their weights, and the middle's
};
Texture2D<float4> scfa_picture : register(t4);
SamplerState LinearSampler : register(s0);

struct GlassVertex { float4 position : SV_Position; };
GlassVertex GlassVS(uint id : SV_VertexID)
{
    GlassVertex o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.position = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float4 Read(float2 uv) { return scfa_picture.SampleLevel(LinearSampler, uv, 0); }

float4 ReadPart(float2 uv) { return Read(min(uv, uOffsets.zw)); }

float4 GlassQuarterPS(GlassVertex v) : SV_Target0
{
    float2 uv = (floor(v.position.xy) + 0.5) * uSize.xy * uOffsets.xy;
    float2 o = uTexel.xy;
    return 0.25 *
        (ReadPart(uv - o) + ReadPart(uv + o) + ReadPart(uv + float2(o.x, -o.y)) + ReadPart(uv + float2(-o.x, o.y)));
}

float4 GlassBlurPS(GlassVertex v) : SV_Target0
{
    float2 uv = (floor(v.position.xy) + 0.5) * uSize.xy;
    float4 sum = uWeights.w * Read(uv);
    sum += uWeights.x * (Read(uv - uOffsets.x * uTexel.xy) + Read(uv + uOffsets.x * uTexel.xy));
    sum += uWeights.y * (Read(uv - uOffsets.y * uTexel.xy) + Read(uv + uOffsets.y * uTexel.xy));
    sum += uWeights.z * (Read(uv - uOffsets.z * uTexel.xy) + Read(uv + uOffsets.z * uTexel.xy));
    return sum;
}
)hlsl";
} // namespace moho::glass
