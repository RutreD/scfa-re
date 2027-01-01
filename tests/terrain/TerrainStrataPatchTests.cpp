// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the patch that reads only the ground's layers that show (src/moho/terrain/TerrainStrataPatch): each
// layer's read goes behind the mask that blends it, a layer that something else uses or whose mask or blend function
// isn't the expected one is left alone, unknown text is left untouched, and with SCFA_STOCK_FX_DIR (a folder with FAF's
// stock terrain.fx) the real file is patched and the patches beside it in the effect chain still apply.

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "moho/render/lighting/ModernLightingPatch.h"
#include "moho/render/lights/LightEffectPatch.h"
#include "moho/render/shadow/ShadowEffectPatch.h"
#include "moho/terrain/TerrainDecalPatch.h"
#include "moho/terrain/TerrainStrataPatch.h"
#include "moho/terrain/water/TerrainWaterLevelPatch.h"

namespace
{
  using moho::terrain::PatchTerrainStrataSkip;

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

  /**
   * Two layers and the ones that are always read, as terrain.fx has them.
   */
  const std::string kColour = R"(float4 TerrainPS( VS_OUTPUT inV, uniform bool inShadows ) : COLOR
{
    // sample all the textures; stratum0Albedo is one of them
    float4 mask = saturate(tex2D( UtilitySamplerA, inV.mTexWT * TerrainScale) * 2 - 1);
    float4 upperAlbedo = tex2D( UpperAlbedoSampler, inV.mTexWT * UpperAlbedoTile);
    float4 lowerAlbedo = tex2D( LowerAlbedoSampler, inV.mTexWT * LowerAlbedoTile);
    float4 stratum0Albedo = tex2D(Stratum0AlbedoSampler, inV.mTexWT * Stratum0AlbedoTile);
    float4 stratum1Albedo = tex2D(Stratum1AlbedoSampler, inV.mTexWT * Stratum1AlbedoTile);
    stratum1Albedo.a = 0;
    float4 albedo = lowerAlbedo;
    albedo = lerp( albedo, stratum0Albedo, mask.x );
    albedo = lerp( albedo, stratum1Albedo, mask.y );
    albedo.xyz = lerp( albedo.xyz, upperAlbedo.xyz, upperAlbedo.w );
    return albedo;
}
)";

  const std::string kSplat = R"(float4 Terrain200NormalsPS ( VS_OUTPUT inV, uniform bool halfRange ) : COLOR
{
    float4 mask0 = tex2D(UtilitySamplerA, inV.uv);
    if (halfRange) {
        mask0 = saturate(mask0 * 2 - 1);
    }
    float3 stratum0Normal = normalize(tex2D(Stratum0NormalSampler, inV.uv).rgb * 2 - 1);
    stratum0Normal.xy = mul(rotationMatrix, stratum0Normal.xy);
    float stratum0Height = sampleHeight(inV.uv, float2(0.5, 0.0), true);
    float3 normal = float3(0, 0, 1);
    normal = splatBlendNormal(normal, stratum0Normal, stratum0Height, mask0.x, SpecularColor.r);
    return float4(normal, 1);
}
)";

  const std::string kSplatBlendNormal =
    R"(float3 splatBlendNormal(float3 n1, float3 n2, float t2height, float opacity, uniform float blurriness = 0.06) {
    t2height = lerp(t2height, 0.5, blurriness);
    t2height = (1 + SpecularColor.g) * t2height - 0.5 * SpecularColor.g;
    float factor = 0;
    if (opacity > 0) {
        factor = (opacity >= 1) ? 1 : saturate((t2height + opacity - 1 + 0.5 * blurriness) / blurriness);
    }
    // the weight of a faint layer is raised
    float factormodified = pow(factor, 0.6);
    // UDN blending
    return normalize(float3((n1.xy * (1 - factormodified) + n2.xy * factormodified), n1.z));
}
)";

  const std::string kPrefix = "float4 SpecularColor;\n\n";
} // namespace

TEST(
  TerrainStrataPatch,
  RefusesUnknownTextAndLeavesItAlone
)
{
  for (const std::string& original : {std::string(), std::string("float4 main() : COLOR0 { return 0; }")}) {
    std::string text = original;
    const auto r = PatchTerrainStrataSkip(text, false);
    EXPECT_FALSE(r.patched);
    EXPECT_FALSE(r.error.empty());
    EXPECT_EQ(text, original);
  }
}

TEST(
  TerrainStrataPatch,
  PutsEachLayerBehindItsOwnMask
)
{
  std::string text = kPrefix + kColour;
  const std::string original = text;
  const auto r = PatchTerrainStrataSkip(text, false);
  ASSERT_TRUE(r.patched) << r.error;
  EXPECT_EQ(r.shaders, 1);
  EXPECT_EQ(r.reads, 2);

  const std::string first =
    "float4 stratum0Albedo = 0; [branch] if (ScfaStratumShown(mask.x)) stratum0Albedo = tex2D(Stratum0AlbedoSampler, "
    "inV.mTexWT * Stratum0AlbedoTile);\n";
  const std::string second =
    "float4 stratum1Albedo = 0; [branch] if (ScfaStratumShown(mask.y)) stratum1Albedo = tex2D(Stratum1AlbedoSampler, "
    "inV.mTexWT * Stratum1AlbedoTile);\n";
  EXPECT_EQ(Count(text, first), 1u) << text;
  EXPECT_EQ(Count(text, second), 1u) << text;
  // the layers every pixel shows keep their reads, and the helper stands between the globals and the shader
  EXPECT_EQ(Count(text, "float4 lowerAlbedo = tex2D("), 1u);
  EXPECT_EQ(Count(text, "float4 upperAlbedo = tex2D("), 1u);
  EXPECT_LT(text.find("float4 SpecularColor;"), text.find("bool ScfaStratumShown(float weight)"));
  EXPECT_LT(text.find("bool ScfaStratumShown(float weight)"), text.find("float4 TerrainPS("));

  // the rest of the text is the original's
  std::string stripped = text;
  for (const std::string layer : {"0", "1"}) {
    const std::string name = "stratum" + layer + "Albedo";
    const std::size_t at = stripped.find("0; [branch] if (ScfaStratumShown(mask.");
    const std::size_t end = stripped.find(name + " = ", at) + name.size() + 3U;
    stripped.erase(at, end - at);
  }
  const std::size_t helperAt = stripped.find("// ---- layers behind their masks");
  stripped.erase(helperAt, stripped.find("float4 TerrainPS(") - helperAt);
  EXPECT_EQ(stripped, original);

  // twice: refused, unchanged
  std::string again = text;
  EXPECT_FALSE(PatchTerrainStrataSkip(again, false).patched);
  EXPECT_EQ(again, text);
}

TEST(
  TerrainStrataPatch,
  TheCheckFillsASkippedLayerWithAGlaringValue
)
{
  std::string text = kPrefix + kColour;
  ASSERT_TRUE(PatchTerrainStrataSkip(text, true).patched);
  EXPECT_EQ(Count(text, " = 1000.0; [branch] if (ScfaStratumShown("), 2u);
}

TEST(
  TerrainStrataPatch,
  TakesTheHeightOfASplattedLayerToo
)
{
  std::string text = kPrefix + kSplatBlendNormal + kSplat;
  const auto r = PatchTerrainStrataSkip(text, false);
  ASSERT_TRUE(r.patched) << r.error;
  EXPECT_EQ(r.reads, 2);
  EXPECT_EQ(Count(text, "float3 stratum0Normal = 0; [branch] if (ScfaStratumShown(mask0.x)) stratum0Normal = "), 1u);
  EXPECT_EQ(
    Count(text, "float stratum0Height = 0; [branch] if (ScfaStratumShown(mask0.x)) stratum0Height = sampleHeight("), 1u
  );

  // a blend function of another text, or none in the file: nothing is known about its weight 0
  std::string changed = kPrefix + kSplatBlendNormal + kSplat;
  changed.replace(changed.find("if (opacity > 0)"), 16U, "if (opacity > -1)");
  for (std::string other : {changed, std::string(kPrefix + kSplat)}) {
    const std::string original = other;
    EXPECT_FALSE(PatchTerrainStrataSkip(other, false).patched);
    EXPECT_EQ(other, original);
  }
}

TEST(
  TerrainStrataPatch,
  LeavesALayerThatSomethingElseReads
)
{
  // stratum0Albedo used outside its blend, its mask changed after the read, its mask handed to a function, the blend
  // inside a branch, a weight that isn't a mask, a skipped layer's 0 normalised: only stratum1Albedo goes behind its
  // mask
  for (const auto& [from, to] : {
         std::pair<std::string, std::string>{"return albedo;", "return albedo * stratum0Albedo.a;"},
         {"    float4 albedo = lowerAlbedo;", "    if (stratum0Albedo.a > 1) { mask2 = 1; }\n    float4 albedo = 0;"},
         {"albedo = lerp( albedo, stratum0Albedo, mask.x );",
          "if (inShadows) { albedo = lerp( albedo, stratum0Albedo, mask.x ); }"},
         {"lerp( albedo, stratum0Albedo, mask.x )", "lerp( albedo, stratum0Albedo, WaterDepths.x )"},
         {"lerp( albedo, stratum0Albedo, mask.x )", "lerp( lowerAlbedo, stratum0Albedo, mask.x )"},
         {"lerp( albedo, stratum0Albedo, mask.x )", "lerp( albedo, stratum0Albedo, 1 - mask.x )"},
         {"    float4 albedo = lowerAlbedo;",
          "    stratum0Albedo.xyz = normalize(stratum0Albedo.xyz);\n    float4 albedo = lowerAlbedo;"},
       }) {
    std::string text = kPrefix + kColour;
    text.replace(text.find(from), from.size(), to);
    const auto r = PatchTerrainStrataSkip(text, false);
    ASSERT_TRUE(r.patched) << to;
    EXPECT_EQ(r.reads, 1) << to;
    EXPECT_EQ(Count(text, "ScfaStratumShown(mask.y)"), 1u) << to;
  }
  for (const std::string added : {
         "    mask = 1;\n",
         "    mask.xy *= 2;\n",
         "    Touch(mask);\n",
         "    if (inShadows) mask = 1 - mask;\n",
         "    if (inShadows) mask.x++;\n",
       }) {
    std::string text = kPrefix + kColour;
    text.insert(text.find("    float4 albedo = lowerAlbedo;"), added);
    const std::string original = text;
    EXPECT_FALSE(PatchTerrainStrataSkip(text, false).patched) << added;
    EXPECT_EQ(text, original);
  }

  // two layers declared in one statement: neither is moved, or the second would lose its declaration
  std::string pair = kPrefix + kColour;
  const std::string between = ";\n    float4 stratum1Albedo";
  pair.replace(pair.find(between), between.size(), ",\n        stratum1Albedo");
  const std::string original = pair;
  EXPECT_FALSE(PatchTerrainStrataSkip(pair, false).patched);
  EXPECT_EQ(pair, original);
}

TEST(
  TerrainStrataPatch,
  StockTerrainKeepsTheOtherPatches
)
{
  std::string stock = stock_effects::Read("terrain.fx");
  if (stock.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  std::string plain = stock;
  std::string patched = stock;
  ASSERT_TRUE(moho::terrain::PatchTerrainDecalEarlyOut(plain).patched);
  ASSERT_TRUE(moho::terrain::PatchTerrainDecalEarlyOut(patched).patched);
  const auto r = PatchTerrainStrataSkip(patched, false);
  ASSERT_TRUE(r.patched) << r.error;
  // the two original shaders and their normals: four strata and eight
  EXPECT_GE(r.shaders, 4);
  EXPECT_GE(r.reads, 24);
  for (const std::string shader : {"TerrainNormalsPS(", "TerrainNormalsXP(", "TerrainPS(", "TerrainAlbedoXP("}) {
    const std::size_t at = patched.find("float4 " + shader);
    ASSERT_NE(at, std::string::npos) << shader;
    const std::string body = patched.substr(at, patched.find("\n}", at) - at);
    EXPECT_EQ(Count(body, "ScfaStratumShown("), shader.contains("XP") ? 8u : 4u) << shader;
  }

  // every later patch of the chain does on the patched text what it does without this one
  const auto levelsPlain = moho::water::PatchTerrainWaterLevels(plain);
  const auto levels = moho::water::PatchTerrainWaterLevels(patched);
  EXPECT_EQ(levels.patched, levelsPlain.patched) << levels.error;
  EXPECT_EQ(levels.sites, levelsPlain.sites);
  const auto modernPlain = moho::lighting::PatchTerrainLighting(plain);
  const auto modern = moho::lighting::PatchTerrainLighting(patched);
  EXPECT_EQ(modern.patched, modernPlain.patched) << modern.error;
  EXPECT_EQ(modern.sites, modernPlain.sites);
  const auto shadowPlain = moho::shadowfilter::PatchTerrainEffect(plain, true);
  const auto shadow = moho::shadowfilter::PatchTerrainEffect(patched, true);
  EXPECT_EQ(shadow.patched, shadowPlain.patched) << shadow.error;
  EXPECT_EQ(shadow.lookups, shadowPlain.lookups);
  const auto lightsPlain = moho::lights::PatchTerrainEffect(plain);
  const auto lights = moho::lights::PatchTerrainEffect(patched);
  EXPECT_EQ(lights.patched, lightsPlain.patched) << lights.error;
  EXPECT_EQ(lights.techniques, lightsPlain.techniques);
  EXPECT_EQ(Count(patched, "ScfaStratumShown("), static_cast<std::size_t>(r.reads) + 1U);
}
