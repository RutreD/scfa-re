// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the effect source patch (src/moho/render/lights/LightEffectPatch): it must refuse text it does not
// recognise and leave it untouched, and, when SCFA_STOCK_FX_DIR names a folder with FAF's stock mesh.fx and terrain.fx
// (extract them from effects.nx2; the files are not part of this repository), patch both completely and consistently.
// Called from main() in LightCollectorTests.cpp.

#include <cstdint>
#include "../StockEffects.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "moho/render/WeatherSnow.h"
#include "moho/render/lights/LightEffectPatch.h"
#include "moho/render/lights/WreckGlowPatch.h"
#include "moho/terrain/water/WaterEffectPatch.h"

namespace
{
  using namespace moho::lights;

  int gPatchFailures = 0;
  int gPatchChecks = 0;

#define PCHECK(cond)                                                                                                   \
  do {                                                                                                                 \
    ++gPatchChecks;                                                                                                    \
    if (!(cond)) {                                                                                                     \
      ++gPatchFailures;                                                                                                \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                                                      \
    }                                                                                                                  \
  } while (0)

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
    for (const std::string& original :
         {std::string(),
          std::string("float4 main() : COLOR { return 0; }\n"),
          std::string("technique Foo < int a = 1; > { pass P0 { } }\n")}) {
      std::string text = original;
      EffectPatchResult mesh = PatchMeshEffect(text);
      PCHECK(!mesh.patched && !mesh.error.empty() && text == original);
      EffectPatchResult terrain = PatchTerrainEffect(text);
      PCHECK(!terrain.patched && !terrain.error.empty() && text == original);
    }
    PCHECK(EffectForName("mesh") == PatchedEffect::Mesh);
    PCHECK(EffectForName("terrain") == PatchedEffect::Terrain);
    PCHECK(EffectForName("water") == PatchedEffect::None);
    PCHECK(EffectForName("") == PatchedEffect::None);
  }

  void TestStockMesh(
    const std::string& original
  )
  {
    std::string text = original;
    const EffectPatchResult r = PatchMeshEffect(text);
    if (!r.patched) {
      std::printf("mesh.fx: %s\n", r.error.c_str());
    }
    PCHECK(r.patched);
    PCHECK(r.techniques == 19); // the generator's count for this FAF version
    PCHECK(Braces(text) == Braces(original));
    PCHECK(Count(text, "pass PDynLight") == static_cast<std::size_t>(r.techniques));
    PCHECK(Count(text, "int dynLightPasses = 1;") == static_cast<std::size_t>(r.techniques));
    PCHECK(Count(text, "dynLightCamera.xyz") == 3); // DynLightsPS, DynLightsVertexNormalPS, DynLightsFactionPS
    // #512: the light passes of FAF's faction shaders shade that faction's own material; the others keep DynLightsPS
    PCHECK(r.factionPasses > 0 && r.factionPasses < r.techniques);
    PCHECK(
      Count(text, "PixelShader = compile ps_3_0 DynLightsFactionPS(") == static_cast<std::size_t>(r.factionPasses)
    );
    PCHECK(Count(text, "float4 DynLightsFactionPS(") == 1);
    PCHECK(text.find("float4 DynLightsFactionPS(") < text.find("PixelShader = compile ps_3_0 DynLightsFactionPS("));
    PCHECK(text.find("0.01 * vertex.depth.y") == std::string::npos);
    PCHECK(Count(text, "vertex.depth.y = length(vertex.viewDirection);") >= 2);
    PCHECK(Count(text, "vertex.texcoord0.z = dynLightDist;") == 1);
    PCHECK(text.size() > original.size());
    // the meshes keep the field's sun shadow whatever the terrain does (ren_DynLightsTerrainSunShadow)
    PCHECK(r.sunShadowSites == 1);
    PCHECK(Count(text, "vis = DynFieldSun(w.xyz / w.w);") == 1);
    PCHECK(Count(text, "* DynFieldSunTerrain(") == 0);

    std::string again = text;
    PCHECK(!PatchMeshEffect(again).patched && again == text); // already patched: refused, unchanged

    // a changed FAF file (the wreckage shader moved) is refused whole
    std::string broken = original;
    broken.replace(broken.find("0.01 * vertex.depth.y"), 21, "0.02 * vertex.depth.y");
    const std::string brokenBefore = broken;
    PCHECK(!PatchMeshEffect(broken).patched && broken == brokenBefore);

    // the wreck glow goes in once, before the light patch, which still finds its places after it
    std::string glowing = original;
    std::string error;
    PCHECK(PatchWreckGlow(glowing, error));
    PCHECK(Count(glowing, "ScfaWreckGlow(") == 2);
    PCHECK(Braces(glowing) == Braces(original));
    const std::string glowingOnce = glowing;
    PCHECK(!PatchWreckGlow(glowing, error) && !error.empty() && glowing == glowingOnce);
    PCHECK(PatchMeshEffect(glowing).techniques == r.techniques);
  }

  void TestStockTerrain(
    const std::string& original
  )
  {
    // The snow pass is appended only to a terrain.fx that has every name it reads (WeatherSnow.h).
    PCHECK(moho::WeatherSnowFits(original));
    std::string withoutShadow = original;
    for (std::size_t at = withoutShadow.find("ComputeShadow"); at != std::string::npos;
         at = withoutShadow.find("ComputeShadow")) {
      withoutShadow.replace(at, 13, "ComputeShade_");
    }
    PCHECK(!moho::WeatherSnowFits(withoutShadow));

    std::string text = original;
    const EffectPatchResult r = PatchTerrainEffect(text);
    if (!r.patched) {
      std::printf("terrain.fx: %s\n", r.error.c_str());
    }
    PCHECK(r.patched);
    std::printf(
      "terrain.fx: %d techniques with the light pass (%d draw the composite again), %d light through "
      "CalculateLighting\n",
      r.techniques,
      r.litOver,
      r.litInside
    );
    // the 33 composites of this FAF version: the classic ones (TTerrain, its glow) light through CalculateLighting,
    // which carries the lights, so they take no pass (a pass there lit the ground twice)
    PCHECK(r.techniques + r.litInside == 33);
    PCHECK(r.litInside >= 2);
    PCHECK(r.litOver > 0 && r.litOver <= r.techniques);
    PCHECK(Braces(text) == Braces(original));
    PCHECK(Count(text, "pass PDynLight") == static_cast<std::size_t>(r.techniques));
    PCHECK(Count(text, "int dynLightPasses = 1;") == static_cast<std::size_t>(r.techniques));
    PCHECK(
      Count(
        text,
        "color.rgb = DynLightsOver(color.rgb, inAlbedo, DynLightTerrainFew(worldTerrain.xzy, inNormal), "
        "inAlbedo * dynGroundBright.yzw);"
      ) == 1
    );
    PCHECK(Count(text, "light += DynLightTerrainFew(") == 0);
    PCHECK(Count(text, "float3 DynLightTerrain(") == 1);
    // the snow pass appended after the patched file lights its snow with the same lights, behind the patch's define
    PCHECK(Count(text, "#define SCFA_DYN_LIGHTS_TERRAIN 1") == 1);
    PCHECK(text.find("#define SCFA_DYN_LIGHTS_TERRAIN 1") < text.find("float3 DynLightsOver("));
    PCHECK(moho::WeatherSnowFits(text));
    PCHECK(std::string_view(moho::kWeatherSnowSource).find("DynLightsOver(c, ") != std::string_view::npos);
    // the declarations come before their first use; each redraw shader once, before the first technique calling it
    PCHECK(text.find("float3 DynLightsOver(") < text.find("color.rgb = DynLightsOver("));
    PCHECK(text.find("float4 TerrainLightsPS(") < text.find("technique TTerrainDepth"));
    PCHECK(Count(text, "float4 DynLightsOver0PS(") == 1);
    PCHECK(text.find("float4 DynLightsOver0PS(") < text.find("compile ps_3_0 DynLightsOver0PS()"));
    // TTerrain keeps its one pass
    const std::size_t classic = text.find("technique TTerrain <");
    PCHECK(classic != std::string::npos && text.find("pass PDynLight", classic) > text.find("technique", classic + 10));
    // without sampler room (Direct3D 11) nothing is drawn again: the other composites keep the (1 + light) pass
    std::string narrow = original;
    const EffectPatchResult n = PatchTerrainEffect(narrow, 0, false);
    PCHECK(n.patched && n.litOver == 0 && n.litInside == r.litInside && n.techniques == r.techniques);
    PCHECK(Count(narrow, "DynLightsOver0PS") == 0);
    // the terrain reads the sun shadow through the switchable DynFieldSunTerrain (ren_DynLightsTerrainSunShadow, off
    // by default), never DynFieldSun directly; the field declaration comes first
    PCHECK(r.sunShadowSites > 0);
    PCHECK(Count(text, "float DynFieldSunTerrain(") == 1);
    PCHECK(Count(text, "* DynFieldSun(") == 0);
    PCHECK(Count(text, "* DynFieldSunTerrain(") >= static_cast<std::size_t>(r.sunShadowSites));
    PCHECK(text.find("float DynFieldSunTerrain(") < text.find("* DynFieldSunTerrain("));
    // the sun dimming under water stays wrapped around the shadow
    PCHECK(Count(text, "ScfaSunUnder(") >= 2);

    std::string again = text;
    PCHECK(!PatchTerrainEffect(again).patched && again == text);
  }

  /**
   * water2.fx: the light patch declares the field and lights the water; the water filter patch (Water Quality) that
   * comes after it in the effect builder still finds its anchors, and the two together do not stack on a second pass.
   */
  void TestStockWater(
    const std::string& original
  )
  {
    std::string text = original;
    const EffectPatchResult r = PatchWaterEffect(text);
    if (!r.patched) {
      std::printf("water2.fx: %s\n", r.error.c_str());
    }
    PCHECK(r.patched);
    PCHECK(Braces(text) == Braces(original));
    PCHECK(Count(text, "float3 DynFieldWater(") == 1 || Count(text, "dynField") > 0);
    // what the detailed water goes by (tests/water/WaterDetailPatchTests.cpp has its side)
    PCHECK(Count(text, "#define SCFA_WATER_LIGHTS 1\n") == 1);
    PCHECK(Count(text, "float3 ScfaWaterLights(float3 water, float3 worldPos, float3 N, float3 V, float depth)") == 1);
    std::string again = text;
    PCHECK(!PatchWaterEffect(again).patched && again == text);

    // the water filter patch continues from the lit text
    std::string chained = text;
    const moho::water::EffectPatchResult filtered = moho::water::PatchWaterEffect(chained);
    if (!filtered.patched) {
      std::printf("water2.fx (filter after lights): %s\n", filtered.error.c_str());
    }
    PCHECK(filtered.patched);
    PCHECK(Count(chained, "dynField") == Count(text, "dynField")); // the filter patch left the light patch alone
    PCHECK(Braces(chained) >= Braces(text));
  }
} // namespace

int RunPatchTests(
  int& checks
)
{
  TestRefusesUnknownText();
  checks += gPatchChecks;
  return gPatchFailures;
}

int RunStockPatchTests(
  int& checks
)
{
  gPatchChecks = 0;
  gPatchFailures = 0;
  TestStockMesh(stock_effects::Read("mesh.fx"));
  TestStockTerrain(stock_effects::Read("terrain.fx"));
  TestStockWater(stock_effects::Read("water2.fx"));
  checks += gPatchChecks;
  return gPatchFailures;
}
