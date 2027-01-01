// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the decal early-out patch (src/moho/terrain/TerrainDecalPatch): the check uses the shader's own alpha
// and goes after the locals it reads, a shader whose alpha can change after that is left alone, unknown text is left
// untouched, and with SCFA_STOCK_FX_DIR (a folder with FAF's stock terrain.fx) the real file is patched and the patches
// after it in the effect chain (water levels, modern lighting, shadow filter, dynamic lights) still apply.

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
#include "moho/terrain/water/TerrainWaterLevelPatch.h"

namespace
{
  using moho::terrain::PatchTerrainDecalEarlyOut;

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

  /**
   * The two albedo decal shaders as FAF's terrain.fx has them (lighting calls shortened).
   */
  const std::string kDecalsPS = R"(float4 DecalsPS( VS_OUTPUT inV, uniform bool inShadows) : COLOR
{
    // sample all the textures we'll need
    float4 decalAlbedo = tex2Dproj(DecalAlbedoSampler, inV.mTexDecal);
    float4 decalSpec = tex2Dproj(DecalSpecSampler, inV.mTexDecal);
    float4 decalMask = tex2Dproj(DecalMaskSampler, inV.mTexDecal).xxxx;
    float3 normal = SampleScreen(NormalSampler, inV.mTexSS).xyz * 2 -1;
    float3 color = CalculateLighting(normal, inV.mTexWT.xyz, decalAlbedo.xyz, decalSpec.r, 0, inV.mShadow, inShadows).xyz;
    return float4(color.rgb, decalAlbedo.w * decalMask.w * DecalAlpha);
}
)";

  const std::string kDecalAlbedoXP = R"(float4 DecalAlbedoXP( VS_OUTPUT inV, uniform bool inShadows) : COLOR
{
    float4 albedo = tex2Dproj(DecalAlbedoSampler,inV.mTexDecal);
    float  specularAmount = tex2Dproj(DecalSpecSampler,inV.mTexDecal).a;
    float  mask = tex2Dproj(DecalMaskSampler,inV.mTexDecal).a;
    float3 light = SunColor + SunAmbience;
    albedo.rgb = light * ( albedo.rgb + specularAmount );
    return float4(albedo.rgb,DecalAlpha*albedo.a*mask);
}
)";

  const std::string kPrefix = "float DecalAlpha;\n\n";
} // namespace

TEST(
  TerrainDecalPatch,
  RefusesUnknownTextAndLeavesItAlone
)
{
  for (const std::string original : {std::string(), std::string("float4 main() : COLOR0 { return 0; }")}) {
    std::string text = original;
    const auto r = PatchTerrainDecalEarlyOut(text);
    EXPECT_FALSE(r.patched);
    EXPECT_FALSE(r.error.empty());
    EXPECT_EQ(text, original);
  }
}

TEST(
  TerrainDecalPatch,
  ChecksTheShadersOwnAlphaAfterItsLocals
)
{
  std::string text = kPrefix + kDecalsPS + "\n" + kDecalAlbedoXP;
  const std::string original = text;
  const auto r = PatchTerrainDecalEarlyOut(text);
  ASSERT_TRUE(r.patched) << r.error;
  EXPECT_EQ(r.sites, 2);
  EXPECT_TRUE(r.error.empty()) << r.error;
  EXPECT_EQ(Braces(text), Braces(original));
  EXPECT_EQ(Count(text, "bool ScfaDecalQuadClear(float weight)"), 1u);

  // DecalsPS: after decalMask (the last local of its alpha), before the screen normal and the lighting
  const std::string ps =
    "    if (ScfaDecalQuadClear(decalAlbedo.w * decalMask.w * DecalAlpha)) discard; // ren_DecalEarlyOut";
  ASSERT_EQ(Count(text, ps), 1u);
  EXPECT_LT(text.find("float4 decalMask = tex2Dproj"), text.find(ps));
  EXPECT_LT(text.find(ps), text.find("float3 normal = SampleScreen"));
  // DecalAlbedoXP: after mask; its later write of albedo.rgb leaves the alpha's albedo.a alone
  const std::string xp = "    if (ScfaDecalQuadClear(DecalAlpha*albedo.a*mask)) discard; // ren_DecalEarlyOut";
  ASSERT_EQ(Count(text, xp), 1u);
  EXPECT_LT(text.find("float  mask = tex2Dproj"), text.find(xp));
  EXPECT_LT(text.find(xp), text.find("float3 light = SunColor"));
  // the helper before the first shader that calls it, after the globals
  EXPECT_LT(text.find("float DecalAlpha;"), text.find("bool ScfaDecalQuadClear("));
  EXPECT_LT(text.find("bool ScfaDecalQuadClear("), text.find("float4 DecalsPS("));

  // the rest of the text is the original's
  std::string stripped = text;
  for (const std::string& added : {ps, xp}) {
    stripped.erase(stripped.find("\n" + added), added.size() + 1U);
  }
  const std::size_t helperAt = stripped.find("// ---- decal early-out");
  stripped.erase(helperAt, stripped.find("float4 DecalsPS(") - helperAt);
  EXPECT_EQ(stripped, original);

  // twice: refused, unchanged
  std::string again = text;
  EXPECT_FALSE(PatchTerrainDecalEarlyOut(again).patched);
  EXPECT_EQ(again, text);
}

TEST(
  TerrainDecalPatch,
  LeavesAShaderWhoseAlphaCanChangeAlone
)
{
  // the alpha's own component written after the declaration: DecalsPS skipped, DecalAlbedoXP still patched
  std::string rewritten = kPrefix + kDecalsPS + "\n" + kDecalAlbedoXP;
  rewritten.insert(rewritten.find("    float3 normal = SampleScreen"), "    decalMask.w = 1;\n");
  auto r = PatchTerrainDecalEarlyOut(rewritten);
  ASSERT_TRUE(r.patched);
  EXPECT_EQ(r.sites, 1);
  EXPECT_NE(r.error.find("decalMask is written again"), std::string::npos) << r.error;
  EXPECT_EQ(Count(rewritten, "ScfaDecalQuadClear(decalAlbedo.w"), 0u);
  EXPECT_EQ(Count(rewritten, "ScfaDecalQuadClear(DecalAlpha*albedo.a*mask)"), 1u);

  // an alpha that isn't a product of names, a local passed whole to a function, a second return: nothing patched
  for (const auto& [from, to] :
       {std::pair<std::string, std::string>{"DecalAlpha*albedo.a*mask", "saturate(albedo.a)"},
        {"float3 light = SunColor", "Touch(albedo);\n    float3 light = SunColor"},
        {"float3 light = SunColor", "if (mask > 2) return 0;\n    float3 light = SunColor"}}) {
    std::string text = kPrefix + kDecalAlbedoXP;
    text.replace(text.find(from), from.size(), to);
    const std::string original = text;
    r = PatchTerrainDecalEarlyOut(text);
    EXPECT_FALSE(r.patched) << to;
    EXPECT_FALSE(r.error.empty());
    EXPECT_EQ(text, original);
  }
}

TEST(
  TerrainDecalPatch,
  StockTerrainKeepsTheOtherPatches
)
{
  std::string stock = stock_effects::Read("terrain.fx");
  if (stock.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  std::string text = stock;
  const auto r = PatchTerrainDecalEarlyOut(text);
  ASSERT_TRUE(r.patched) << r.error;
  EXPECT_EQ(r.sites, 2) << r.error;
  EXPECT_EQ(Braces(text), Braces(stock));
  EXPECT_EQ(Count(text, ")) discard; // ren_DecalEarlyOut"), 2u);

  // every later patch of the chain does on the patched text what it does on the stock one
  std::string plain = stock;
  std::string patched = text;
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
  EXPECT_EQ(Count(patched, ")) discard; // ren_DecalEarlyOut"), 2u);
}
