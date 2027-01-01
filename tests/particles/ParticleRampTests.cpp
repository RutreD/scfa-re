// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of the ramps read in the vertex shaders (src/moho/particles/ParticleRamp.h), without a graphics card:
// which techniques leave out the particles that have faded, and which files are left alone.

#include <cstddef>
#include <string>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "ParticleMergeSource.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleMerge.h"
#include "moho/particles/ParticleRamp.h"
#include "moho/render/EffectCoverPatch.h"

namespace
{
  using moho::particleramp::AddParticleRamp;

  [[nodiscard]] std::size_t Count(
    const std::string& text,
    const std::string& what
  )
  {
    std::size_t count = 0U;
    for (std::size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) {
      ++count;
    }
    return count;
  }

  /**
   * The last argument of the technique's vertex shader.
   */
  [[nodiscard]] bool Fades(
    const std::string& source,
    const std::string& technique
  )
  {
    const std::size_t at = source.find("technique " + technique + "\n");
    const std::size_t call = at != std::string::npos ? source.find("compile vs_1_1", at) : at;
    const std::size_t end = call != std::string::npos ? source.find(");", call) : call;
    EXPECT_NE(end, std::string::npos) << technique;
    const std::string arguments = end != std::string::npos ? source.substr(call, end - call) : std::string();
    EXPECT_EQ(Count(arguments, ","), 2U) << technique << ": " << arguments;
    return arguments.ends_with("true");
  }
} // namespace

// Only where the source's alpha rules does alpha 0 mean that nothing shows: an exclusion and a premultiplied colour
// still show theirs.
TEST(
  ParticleRamp,
  LeavesOutTheFadedOnesWhereTheAlphaRules
)
{
  std::string source = particle_merge::Source();
  ASSERT_TRUE(moho::PatchParticleEffect(source).patched);
  ASSERT_GT(moho::AddParticleVertices(source), 0);
  ASSERT_TRUE(moho::effectcover::PatchParticleCover(source).patched);
  ASSERT_TRUE(AddParticleRamp(source));
  for (const std::string tag : {"TRamp", "TRampAnimate", "TRampFlat", "TRampAlign", "TRampAnimateAlignToBone"}) {
    for (const std::string end : {"_ALPHABLEND", "_ALPHABLEND_LR", "_ALPHABLEND_XV", "_ADD", "_ADD_LR", "_ADD_HDR"}) {
      EXPECT_TRUE(Fades(source, tag + end)) << tag << end;
    }
    for (const std::string end : {
           "_MODULATEINVERSE",
           "_MODULATEINVERSE_XV",
           "_MODULATE2XINVERSE",
           "_MODULATE2XINVERSE_HDR",
           "_PREMODALPHA",
           "_PREMODALPHA_LR",
         }) {
      EXPECT_FALSE(Fades(source, tag + end)) << tag << end;
    }
  }
  EXPECT_TRUE(Fades(source, "TLight_ADD"));
  EXPECT_FALSE(Fades(source, "TRamp_REFRACT")); // its alpha doesn't come from the ramp
  EXPECT_FALSE(source.contains("tex2D(ParticleSampler1"));
  EXPECT_EQ(Count(source, "Out.mScfaRamp = ScfaRampAt"), 2U);
}

/**
 * The file's own shaders alone, and the merged techniques written from them.
 */
TEST(
  ParticleRamp,
  TheMergedTechniquesCarryIt
)
{
  using namespace moho::particlemerge;
  std::string source = particle_merge::Source();
  ASSERT_TRUE(AddParticleRamp(source));
  Techniques techniques;
  ASSERT_TRUE(AddMergedParticleTechniques(source, techniques));
  const Variant* const add = techniques.Find("TRampFlat_ADD");
  const Variant* const premultiplied = techniques.Find("TRampFlat_PREMODALPHA");
  ASSERT_NE(add, nullptr);
  ASSERT_NE(premultiplied, nullptr);
  EXPECT_EQ(add->flags, kSecond | kFades);
  EXPECT_EQ(premultiplied->flags, kSecond);
  EXPECT_FALSE(source.contains("@FADES@"));
}

/**
 * A file that isn't FAF's keeps its text to the letter.
 */
TEST(
  ParticleRamp,
  LeavesOtherFilesAlone
)
{
  const std::string original = particle_merge::Source();
  const auto with = [&original](const std::string& from, const std::string& to) {
    std::string text = original;
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    return at != std::string::npos ? text.replace(at, from.size(), to) : text;
  };
  std::string twice = original;
  ASSERT_TRUE(AddParticleRamp(twice));
  std::string lookups = original; // the ramp read at a place of the shader's own
  for (std::size_t at = 0U; (at = lookups.find("ParticleSampler1,inData.mTex1)", at)) != std::string::npos;) {
    lookups.insert(at + 29U, "*2");
  }
  for (const std::string& other : {
         std::string(),
         twice,
         lookups,
         with("WORLD_OUTPUT WorldVSAlign(", "WORLD_OUTPUT OtherVSAlign("),
         with("struct WORLD_OUTPUT", "struct OTHER_OUTPUT"),
         with(
           "struct PS_OUTPUT",
           "WORLD_OUTPUT Mine(float2 c) { WORLD_OUTPUT o = WorldVS(c); return o; }\nstruct PS_OUTPUT"
         ),
         with("\treturn Out;", "\treturn (Out);"),
         with("struct WORLD_OUTPUT {", "struct WORLD_OUTPUT {\n   float4 mMine : TEXCOORD8;"), // the place is taken
         with("LightPS(WORLD_OUTPUT inData)", "LightPS(MY_OUTPUT inData)"), // not what the vertex shaders hand on
       }) {
    std::string text = other;
    EXPECT_FALSE(AddParticleRamp(text)) << other.substr(0U, 200U);
    EXPECT_EQ(text, other);
  }

  // A pixel shader of a mod's own: what its alpha means is not known, so no particle is left out.
  std::string shader = with("o.color = tex2D(ParticleSampler0", "o.color = 1 - tex2D(ParticleSampler0");
  ASSERT_TRUE(AddParticleRamp(shader));
  EXPECT_FALSE(Fades(shader, "TRamp_ADD"));
  EXPECT_TRUE(Fades(shader, "TLight_ADD"));
}

TEST(
  ParticleRamp,
  StockParticleFx
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  std::string text = original;
  ASSERT_TRUE(AddParticleRamp(text));
  EXPECT_EQ(Count(text, "inData.mScfaRamp"), 3U); // WorldPS, WorldRefractPS and LightPS
  // The 8 tags of the particles in ALPHABLEND and ADD, and TLight in the same two.
  EXPECT_EQ(Count(text, ", true);"), 18U);
}
