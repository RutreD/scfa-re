// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

#include "platform/PlatformDefines.h"
#include "scfa/gal/backends/common/ColourGrade.h"
#include "scfa/view/RenderShare.h"
#include "scfa/view/ScreenSpaces.h"

/**
 * Added in our engine implementation: render scale. The 3D world is drawn into a target that is a fraction of the
 * window, or up to twice as wide and high, and then brought to the back buffer's size before the interface, which is
 * drawn at native resolution
 * (docs/graphics/RENDERER_BACKENDS.md, "Render scale"). This header holds the quality table, the pure arithmetic around
 * the pass and the HLSL (shared by Direct3D 11, 12 and Vulkan through the GPU programs of GpuDriven.h); a host test
 * runs the same source on a software device.
 *
 * The upscaler is our own, in the spirit of an edge-adaptive spatial upscaler:
 *   - Upscale: the 4x4 source texels around the sample point are weighted with a Lanczos-2 style kernel whose axes
 *   follow the local image
 *     structure. A structure tensor of the luma (bilinearly blended from the four central texels) gives the edge
 *     direction and how one-sided the neighbourhood is; the kernel is stretched along the edge and tightened across it,
 *     so a diagonal edge is reconstructed as a clean line instead of a staircase. The result is clamped to the range of
 *     the four texels around the sample, which removes ringing.
 *   - Sharpen: a contrast-adaptive 5-tap pass on the upscaled image. The negative lobe is limited per pixel to what the
 *   neighbours can take
 *     without leaving the 0..1 range, so flat areas and already-bright edges get nothing and thin dark lines get the
 *     most.
 *   - Shrink: a world drawn larger than the view. Each pixel is the average of the texels it covers, by the area it
 *   covers of each.
 */
namespace scfa::gal
{
  // The size that the 3D picture has is decided in the core (scfa/view/RenderShare.h).
  using view::AutomaticRenderScale;
  using view::DefaultRenderShare;
  using view::DrawsAtWindowSize;
  using view::kAutomaticRenderPixels;
  using view::kDefaultRenderShare;
  using view::kLargestRenderShare;
  using view::kSmallestRenderShare;
  using view::PictureShare;
  using view::PictureSizeShare;
  using view::RenderScaleFactorFor;
  using view::RenderScaleWithin;
  using view::RequestedRenderScale;

  /**
   * The longest side of a world drawn larger than the window, in pixels. A graphics card for Direct3D 11 takes 16384;
   * Vulkan promises 4096, which is what some phones have.
   */
  inline constexpr float kLongestRenderSide = SCFA_PLATFORM_ANDROID ? 4096.0f : 8192.0f;

  /**
   * About the bytes of graphics memory that one pixel of a world drawn larger than the window takes with every effect
   * on: colour, depth, two helper targets and their depth (20), the HDR frame, its copy, the interface's mark and the
   * bloom (23), the grass's copies and the weather's surface (16).
   */
  inline constexpr float kRenderBytesPerPixel = 60.0f;

  /**
   * @brief The largest share of each side the world of a window this size may be drawn at: at least 1.
   *
   * A world drawn larger than the window keeps each side to kLongestRenderSide and its targets to a quarter of the
   * graphics memory. With more than the card has, Windows moves textures out of it and every frame stutters.
   * @param windowWidth,windowHeight The window's size in pixels.
   * @param memory The graphics memory in bytes, 0 when the API can't say: only the sides count then.
   */
  [[nodiscard]] inline float LargestRenderShareFor(
    const int windowWidth,
    const int windowHeight,
    const std::uint64_t memory
  ) noexcept
  {
    if (windowWidth <= 0 || windowHeight <= 0) {
      return 1.0f;
    }
    const float width = static_cast<float>(windowWidth);
    const float height = static_cast<float>(windowHeight);
    float share = std::min(kLargestRenderShare, kLongestRenderSide / std::max(width, height));
    if (memory != 0U) {
      // A 32-bit game has 4 GB of addresses for everything, and its targets may take some of them.
      constexpr std::uint64_t kMost = sizeof(void*) == 4U ? 2ULL << 30U : ~0ULL;
      const float pixels = static_cast<float>(std::min(memory, kMost)) * 0.25f / kRenderBytesPerPixel;
      share = std::min(share, std::sqrt(pixels / (width * height)));
    }
    return std::max(share, 1.0f);
  }

  /**
   * @brief Whether the depth the world left behind fits what is drawn over the view afterwards.
   *
   * A world drawn smaller fills only the upper left part of the depth. Its picture is then brought to the view's size,
   * its depth is not, so a point of the view would be compared with another point of the world.
   * @param worldWidth,worldHeight The size the world was drawn at, in pixels.
   * @param viewWidth,viewHeight The view's size, at which its order lines and outlines are drawn.
   */
  [[nodiscard]] constexpr bool WorldDepthFitsView(
    const int worldWidth,
    const int worldHeight,
    const int viewWidth,
    const int viewHeight
  ) noexcept
  {
    return worldWidth == viewWidth && worldHeight == viewHeight;
  }

  /**
   * Whether ren_RenderScaleFast's one pass may stand in for the upscale, its sharpening, FXAA and Post, at any scale
   * below 1: switched on, no TAA, FXAA or no post-process anti-aliasing (not SMAA), Sharpening Low (0.25) or off, and
   * not the diagnostic sharpness (< 0). The pass grades the picture itself.
   */
  [[nodiscard]] inline bool CanUseFastScale(
    bool enabled,
    int taa,
    int aa,
    float sharpen,
    float scaleSharpness
  ) noexcept
  {
    return enabled && taa == 0 && (aa == 0 || aa == 1) && sharpen >= 0.0f && sharpen <= 0.25f && scaleSharpness >= 0.0f;
  }

  /**
   * Size of the scaled target for a window extent: rounded up, at least 1.
   */
  [[nodiscard]] inline std::uint32_t RenderScaleExtent(
    const std::uint32_t extent,
    const float factor
  ) noexcept
  {
    const float scaled = std::ceil(static_cast<float>(extent) * factor - 1.0e-4f);
    return std::max(1U, static_cast<std::uint32_t>(scaled));
  }

  using RenderScaleRect = view::Area;

  /**
   * The rectangle of the scaled target that stands for `window` (a view's pixel rectangle in the window): origin
   * rounded down, far edge rounded up, so adjacent views neither leave a gap nor overlap by more than a pixel.
   */
  [[nodiscard]] inline RenderScaleRect RenderScaleSourceRect(
    const RenderScaleRect& window,
    const float factor,
    const std::uint32_t targetWidth,
    const std::uint32_t targetHeight
  ) noexcept
  {
    const int x0 = std::max(0, static_cast<int>(std::floor(static_cast<float>(window.x) * factor + 1.0e-4f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(static_cast<float>(window.y) * factor + 1.0e-4f)));
    const int x1 = std::min(
      static_cast<int>(targetWidth),
      static_cast<int>(std::ceil(static_cast<float>(window.x + window.width) * factor - 1.0e-4f))
    );
    const int y1 = std::min(
      static_cast<int>(targetHeight),
      static_cast<int>(std::ceil(static_cast<float>(window.y + window.height) * factor - 1.0e-4f))
    );
    RenderScaleRect rect;
    rect.x = x0;
    rect.y = y0;
    rect.width = std::max(0, x1 - x0);
    rect.height = std::max(0, y1 - y0);
    return rect;
  }

  /**
   * The b0 block of the programs (float4s, so every backend lays it out alike).
   */
  struct RenderScaleConstants
  {
    float source[4]; ///< texels of the scaled target: x, y, width, height of the region that is upscaled
    float dest[4];   ///< pixels of the back buffer: x, y, width, height of the region it fills
    float params[4]; ///< sharpness 0..1, then for FastScalePS 1 / the scaled target's width and height, 0
    float grade[4];  ///< for FastScalePS: ColourGradeValues, 0
  };
  static_assert(sizeof(RenderScaleConstants) == 64, "four float4");

  [[nodiscard]] inline RenderScaleConstants BuildRenderScaleConstants(
    const RenderScaleRect& source,
    const RenderScaleRect& dest,
    const float sharpness
  ) noexcept
  {
    RenderScaleConstants constants{};
    constants.source[0] = static_cast<float>(source.x);
    constants.source[1] = static_cast<float>(source.y);
    constants.source[2] = static_cast<float>(source.width);
    constants.source[3] = static_cast<float>(source.height);
    constants.dest[0] = static_cast<float>(dest.x);
    constants.dest[1] = static_cast<float>(dest.y);
    constants.dest[2] = static_cast<float>(dest.width);
    constants.dest[3] = static_cast<float>(dest.height);
    constants.params[0] = std::clamp(sharpness, -1.0f, 1.0f); // < 0: diagnostic, the scaled texels unfiltered
    return constants;
  }

  /**
   * HLSL. Entry points: `ScaleVS` (one full-screen triangle), `UpscalePS` (source texture `t4` -> the upscaled colour),
   * `ShrinkPS` (the same for a source larger than the view, up to twice as wide and high) and `SharpenPS`
   * (`t4` is the upscaled image, at back buffer coordinates). `Load` only, so the sampler is never used. Pixel
   * coordinates come from SV_Position floored (Vulkan draws through a viewport the engine shifts by half a pixel: the
   * floor is right either way).
   */
  inline constexpr char kRenderScaleSource[] = R"hlsl(
cbuffer ScaleConstants : register(b0)
{
    float4 uSource; // texels of the scaled target: x, y, width, height
    float4 uDest;   // back buffer pixels: x, y, width, height
    float4 uParams; // sharpness; for FastScalePS also 1 / the scaled target's width and height
    float4 uGrade;  // for FastScalePS: ColourGrade's vibrance, contrast and film
};
#ifndef SCALE_TEXTURE_REG
#define SCALE_TEXTURE_REG t4
#endif
Texture2D<float4> scfa_scene : register(SCALE_TEXTURE_REG);

struct ScaleVertex { float4 position : SV_Position; };
ScaleVertex ScaleVS(uint id : SV_VertexID)
{
    ScaleVertex o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.position = float4(p * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float ScaleLuma(float3 c) { return dot(c, float3(0.25, 0.5, 0.25)); }

// Kernel weight at squared distance x2 (0..4): a smooth polynomial with Lanczos-2's zeros at 1 and 2 and the value 1 at 0.
float ScaleKernel(float x2)
{
    float a = 0.4 * x2 - 1.0;
    float b = 0.25 * x2 - 1.0;
    return (1.5625 * a * a - 0.5625) * b * b * step(x2, 4.0);
}

float4 UpscalePS(ScaleVertex v) : SV_Target0
{
    int2 pixel = int2(floor(v.position.xy));
    // The sample point in texels of the scaled target, continuous (texel i has its centre at i + 0.5).
    float2 uv = (float2(pixel) + 0.5 - uDest.xy) * (uSource.zw / uDest.zw) + uSource.xy;
    if (uParams.x < 0.0)
    {
        // diagnostic (ren_RenderScaleSharpness = -1): the texels of the scaled world as they are, no filter
        int2 lo0 = int2(uSource.xy);
        return scfa_scene.Load(int3(clamp(int2(floor(uv)), lo0, lo0 + int2(uSource.zw) - 1), 0));
    }
    float2 f = uv - 0.5;
    float2 base = floor(f);
    float2 fr = f - base;
    int2 origin = int2(base) - 1;
    int2 lo = int2(uSource.xy);
    int2 hi = lo + int2(uSource.zw) - 1;

    float3 c[16];
    float l[16];
    float glow[16];
    [unroll] for (int j = 0; j < 4; ++j)
    {
        [unroll] for (int i = 0; i < 4; ++i)
        {
            int2 p = clamp(origin + int2(i, j), lo, hi);
            float4 texel = scfa_scene.Load(int3(p, 0));
            float3 s = texel.rgb;
            glow[j * 4 + i] = texel.a;
            c[j * 4 + i] = s;
            l[j * 4 + i] = ScaleLuma(s);
        }
    }

    // Structure tensor of the luma gradient at the four central texels, blended with the bilinear weights of the sample point.
    float4 bw = float4((1.0 - fr.x) * (1.0 - fr.y), fr.x * (1.0 - fr.y), (1.0 - fr.x) * fr.y, fr.x * fr.y);
    float txx = 0.0, tyy = 0.0, txy = 0.0;
    [unroll] for (int q = 0; q < 4; ++q)
    {
        int ci = 1 + (q & 1);
        int cj = 1 + (q >> 1);
        float gx = l[cj * 4 + ci + 1] - l[cj * 4 + ci - 1];
        float gy = l[(cj + 1) * 4 + ci] - l[(cj - 1) * 4 + ci];
        txx += bw[q] * gx * gx;
        tyy += bw[q] * gy * gy;
        txy += bw[q] * gx * gy;
    }
    // Eigen decomposition of [[txx, txy], [txy, tyy]]: the normal is the strong gradient direction, the edge runs across it.
    float tr = txx + tyy;
    float dif = txx - tyy;
    float root = sqrt(dif * dif + 4.0 * txy * txy);
    float lam1 = 0.5 * (tr + root);
    float lam2 = 0.5 * (tr - root);
    float2 normal = float2(1.0, 0.0);
    if (root > 1.0e-8)
        normal = normalize(float2(dif + root, 2.0 * txy));
    else if (tyy > txx)
        normal = float2(0.0, 1.0);
    float2 edge = float2(-normal.y, normal.x);
    // One-sidedness of the neighbourhood (0 isotropic, 1 a clean edge) gated by its contrast, so noise and flat areas keep the plain kernel.
    float aniso = (lam1 - lam2) / (lam1 + lam2 + 1.0e-6);
    float contrast = saturate(sqrt(lam1) * 6.0);
    float a = aniso * contrast;
    float alongScale = lerp(1.0, 0.72, a);   // < 1: the kernel reaches further along the edge
    float acrossScale = lerp(1.0, 1.30, a);  // > 1: and is tighter across it

    float3 sum = 0.0;
    float wsum = 0.0;
    [unroll] for (int j2 = 0; j2 < 4; ++j2)
    {
        [unroll] for (int i2 = 0; i2 < 4; ++i2)
        {
            float2 d = float2(float(i2 - 1), float(j2 - 1)) - fr;
            float along = dot(d, edge) * alongScale;
            float across = dot(d, normal) * acrossScale;
            float w = ScaleKernel(along * along + across * across);
            sum += w * c[j2 * 4 + i2];
            wsum += w;
        }
    }
    float3 result = sum / max(wsum, 1.0e-5);
    // No ringing: stay inside the range of the four texels the sample point lies between.
    float3 mn = min(min(c[5], c[6]), min(c[9], c[10]));
    float3 mx = max(max(c[5], c[6]), max(c[9], c[10]));
    // Alpha is the glow that bloom takes from the finished frame: the nearest texel's, as temporal anti-aliasing takes it.
    float2 column = fr.x < 0.5 ? float2(glow[5], glow[9]) : float2(glow[6], glow[10]);
    float alpha = fr.y < 0.5 ? column.x : column.y;
    return float4(clamp(result, mn, mx), alpha);
}

// The average of the texels a pixel covers, each by the area covered: at most 3 along a side, for a source of up to
// twice the view's width and height. Alpha, the glow, with them.
float4 ShrinkPS(ScaleVertex v) : SV_Target0
{
    float2 ratio = uSource.zw / uDest.zw;
    float2 from = (floor(v.position.xy) - uDest.xy) * ratio + uSource.xy;
    float2 to = from + ratio;
    int2 lo = int2(uSource.xy);
    int2 hi = lo + int2(uSource.zw) - 1;
    int2 first = int2(floor(from + 1.0e-3));
    float4 sum = 0.0;
    float wsum = 0.0;
    [unroll] for (int j = 0; j < 3; ++j)
    {
        [unroll] for (int i = 0; i < 3; ++i)
        {
            int2 cell = first + int2(i, j);
            float2 covered = max(min(to, float2(cell) + 1.0) - max(from, float2(cell)), 0.0);
            float w = covered.x * covered.y;
            sum += w * scfa_scene.Load(int3(clamp(cell, lo, hi), 0));
            wsum += w;
        }
    }
    return sum / max(wsum, 1.0e-5);
}

float4 SharpenPS(ScaleVertex v) : SV_Target0
{
    int2 pixel = int2(floor(v.position.xy));
    int2 lo = int2(uDest.xy);
    int2 hi = lo + int2(uDest.zw) - 1;
    float4 centre = scfa_scene.Load(int3(pixel, 0));
    float3 cc = centre.rgb;
    float3 cn = scfa_scene.Load(int3(clamp(pixel + int2(0, -1), lo, hi), 0)).rgb;
    float3 cs = scfa_scene.Load(int3(clamp(pixel + int2(0, 1), lo, hi), 0)).rgb;
    float3 cw = scfa_scene.Load(int3(clamp(pixel + int2(-1, 0), lo, hi), 0)).rgb;
    float3 ce = scfa_scene.Load(int3(clamp(pixel + int2(1, 0), lo, hi), 0)).rgb;
    float3 mn = min(min(cn, cs), min(cw, ce));
    float3 mx = max(max(cn, cs), max(cw, ce));
    // How negative the lobe may get before the result reaches 0 (low side) or 1 (high side), per channel; the least of the three channels
    // limits the pixel so no colour shifts.
    float3 hitMin = mn / (4.0 * mx + 1.0e-5);
    float3 hitMax = (1.0 - mx) / (4.0 * mn - 4.0 - 1.0e-5);
    float3 lobes = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0)) * uParams.x;
    float3 result = (lobe * (cn + cs + cw + ce) + cc) / (4.0 * lobe + 1.0);
    return float4(saturate(result), centre.a);
}
)hlsl";

  /**
   * ren_RenderScaleFast's pass, after kRenderScaleSource: one bilinear sample of the scaled world, clamped to this
   * view's texels, and the colour grade. With sharpening the phase between texel centres is eased, which steepens edges
   * without ringing.
   */
  inline constexpr char kFastScaleSource[] = SCFA_COLOUR_GRADE_HLSL R"hlsl(
SamplerState FastSampler : register(s0);
float4 FastScalePS(ScaleVertex v) : SV_Target0
{
    float2 pos = floor(v.position.xy) + 0.5 - uDest.xy;
    float2 texel = pos * (uSource.zw / uDest.zw) + uSource.xy - 0.5;
    float2 phase = frac(texel);
    float2 eased = phase * phase * (3.0 - 2.0 * phase);
    texel += (eased - phase) * saturate(2.0 * uParams.x);
    float2 bounded = clamp(texel, uSource.xy, uSource.xy + uSource.zw - 1.0);
    float2 uv = (bounded + 0.5) * uParams.yz;
    const float4 scene = scfa_scene.SampleLevel(FastSampler, uv, 0);
    return float4(ColourGrade(scene.rgb, uGrade.x, uGrade.y, uGrade.z), scene.a); // alpha: the glow that bloom reads
}
)hlsl";

  [[nodiscard]] inline std::string RenderScaleSource()
  {
    return std::string(kRenderScaleSource);
  }
} // namespace scfa::gal
