// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the bright-effect patches of particle.fx, mesh.fx and frame.fx (src/moho/render/EffectCoverPatch): what
// they add to small sources of the shape they rely on, that they leave text they don't know untouched, and, when
// SCFA_STOCK_FX_DIR names a folder with FAF's stock effect files, that those patch completely.

#include <cstdlib>
#include "../StockEffects.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "moho/particles/ParticleEffectPatch.h"
#include "moho/render/EffectCoverPatch.h"
#include "moho/render/GroundSlopePatch.h"

namespace
{
  using moho::effectcover::PatchResult;

  std::size_t Count(
    const std::string& text,
    const std::string& needle
  )
  {
    std::size_t count = 0;
    for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
      ++count;
    }
    return count;
  }

  long Braces(
    const std::string& text
  )
  {
    long depth = 0;
    for (const char c : text) {
      depth += c == '{' ? 1 : (c == '}' ? -1 : 0);
    }
    return depth;
  }

  /**
   * The text of one technique, from its name to the next one.
   */
  std::string Technique(
    const std::string& text,
    const std::string& name
  )
  {
    const std::size_t at = text.find("technique " + name + "\n");
    return at != std::string::npos ? text.substr(at, text.find("\ntechnique ", at + 1U) - at) : std::string();
  }

  std::string Pass(
    const std::string& name,
    const std::string& state,
    const std::string& shader
  )
  {
    return "technique " + name + "\n{\n\tpass P0\n\t{\n\t\tAlphaState( " + state +
      " )\n\t\tVertexShader = compile vs_1_1 SomeVS();\n\t\tPixelShader = compile ps_2_0 " + shader + ";\n\t}\n}\n";
  }

  const std::string kParticle = std::string(R"FX(
struct PS_OUTPUT { float4 color : COLOR0; };
PS_OUTPUT WorldPS(WORLD_OUTPUT inData)
{
	PS_OUTPUT o = (PS_OUTPUT)0;
	return o; // }
}
float4 BeamPS(BEAM_OUTPUT inData, uniform int textureCount) : COLOR
{
	return inData.mColor;
}
)FX") +
    Pass("TRamp_ADD", "AlphaBlend_SrcAlpha_One", "WorldPS()") +
    Pass("TRamp_ALPHABLEND", "AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB", "WorldPS()") +
    Pass("TRamp_MODULATEINVERSE", "AlphaBlend_Zero_InvSrcColor", "WorldPS()") +
    Pass("TBeam_OneTexture_MODULATE2XINVERSE", "AlphaBlend_InvDestColor_InvSrcColor", "BeamPS(1)") +
    Pass("TBeam_OneTexture_ADD", "AlphaBlend_One_One_Write_RGBA", "BeamPS(1)") +
    Pass("TLight_ADD", "AlphaBlend_SrcAlpha_One_Write_RGBA", "WorldPS()") +
    Pass("TRamp_ADD_LR", "AlphaBlend_SrcAlpha_One", "WorldPS()");

  const std::string kMesh = std::string(R"FX(
float4 ShieldPS( EFFECT_VERTEX vertex ) : COLOR
{
    return float4(1, 1, 1, 1);
}
/// ShieldFillPS()
float4 ShieldFillPS( FLAT_VERTEX vertex ) : COLOR0
{
    return float4(0, 0, 0, 0);
}
float4 ShieldLoFiPS( EFFECT_VERTEX vertex, uniform float alpha ) : COLOR
{
    return float4(1, 1, 1, alpha);
}
)FX") +
    Pass("ShieldA", "AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGBA", "ShieldPS()") +
    Pass("ShieldB", "AlphaBlend_SrcAlpha_One_Write_RGB", "ShieldLoFiPS( 0.5 )") +
    Pass("ShieldC", "AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGBA", "ShieldLoFiPS( 0.5 )") +
    Pass("ShieldFill", "AlphaBlend_Disable_Write_None", "ShieldFillPS()");
} // namespace

TEST(
  EffectCoverPatch,
  ParticleTwins
)
{
  std::string text = kParticle;
  const PatchResult result = moho::effectcover::PatchParticleCover(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(result.techniques, 5); // the ADD and MODULATE2XINVERSE ones, the low-resolution one among them
  EXPECT_EQ(result.shaders, 3);
  // Everything that was there is as it was, so a view without HDR draws as before.
  EXPECT_TRUE(text.starts_with(kParticle));
  EXPECT_EQ(Braces(text), Braces(kParticle));
  EXPECT_EQ(Count(text, "float4 HdrCover ="), 1U);
  EXPECT_EQ(Count(text, "technique TRamp_ALPHABLEND_HDR"), 0U);
  EXPECT_EQ(Count(text, "technique TRamp_MODULATEINVERSE_HDR"), 0U);

  const std::string add = Technique(text, "TRamp_ADD_HDR");
  EXPECT_TRUE(add.contains("AlphaState( AlphaBlend_One_InvSrcAlpha_Write_RGB )")) << add;
  EXPECT_TRUE(add.contains("compile ps_2_0 ScfaAdd_WorldPS();")) << add;
  // The low-resolution target gathers the coverage, and a weapon's glow its own, in the alpha channel.
  EXPECT_TRUE(Technique(text, "TRamp_ADD_LR_HDR").contains("AlphaBlend_One_InvSrcAlpha_Write_RGBA"));
  EXPECT_TRUE(Technique(text, "TLight_ADD_HDR").contains("AlphaBlend_One_InvSrcAlpha_Write_RGBA"));
  // The blend that turns negative over ground above 1 is gone from the twin.
  const std::string inverse = Technique(text, "TBeam_OneTexture_MODULATE2XINVERSE_HDR");
  EXPECT_TRUE(inverse.contains("AlphaBlend_One_InvSrcAlpha_Write_RGB ")) << inverse;
  EXPECT_TRUE(inverse.contains("ScfaExclude_BeamPS(1)")) << inverse;

  // A beam's glow amount is added as before by a second pass that writes alpha only, with the beam's own shader.
  const std::string beam = Technique(text, "TBeam_OneTexture_ADD_HDR");
  EXPECT_EQ(Count(beam, "pass "), 2U) << beam;
  EXPECT_TRUE(beam.contains("ScfaOne_BeamPS(1)")) << beam;
  EXPECT_LT(beam.find("AlphaBlend_One_InvSrcAlpha_Write_RGB "), beam.find("AlphaBlend_One_One_Write_A ")) << beam;
  EXPECT_TRUE(beam.contains("compile ps_2_0 BeamPS(1);")) << beam;
  EXPECT_EQ(Braces(beam), 0L) << beam;

  // A wrapper takes the shader's own parameters and passes the uniform ones on.
  EXPECT_TRUE(text.contains("float4 ScfaOne_BeamPS(BEAM_OUTPUT inData, uniform int textureCount) : COLOR"));
  EXPECT_TRUE(text.contains("ScfaCoverOne(BeamPS(inData, textureCount))"));
  EXPECT_TRUE(text.contains("PS_OUTPUT scfaOut = WorldPS(inData);"));

  std::string again = text;
  EXPECT_FALSE(moho::effectcover::PatchParticleCover(again).patched);
  EXPECT_EQ(again, text);
}

/**
 * `ren_ParticleVertices` with the cover on top: the techniques for plain vertices have their covering twins too, with
 * the vertex shader of the first and the pixel shader and blend of the second.
 */
TEST(
  EffectCoverPatch,
  ParticlesAsPlainVertices
)
{
  // What AddParticleVertices makes of TRamp_ADD, TLight_ADD and a technique that needs no twin.
  std::string text = kParticle + Pass("TRamp_ADD_XV", "AlphaBlend_SrcAlpha_One", "WorldPS()") +
    Pass("TLight_ADD_XV", "AlphaBlend_SrcAlpha_One_Write_RGBA", "WorldPS()") +
    Pass("TRamp_MODULATE2XINVERSE_XV", "AlphaBlend_InvDestColor_InvSrcColor", "WorldPS()") +
    Pass("TRamp_ALPHABLEND_XV", "AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB", "WorldPS()");
  const std::string before = text;
  const PatchResult result = moho::effectcover::PatchParticleCover(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(result.techniques, 8);
  EXPECT_TRUE(text.starts_with(before));
  EXPECT_EQ(Count(text, "technique TRamp_ALPHABLEND_XV_HDR"), 0U);
  const std::string add = Technique(text, "TRamp_ADD_XV_HDR");
  EXPECT_TRUE(add.contains("compile vs_1_1 SomeVS();")) << add;
  EXPECT_TRUE(add.contains("compile ps_2_0 ScfaAdd_WorldPS();")) << add;
  EXPECT_TRUE(add.contains("AlphaBlend_One_InvSrcAlpha_Write_RGB ")) << add;
  EXPECT_TRUE(Technique(text, "TLight_ADD_XV_HDR").contains("AlphaBlend_One_InvSrcAlpha_Write_RGBA"));
  EXPECT_TRUE(Technique(text, "TRamp_MODULATE2XINVERSE_XV_HDR").contains("ScfaExclude_WorldPS()"));
}

TEST(
  EffectCoverPatch,
  Shields
)
{
  std::string text = kMesh;
  const PatchResult result = moho::effectcover::PatchShieldCover(text);
  ASSERT_TRUE(result.patched) << result.error;
  EXPECT_EQ(result.techniques, 3);
  EXPECT_EQ(result.shaders, 3); // one shader is both blended over and added
  EXPECT_EQ(Braces(text), Braces(kMesh));
  EXPECT_TRUE(Technique(text, "ShieldA").contains("compile ps_2_0 ScfaShieldHold_ShieldPS();"));
  EXPECT_TRUE(Technique(text, "ShieldA").contains("AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGBA"));
  EXPECT_TRUE(Technique(text, "ShieldB").contains("compile ps_2_0 ScfaShieldAdd_ShieldLoFiPS( 0.5 );"));
  EXPECT_TRUE(Technique(text, "ShieldB").contains("AlphaBlend_One_InvSrcAlpha_Write_RGB "));
  EXPECT_TRUE(Technique(text, "ShieldC").contains("compile ps_2_0 ScfaShieldHold_ShieldLoFiPS( 0.5 );"));
  EXPECT_TRUE(Technique(text, "ShieldFill").contains("compile ps_2_0 ShieldFillPS();"));
  EXPECT_LT(text.find("float4 HdrShield ="), text.find("float4 ShieldPS("));
  EXPECT_LT(text.find("float4 ShieldPS("), text.find("float4 ScfaShieldHold_ShieldPS("));
  EXPECT_LT(text.find("float4 ScfaShieldAdd_ShieldLoFiPS("), text.find("technique ShieldA"));
}

TEST(
  EffectCoverPatch,
  UnknownTextIsLeftAlone
)
{
  std::string text = "technique TRamp_ADD\n{\n\tpass P0\n\t{\n\t\tAlphaState( SomethingElse )\n\t}\n}\n";
  const std::string original = text;
  EXPECT_FALSE(moho::effectcover::PatchParticleCover(text).patched);
  EXPECT_EQ(text, original);
  const PatchResult shields = moho::effectcover::PatchShieldCover(text);
  EXPECT_FALSE(shields.patched);
  EXPECT_FALSE(shields.error.empty());
  EXPECT_EQ(text, original);
  EXPECT_FALSE(moho::effectcover::PatchBloomRoom(text).patched);
  EXPECT_EQ(text, original);
}

TEST(
  EffectCoverPatch,
  StockFiles
)
{
  std::string particle = stock_effects::Read("particle.fx");
  std::string mesh = stock_effects::Read("mesh.fx");
  std::string frame = stock_effects::Read("frame.fx");
  if (particle.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  const PatchResult particles = moho::effectcover::PatchParticleCover(particle);
  EXPECT_TRUE(particles.patched) << particles.error;
  EXPECT_EQ(particles.techniques, 24); // 8 particle tags, the lights, 2 beams and the trail, 2 blends each

  // All three parts of particle.fx, as the engine puts them on (EffectAdditions).
  for (const bool lowResolution : {false, true}) {
    std::string all = stock_effects::Read("particle.fx");
    const long braces = Braces(all);
    if (lowResolution) {
      ASSERT_TRUE(moho::PatchParticleEffect(all).patched);
    }
    EXPECT_EQ(moho::AddParticleVertices(all), 53);
    const std::string before = all;
    const PatchResult covered = moho::effectcover::PatchParticleCover(all);
    ASSERT_TRUE(covered.patched) << covered.error;
    EXPECT_TRUE(all.starts_with(before));
    EXPECT_EQ(Braces(all), braces);
    // the 24, the 8 tags and the lights again for plain vertices, and the 8 low-resolution ADD ones
    EXPECT_EQ(covered.techniques, lowResolution ? 50 : 42);
    // Every technique for plain vertices that adds has its twin, with the vertex shader for them.
    std::size_t adding = 0U;
    for (const char* const tag :
         {"TRamp",
          "TRampAnimate",
          "TRampAlign",
          "TRampAnimateAlign",
          "TRampAnimateAlignToBone",
          "TRampAlignToBone",
          "TRampFlat",
          "TRampAnimateFlat",
          "TLight"}) {
      for (const char* const blend : {"_ADD", "_MODULATE2XINVERSE"}) {
        const std::string name = std::string(tag) + blend + "_XV";
        const std::string twin = Technique(all, name + "_HDR");
        EXPECT_FALSE(twin.empty()) << name;
        EXPECT_TRUE(twin.contains("WorldVSVertex(") || twin.contains("WorldVSAlignVertex(")) << twin;
        EXPECT_TRUE(twin.contains("compile ps_2_0 Scfa")) << twin;
        EXPECT_TRUE(twin.contains("AlphaBlend_One_InvSrcAlpha_Write_RGB")) << twin;
        adding += twin.empty() ? 0U : 1U;
      }
    }
    EXPECT_EQ(Count(all, "_XV_HDR\n"), adding);
  }
  const PatchResult shields = moho::effectcover::PatchShieldCover(mesh);
  EXPECT_TRUE(shields.patched) << shields.error;
  EXPECT_EQ(shields.techniques, 25);
  EXPECT_EQ(shields.shaders, 17);
  std::string slopes = frame;
  EXPECT_TRUE(moho::groundslope::PatchFrame(slopes));
  EXPECT_EQ(slopes.compare(0U, frame.size(), frame), 0);
  const PatchResult bloom = moho::effectcover::PatchBloomRoom(frame);
  EXPECT_TRUE(bloom.patched) << bloom.error;
}

namespace
{
  const std::string kBasisFrame = "float4 BasisPS( float2 Tex1 : TEXCOORD0 ) : COLOR\n{\n\tfloat3 yaxis = baseNormal;\n"
                                  "\treturn float4(yaxis, 0);\n}\n\nfloat4 OtherPS() : COLOR\n{\n\treturn 1;\n}\n" +
    Pass("TCreateBasis", "AlphaBlend_Disable", "BasisPS()") + "// FIXED_FUNC_VS\n";
}

TEST(
  GroundSlopePatch,
  AddsTheTurnBesideTheShippedOne
)
{
  std::string text = kBasisFrame;
  ASSERT_TRUE(moho::groundslope::PatchFrame(text));
  EXPECT_EQ(text.compare(0U, kBasisFrame.size(), kBasisFrame), 0) << "the shipped text changed";
  const std::string added = text.substr(kBasisFrame.size());
  EXPECT_EQ(Count(added, "float4 ScfaBasisPS("), 1U);
  EXPECT_EQ(Count(added, "yaxis = baseNormal.xyz * float3( -1, 1, -1 );"), 1U);
  EXPECT_EQ(Count(added, "yaxis = baseNormal;"), 0U);
  EXPECT_EQ(Count(added, "OtherPS"), 0U);
  EXPECT_EQ(Count(added, "compile ps_2_0 ScfaBasisPS()"), 1U);
  EXPECT_EQ(Braces(added), 0);
}

TEST(
  GroundSlopePatch,
  LeavesAnUnknownFileAlone
)
{
  std::string other = kBasisFrame;
  other.replace(other.find("yaxis = baseNormal;"), 19U, "yaxis = baseNormal2;");
  const std::string before = other;
  EXPECT_FALSE(moho::groundslope::PatchFrame(other));
  EXPECT_EQ(other, before);
  std::string twice = kBasisFrame;
  ASSERT_TRUE(moho::groundslope::PatchFrame(twice));
  const std::string once = twice;
  EXPECT_FALSE(moho::groundslope::PatchFrame(twice));
  EXPECT_EQ(twice, once);
  std::string empty;
  EXPECT_FALSE(moho::groundslope::PatchFrame(empty));
}
