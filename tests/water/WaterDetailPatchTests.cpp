// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The wave simulation's patch of the detailed water (PatchWaterDetail, src/moho/terrain/water/WaterSimulation.cpp)
// on the shipped water_hd.fx: the relief light and shade gets one fifth of the simulation's bend (issue #658), and
// the ocean patch still finds its line after it.

#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <iterator>
#include <string>

#include "moho/terrain/water/WaterOcean.h"
#include "moho/terrain/water/WaterReflectionPatch.h"
#include "moho/terrain/water/WaterSimulation.h"

namespace
{
  [[nodiscard]] std::string ReadWaterHd()
  {
    std::ifstream file(SCFA_WATER_HD_FX, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  }

  [[nodiscard]] std::size_t Count(
    const std::string& text,
    const std::string& needle
  )
  {
    std::size_t n = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
      ++n;
    }
    return n;
  }

  const std::string kRelief = "WaterHdRelief * dot(N.xz, sunFlat)";
  const std::string kDampedRelief = "WaterHdRelief * dot(N.xz - N.y * scfaExcessSlope, sunFlat)";
} // namespace

TEST(
  WaterDetailPatch,
  ReliefTakesOneFifthOfTheSimulationBend
)
{
  std::string text = ReadWaterHd();
  ASSERT_EQ(Count(text, kRelief), 1U) << "water_hd.fx: " << SCFA_WATER_HD_FX;

  const moho::water::SimPatchResult result = moho::water::PatchWaterDetail(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(Count(text, kRelief), 0U);
  EXPECT_EQ(Count(text, kDampedRelief), 1U);
  const std::size_t declared = text.find("float2 scfaExcessSlope = scfaBend * (0.8 / max(N.y, 0.0001));");
  ASSERT_NE(declared, std::string::npos);
  // Relief and reflection must start from the same limited bend, including on the steep face of a wake.
  const std::size_t bend = text.find("float2 scfaBend = ScfaWaterBend(simRipple);");
  ASSERT_LT(bend, declared);
  EXPECT_LT(text.find("float4 simRipple = ScfaWaterRipple(worldPos.xz);"), bend);
  // Taken from the normal before the bend: declared ahead of the line that bends it, and ahead of its one use.
  EXPECT_LT(declared, text.find("N = normalize(N + float3(scfaBend.x, 0.0, scfaBend.y));"));
  EXPECT_LT(declared, text.find(kDampedRelief));
}

/**
 * The light patch of water2.fx (lights::PatchWaterEffect) defines the function for the file appended after it: without
 * this call the detailed water shows no light of a weapon or an explosion.
 */
TEST(
  WaterDetailPatch,
  TakesTheDynamicLightsWhereWater2HasThem
)
{
  const std::string text = ReadWaterHd();
  const std::string call = "ScfaWaterLights(water, worldPos, N, viewVector, waterDepth)";
  ASSERT_EQ(Count(text, call), 1U);
  const std::size_t at = text.find(call);
  const std::size_t guard = text.rfind("#ifdef SCFA_WATER_LIGHTS", at);
  ASSERT_NE(guard, std::string::npos);
  EXPECT_GT(text.find("#endif", guard), at);
}

/**
 * The same patch cuts the glint of FAF's own water where the terrain shades it: the detailed water does it too, on the
 * finished sun (the reflection and the sparkles) and ahead of the line that adds it.
 */
TEST(
  WaterDetailPatch,
  TheTerrainShadesTheSunsGlint
)
{
  const std::string text = ReadWaterHd();
  const std::string call = "sunIntensity *= DynFieldSun(worldPos);";
  ASSERT_EQ(Count(text, call), 1U);
  const std::size_t at = text.find(call);
  const std::size_t guard = text.rfind("#ifdef SCFA_WATER_LIGHTS", at);
  ASSERT_NE(guard, std::string::npos);
  EXPECT_GT(text.find("#endif", guard), at);
  EXPECT_LT(text.rfind("sunIntensity +="), at);
  EXPECT_LT(at, text.find("water += SunColor * (sunIntensity"));
}

TEST(
  WaterDetailPatch,
  TheOceanStillPatchesAfterTheSimulation
)
{
  std::string text = ReadWaterHd();
  ASSERT_TRUE(moho::water::PatchWaterDetail(text).patched);
  const moho::water::SimPatchResult ocean = moho::water::PatchWaterDetailOcean(text);
  EXPECT_TRUE(ocean.patched) << ocean.error;
  EXPECT_EQ(Count(text, kDampedRelief), 1U);
}

TEST(
  WaterDetailPatch,
  FoamSwitchCoversBothTheLocalFoamAndOceanWhitecaps
)
{
  std::string text = ReadWaterHd();
  ASSERT_TRUE(moho::water::PatchWaterDetail(text).patched);
  ASSERT_TRUE(moho::water::PatchWaterDetailOcean(text).patched);
  const auto gate = text.find("if (waterSimParams2.z > 0.0)");
  ASSERT_NE(gate, std::string::npos);
  const auto end = text.find('}', gate);
  ASSERT_NE(end, std::string::npos);
  const auto layer = text.substr(gate, end - gate);
  EXPECT_EQ(Count(layer, "ScfaWaterFoam(worldPos.xz)"), 1U);
  EXPECT_EQ(Count(layer, "scfaOcean.z * waterOceanParams.w"), 1U);
  EXPECT_EQ(Count(layer, "water = lerp(water, scfaFoamColor"), 1U);
  EXPECT_LT(text.find("float4 simRipple = ScfaWaterRipple("), gate);
}

TEST(
  WaterDetailPatch,
  WithoutTheReliefLineTheRestStillPatches
)
{
  std::string text = ReadWaterHd();
  const std::size_t at = text.find(kRelief);
  ASSERT_NE(at, std::string::npos);
  text.replace(at, kRelief.size(), "WaterHdRelief * dot(N.zx, sunFlat)");

  const moho::water::SimPatchResult result = moho::water::PatchWaterDetail(text);
  EXPECT_TRUE(result.patched) << result.error;
  EXPECT_EQ(Count(text, kDampedRelief), 0U);
  EXPECT_EQ(Count(text, "WaterHdRelief * dot(N.zx, sunFlat)"), 1U);
}

TEST(
  WaterDetailPatch,
  OnlyPositiveHeightsAddToTheMapsCrests
)
{
  std::string text = ReadWaterHd();
  ASSERT_TRUE(moho::water::PatchWaterDetail(text).patched);
  ASSERT_TRUE(moho::water::PatchWaterDetailOcean(text).patched);
  EXPECT_EQ(Count(text, "abs(simRipple.z)"), 0U);
  const auto crest = text.find("waveCrest = saturate(waveCrest + ScfaWaveCrest(simRipple))");
  EXPECT_LT(text.find("simRipple = ScfaWaterRippleSeen("), crest);
  EXPECT_LT(crest, text.find("water = lerp(water, waveCrestColor"));
}

TEST(
  WaterDetailPatch,
  SurfaceReliefAndReflectionsUseTheSameWaterline
)
{
  std::string text = ReadWaterHd();
  ASSERT_TRUE(moho::water::PatchWaterDetail(text).patched);
  ASSERT_TRUE(moho::water::PatchWaterDetailOcean(text).patched);
  ASSERT_TRUE(moho::water::PatchWaterDetailReflections(text).patched);
  // WaterVS supplies the shared declarations. The HD reflection patch reads
  // the hull's shadow mask even outside the narrow foam band.
  std::string base = R"HLSL(
VS_OUTPUT WaterVS(
inPos.y = WaterElevation;
float4 HighFidelityPS(
float waveCrest = saturate( sum.a - waveCrestThreshold );
N = normalize(N.xzy);
returnPixels.a = 1 - mask;
)HLSL";
  ASSERT_TRUE(moho::water::PatchWaterSimulation(base).patched);
  EXPECT_EQ(Count(base, "lists.w >= 2097152u"), 1U);
  EXPECT_EQ(Count(base, "lists[lane] & 2097151u"), 1U);
  const auto mask = base.find("outWave.nearby=");
  ASSERT_NE(mask, std::string::npos);
  EXPECT_LT(base.find("float nearby;"), mask);
  const auto skip = base.find("if (!bow &&");
  ASSERT_NE(skip, std::string::npos);
  EXPECT_LT(mask, skip);
  EXPECT_EQ(Count(text, "ScfaHullLight(worldPos,scfaLip.nearby,scfaLip.touch,scfaLip.slope)"), 1U);
  const auto hull = text.find("ScfaLift scfaLip = ScfaAtHull(");
  const auto bend = text.find("scfaBend *= (1.0 - 0.35*scfaLip.touch)");
  const auto relief = text.find("float2 scfaExcessSlope = scfaBend");
  ASSERT_NE(hull, std::string::npos);
  EXPECT_LT(hull, bend);
  EXPECT_LT(bend, relief);
  EXPECT_LT(relief, text.find("water = ScfaWaveLight("));
  EXPECT_EQ(Count(text, "water = ScfaWaveLight("), 1U);
  EXPECT_EQ(Count(text, "scfaLip.braid>0.002 && filterWidth<0.032 && waterSimParams2.z>0.0"), 1U);
}
