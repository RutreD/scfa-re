// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Particles whose ramp is read in the vertex shader (src/moho/particles/ParticleRamp.h) next to the ones that read it
// for every pixel, on a software Direct3D 11 device (WARP): the pictures are the same, and the particles that have
// faded are no longer drawn. ParticleMergeShaderTests.cpp does the same with the merged draws.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <regex>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "ParticleMergeSource.h"
#include "ParticleTestGpu.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleRamp.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/render/EffectCoverPatch.h"

namespace
{
  using namespace particle_gpu;

  constexpr int kPicture = 1;
  constexpr int kRamp = 2;

  /**
   * Noise whose alpha is 0 in the right half: a particle past the middle of its life shows by its colour alone.
   */
  [[nodiscard]] Level FadedRamp()
  {
    std::mt19937 random(5U);
    Level level{kTextureSize, kTextureSize, {}};
    for (int texel = 0; texel < kTextureSize * kTextureSize; ++texel) {
      for (int channel = 0; channel < 4; ++channel) {
        const bool faded = channel == 3 && texel % kTextureSize >= kTextureSize / 2;
        level.rgba.push_back(faded ? std::uint8_t{0U} : static_cast<std::uint8_t>(random()));
      }
    }
    return level;
  }

  /**
   * The techniques of the shipped file and our twins that draw one kind of particle, by the names in the file.
   */
  [[nodiscard]] std::vector<std::string> TechniquesOf(
    const std::string& source,
    const std::string& tag
  )
  {
    std::vector<std::string> names;
    const std::regex technique("technique\\s+(" + tag + "_\\w+)\\s*\\{");
    for (std::sregex_iterator found(source.begin(), source.end(), technique), end; found != end; ++found) {
      names.push_back((*found)[1].str());
    }
    return names;
  }

  /**
   * One technique of `source` with and without the change; `mesh` is what its vertex shader is made for.
   */
  void CompareTechnique(
    Gpu& gpu,
    const std::string& source,
    const std::string& rampSource,
    const std::string& plain,
    const std::string& ramps,
    const std::string& technique,
    const Mesh mesh
  )
  {
    SCOPED_TRACE(technique);
    std::mt19937 random(3U);
    const std::vector<float> particles = Particles(random, 60);
    const Pass pass = PassOf(rampSource, technique);
    gpu.Clear();
    const std::vector<Colour> ground = gpu.Picture();
    gpu.Draw(plain, PassOf(source, technique), particles, {kPicture, kRamp}, mesh);
    const std::vector<Colour> before = gpu.Picture();
    const std::uint64_t shadedBefore = gpu.shaded;
    gpu.Clear();
    gpu.Draw(ramps, pass, particles, {kPicture, kRamp}, mesh);
    const std::vector<Colour> after = gpu.Picture();
    const std::uint64_t shadedAfter = gpu.shaded;

    ASSERT_EQ(before.size(), after.size());
    ASSERT_FALSE(before.empty());
    float largest = 0.0F;
    std::size_t drawn = 0U;
    for (std::size_t pixel = 0U; pixel < before.size(); ++pixel) {
      const auto away = [](const Colour& a, const Colour& b) {
        const float most =
          std::max({std::fabs(a.r - b.r), std::fabs(a.g - b.g), std::fabs(a.b - b.b), std::fabs(a.a - b.a)});
        return std::isfinite(most) ? most : 1.0e9F;
      };
      largest = std::max(largest, away(before[pixel], after[pixel]));
      drawn += away(before[pixel], ground[pixel]) > 0.02F ? 1U : 0U;
    }
    std::printf(
      "%s: %zu pixels drawn, %.7f apart at most, %llu then %llu shaded\n",
      technique.c_str(),
      drawn,
      static_cast<double>(largest),
      static_cast<unsigned long long>(shadedBefore),
      static_cast<unsigned long long>(shadedAfter)
    );
    EXPECT_GT(drawn, before.size() / 20U);
    EXPECT_LT(largest, kRampStep);
    // Which ones leave the faded particles out: ParticleRampTests.cpp has them by name.
    if (pass.vertexShader.ends_with("true)")) {
      EXPECT_LT(shadedAfter, shadedBefore * 9U / 10U);
    } else {
      EXPECT_EQ(shadedAfter, shadedBefore);
    }
  }

  /**
   * Every technique of the first of `tags` and of the lights, and the usual blends of the others.
   */
  void Compare(
    const std::string& original,
    const std::vector<std::string>& tags
  )
  {
    Gpu gpu;
    ASSERT_TRUE(gpu.Good()) << "no WARP device";
    SetCamera(gpu);
    gpu.SetTexture(kRamp, {FadedRamp()});
    std::string source = original;
    ASSERT_TRUE(moho::PatchParticleEffect(source).patched);
    ASSERT_GT(moho::AddParticleVertices(source), 0);
    ASSERT_TRUE(moho::effectcover::PatchParticleCover(source).patched);
    std::string rampSource = source;
    ASSERT_TRUE(moho::particleramp::AddParticleRamp(rampSource));
    const std::string plain = Functions(source);
    const std::string ramps = Functions(rampSource);

    std::vector<std::string> names = TechniquesOf(source, tags.front());
    const std::vector<std::string> lights = TechniquesOf(source, "TLight");
    names.insert(names.end(), lights.begin(), lights.end());
    for (std::size_t tag = 1U; tag < tags.size(); ++tag) {
      for (const char* const blend : {"_ALPHABLEND", "_ADD", "_PREMODALPHA", "_ADD_HDR", "_ADD_XV"}) {
        names.push_back(tags[tag] + blend);
      }
    }
    std::size_t faint = 0U;
    std::size_t vertices = 0U;
    std::size_t refracting = 0U;
    for (const std::string& name : names) {
      const Mesh mesh = name.contains("_XV") ? Mesh::Vertices : Mesh::Square;
      vertices += mesh == Mesh::Vertices ? 1U : 0U;
      faint += name.contains("_LR") ? 1U : 0U;
      refracting += name.contains("_REFRACT") ? 1U : 0U;
      CompareTechnique(gpu, source, rampSource, plain, ramps, name, mesh);
    }
    EXPECT_GE(vertices, tags.size());
    EXPECT_GE(faint, 2U);
    EXPECT_GE(refracting, 1U);
    EXPECT_FALSE(lights.empty());

    // With the shaders of the polygons (ParticleTrim.h), which are changed before these.
    std::vector<moho::particletrim::Technique> trimmed;
    ASSERT_TRUE(moho::particletrim::AddParticleTrim(source, 1U, trimmed));
    rampSource = source;
    ASSERT_TRUE(moho::particleramp::AddParticleRamp(rampSource));
    for (const char* const blend : {"_ALPHABLEND", "_ADD", "_PREMODALPHA"}) {
      CompareTechnique(
        gpu, source, rampSource, Functions(source), Functions(rampSource), tags.front() + blend, Mesh::Square
      );
    }
  }
} // namespace

TEST(
  ParticleRampShaders,
  TheSamePictureWithoutTheFadedOnes
)
{
  Compare(particle_merge::Source(), {"TRamp", "TRampAnimate", "TRampFlat", "TRampAlign", "TRampAnimateAlignToBone"});
}

TEST(
  ParticleRampShaders,
  TheSamePictureWithTheGamesShaders
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  Compare(original, {"TRamp", "TRampAnimate", "TRampFlat", "TRampAlign", "TRampAnimateAlign", "TRampAlignToBone"});
}
