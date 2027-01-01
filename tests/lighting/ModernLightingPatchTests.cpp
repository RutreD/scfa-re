// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the modern lighting patch (src/moho/render/lighting/ModernLightingPatch): it refuses text it does not
// recognise and leaves it untouched, and with SCFA_STOCK_FX_DIR (a folder with FAF's stock mesh.fx and terrain.fx,
// extracted from effects.nx2) it patches both, and the patches that run after it in the effect chain (shadow filter,
// dynamic lights) still find their anchors in its text.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "moho/render/HdrShader.h"
#include "moho/render/lighting/ModernLighting.h"
#include "scfa/gal/upscale/TemporalUpscalerShader.h"
#include "moho/render/WideBloomShader.h"
#include "moho/render/WeatherD3D9.h"
#include "moho/render/WeatherShader.h"
#include "moho/render/WeatherSnow.h"
#include "moho/render/lighting/ModernLightingPatch.h"
#include "moho/render/lights/LightEffectPatch.h"
#include "moho/render/shadow/ShadowEffectPatch.h"
#include "moho/terrain/water/TerrainWaterLevelPatch.h"

namespace
{
  using namespace moho::lighting;

  std::size_t Count(
    const std::string& s,
    const std::string& needle
  )
  {
    std::size_t n = 0;
    for (std::size_t p = s.find(needle); p != std::string::npos; p = s.find(needle, p + needle.size())) {
      ++n;
    }
    return n;
  }

  long Braces(
    const std::string& s
  )
  {
    long depth = 0;
    for (const char c : s) {
      depth += c == '{' ? 1 : (c == '}' ? -1 : 0);
    }
    return depth;
  }
} // namespace

// A shadow that takes the sun's three quarters of the light leaves a quarter, and the frame stores that encoded: about
// half, not a quarter. Stones and cloud shadows multiply the frame by it, so a quarter would draw them near black.
TEST(
  ModernLighting,
  ShadowFactorIsTheEncodedShareOfTheSkyLight
)
{
  EXPECT_NEAR(moho::lighting::FrameFactorInShadow(3.0f, 1.0f), std::pow(0.25f, 1.0f / 2.2f), 1.0e-5f);
  EXPECT_GT(moho::lighting::FrameFactorInShadow(3.0f, 1.0f), 0.5f);
  // no sun: the shadow changes nothing; no sky: it never draws quite black; no light at all: nothing to take
  EXPECT_FLOAT_EQ(moho::lighting::FrameFactorInShadow(0.0f, 1.0f), 1.0f);
  EXPECT_FLOAT_EQ(moho::lighting::FrameFactorInShadow(1.0f, 0.0f), 0.05f);
  EXPECT_FLOAT_EQ(moho::lighting::FrameFactorInShadow(0.0f, 0.0f), 1.0f);
}

TEST(
  ModernLightingPatch,
  RefusesUnknownTextAndLeavesItAlone
)
{
  for (const std::string original : {std::string(), std::string("float4 main() : COLOR0 { return 0; }")}) {
    std::string mesh = original;
    const PatchResult m = PatchMeshLighting(mesh);
    EXPECT_FALSE(m.patched);
    EXPECT_FALSE(m.error.empty());
    EXPECT_EQ(mesh, original);
    std::string terrain = original;
    const PatchResult t = PatchTerrainLighting(terrain);
    EXPECT_FALSE(t.patched);
    EXPECT_FALSE(t.error.empty());
    EXPECT_EQ(terrain, original);
  }
}

TEST(
  ModernLightingPatch,
  StockMeshKeepsTheOtherPatchesAnchors
)
{
  std::string text = stock_effects::Read("mesh.fx");
  if (text.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  const std::string original = text;
  const PatchResult r = PatchMeshLighting(text);
  ASSERT_TRUE(r.patched) << r.error;
  EXPECT_EQ(Count(text, "float3 PBR(\n    NORMALMAPPED_VERTEX vertex,"), 1u);
  EXPECT_EQ(Count(text, "float3 ScfaClassicPBR(\n    NORMALMAPPED_VERTEX vertex,"), 1u);
  EXPECT_EQ(Count(text, "return ScfaModernMeshPBR("), 1u);
  // what faces down takes the ground's light (ren_ModernGroundBounce) in place of the cube's floor
  EXPECT_EQ(Count(text, "float4 scfaGroundLight = float4(0, 0, 0, 0);"), 1u);
  EXPECT_EQ(Count(text, "scfaGroundLight.rgb, below * scfaGroundLight.w);"), 1u);
  EXPECT_EQ(Count(text, "scfaGroundLight.rgb, mirrorBelow);"), 1u);
  EXPECT_EQ(Braces(text), Braces(original));
  // the new PBR() comes after the old one and before its first caller (PBR_UEF)
  EXPECT_LT(text.find("float3 ScfaClassicPBR("), text.find("float3 PBR("));
  EXPECT_LT(text.find("float3 PBR("), text.find("float4 PBR_UEF("));

  // twice: refused, unchanged
  std::string again = text;
  EXPECT_FALSE(PatchMeshLighting(again).patched);
  EXPECT_EQ(again, text);

  // trees and rocks: the near ones and the far ones, each reading the shadow map once
  const std::size_t lookups = Count(text, "ComputeShadow( vertex.shadow, hiDefShadows)");
  const PatchResult props = PatchPropLighting(text);
  ASSERT_TRUE(props.patched) << props.error;
  EXPECT_EQ(props.sites, 4);
  EXPECT_EQ(Count(text, "color = ScfaModernProp("), 4u);
  EXPECT_EQ(Count(text, "scfaPropLight.x > 0.5 && vertex.material.w < 0.5"), 4u);
  EXPECT_EQ(Count(text, "if (maskAlbedo || glow || scfaPropLight.x < 0.5) { environment = "), 1u);
  EXPECT_EQ(Count(text, "float scfaPropShadow = ComputeShadow( vertex.shadow, hiDefShadows);"), 3u);
  EXPECT_EQ(Count(text, "float scfaPropShadow = ComputeShadow(vertex.shadow, true);"), 1u);
  EXPECT_EQ(Count(text, "ComputeShadow( vertex.shadow, hiDefShadows)"), lookups);
  EXPECT_LT(text.find("float3 ScfaEnvironment("), text.find("float3 ScfaModernProp("));
  EXPECT_LT(text.find("float3 ScfaModernProp("), text.find("color = ScfaModernProp("));
  EXPECT_EQ(Braces(text), Braces(original));
  EXPECT_FALSE(PatchPropLighting(text).patched);
  std::string unlit = original;
  EXPECT_FALSE(PatchPropLighting(unlit).patched); // needs the units' lighting first
  EXPECT_EQ(unlit, original);

  // the shadow filter and the dynamic lights continue from this text
  std::string shadowed = text;
  const moho::shadowfilter::PatchResult shadow = moho::shadowfilter::PatchMeshEffect(shadowed, true);
  EXPECT_TRUE(shadow.patched) << shadow.error;
  const moho::lights::EffectPatchResult lit = moho::lights::PatchMeshEffect(shadowed);
  EXPECT_TRUE(lit.patched) << lit.error;
  std::string litOnly = text;
  EXPECT_TRUE(moho::lights::PatchMeshEffect(litOnly).patched);
}

TEST(
  ModernLightingPatch,
  StockTerrainKeepsTheOtherPatchesAnchors
)
{
  std::string text = stock_effects::Read("terrain.fx");
  if (text.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  const std::string original = text;
  // the water levels run first in the chain
  std::string leveled = original;
  const moho::water::TerrainWaterLevelPatchResult levels = moho::water::PatchTerrainWaterLevels(leveled);
  for (std::string* source : {&text, &leveled}) {
    if (source == &leveled && !levels.patched) {
      continue;
    }
    const std::string before = *source;
    const PatchResult r = PatchTerrainLighting(*source);
    ASSERT_TRUE(r.patched) << r.error;
    EXPECT_EQ(r.sites, 2);
    EXPECT_EQ(Count(*source, "ScfaModernGround(inNormal, worldTerrain.xy, -viewDirection"), 1u);
    EXPECT_EQ(Count(*source, "color = ScfaModernGround(n, inV.mTexWT.xy, v, albedo, F0"), 1u);
    EXPECT_EQ(Braces(*source), Braces(before));
    // the creases know where the pixel lies in the picture of normals
    EXPECT_EQ(Count(*source, "scfaNormalAt = inTex.xy / inTex.w;"), 1u);
    // the modern colour comes after the classic one and before the water's tint, in both functions
    const std::size_t lit = source->find("// calculate the lit pixels\nfloat4 CalculateLighting(");
    ASSERT_NE(lit, std::string::npos);
    const std::size_t modernLit = source->find("ScfaModernGround(inNormal", lit);
    EXPECT_LT(source->find("    color.rgb = light * inAlbedo;\n", lit), modernLit);
    EXPECT_LT(modernLit, source->find("ApplyWaterColor(", lit));

    std::string shadowed = *source;
    const moho::shadowfilter::PatchResult shadow = moho::shadowfilter::PatchTerrainEffect(shadowed, true);
    EXPECT_TRUE(shadow.patched) << shadow.error;
    const moho::lights::EffectPatchResult dyn = moho::lights::PatchTerrainEffect(shadowed);
    EXPECT_TRUE(dyn.patched) << dyn.error;
    // the dynamic lights go over the modern colour, before the water's tint
    const std::size_t litAt = shadowed.find("// calculate the lit pixels\nfloat4 CalculateLighting(");
    const std::size_t dynLine = shadowed.find("color.rgb = DynLightsOver(color.rgb, inAlbedo, DynLightTerrainFew(");
    ASSERT_NE(dynLine, std::string::npos);
    EXPECT_LT(shadowed.find("ScfaModernGround(inNormal", litAt), dynLine);
    EXPECT_LT(dynLine, shadowed.find("ApplyWaterColor(", litAt));
  }
}

/**
 * The snow pass is appended to terrain.fx only when the file has every name it reads (WeatherSnow.h): a missing one
 * would break every ground shader of an effect compiled as one program.
 */
TEST(
  WeatherSnowFits,
  NeedsEveryNameThePassReads
)
{
  std::string text;
  for (const std::string_view need : moho::kWeatherSnowNeeds) {
    text.append(need).append(" ...\n");
  }
  EXPECT_TRUE(moho::WeatherSnowFits(text));
  for (const std::string_view need : moho::kWeatherSnowNeeds) {
    std::string without = text;
    without.erase(without.find(need), need.size());
    EXPECT_FALSE(moho::WeatherSnowFits(without)) << need;
  }
  EXPECT_FALSE(moho::WeatherSnowFits(""));
}

/**
 * Each name the pass reads appears in it, so the list cannot fall behind the shader.
 */
TEST(
  WeatherSnowFits,
  ListsNamesThePassUses
)
{
  const std::string_view source(moho::kWeatherSnowSource);
  for (const std::string_view need :
       {"ComputeShadow(",
        "SampleScreen(",
        "NormalSampler",
        "ShadowsEnabled",
        "WaterElevation",
        "LightingMultiplier",
        "ShadowFillColor",
        "CameraPosition",
        "TerrainVS(",
        "mTexWT",
        "mTexSS",
        "mShadow"}) {
    EXPECT_NE(source.find(need), std::string_view::npos) << need;
  }
}

/**
 * Automatic exposure: the meter writes one exposure the tone map reads, eased from the last frame's within its
 * limits, and the interface drawn in the world keeps the exposure without it.
 */
TEST(
  HdrAutoExposure,
  MetersOnceAndLeavesTheInterfaceAlone
)
{
  const std::string_view hdr(moho::kHdrShaderSource);
  for (const std::string_view need :
       {"void ExposureCS(",
        "RWStructuredBuffer<float4> ExposureState : register(u0)",
        "StructuredBuffer<float4> Exposure : register(t0)",
        "clamp(Auto.x / max(average, 1.0e-4), Auto.y, Auto.z)",
        "lerp(last.x, target, target > last.x ? Auto.w : Mask.w)",
        "const float metered = Mask.y > 0.5 ? Exposure[0].x : 1.0;",
        "lerp(mapped, saturate(plain),"}) {
    EXPECT_NE(hdr.find(need), std::string_view::npos) << need;
  }
  EXPECT_EQ(hdr.find("lerp(mapped, saturate(light),"), std::string_view::npos);
}

/**
 * The bloom spreads light above white before the exposure and the curve, from the float frame, not the display value.
 */
TEST(
  HdrBloom,
  SpreadsLightBeforeTheCurve
)
{
  const std::string_view hdr(moho::kHdrShaderSource);
  EXPECT_NE(
    hdr.find("glow = Bloom.SampleLevel(Linear, position.xy * Auto.yz, 0).rgb * (Auto.x * Params.x * metered);"),
    std::string_view::npos
  );
  // With a share set, it fills that much of the room the exposed pixel leaves up to white, and no more.
  EXPECT_NE(hdr.find("room = Auto.w * max(1.0 - max(light.r, max(light.g, light.b)), 0.0);"), std::string_view::npos);
  // Bloom goes into the light before the curve, but the interface blends towards the picture without it.
  EXPECT_LT(hdr.find("light += glow;"), hdr.find("mapped = FilmCurve(light)"));
  EXPECT_NE(hdr.find("const float3 plain = pow(display, 2.2) * Params.x;"), std::string_view::npos);
  EXPECT_NE(hdr.find("mapped = lerp(mapped, saturate(plain), Second.Load("), std::string_view::npos);
  EXPECT_EQ(hdr.find("plain +="), std::string_view::npos);
  const std::string_view wide(moho::kWideBloomShaderSource);
  EXPECT_NE(wide.find("float4 DownHdrPS("), std::string_view::npos);
  // In linear light, and capped: an infinite pixel times its own zero weight is no number, which lit a whole block.
  EXPECT_NE(wide.find("pow(clamp(Glow.SampleLevel(Linear, at, 0).rgb, 0.0, 64.0), 2.2)"), std::string_view::npos);
}

/**
 * The strategic view settles the automatic exposure at none, inside the easing, so zooming doesn't make it jump.
 */
TEST(
  HdrExposure,
  SettlesAtNoneInTheStrategicView
)
{
  const std::string_view hdr(moho::kHdrShaderSource);
  const std::size_t target = hdr.find("Auto.y, Auto.z), 1.0, Params.y);");
  ASSERT_NE(target, std::string_view::npos);
  EXPECT_LT(target, hdr.find("exposure = lerp(last.x, target,"));
}

/**
 * The glow amount in alpha is blended over frames with the colour: taken from this frame alone, thin glowing lines
 * blinked in the bloom with the sub-pixel offset.
 */
TEST(
  TemporalAAShader,
  BlendsTheGlowAmount
)
{
  const std::string_view taa(scfa::gal::kTemporalAAShaderSource);
  EXPECT_NE(taa.find("clamp(history.a, glowRange.x, glowRange.y)"), std::string_view::npos);
  EXPECT_EQ(taa.find("float4(result, drawn.a)"), std::string_view::npos);
}

/**
 * The snow undoes the HDR pass's two curves: both shaders carry the same constants, and each curve given the snow's
 * inverse of a value gives that value back.
 */
TEST(
  WeatherSnowFits,
  UndoesTheHdrCurves
)
{
  const std::string_view hdr(moho::kHdrShaderSource);
  EXPECT_NE(hdr.find("x * (8.7364 * x + 0.6491) / (x * (8.4619 * x + 2.0395) + 1.0)"), std::string_view::npos);
  EXPECT_NE(hdr.find("mapped = FilmCurve(light);"), std::string_view::npos);
  EXPECT_NE(hdr.find("min(x, knee) + span * (1.0 - exp(-over / span))"), std::string_view::npos);
  const std::string_view snow(moho::kWeatherSnowSource);
  for (const std::string_view inverse : {
         "8.7364 - 8.4619 * t", "0.6491 - 2.0395 * t", "4.0 * a * t", "/ (2.0 * a)", "- span * log(1.0 - over / span)"
       }) {
    EXPECT_NE(snow.find(inverse), std::string_view::npos) << inverse;
  }
  const auto film = [](const double x) {
    return x * (8.7364 * x + 0.6491) / (x * (8.4619 * x + 2.0395) + 1.0);
  };
  const auto filmInverse = [](const double t) {
    const double a = 8.7364 - 8.4619 * t;
    const double b = 0.6491 - 2.0395 * t;
    return (-b + std::sqrt(b * b + 4.0 * a * t)) / (2.0 * a);
  };
  const double knee = 0.6;
  const double span = 1.0 - knee;
  const auto rollOff = [&](const double x) {
    return std::min(x, knee) + span * (1.0 - std::exp(-std::max(x - knee, 0.0) / span));
  };
  const auto rollOffInverse = [&](const double t) {
    return std::min(t, knee) - span * std::log(1.0 - std::max(t - knee, 0.0) / span);
  };
  for (double t = 0.05; t < 0.97; t += 0.05) {
    EXPECT_NEAR(film(filmInverse(t)), t, 1.0e-6) << t;
    EXPECT_NEAR(rollOff(rollOffInverse(t)), t, 1.0e-6) << t;
  }
}

/**
 * Added in our engine implementation: the snow on units writes its colour through the same curve function as the
 * ground's snow, with the curve the surface pass is given, so a snowed roof matches the snowed ground beside it.
 */
TEST(
  WeatherSnowFits,
  UnitSnowSharesTheGroundsCurve
)
{
  const std::string_view ground(moho::kWeatherSnowSource);
  const std::string_view surface(moho::kWeatherShaderSource);
  for (const std::string_view source : {ground, surface}) {
    EXPECT_NE(source.find("float3 WeatherSnowDisplay(float3 c, float packedCurve)"), std::string_view::npos);
  }
  EXPECT_NE(ground.find("WeatherSnowDisplay(c, WeatherSnowParams.w)"), std::string_view::npos);
  // both take the hour's light (day and night) before the curve, as a display colour gets none from the scene
  EXPECT_NE(ground.find("c *= WeatherSnowTint.rgb;"), std::string_view::npos);
  EXPECT_NE(
    surface.find("WeatherSnowDisplay(float3(0.9, 0.92, 0.95) * relative * DayTint.rgb, Box.z)"), std::string_view::npos
  );
}

/**
 * The snow's tint is widened by what the curve's slope narrows it by, at most 1.5 times: not at all below the
 * roll-off's knee, and the film curve's slope is its true derivative.
 */
TEST(
  WeatherSnowFits,
  TintFollowsTheCurvesSlope
)
{
  const std::string_view snow(moho::kWeatherSnowSource);
  for (const std::string_view line :
       {"slope = 1.0 - over / span;",
        "slope = ((17.4728 * y + 0.6491) * d - n * (16.9238 * y + 2.0395)) / (d * d);",
        "float gain = clamp(brightness / max(linearBrightness * slope, 1.0e-4), 1.0, 1.5);",
        "float3 tinted = max(brightness + (target - brightness) * gain, 0.0);"}) {
    EXPECT_NE(snow.find(line), std::string_view::npos) << line;
  }
  const auto film = [](const double y) {
    return y * (8.7364 * y + 0.6491) / (y * (8.4619 * y + 2.0395) + 1.0);
  };
  const auto filmSlope = [](const double y) {
    const double n = y * (8.7364 * y + 0.6491);
    const double d = y * (8.4619 * y + 2.0395) + 1.0;
    return ((17.4728 * y + 0.6491) * d - n * (16.9238 * y + 2.0395)) / (d * d);
  };
  for (double light = 0.05; light < 3.0; light += 0.05) {
    const double h = 1.0e-5;
    EXPECT_NEAR(filmSlope(light), (film(light + h) - film(light - h)) / (2.0 * h), 1.0e-6) << light;
  }
  const double knee = 0.6;
  const double span = 1.0 - knee;
  const auto rollOffGain = [&](const double brightness) {
    const double over = std::max(std::min(brightness, knee + span * 0.98) - knee, 0.0);
    const double linear = std::min(brightness, knee) - span * std::log(1.0 - over / span);
    return std::clamp(brightness / std::max(linear * (1.0 - over / span), 1.0e-4), 1.0, 1.5);
  };
  for (double brightness = 0.01; brightness <= knee; brightness += 0.01) {
    EXPECT_DOUBLE_EQ(rollOffGain(brightness), 1.0) << brightness;
  }
  for (double brightness = knee; brightness < 1.0; brightness += 0.01) {
    EXPECT_GE(rollOffGain(brightness), 1.0) << brightness;
    EXPECT_LE(rollOffGain(brightness), 1.5) << brightness;
  }
}

/**
 * Snow on units takes the sun's shadow from meshes nearer the sun and is lit with the ground snow pass's formula (the
 * map's light and shadow fill), so a shaded roof matches shaded ground snow; the open-sun reference takes the fill too.
 */
TEST(
  WeatherSnowFits,
  UnitSnowTakesTheSunsShadow
)
{
  const std::string_view surface(moho::kWeatherShaderSource);
  for (const std::string_view line :
       {"Texture2D<float4> ShadowMap : register(t4);",
        "float MeshSunSeen(float3 world, float3 n)",
        "(caster.g > 0.5 || caster.r + bias >= z)",
        "const float sunSeen = lerp(MeshSunSeen(p, n), 1.0, ground * (1.0 - foliageHere));",
        "float3 light = MapSun.rgb * lit * sunSeen + sky;",
        "light = MapSun.w * light + ShadowParams.yzw * (1.0 - light);",
        "openSun = MapSun.w * openSun + ShadowParams.yzw * (1.0 - openSun);"}) {
    EXPECT_NE(surface.find(line), std::string_view::npos) << line;
  }
  const std::string_view ground(moho::kWeatherSnowSource);
  for (const std::string_view line :
       {"float3 light = SunColor * lit * shadow + SunAmbience * float3(0.86, 0.93, 1.07);",
        "light = LightingMultiplier * light + ShadowFillColor * (1 - light);",
        "openSun = LightingMultiplier * openSun + ShadowFillColor * (1 - openSun);"}) {
    EXPECT_NE(ground.find(line), std::string_view::npos) << line;
  }
}

/**
 * Lit snow written through the snow colour's curve inverse comes back from the HDR pass's per-channel curve within 6
 * of 255 on every channel, for knees 0.2 to 0.9, the film curve and exposures 0.5 to 2.
 */
TEST(
  WeatherSnowFits,
  LitSnowComesBackThroughTheCurve
)
{
  using Rgb = std::array<double, 3>;
  const auto display = [](const Rgb& c, const int curve, const double exposure, const double knee) {
    Rgb target{};
    for (int i = 0; i < 3; ++i) {
      target[i] = std::pow(std::clamp(c[i], 0.0, 1.0), 2.2);
    }
    const double brightness = std::max(target[0] * 0.3 + target[1] * 0.59 + target[2] * 0.11, 1.0e-4);
    double linear = brightness;
    double slope = 1.0;
    if (curve == 2) {
      const double span = 1.0 - knee;
      const double over = std::max(std::min(brightness, knee + span * 0.98) - knee, 0.0);
      linear = std::min(brightness, knee) - span * std::log(1.0 - over / span);
      slope = 1.0 - over / span;
    } else {
      const double t = std::min(brightness, 0.98);
      const double a = 8.7364 - 8.4619 * t;
      const double b = 0.6491 - 2.0395 * t;
      linear = (-b + std::sqrt(b * b + 4.0 * a * t)) / (2.0 * a);
      const double y = linear;
      const double n = y * (8.7364 * y + 0.6491);
      const double d = y * (8.4619 * y + 2.0395) + 1.0;
      slope = ((17.4728 * y + 0.6491) * d - n * (16.9238 * y + 2.0395)) / (d * d);
    }
    const double gain = std::clamp(brightness / std::max(linear * slope, 1.0e-4), 1.0, 1.5);
    Rgb out{};
    for (int i = 0; i < 3; ++i) {
      const double tinted = std::max(brightness + (target[i] - brightness) * gain, 0.0);
      out[i] = std::pow(std::max(tinted * (linear / brightness) / exposure, 0.0), 1.0 / 2.2);
    }
    return out;
  };
  const auto hdrPass = [](const double written, const int curve, const double exposure, const double knee) {
    const double light = std::pow(std::max(written, 0.0), 2.2) * exposure;
    double mapped = 0.0;
    if (curve == 2) {
      const double span = std::max(1.0 - knee, 1.0e-3);
      mapped = std::min(light, knee) + span * (1.0 - std::exp(-std::max(light - knee, 0.0) / span));
    } else {
      const double y = light;
      mapped = y * (8.7364 * y + 0.6491) / (y * (8.4619 * y + 2.0395) + 1.0);
    }
    return std::pow(std::clamp(mapped, 0.0, 1.0), 1.0 / 2.2);
  };
  const std::array<std::pair<int, double>, 4> curves{{{2, 0.2}, {2, 0.6}, {2, 0.9}, {1, 0.6}}};
  for (const auto& [curve, knee] : curves) {
    for (const double exposure : {0.5, 1.0, 2.0}) {
      for (const double light : {0.6, 0.8, 1.0}) {
        const Rgb c{0.9 * light, 0.92 * light, 0.95 * light};
        const Rgb written = display(c, curve, exposure, knee);
        for (int i = 0; i < 3; ++i) {
          EXPECT_NEAR(hdrPass(written[i], curve, exposure, knee) * 255.0, c[i] * 255.0, 6.0)
            << "curve " << curve << " knee " << knee << " exposure " << exposure << " light " << light << " channel "
            << i;
        }
      }
    }
  }
}

/**
 * A stone's shadow on lying snow is as dark as any other shadow there: the factor takes open snow to what the snow pass
 * lights shaded snow with, also through the curves the HDR pass puts after it. The light is a warm low sun's.
 */
TEST(
  WeatherSnowFits,
  ShadowOnSnowIsTheSnowsOwn
)
{
  moho::SnowLight light{};
  light.sunUp = 0.64f;
  light.multiplier = 1.35f;
  light.sun = {1.0f, 0.8f, 0.45f};
  light.ambience = {0.05f, 0.07f, 0.1f};
  light.fill = {0.082f, 0.0f, 0.0f};
  const std::array<float, 3> plain = moho::SnowShadowFactor(light);
  EXPECT_NEAR(plain[0], 0.131f, 2.0e-3f);
  EXPECT_NEAR(plain[1], 0.103f, 2.0e-3f);
  EXPECT_NEAR(plain[2], 0.250f, 2.0e-3f);
  const std::array<float, 3> snow{0.9f, 0.92f, 0.95f};
  for (const float curve : {2100.6f, 2100.2f, 1100.6f}) {
    light.packedCurve = curve;
    const std::array<float, 3> factor = moho::SnowShadowFactor(light);
    const std::array<float, 3> open = moho::WeatherSnowDisplay(snow, curve);
    const std::array<float, 3> shaded =
      moho::WeatherSnowDisplay({snow[0] * plain[0], snow[1] * plain[1], snow[2] * plain[2]}, curve);
    for (std::size_t i = 0U; i < 3U; ++i) {
      EXPECT_NEAR(open[i] * factor[i], shaded[i], 2.0e-3f) << "curve " << curve << " channel " << i;
      EXPECT_LT(factor[i], 0.35f) << "curve " << curve << " channel " << i;
    }
  }
  // no sun at all: nothing for a shadow to take away
  light.packedCurve = 0.0f;
  light.sun = {0.0f, 0.0f, 0.0f};
  for (const float share : moho::SnowShadowFactor(light)) {
    EXPECT_FLOAT_EQ(share, 1.0f);
  }
}

/**
 * Wet ground is matte: the mirror of the sky and the sharp glint of the sun belong to puddles alone, on every renderer,
 * and puddles stand only on level ground. The highlight between them is broad and capped.
 */
TEST(
  WeatherWetGround,
  OnlyPuddlesMirror
)
{
  const std::string_view surface(moho::kWeatherShaderSource);
  const std::size_t begin = surface.find("void WetGround(");
  ASSERT_NE(begin, std::string_view::npos);
  const std::string_view ground = surface.substr(begin, surface.find("\n}\n", begin) - begin);
  const std::size_t puddles = ground.find("[branch] if (puddle > 0.0) {");
  ASSERT_NE(puddles, std::string_view::npos);
  const std::string_view matte = ground.substr(0, puddles);
  EXPECT_EQ(matte.find("reflect("), std::string_view::npos);
  EXPECT_EQ(matte.find("RainyWaterNormal("), std::string_view::npos);
  EXPECT_NE(matte.find("const float a2 = 0.5 * 0.5 * 0.5 * 0.5;"), std::string_view::npos);
  EXPECT_NE(matte.find("(4.0 * nv), 0.16)"), std::string_view::npos);
  EXPECT_NE(matte.find("puddle = smoothstep(0.0, rim, level - bar) * flat;"), std::string_view::npos);
  const std::string_view water = ground.substr(puddles);
  EXPECT_NE(water.find("reflect(-view, water)"), std::string_view::npos);
  EXPECT_NE(water.find("* puddle * wet;"), std::string_view::npos);
  // what is mirrored is the sky at the map's hour: a puddle at night does not shine like one at noon
  EXPECT_NE(water.find("SkyTint.rgb * DayTint.rgb"), std::string_view::npos);
  // the sun in it levels off (at 2.5 / 6 of the sun's colour), so after the rain no puddle has hard white shapes
  EXPECT_NE(water.find("max(roughness, 0.25)"), std::string_view::npos);
  EXPECT_NE(water.find("sun * bright / (1.0 + 6.0 * bright)"), std::string_view::npos);

  const std::string_view old(moho::kWeatherGroundSource);
  EXPECT_NE(old.find("* 0.35 * pool;"), std::string_view::npos);
  EXPECT_NE(old.find("* 0.03 * WeatherWetLook.z * (1.0 - pool)"), std::string_view::npos);
}

/**
 * While it rains the sun in a lake is a broad soft patch behind clouds: a narrow, bright highlight on the tilted water
 * breaks up into hard white shapes. Only what the rain adds is drawn, and it comes and goes with the wetness.
 */
TEST(
  WeatherRainOnWater,
  SunIsASoftPatch
)
{
  const std::string_view surface(moho::kWeatherShaderSource);
  const std::size_t begin = surface.find("float3 WaterReflection(");
  ASSERT_NE(begin, std::string_view::npos);
  const std::string_view mirror = surface.substr(begin, surface.find("\n}\n", begin) - begin);
  EXPECT_NE(mirror.find("const float a2 = 0.3 * 0.3 * 0.3 * 0.3;"), std::string_view::npos);
  EXPECT_NE(mirror.find("sun * (bright / (1.0 + 6.0 * bright))"), std::string_view::npos);
  EXPECT_NE(mirror.find("(1.0 - 0.6 * saturate(MapAmbience.w * 1.4))"), std::string_view::npos);
  EXPECT_EQ(mirror.find("SceneColour"), std::string_view::npos);
  const std::size_t pass = surface.find("void WaterRainCS(");
  ASSERT_NE(pass, std::string_view::npos);
  EXPECT_NE(
    surface.find("max(WaterReflection(n, -dir) - flat, 0.0) * SunColor.w * saturate(", pass), std::string_view::npos
  );
}

/**
 * Snow lies by the land's slope: a decal's relief on level ground leaves no bare ring in it.
 */
TEST(
  WeatherSnowFits,
  DecalReliefKeepsNoSnowOff
)
{
  const std::string_view snow(moho::kWeatherSnowSource);
  EXPECT_NE(snow.find("float relief = max(facet.y - ground.y, 0.0);"), std::string_view::npos);
  EXPECT_NE(snow.find("WeatherSnowCover(p, laid, "), std::string_view::npos);
}

/**
 * The snow's tessellated twin reads every name on its list, and the list holds every outside name the twin reads, so
 * a terrain.fx or terrain_tess.fx without one keeps the flat snow pass instead of failing the whole build.
 */
TEST(
  WeatherSnowTessFits,
  ListsNamesTheTwinUses
)
{
  const std::string_view source(moho::kWeatherSnowTessSource);
  for (std::string_view need : moho::kWeatherSnowTessNeeds) {
    if (need.starts_with("struct ")) {
      need.remove_prefix(7);
    }
    const std::size_t space = need.find(' ');
    if (space != std::string_view::npos) {
      need = need.substr(space + 1);
    }
    if (need.ends_with("(")) {
      need.remove_suffix(1);
    }
    EXPECT_NE(source.find(need), std::string_view::npos) << need;
  }
  for (const std::string_view used :
       {"TerrainTessVS",
        "TerrainTessFactors",
        "TerrainTessSurface",
        "TerrainTessFade",
        "calculateHomogenousCoordinate",
        "ShadowMatrix",
        "VS_OUTPUT",
        "Stratum0AlbedoTile",
        "Stratum3NormalTile"}) {
    bool listed = false;
    for (const std::string_view need : moho::kWeatherSnowTessNeeds) {
      listed = listed || need.find(used) != std::string_view::npos;
    }
    EXPECT_TRUE(listed) << used;
  }
}

/**
 * Where the ground's tessellation ends, the snow's twin rises by less than the depth buffer can tell from the ground,
 * and rounding dropped triangles of it on the hillsides: those patches are pulled a hair towards the camera, after
 * everything else has read the position.
 */
TEST(
  WeatherSnowTessFits,
  StaysOverTheGroundItLiesOn
)
{
  const std::string_view source(moho::kWeatherSnowTessSource);
  const std::size_t read = source.find("result.mTexSS = result.mPos;");
  const std::size_t pulled =
    source.find("result.mPos.z -= WeatherSnowTessHair * WeatherSnowTessInReach(a, b, c) * result.mPos.w;");
  ASSERT_NE(read, std::string_view::npos);
  ASSERT_NE(pulled, std::string_view::npos);
  EXPECT_LT(read, pulled);
  EXPECT_LT(pulled, source.find("technique TWeatherSnowTess"));
  // A few steps of a 24-bit depth buffer and no more: a large pull puts far snow in front of what stands on it.
  const std::string_view declared = "static const float WeatherSnowTessHair = ";
  const std::size_t at = source.find(declared);
  ASSERT_NE(at, std::string_view::npos);
  const double hair = std::strtod(std::string(source.substr(at + declared.size(), 16)).c_str(), nullptr);
  EXPECT_GE(hair, 2.0 / 16777216.0);
  EXPECT_LE(hair, 16.0 / 16777216.0);
  // Only patches the tessellation's reach may touch; the rest must stay bit for bit on the ground.
  EXPECT_NE(source.find("return (nearest - longest < TerrainTessFadeEnd) ? 1.0 : 0.0;"), std::string_view::npos);
}

/**
 * A face the ground's normal picture calls sheer keeps that smooth normal, levelled to the horizon, and a short one
 * leans to up; the mesh's flat facet stands in only where the picture holds no normal at all.
 */
TEST(
  WeatherSnowFits,
  KeepsTheGroundsNormalOnSheerFaces
)
{
  const std::string_view snow(moho::kWeatherSnowSource);
  EXPECT_NE(snow.find("bool hasMap = mappedLength > 0.02 && mappedLength < 1.5;"), std::string_view::npos);
  EXPECT_NE(
    snow.find("float3(mapped.x, max(mapped.y, 0.02) + 2.0 * saturate(0.3 - mappedLength), mapped.z)"),
    std::string_view::npos
  );
  EXPECT_NE(snow.find("hasMap ? normalize(lerp(mappedUp, float3(0, 1, 0), soften))"), std::string_view::npos);
}

/**
 * The strip the waves wash stays bare, however flat the shore, in the ground's snow pass and in the pass that paints
 * snow where that one does not reach, by the same band and weight, so the two agree along a shore.
 */
TEST(
  WeatherSnowFits,
  LeavesTheWashedStripAtTheWaterBare
)
{
  const std::string_view snow(moho::kWeatherSnowSource);
  EXPECT_NE(snow.find("static const float WeatherSnowShoreWidth = 3.5;"), std::string_view::npos);
  EXPECT_NE(snow.find("static const float WeatherSnowShoreBand = 1.2;"), std::string_view::npos);
  EXPECT_NE(snow.find("clamp(WeatherSnowShoreWidth * tilt, 0.2, WeatherSnowShoreBand)"), std::string_view::npos);
  EXPECT_NE(snow.find("- shore * 1.3) / 0.2"), std::string_view::npos);
  const std::string_view surface(moho::kWeatherShaderSource);
  EXPECT_NE(surface.find("clamp(3.5 * tilt, 0.2, 1.2)) * (1.0 - onUnit)"), std::string_view::npos);
  EXPECT_NE(surface.find("- shore * 1.3) / 0.2"), std::string_view::npos);
}
