// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the particle.fx source patch (src/moho/particles/ParticleEffectPatch): it must refuse text it does not
// recognise and leave it untouched, patch a minimal source that has the shape the patch relies on, and, when
// SCFA_STOCK_FX_DIR names a folder with FAF's stock particle.fx (extract it from effects.nx2; the file is not part of
// this repository), patch it completely and consistently.

#include <cstdlib>
#include "../StockEffects.h"
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/particles/ParticleEffectPatch.h"

namespace
{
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
   * The parts of particle.fx the patch looks at, in the same order and with the same text.
   */
  const char* kMinimal = R"FX(
float4x4 Projection;
float4x4 WorldToProjection;
struct WORLD_OUTPUT {
   float4 mPos  : POSITION;
};
WORLD_OUTPUT WorldVS(float2 Corner : POSITION0, float4 Pos: POSITION1, float2 Size: TEXCOORD0,
	float4 Velocity: TEXCOORD1, float3 Acceleration: TEXCOORD2,
    float4 inTime : TEXCOORD3, float3 inTexOffset : TEXCOORD4, float3 dragCoeff : TEXCOORD5, uniform bool inAnimTexture,
    uniform bool inFlat
)
{
    WORLD_OUTPUT Out = (WORLD_OUTPUT)0;
    float t = 0;
    float3 pos = float3(0,0,0);
		// Billboard the quads.
		pos += float3(Corner, 0) * (Size.x + (Size.y * t));
    return Out;
}
WORLD_OUTPUT WorldVSAlign(float2 Corner : POSITION0, float4 Pos: POSITION1, float2 Size: TEXCOORD0,
	float4 Velocity: TEXCOORD1, float3 Acceleration: TEXCOORD2,
    float4 inTime : TEXCOORD3, float3 inTexOffset : TEXCOORD4, float3 dragCoeff : TEXCOORD5, uniform bool inAnimTexture,
    uniform bool nomovement
)
{
    WORLD_OUTPUT Out = (WORLD_OUTPUT)0;
    float t = 0;
    float3 pos = float3(0,0,0);
			pos = mul( float4(pos, 1), ViewMatrix );
    return Out;
}
struct PS_OUTPUT {
   float4 color : COLOR0;
};
PS_OUTPUT WorldPS(WORLD_OUTPUT inData)
{
	PS_OUTPUT o = (PS_OUTPUT)0;
	return o;
}
technique TRamp_ADD
{
	pass P0
	{
		AlphaState( AlphaBlend_SrcAlpha_One )
		DepthState( Depth_Enable_Less_Write_None )
		RasterizerState( Rasterizer_Cull_None )

		VertexShader = compile vs_1_1 WorldVS(false,false);
		PixelShader = compile ps_2_0 WorldPS();
	}
}
technique TRamp_ALPHABLEND
{
	pass P0
	{
		AlphaState( AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB )
		DepthState( Depth_Enable_Less_Write_None )
		RasterizerState( Rasterizer_Cull_None )

		VertexShader = compile vs_1_1 WorldVS(false,false);
		PixelShader = compile ps_2_0 WorldPS();
	}
}
technique TRampFlat_ADD
{
	pass P0
	{
		AlphaState( AlphaBlend_SrcAlpha_One )
		DepthState( Depth_Enable_Less_Write_None )
		RasterizerState( Rasterizer_Cull_None )

		VertexShader = compile vs_1_1 WorldVS(false,true);
		PixelShader = compile ps_2_0 WorldPS();
	}
}
technique TRamp_PREMODALPHA
{
	pass P0
	{
		AlphaState( AlphaBlend_One_InvSrcAlpha_Write_RGB )
		DepthState( Depth_Enable_Less_Write_None )
		RasterizerState( Rasterizer_Cull_None )

		VertexShader = compile vs_1_1 WorldVS(false,false);
		PixelShader = compile ps_2_0 WorldPS();
	}
}
technique TRamp_MODULATEINVERSE
{
	pass P0
	{
		AlphaState( AlphaBlend_Zero_InvSrcColor )
		DepthState( Depth_Enable_Less_Write_None )
		VertexShader = compile vs_1_1 WorldVS(false,false);
		PixelShader = compile ps_2_0 WorldPS();
	}
}
technique TLight_ADD
{
	pass P0
	{
		VertexShader = compile vs_1_1 WorldVS(false,true);
		PixelShader = compile ps_2_0 LightPS();
	}
}
)FX";

} // namespace

TEST(
  ParticleEffectPatch,
  RefusesUnknownText
)
{
  for (const std::string original : {std::string(), std::string("float4 main() : COLOR { return 0; }\n")}) {
    std::string text = original;
    const moho::ParticleEffectPatchResult result = moho::PatchParticleEffect(text);
    EXPECT_TRUE(!result.patched);
    EXPECT_TRUE(!result.error.empty());
    EXPECT_EQ(text, original);
  }
}

TEST(
  ParticleEffectPatch,
  MinimalSource
)
{
  std::string text = kMinimal;
  const moho::ParticleEffectPatchResult result = moho::PatchParticleEffect(text);
  EXPECT_TRUE(result.patched);
  EXPECT_TRUE(
    result.techniques == 4
  ); // the ADD, ALPHABLEND, PREMODALPHA and flat ADD ones; neither MODULATE nor the TLight technique
  EXPECT_TRUE(result.softened == 3); // the flat one stays hard-edged
  EXPECT_TRUE(Count(text, "technique TRamp_ADD_LR") == 1U);
  EXPECT_TRUE(Count(text, "technique TRamp_ALPHABLEND_LR") == 1U);
  EXPECT_TRUE(Count(text, "technique TRamp_PREMODALPHA_LR") == 1U);
  EXPECT_TRUE(Count(text, "MODULATEINVERSE_LR") == 0U);
  EXPECT_TRUE(Count(text, "TLight_ADD_LR") == 0U);
  EXPECT_TRUE(Count(text, "LRCull(") >= 2U);                      // the declaration and the aligned quads' hook
  EXPECT_TRUE(Count(text, "WorldPSSoftLRPremultiplied()") == 1U); // only the ALPHABLEND twin
  EXPECT_TRUE(Count(text, "WorldPSSoftLR()") == 1U);              // the ADD twin
  EXPECT_TRUE(Count(text, "WorldPSSoftLRPremod()") == 1U);        // the PREMODALPHA twin
  EXPECT_TRUE(Count(text, "technique LRComposite") == 1U);
  EXPECT_EQ(Count(text, "float4 LRRect"), 1U);        // the composite covers only the rectangle it is given
  EXPECT_EQ(Count(text, "tex2D(LRDepthSampler"), 0U); // after the composite's discard only explicit levels
  EXPECT_TRUE(Count(text, "LRDownsamplePS2") >= 2U && Count(text, "LRDownsamplePS4") >= 2U);
  EXPECT_TRUE(Braces(text) == Braces(std::string(kMinimal)));

  // Soft particles: the full-resolution ADD / ALPHABLEND techniques use WorldPSSoft, PREMODALPHA the premodulated one;
  // MODULATE and TLight keep their shaders; the soft shaders are defined before the first technique that uses them.
  EXPECT_TRUE(Count(text, "WorldPSSoft()") == 2U);
  EXPECT_TRUE(Count(text, "WorldPSSoftPremod()") == 1U);
  EXPECT_TRUE(Count(text, "WorldPS()") == 1U);      // MODULATEINVERSE
  EXPECT_TRUE(Count(text, "WorldPSFaint()") == 2U); // the flat ADD technique and its twin: no soft edge, the discard
  EXPECT_TRUE(Count(text, "LightPS()") == 1U);
  EXPECT_TRUE(Count(text, "float4 SoftParams") == 1U);
  EXPECT_TRUE(text.find("PS_OUTPUT WorldPSSoft(") < text.find("technique TRamp_ADD"));
  EXPECT_TRUE(text.find("PS_OUTPUT WorldPSSoftPremod(") < text.find("technique TRamp_PREMODALPHA"));
  EXPECT_TRUE(text.find("PS_OUTPUT WorldPS(") < text.find("PS_OUTPUT WorldPSSoft("));
  EXPECT_TRUE(text.find("float SoftFade(") < text.find("PS_OUTPUT WorldPSSoft("));
  EXPECT_TRUE(text.find("float4 SoftParams") < text.find("float SoftFade("));

  // Faint texels: the five softened shaders (two at full resolution, three twins), the two flat ones and the flat
  // ALPHABLEND twin discard below SoftParams.z, before the fade; the helper comes before its first use.
  EXPECT_TRUE(Count(text, "void FaintDiscard(") == 1U);
  EXPECT_TRUE(Count(text, "FaintDiscard(color.a)") + Count(text, "FaintDiscard(max(") == 8U);
  EXPECT_TRUE(text.find("strength < SoftParams.z") != std::string::npos);
  EXPECT_TRUE(text.find("void FaintDiscard(") < text.find("PS_OUTPUT WorldPSSoft("));
  EXPECT_TRUE(
    text.find("FaintDiscard(", text.find("PS_OUTPUT WorldPSSoft(")) <
    text.find("SoftFade(", text.find("PS_OUTPUT WorldPSSoft("))
  );

  // The vertex shader hooks sit where the quad is still the particle's centre.
  EXPECT_TRUE(text.find("LRCull") < text.find("WORLD_OUTPUT WorldVS("));
  EXPECT_TRUE(text.find("return Out;", text.find("WORLD_OUTPUT WorldVS(")) < text.find("pos += float3(Corner, 0)"));

  // The flash pull (muzzle flashes toward the camera) sits in the billboard hook of WorldVS, before the size test that
  // uses the pulled position.
  EXPECT_EQ(Count(text, "float4 FlashParams"), 1U);
  EXPECT_EQ(Count(text, "FlashParams.x > 0"), 1U);
  // The size test stands before the pull and takes the position the CPU's estimate has; a large quad is not pulled.
  EXPECT_LT(text.find("bool scfaLarge = LRIsLarge("), text.find("FlashParams.x > 0"));
  EXPECT_TRUE(text.contains("!inFlat && !scfaLarge && FlashParams.x > 0"));
  // Lifetimes are in game ticks, and the pull never reaches the camera or divides by its distance of 0.
  EXPECT_TRUE(text.contains("float4 FlashParams = float4(0, 2.5, 6, 0);"));
  EXPECT_TRUE(text.contains("pos += toCamera * min(flashPull / max(length(toCamera), 0.001), 0.5);"));
  // The size test takes a positive depth: the w of WorldVS's projection, and WorldVSAlign's view z with its sign turned
  // (in view space the camera looks along -z).
  EXPECT_TRUE(text.contains("LRCull(Size.x + (Size.y * t), -pos.z)"));

  // The soft edge follows the particle's size: both vertex shaders hand it on, every soft shader passes it.
  EXPECT_EQ(Count(text, "float mScfaSize : TEXCOORD7;"), 1U);
  EXPECT_EQ(Count(text, "Out.mScfaSize = Size.x + (Size.y * t);"), 2U);
  EXPECT_EQ(Count(text, "inData.mPos.z, inData.mScfaSize, "), 5U);

  // A patched source is not patched twice.
  std::string again = text;
  const moho::ParticleEffectPatchResult second = moho::PatchParticleEffect(again);
  EXPECT_TRUE(!second.patched);
  EXPECT_EQ(again, text);
}

/**
 * `ren_ParticleVertices`: a twin that draws particles as plain vertices for every technique of the two vertex shaders.
 */
TEST(
  ParticleEffectPatch,
  VerticesTwinEveryWorldTechnique
)
{
  const std::string original = kMinimal;
  const std::size_t techniques = Count(original, "\ntechnique ");
  std::string text = original;
  EXPECT_EQ(moho::AddParticleVertices(text), static_cast<int>(techniques));
  EXPECT_TRUE(text.starts_with(original)); // what was there stays as it was
  EXPECT_EQ(Braces(text), Braces(original));
  EXPECT_EQ(Count(text, "_XV\n{"), techniques);
  EXPECT_EQ(
    Count(text, "compile vs_1_1 WorldVSVertex(") + Count(text, "compile vs_1_1 WorldVSAlignVertex("), techniques
  );
  // A twin differs from its technique in the vertex shader's name only.
  const std::string body = original.substr(original.find("technique TRamp_PREMODALPHA\n"));
  std::string twin = body.substr(0U, body.find("\n}\n") + 3U);
  twin.replace(twin.find("TRamp_PREMODALPHA"), 17U, "TRamp_PREMODALPHA_XV");
  twin.replace(twin.find("WorldVS("), 8U, "WorldVSVertex(");
  EXPECT_TRUE(text.contains(twin));
  // With the low-resolution patch the twins take its pixel shaders; its own twins get none.
  std::string both = original;
  ASSERT_TRUE(moho::PatchParticleEffect(both).patched);
  EXPECT_EQ(moho::AddParticleVertices(both), static_cast<int>(techniques));
  EXPECT_EQ(Count(both, "_LR_XV"), 0U);
  EXPECT_EQ(Count(both.substr(both.find("WorldVSVertex(")), "WorldPSSoft()"), Count(both, "WorldPSSoft();") / 2U);

  std::string other = "technique T\n{\n\tpass P0 { VertexShader = compile vs_1_1 OtherVS(); }\n}\n";
  const std::string untouched = other;
  EXPECT_EQ(moho::AddParticleVertices(other), 0);
  EXPECT_EQ(other, untouched);
}

/**
 * A vertex reads 42 floats from its own place on, and its particle's record begins 18, 12, 6 or 0 floats into them,
 * for the first to the last vertex of a quad (vertex format 25). Whichever it is, the shader puts the same record
 * together.
 */
TEST(
  ParticleEffectPatch,
  VerticesPutTheirParticleTogether
)
{
  std::string text = kMinimal;
  ASSERT_NE(moho::AddParticleVertices(text), 0);
  // The floats that "inN", "inN.zw" and "inN.xy" stand for, in a list of them.
  const auto floats = [](const std::string& expression) {
    std::vector<int> found;
    for (std::size_t at = expression.find("in"); at != std::string::npos; at = expression.find("in", at + 1U)) {
      const std::size_t end = expression.find_first_not_of("0123456789", at + 2U);
      const int first = 4 * std::stoi(expression.substr(at + 2U));
      const std::string part = end != std::string::npos ? expression.substr(end, 3U) : "";
      for (int lane = part == ".zw" ? 2 : 0; lane < (part == ".xy" ? 2 : 4); ++lane) {
        found.push_back(first + lane);
      }
    }
    return found;
  };
  for (const char* const shader : {"WORLD_OUTPUT WorldVSVertex(", "WORLD_OUTPUT WorldVSAlignVertex("}) {
    const std::size_t begin = text.find(shader);
    ASSERT_NE(begin, std::string::npos);
    for (int part = 0; part < 6; ++part) {
      const std::string opening = "float4 p" + std::to_string(part) + " = corner < 2 ? (corner == 0 ? ";
      const std::size_t at = text.find(opening, begin);
      ASSERT_NE(at, std::string::npos) << part;
      // "A : B) : (corner == 2 ? C : D);"
      const std::string line = text.substr(at + opening.size(), text.find(";", at) - at - opening.size());
      const std::size_t second = line.find(" : in");
      const std::size_t third = line.find(") : (corner == 2 ? ");
      const std::size_t fourth = line.rfind(" : in");
      const std::string corners[4] = {
        line.substr(0U, second),
        line.substr(second, third - second),
        line.substr(third + 19U, fourth - third - 19U),
        line.substr(fourth)
      };
      for (int corner = 0; corner < 4; ++corner) {
        const int from = 18 - 6 * corner + 4 * part;
        EXPECT_EQ(floats(corners[corner]), (std::vector<int>{from, from + 1, from + 2, from + 3}))
          << shader << " part " << part << ", corner " << corner << ": " << corners[corner];
      }
    }
  }
}

/**
 * A mod's own particle.fx: what the twins couldn't draw right gets none and is drawn one particle to an instance.
 */
TEST(
  ParticleEffectPatch,
  VerticesLeaveOutWhatTheyCannotDraw
)
{
  const auto with = [](const std::string& from, const std::string& to) {
    std::string text = kMinimal;
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    return at != std::string::npos ? text.replace(at, from.size(), to) : text;
  };
  const int all = static_cast<int>(Count(kMinimal, "\ntechnique "));

  // Other parameters, one more or of another type: no twins at all, and the text as it was.
  for (std::string text :
       {with("uniform bool inFlat\n", "uniform bool inFlat,\n    uniform float scale\n"),
        with("float2 Size: TEXCOORD0", "float3 Size: TEXCOORD0"),
        with("float3 dragCoeff : TEXCOORD5", "float3 dragCoeff : TEXCOORD6")}) {
    const std::string untouched = text;
    EXPECT_EQ(moho::AddParticleVertices(text), 0);
    EXPECT_EQ(text, untouched);
  }

  // Another vertex shader, also one whose name only ends like ours: the others have their twins.
  std::string other = with("compile vs_1_1 WorldVS(false,false)", "compile vs_1_1 MyWorldVS(false,false)");
  EXPECT_EQ(moho::AddParticleVertices(other), all - 1);
  EXPECT_EQ(Count(other, "technique TRamp_ADD_XV"), 0U);
  EXPECT_EQ(Count(other, "MyWorldVSVertex"), 0U);

  // A second pass, which would go on reading one particle to an instance.
  std::string passes = with(
    "technique TRamp_ADD\n{\n",
    "technique TRamp_ADD\n{\n\tpass P1 { VertexShader = compile vs_1_1 WorldVS(false,false); }\n"
  );
  EXPECT_EQ(moho::AddParticleVertices(passes), all - 1);
  EXPECT_EQ(Count(passes, "technique TRamp_ADD_XV"), 0U);
}

/**
 * An effect that does not build is tried again with one part less, then with two: a part that fails costs no other.
 */
TEST(
  ParticleEffectPatch,
  FallbacksLeaveOutAsLittleAsPossible
)
{
  using moho::EffectAdditions;
  const std::vector<EffectAdditions> all = moho::EffectAdditionFallbacks({true, true, true});
  const std::vector<EffectAdditions> expected{
    {true, true, false},
    {true, false, true},
    {false, true, true},
    {true, false, false},
    {false, true, false},
    {false, false, true},
    {false, false, false},
  };
  EXPECT_EQ(all, expected);

  // Without the low-resolution patch: the vertices stay when the cover fails, and the cover when the vertices do.
  const std::vector<EffectAdditions> two = moho::EffectAdditionFallbacks({false, true, true});
  ASSERT_EQ(two.size(), 3U);
  EXPECT_EQ(two[0], (EffectAdditions{false, true, false}));
  EXPECT_EQ(two[1], (EffectAdditions{false, false, true}));
  EXPECT_FALSE(two[2].Any());

  // The merged techniques go first: they are made from the others.
  const std::vector<EffectAdditions> merged = moho::EffectAdditionFallbacks({true, true, true, true});
  ASSERT_EQ(merged.size(), 15U);
  EXPECT_EQ(merged[0], (EffectAdditions{true, true, true, false}));
  EXPECT_EQ(merged[1], (EffectAdditions{true, true, false, true}));
  EXPECT_FALSE(merged.back().Any());

  // And the polygons before them.
  const std::vector<EffectAdditions> trimmed = moho::EffectAdditionFallbacks({true, true, true, true, true});
  ASSERT_EQ(trimmed.size(), 31U);
  EXPECT_EQ(trimmed[0], (EffectAdditions{true, true, true, true, false}));
  EXPECT_EQ(trimmed[1], (EffectAdditions{true, true, true, false, true}));
  EXPECT_FALSE(trimmed.back().Any());

  // The ramps after those two: the merged techniques are written from the shaders that read them.
  const std::vector<EffectAdditions> ramps = moho::EffectAdditionFallbacks({true, true, true, true, true, true});
  ASSERT_EQ(ramps.size(), 63U);
  EXPECT_EQ(ramps[0], (EffectAdditions{true, true, true, true, false, true}));
  EXPECT_EQ(ramps[1], (EffectAdditions{true, true, true, false, true, true}));
  EXPECT_EQ(ramps[2], (EffectAdditions{true, true, true, true, true, false}));
  EXPECT_EQ(ramps[3], (EffectAdditions{true, true, false, true, true, true}));

  // The shading rates before all of them: nothing is made from those.
  const std::vector<EffectAdditions> rates = moho::EffectAdditionFallbacks({true, true, true, true, true, true, true});
  ASSERT_EQ(rates.size(), 127U);
  EXPECT_EQ(rates[0], (EffectAdditions{true, true, true, true, true, true, false}));
  EXPECT_EQ(rates[1], (EffectAdditions{true, true, true, true, false, true, true}));
  EXPECT_FALSE(ramps.back().Any());

  EXPECT_EQ(moho::EffectAdditionFallbacks({false, false, true}).size(), 1U);
  EXPECT_TRUE(moho::EffectAdditionFallbacks({}).empty());
}

TEST(
  ParticleEffectPatch,
  StockParticleFx
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  std::string text = original;
  const moho::ParticleEffectPatchResult result = moho::PatchParticleEffect(text);
  EXPECT_TRUE(result.patched);
  // 8 tags (TRamp, TRampAnimate, TRampAlign, TRampAnimateAlign, TRampAnimateAlignToBone, TRampAlignToBone, TRampFlat,
  // TRampAnimateFlat) x 3 blends.
  EXPECT_TRUE(result.techniques == 24);
  EXPECT_TRUE(result.softened == 18); // not the Flat and AnimateFlat tags
  EXPECT_TRUE(Count(text, "WorldPSSoft()") + Count(text, "WorldPSSoftPremod()") == 18U);
  // The 6 flat techniques and their ADD and PREMODALPHA twins skip faint texels (the ALPHABLEND twins do it in
  // WorldPSLRPremultiplied).
  EXPECT_TRUE(Count(text, "WorldPSFaint()") == 6U);
  EXPECT_TRUE(Count(text, "WorldPSFaintPremod()") == 4U);
  EXPECT_TRUE(Braces(text) == Braces(original));
  EXPECT_TRUE(Count(text, "_LR\n") + Count(text, "_LR\r\n") == 24U);
  // The 8 tags above in all six blends, and TLight in five.
  EXPECT_EQ(moho::AddParticleVertices(text), 53);
  EXPECT_EQ(Braces(text), Braces(original));
}
