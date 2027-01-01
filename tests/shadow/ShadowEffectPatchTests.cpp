// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the shadow filter effect patch (src/moho/render/shadow/ShadowEffectPatch): it must refuse text it does
// not recognise and leave it untouched, and, when SCFA_STOCK_FX_DIR names a folder with FAF's stock mesh.fx and
// terrain.fx (extract them from effects.nx2; the files are not part of this repository), patch both completely,
// consistently, and chain with the dynamic light patch in either order.

#include <cstdio>
#include "../StockEffects.h"
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

#include "moho/render/lights/LightEffectPatch.h"
#include "moho/render/shadow/ShadowEffectPatch.h"

namespace
{
  using namespace moho::shadowfilter;

  int gFailures = 0;
  int gChecks = 0;

#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    ++gChecks;                                                                                                         \
    if (!(cond)) {                                                                                                     \
      ++gFailures;                                                                                                     \
      std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                                                      \
    }                                                                                                                  \
  } while (0)

  std::size_t Count(
    const std::string& s,
    const std::string& needle,
    const std::size_t from = 0
  )
  {
    std::size_t n = 0;
    for (std::size_t p = s.find(needle, from); p != std::string::npos; p = s.find(needle, p + needle.size())) {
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
   * A terrain effect whose vertex shaders make their shadow coordinates another way keeps the filter and gets no
   * stored sun term: the engine's matrix would take such coordinates to another point.
   */
  void TestGroundSunNeedsKnownCoordinates(
    const std::string& stock
  )
  {
    std::string other = stock;
    const std::string epsilon = ".z -= 0.01f;";
    const std::size_t at = other.find(epsilon);
    CHECK(at != std::string::npos);
    if (at == std::string::npos) {
      return;
    }
    other.replace(at, epsilon.size(), ".z -= 0.02f;");
    const PatchResult result = PatchTerrainEffect(other, true);
    CHECK(result.patched);
    CHECK(!result.groundSun);
    CHECK(other.find("ScfaGroundSun") == std::string::npos);
  }

  void TestRefusesUnknownText()
  {
    for (const std::string& original : {std::string(), std::string("float4 main() : COLOR { return 0; }\n")}) {
      std::string text = original;
      CHECK(!PatchMeshEffect(text, false).patched);
      CHECK(text == original);
      CHECK(!PatchTerrainEffect(text, false).patched);
      CHECK(text == original);
    }
    CHECK(HandlesEffect("mesh") && HandlesEffect("terrain") && !HandlesEffect("water2"));
  }

  /**
   * The lookup of the patched text: through the effect layer's tile helpers (Direct3D 12, Vulkan) or on the map
   * directly (Direct3D 11).
   */
  void CheckLookupForm(
    const std::string& text,
    const bool tileAware,
    const std::string& sampler
  )
  {
    CHECK((text.find("tex2Dtile(" + sampler) != std::string::npos) == tileAware);
    CHECK((text.find("tex2Dtilesize(" + sampler) != std::string::npos) == tileAware);
    CHECK((text.find("tex2Dtileload(" + sampler) != std::string::npos) == tileAware);
    CHECK((text.find("tex2Dlod(" + sampler + ", float4(q, 0, 0))") != std::string::npos) == !tileAware);
    CHECK(Count(text, "ShadowFilterTile(") == 2); // the definition and its one use
    CHECK(Count(text, "ShadowUnderClouds(") == 2);
    // a lookup reads the texture's size once, and no tap works out an angle: each point is turned from the last
    CHECK(Count(text, "ShadowFilterTexSize()") == 2);
    CHECK(Count(text, "ShadowFilterNext(") == 3);
    CHECK(
      text.find("@TILE@") == std::string::npos && text.find("@FETCH@") == std::string::npos &&
      text.find("@BIAS@") == std::string::npos && text.find("@CLOUDS@") == std::string::npos
    );
  }

  void TestMesh(
    const std::string& stock,
    const bool tileAware
  )
  {
    std::string text = stock;
    const PatchResult result = PatchMeshEffect(text, tileAware);
    CHECK(result.patched);
    CHECK(result.error.empty());
    CHECK(Braces(text) == Braces(stock));
    CHECK(Count(text, "float4 shadowFilter;") == 1);
    // shadows fade out before the shadow distance: the third parameter scales the result
    CHECK(Count(text, "float4 shadowFilter3;") == 1);
    CHECK(Count(text, "float4 shadowFilterClouds[4];") == 1); // a shadow under a cloud is fainter
    CHECK(Count(text, "saturate(1.0 - dot(shadowFilter3, float4(uv, z, 1.0)))") == 1);
    CHECK(Count(text, "ComputeShadowFiltered(") == 2); // definition + the call in ComputeShadow
    CHECK(
      Count(text, "ComputeShadowPCF(") == Count(stock, "ComputeShadowPCF(")
    ); // the shipped lookup stays as the fallback
    CheckLookupForm(text, tileAware, "shadowSampler");
    CHECK(text.find("int taps = (int)shadowFilter.x;") != std::string::npos);
    CHECK(text.find(char(13)) == std::string::npos);
    std::string again = text;
    CHECK(!PatchMeshEffect(again, tileAware).patched); // not twice
  }

  void TestTerrain(
    const std::string& stock,
    const bool tileAware
  )
  {
    std::string text = stock;
    const PatchResult result = PatchTerrainEffect(text, tileAware);
    CHECK(result.patched);
    CHECK(result.lookups >= 5);
    CHECK(Braces(text) == Braces(stock));
    CHECK(Count(text, "float4 ShadowFilter;") == 1);
    CHECK(Count(text, "float4 ShadowFilter3;") == 1);
    CHECK(Count(text, "float4 ShadowFilterClouds[4];") == 1);
    CHECK(Count(text, "saturate(1.0 - dot(ShadowFilter3, float4(uv, z, 1.0)))") == 1);
    // the only direct lookup of the blurred mask left is the fallback inside ShadowLookup
    CHECK(Count(text, "tex2D( ShadowSampler, coords.xy ).g") == 1);
    // the definition, and with the ground's stored sun term (ren_GroundSunOnce) the pass that stores it
    CHECK(Count(text, "ShadowLookup(") == static_cast<std::size_t>(result.lookups) + 1 + (result.groundSun ? 1 : 0));
    // the stored term is for the effect layer of Direct3D 12 and Vulkan, and the shipped file takes it
    CHECK(result.groundSun == tileAware);
    CHECK(Count(text, "technique TScfaGroundSun") == (tileAware ? 1U : 0U));
    CHECK(Count(text, "float4 ScfaGroundSun;") == (tileAware ? 1U : 0U));
    CHECK(Count(text, "float4x4 ScfaGroundSunMatrix;") == (tileAware ? 1U : 0U));
    CHECK(Count(text, "if (ScfaGroundSun.x > 0.5)") == (tileAware ? 1U : 0U));
    if (tileAware) {
      // the parameters and the lookup stand ahead of every shader that calls it; the pass after the vertex shader
      CHECK(text.find("float4 ScfaGroundSun;") < text.find("float ShadowLookup(float4 coords)"));
      CHECK(text.find("float ShadowLookup(float4 coords)") < text.find("float ComputeShadow( float4 vShadowCoord )"));
      CHECK(text.find("VS_OUTPUT TerrainVS(") < text.find("float4 ScfaGroundSunPS("));
      // the lights patch multiplies `ShadowLookup(X.mShadow)` by its own sun term: the stored term must not carry it
      CHECK(text.find("ShadowLookup(coords));") != std::string::npos);
      std::string lit = text;
      CHECK(moho::lights::PatchTerrainEffect(lit).patched);
      const std::size_t pass = lit.find("float4 ScfaGroundSunPS(");
      const std::size_t technique = lit.find("technique TScfaGroundSun");
      CHECK(pass != std::string::npos && technique != std::string::npos && pass < technique);
      if (pass != std::string::npos && technique != std::string::npos && pass < technique) {
        CHECK(lit.substr(pass, technique - pass).find("DynFieldSunTerrain") == std::string::npos);
        // one pass, as written: the lights patch adds its light pass to the ground's colour techniques only
        const std::size_t end = lit.find("\n}\n", technique);
        CHECK(end != std::string::npos && Count(lit.substr(technique, end - technique), "pass ") == 1U);
      }
    }
    CHECK(text.find("tex2D(ShadowSampler") == std::string::npos);
    CHECK(text.find("ShadowLookup(inV.mShadow)") != std::string::npos);
    // the terrain depth in the map is the depth, not 1/128 of it
    CHECK(text.find("return float4(inDepth.mDepth.z,1,0,1);") == std::string::npos);
    CHECK(text.find("return float4(inDepth.mDepth.z / inDepth.mDepth.w,1,0,1);") != std::string::npos);
    CheckLookupForm(text, tileAware, "ShadowSampler");
    std::string again = text;
    CHECK(!PatchTerrainEffect(again, tileAware).patched);
  }

  void TestChainsWithLights(
    const std::string& mesh,
    const std::string& terrain
  )
  {
    // shadow first, then the lights (the order the engine uses), and the other way round
    for (const bool shadowFirst : {true, false}) {
      std::string m = mesh;
      std::string t = terrain;
      if (shadowFirst) {
        CHECK(PatchMeshEffect(m, false).patched);
        CHECK(PatchTerrainEffect(t, false).patched);
      }
      CHECK(moho::lights::PatchMeshEffect(m).patched);
      CHECK(moho::lights::PatchTerrainEffect(t).patched);
      if (!shadowFirst) {
        CHECK(PatchMeshEffect(m, false).patched);
        CHECK(PatchTerrainEffect(t, false).patched);
      }
      CHECK(m.find("dynLightData") != std::string::npos && m.find("shadowFilter") != std::string::npos);
      CHECK(t.find("dynLightData") != std::string::npos && t.find("ShadowFilter") != std::string::npos);
      CHECK(Braces(m) == Braces(mesh) && Braces(t) == Braces(terrain));
    }
  }
} // namespace

// With --stock only the checks on the game's own effect files, a test of its own in ctest.
int main(
  const int argc,
  const char* const* const argv
)
{
  if (argc > 1 && std::string_view(argv[1]) == "--stock") {
    const std::string mesh = stock_effects::Read("mesh.fx");
    if (mesh.empty()) {
      std::printf("skipped: %s\n", stock_effects::kNoFolder);
      return stock_effects::kSkipped;
    }
    const std::string terrain = stock_effects::Read("terrain.fx");
    for (const bool tileAware : {false, true}) {
      TestMesh(mesh, tileAware);
      TestTerrain(terrain, tileAware);
    }
    TestChainsWithLights(mesh, terrain);
    TestGroundSunNeedsKnownCoordinates(terrain);
  } else {
    TestRefusesUnknownText();
  }

  std::printf("%d checks, %d failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
