// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Host test of the patch that lets the ground's normals be worked out for one pixel of a block of 2x2 under lying snow
// (src/moho/terrain/TerrainNormalsBlocks.h). With SCFA_STOCK_FX_DIR (a folder with FAF's effect files) it patches the
// stock terrain.fx too, after the patch of the layers that show.

#include <cstddef>
#include <string>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "moho/terrain/TerrainNormalsBlocks.h"
#include "moho/terrain/TerrainStrataPatch.h"

namespace
{
  using moho::terrain::PatchNormalsInBlocks;

  [[nodiscard]] std::size_t Count(
    const std::string& text,
    const std::string& what
  )
  {
    std::size_t found = 0U;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) {
      ++found;
    }
    return found;
  }

  const std::string kInput =
    "struct VS_OUTPUT\n{\n    float4 mPos : POSITION0;\n    float4 mTexWT : TEXCOORD1;\n};\n\n";
  const std::string kNormals = R"(float4 TerrainNormalsPS( VS_OUTPUT inV ) : COLOR
{
    float4 mask = saturate(tex2D( UtilitySamplerA, inV.mTexWT * TerrainScale));
    float4 lowerNormal = normalize(tex2D( LowerNormalSampler, inV.mTexWT * LowerNormalTile ) * 2 - 1);
    return lowerNormal * mask.x;
}

float4 TerrainNormalsXP( VS_OUTPUT pixel ) : COLOR
{
    float4 mask0 = saturate(tex2D(UtilitySamplerA,pixel.mTexWT*TerrainScale));
    float4 lowerNormal = normalize(tex2D(LowerNormalSampler,pixel.mTexWT*LowerNormalTile)*2-1);
    return lowerNormal * mask0.x;
}

float4 TerrainPS( VS_OUTPUT inV ) : COLOR
{
    return tex2D(LowerAlbedoSampler, inV.mTexWT);
}
)";
  /**
   * a layer behind its mask, as the patch of the layers that show leaves it
   */
  const std::string kLayer =
    "    float4 a = 0; [branch] if (ScfaStratumShown(mask.x)) a = tex2D( Layer, inV.mTexWT );\n";
  const std::string kTessellated = R"(
float4 TerrainTessTilt(float4 encoded, float3 world)
{
    return encoded;
}
float4 TerrainTessNormalsPS(VS_OUTPUT inV) : COLOR
{
    return TerrainTessTilt(TerrainNormalsPS(inV), inV.mTexWT.xzy);
}
float4 TerrainTessNormalsXP(VS_OUTPUT inV) : COLOR
{
    return TerrainTessTilt(TerrainNormalsXP(inV), inV.mTexWT.xzy);
}
)";
} // namespace

TEST(
  TerrainNormalsBlocks,
  BothShadersMoveToTheirPixelFirst
)
{
  std::string text = kInput + kNormals;
  ASSERT_TRUE(PatchNormalsInBlocks(text));
  EXPECT_EQ(Count(text, "{\n    inV = ScfaNormalsPlaced(inV);\n    float4 mask = saturate(ScfaNormalsRead( Util"), 1U);
  EXPECT_EQ(
    Count(text, "{\n    pixel = ScfaNormalsPlaced(pixel);\n    float4 mask0 = saturate(ScfaNormalsRead(Util"), 1U
  );
  // the four reads of the normals, and the helper's own name
  EXPECT_EQ(Count(text, "ScfaNormalsRead("), 5U);
  // the ground's colour keeps its read
  EXPECT_EQ(Count(text, "return tex2D(LowerAlbedoSampler, inV.mTexWT);"), 1U);
  // the helper stands between the type it takes and the first shader that calls it
  const std::size_t helper = text.find("VS_OUTPUT ScfaNormalsPlaced(VS_OUTPUT ground)");
  ASSERT_NE(helper, std::string::npos);
  EXPECT_LT(text.find("struct VS_OUTPUT"), helper);
  EXPECT_LT(helper, text.find("float4 TerrainNormalsPS("));
  EXPECT_LT(helper, text.find("float4 TerrainNormalsXP("));

  std::string again = text;
  EXPECT_FALSE(PatchNormalsInBlocks(again));
  EXPECT_EQ(again, text);
}

TEST(
  TerrainNormalsBlocks,
  TheTessellatedGroundsReliefMovesWithThem
)
{
  std::string text = kInput + kNormals + kTessellated;
  ASSERT_TRUE(PatchNormalsInBlocks(text));
  EXPECT_EQ(Count(text, "TerrainTessTilt(TerrainNormalsPS(inV), ScfaNormalsPlaced(inV).mTexWT.xzy);"), 1U);
  EXPECT_EQ(Count(text, "TerrainTessTilt(TerrainNormalsXP(inV), ScfaNormalsPlaced(inV).mTexWT.xzy);"), 1U);
}

TEST(
  TerrainNormalsBlocks,
  TakesLayersBehindTheirMasks
)
{
  std::string text = kInput + kNormals;
  text.insert(text.find("    return lowerNormal * mask.x;"), kLayer);
  ASSERT_TRUE(PatchNormalsInBlocks(text));
  EXPECT_EQ(Count(text, "if (ScfaStratumShown(mask.x)) a = ScfaNormalsRead( Layer, inV.mTexWT );"), 1U);
}

TEST(
  TerrainNormalsBlocks,
  LeavesTextItDoesNotKnowAlone
)
{
  std::string otherTess = kInput + kNormals + kTessellated;
  otherTess.replace(otherTess.find("inV.mTexWT.xzy"), 14U, "inV.mTexWT.xyz");
  std::string otherInput = kInput + kNormals;
  otherInput.replace(otherInput.find("VS_OUTPUT pixel"), 15U, "PS_INPUT pixel");
  std::string twice = kInput + kNormals + kNormals;
  for (const std::string& original :
       {std::string(), std::string("float4 main() : COLOR0 { return 0; }"), kNormals, otherTess, otherInput, twice}) {
    std::string text = original;
    EXPECT_FALSE(PatchNormalsInBlocks(text));
    EXPECT_EQ(text, original);
  }
}

TEST(
  TerrainNormalsBlocks,
  OnlyTheTechniquesOfThePatchedShaders
)
{
  EXPECT_TRUE(moho::terrain::NormalsTechniqueTakesBlocks("TTerrainNormals"));
  EXPECT_TRUE(moho::terrain::NormalsTechniqueTakesBlocks("TTerrainNormalsXP"));
  EXPECT_FALSE(moho::terrain::NormalsTechniqueTakesBlocks("Terrain301Normals"));
  EXPECT_FALSE(moho::terrain::NormalsTechniqueTakesBlocks(""));
}

TEST(
  TerrainNormalsBlocks,
  TheStockShaders
)
{
  std::string text = stock_effects::Read("terrain.fx");
  if (text.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  std::string layers = text;
  EXPECT_TRUE(PatchNormalsInBlocks(text));
  ASSERT_TRUE(moho::terrain::PatchTerrainStrataSkip(layers, false).patched);
  EXPECT_TRUE(PatchNormalsInBlocks(layers));
  // two masks and nine layers in one shader, one mask and five in the other, and the helper
  EXPECT_EQ(Count(text, "ScfaNormalsRead("), 18U);
  EXPECT_EQ(Count(layers, "ScfaNormalsRead("), 18U);
}
