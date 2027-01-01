// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the water2.fx source patch (src/moho/terrain/water/WaterEffectPatch): it must refuse text it does not
// recognise and leave it untouched, and, when SCFA_STOCK_FX_DIR names a folder with FAF's stock water2.fx (extract it
// from effects.nx2; the file is not part of this repository), patch it completely and consistently: both lookups
// replaced, the helpers declared before the pixel shader, the braces balanced, and a second patch of the patched text
// refused (it must not stack).

#include <cstdlib>
#include "../StockEffects.h"
#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "moho/terrain/water/WaterEffectPatch.h"
#include "moho/terrain/water/WaterReflectionPatch.h"

namespace
{
#define CHECK(cond) EXPECT_TRUE(cond)

  bool ReadFile(
    const std::string& path,
    std::string& out
  )
  {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
      return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
  }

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

  void TestRefusesUnknownText()
  {
    for (const std::string original :
         {std::string(),
          std::string("float4 main() : COLOR { return 0; }\n"),
          std::string("float4 HighFidelityPS(int x) : COLOR { return tex2D(ReflectionSampler, p); }\n")}) {
      std::string text = original;
      const moho::water::EffectPatchResult result = moho::water::PatchWaterEffect(text);
      CHECK(!result.patched);
      CHECK(!result.error.empty());
      CHECK(text == original);
    }
  }

  void TestReflectionRefusesUnknownText()
  {
    for (const std::string original :
         {std::string(),
          std::string("float4 main() : COLOR { return 0; }\n"),
          std::string("float4 HighFidelityPS(int x) : COLOR { return tex2D(ReflectionSampler, p); }\n")}) {
      std::string text = original;
      const moho::water::ReflectionPatchResult result = moho::water::PatchWaterReflections(text);
      CHECK(!result.patched);
      CHECK(!result.error.empty());
      CHECK(text == original);
    }
  }

  /**
   * `base` is a water2.fx (stock or already filtered); the reflection patch must add the scene additions in the right
   * places, once.
   */
  void TestReflectionPatch(
    const std::string& base,
    const char* const label
  )
  {
    SCOPED_TRACE(label);
    std::string text = base;
    const moho::water::ReflectionPatchResult result = moho::water::PatchWaterReflections(text);
    CHECK(result.patched);
    if (!result.patched) {
      ADD_FAILURE() << result.error;
      return;
    }
    CHECK(text.size() > base.size());
    CHECK(Braces(text) == Braces(base));
    CHECK(Count(text, "ScfaWaterReflection(ViewPosition - inV.mViewVec, viewVector, N, screenPos)") == 1);
    // the march is behind a branch (it is skipped where a steep view shows nothing of it), and so is the caustic web
    CHECK(Count(text, "[branch] if (waterSsrParams.x > 0.5 && dir.y > 0.02 && grazing > 0.0)") == 1);
    CHECK(Count(text, "[branch] if (scfaCausticAmount > 0.0 && scfaFoot < 1.0)") == 1);
    CHECK(Count(text, "ScfaWaterPath(refractionPos, scfaSurfaceZ, scfaEye)") == 1);
    CHECK(Count(text, "ScfaCaustic(scfaBed.xz, scfaVerticalDepth, scfaFoot)") == 1);
    CHECK(Count(text, "sunReflection *= (1.0 - ssrHit.a) * scfaShadow;") == 1);
    CHECK(Count(text, "refractedPixels.rgb *= ScfaWaterShade(scfaShadow, waterDepth);") == 1);
    // the shadow map is read under the name the effect layer knows as a lighting shadow lookup, so the cascade atlas
    // applies to the water
    CHECK(Count(text, "texture ShadowTexture;") == 1);
    CHECK(Count(text, "Texture   = (ShadowTexture);") == 1);
    CHECK(Count(text, "waterShadowTexture") == 0);
    // the caustic web stays one block the lab compiles on its own
    CHECK(Count(text, "// ---- CAUSTIC WEB BEGIN") == 1 && Count(text, "// ---- CAUSTIC WEB END") == 1);
    // without the simulation patch in the text the caustics see a flat surface
    CHECK(Count(text, "#define SCFA_WATER_SIM 1") == 0);
    // the declarations come before the pixel shader that calls them
    const std::size_t helper = text.find("float4 ScfaWaterReflection(");
    const std::size_t shader = text.find("float4 HighFidelityPS(");
    CHECK(helper != std::string::npos && shader != std::string::npos && helper < shader);
    // everything after the pixel shader is untouched
    const std::size_t tail = base.rfind("technique");
    CHECK(tail != std::string::npos && text.substr(text.size() - (base.size() - tail)) == base.substr(tail));
    std::string again = text;
    CHECK(!moho::water::PatchWaterReflections(again).patched);
    CHECK(again == text);

    // with the simulation's ripple function declared before the pixel shader the caustics follow the simulation
    std::string withSim = base;
    withSim.insert(
      withSim.find("float4 HighFidelityPS("),
      "float4 ScfaWaterRipple(float2 xz)\n{\n    return float4(0, 0, 0, 0);\n}\n"
    );
    CHECK(moho::water::PatchWaterReflections(withSim).patched);
    CHECK(Count(withSim, "#define SCFA_WATER_SIM 1") == 1);
  }

  void TestStockEffect(
    const std::string& stock
  )
  {
    std::string text = stock;
    const moho::water::EffectPatchResult result = moho::water::PatchWaterEffect(text);
    CHECK(result.patched);
    if (!result.patched) {
      ADD_FAILURE() << result.error;
      return;
    }
    CHECK(text.size() > stock.size());
    CHECK(Braces(text) == Braces(stock));
    CHECK(Count(text, "tex2D(ReflectionSampler, refractionPos)") == 0);
    CHECK(Count(text, "tex2D(RefractionSampler, refractionPos)") == 0);
    CHECK(Count(text, "ScfaSampleReflection(refractionPos)") == 1);
    CHECK(Count(text, "ScfaSampleRefraction(refractionPos, backGroundPixels)") == 1);
    CHECK(Count(text, "float3 scfa_WaterFilter") == 1);
    CHECK(Count(text, "returnPixels.rgb = water;") == 0);
    CHECK(Count(text, "returnPixels.rgb = ScfaShoreline(water, screenPos);") == 1);
    // the helpers come before the pixel shader that calls them, and after the samplers they read
    const std::size_t helper = text.find("float4 ScfaSampleReflection(");
    const std::size_t shader = text.find("float4 HighFidelityPS(");
    CHECK(helper != std::string::npos && shader != std::string::npos && helper < shader);
    CHECK(text.find("sampler ReflectionSampler") < helper);
    CHECK(text.find("sampler RefractionSampler") < helper);
    // the techniques and everything after the pixel shader are untouched
    const std::size_t tail = stock.rfind("technique");
    CHECK(tail != std::string::npos && text.substr(text.size() - (stock.size() - tail)) == stock.substr(tail));
    // a patched text is not patched again
    std::string again = text;
    CHECK(!moho::water::PatchWaterEffect(again).patched);
    CHECK(again == text);

    // the scene reflections patch chains onto the filtered text and onto the stock text alike
    TestReflectionPatch(stock, "stock");
    TestReflectionPatch(text, "filtered");
  }

  /**
   * The detailed water (water_hd.fx's WaterHdPS): the same filter through its own lookups. The excerpt has the
   * anchor lines in their places.
   */
  const char* const kDetailExcerpt =
    "float4 WaterHdPS(VS_OUTPUT inV) : COLOR\n"
    "{\n"
    "    float2 refractionPos = screenPos;\n"
    "    float4 refractedPixels = backGroundPixels;\n"
    "    [branch] if (dot(bend, bend) > 0.0625 * screenPixel * screenPixel) {\n"
    "        refractedPixels = tex2Dlod(RefractionSampler, float4(refractionPos, 0.0, 0.0));\n"
    "    }\n"
    "    float4 unitReflections = tex2D(ReflectionSampler, refractionPos);\n"
    "    float4 returnPixels;\n"
    "    returnPixels.rgb = water;\n"
    "    return returnPixels;\n"
    "}\n";

  void CheckDetailQuality(
    const std::string& base,
    const char* const label
  )
  {
    std::string text = base;
    const moho::water::EffectPatchResult result = moho::water::PatchWaterDetailQuality(text);
    CHECK(result.patched);
    if (!result.patched) {
      ADD_FAILURE() << label << ": " << result.error;
      return;
    }
    CHECK(Braces(text) == Braces(base));
    CHECK(Count(text, "tex2D(ReflectionSampler, refractionPos)") == 0);
    CHECK(Count(text, "tex2Dlod(RefractionSampler, float4(refractionPos, 0.0, 0.0))") == 0);
    CHECK(Count(text, "ScfaSampleReflection(refractionPos)") == 1);
    CHECK(Count(text, "ScfaSampleRefractionLod(refractionPos, backGroundPixels, scfaFootprint)") == 1);
    CHECK(Count(text, "returnPixels.rgb = ScfaShoreline(water, screenPos);") == 1);
    // the footprint is taken outside the branch of the bent read, before it
    const std::size_t footprint = text.find("const float2 scfaFootprint = ScfaFootprint(refractionPos);");
    const std::size_t branch = text.find("[branch] if (dot(bend, bend)");
    CHECK(footprint != std::string::npos && branch != std::string::npos && footprint < branch);
    std::string again = text;
    CHECK(!moho::water::PatchWaterDetailQuality(again).patched);
    CHECK(again == text);
  }

  /**
   * The detailed water takes the reflections and the shade of units where its anchors are, and keeps the rest.
   */
  const char* const kDetailReflectionExcerpt =
    "float4 WaterHdPS(VS_OUTPUT inV) : COLOR\n"
    "{\n"
    "    const float strength = WaterHdCausticGain * shallow * waterTexture.r;\n"
    "    refractedPixels.rgb = lerp(refractedPixels.rgb, waterColor, tint);\n"
    "    float4 skyReflection = texCUBE(SkySampler, R);\n"
    "    float3 reflections = lerp(skyReflection.rgb, unitReflections.rgb, saturate(unitReflections.a));\n"
    "    const float4 slopes = WaterHdSwellSlopes;\n"
    "    WaterHdSwell(slopeSum, lost, wavePos, seconds, perWave, 41.0, slopes.x);\n"
    "    WaterHdSwell(slopeSum, lost, wavePos, seconds, perWave, 26.0, slopes.y);\n"
    "    WaterHdSwell(slopeSum, lost, wavePos, seconds, perWave, 16.5, slopes.z);\n"
    "    WaterHdSwell(slopeSum, lost, wavePos, seconds, perWave, 6.6, slopes.w);\n"
    "    float3 water = lerp(refractedPixels.rgb, reflections,\n"
    "        saturate(fresnel * skyAmount) * lerp(WaterHdClearReflection, 1.0, distant) * shoreReflection);\n"
    "    const float sunVisible = waterTexture.r * (1.0 - saturate(unitReflections.a * 4.0)) * step(0.0, L.y);\n"
    "    return returnPixels;\n"
    "}\n"
    "float4 WaterHdSelectPS(VS_OUTPUT inV) : COLOR\n"
    "{\n"
    "    if (WaterHdEnabled > 0.5) {\n"
    "        return WaterHdPS(inV);\n"
    "    }\n"
    "    return HighFidelityPS(inV);\n"
    "}\n";

  void CheckDetailReflections(
    const std::string& base,
    const char* const label
  )
  {
    SCOPED_TRACE(label);
    std::string text = base;
    const moho::water::ReflectionPatchResult result = moho::water::PatchWaterDetailReflections(text);
    ASSERT_TRUE(result.patched) << result.error;
    CHECK(Braces(text) == Braces(base));
    CHECK(Count(text, "ScfaWaterReflection(worldPos, viewVector, N, screenPos)") == 1);
    CHECK(
      Count(text, "reflections = lerp(lerp(reflections, ssrHit.rgb, ssrHit.a), unitReflections.rgb, scfaShip);") == 1
    );
    CHECK(Count(text, "WaterHdCausticGain * 4.0 * waterAbsorbParams.z * shallow") == 1);
    CHECK(Count(text, "step(0.0, L.y) * (1.0 - ssrHit.a) * scfaShadow;") == 1);
    CHECK(Count(text, "refractedPixels.rgb *= ScfaWaterShade(scfaShadow, waterDepth);") == 1);
    CHECK(Count(text, "if (WaterHdEnabled > 0.5 && waterSsrParams2.y < 0.5) {") == 1);
    CHECK(Count(text, "waterColor, tint), ScfaWaterByDepth(refractedPixels.rgb,") == 1);
    CHECK(Count(text, "ScfaIsSea(waterColor));") == 1);
    CHECK(Count(text, "ScfaStandsOnBed(worldPos, inV.mViewVec, scfaSurfaceZ,") == 1);
    CHECK(Count(text, "ScfaMirrorShare(saturate(fresnel * skyAmount)") == 1);
    CHECK(Count(text, " * waterLook.y, slopes.") == 4);
    CHECK(Count(text, "float scfaTraced = 0.0;") == 1); // the ray pass looks for this very text
    CHECK(text.find("float scfaTraced = 0.0;") < text.find("texCUBE(SkySampler, R)"));
    std::string again = text;
    CHECK(!moho::water::PatchWaterDetailReflections(again).patched);
    CHECK(again == text);
  }

  void TestDetailReflections()
  {
    CheckDetailReflections(kDetailReflectionExcerpt, "excerpt");
    for (const std::string original : {
           std::string(), std::string(kDetailExcerpt), std::string(kDetailReflectionExcerpt) + kDetailReflectionExcerpt
         }) {
      std::string text = original;
      const moho::water::ReflectionPatchResult result = moho::water::PatchWaterDetailReflections(text);
      CHECK(!result.patched);
      CHECK(!result.error.empty());
      CHECK(text == original);
    }
    // the file the game ships, also after the other patch of it that is pure text
    std::string detail;
    ASSERT_TRUE(ReadFile(SCFA_WATER_HD_FX, detail));
    CheckDetailReflections(detail, "water_hd.fx");
    CHECK(moho::water::PatchWaterDetailQuality(detail).patched);
    CheckDetailReflections(detail, "water_hd.fx with Water Quality");
  }

  void TestDetailQuality()
  {
    CheckDetailQuality(kDetailExcerpt, "excerpt");
    // text it does not recognise is refused and left untouched
    for (const std::string original :
         {std::string(),
          std::string("float4 WaterHdPS(int x) : COLOR { return tex2D(ReflectionSampler, refractionPos); }\n"),
          std::string(kDetailExcerpt) + kDetailExcerpt}) {
      std::string text = original;
      const moho::water::EffectPatchResult result = moho::water::PatchWaterDetailQuality(text);
      CHECK(!result.patched);
      CHECK(!result.error.empty());
      CHECK(text == original);
    }
    // the file the game ships
    std::string detail;
    ASSERT_TRUE(ReadFile(SCFA_WATER_HD_FX, detail));
    CheckDetailQuality(detail, "water_hd.fx");
  }
} // namespace

TEST(
  WaterEffectPatch,
  RefusesUnknownText
)
{
  TestRefusesUnknownText();
}

TEST(
  WaterReflectionPatch,
  RefusesUnknownText
)
{
  TestReflectionRefusesUnknownText();
}

TEST(
  WaterReflectionPatch,
  PatchesTheDetailedWater
)
{
  TestDetailReflections();
}

TEST(
  WaterEffectPatch,
  PatchesStockEffect
)
{
  const std::string stock = stock_effects::Read("water2.fx");
  if (stock.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  TestStockEffect(stock);
}

TEST(
  WaterEffectPatch,
  PatchesDetailedWater
)
{
  TestDetailQuality();
}
