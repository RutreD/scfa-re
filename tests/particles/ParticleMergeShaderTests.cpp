// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The shaders of the merged particle draws (src/moho/particles/ParticleMerge.h), next to the ones they are written
// from: the same buckets of particles are drawn one by one and merged on a software Direct3D 11 device (WARP) and the
// two pictures compared, and the merged techniques go through the way to Direct3D 12 as far as DXC.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "ParticleMergeSource.h"
#include "ParticleTestGpu.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleMerge.h"
#include "moho/particles/ParticleRamp.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/render/EffectCoverPatch.h"
#include "scfa/gal/backends/d3d11/EffectSourceD3D11.h"
#include "scfa/gal/effects/EffectRuntime.h"
#include "scfa/gal/effects/EffectText.h"

namespace
{
  using namespace particle_gpu;
  using namespace moho::particlemerge;

  struct TestBucket
  {
    std::string technique;
    bool drag = false;
    int texture0 = 0;
    int texture1 = 0;
    std::vector<float> particles;
  };

  /**
   * The effect with everything the engine adds to it, as `soft` and `ramp` say, and the merged techniques.
   */
  [[nodiscard]] std::string MergedSource(
    const std::string& original,
    const bool soft,
    const bool ramp,
    Techniques& techniques,
    const bool coarse = false
  )
  {
    std::string source = original;
    if (soft) {
      EXPECT_TRUE(moho::PatchParticleEffect(source).patched);
      EXPECT_TRUE(moho::effectcover::PatchParticleCover(source).patched);
    }
    if (coarse) {
      std::vector<moho::particletrim::Technique> trimmed;
      EXPECT_TRUE(moho::particletrim::AddParticleTrim(source, kMaxRuns, trimmed));
    }
    if (ramp) {
      EXPECT_TRUE(moho::particleramp::AddParticleRamp(source));
    }
    EXPECT_TRUE(AddMergedParticleTechniques(source, techniques, coarse));
    EXPECT_EQ(techniques.coarse, coarse);
    return source;
  }

  /**
   * Draws the buckets one by one and merged, and compares; `draws` is how many merged draws there were. With `ramp` the
   * merged ones have their ramps from the vertex shader (ParticleRamp.h), and the others don't.
   */
  void ComparePictures(
    Gpu& gpu,
    const std::string& original,
    const std::vector<TestBucket>& buckets,
    const bool soft,
    const bool ramp,
    std::size_t& draws
  )
  {
    Techniques techniques;
    const std::string plainSource = MergedSource(original, soft, false, techniques);
    const std::string plainFunctions = Functions(plainSource);
    const std::string source = ramp ? MergedSource(original, soft, true, techniques) : plainSource;
    const std::string functions = Functions(source);

    gpu.Clear();
    const std::vector<Colour> ground = gpu.Picture();
    for (const TestBucket& bucket : buckets) {
      const std::int32_t drag = bucket.drag ? 1 : 0;
      gpu.constants["DragEnabled"].resize(1U);
      std::memcpy(gpu.constants["DragEnabled"].data(), &drag, sizeof(drag));
      gpu.Draw(
        plainFunctions, PassOf(plainSource, bucket.technique), bucket.particles, {bucket.texture0, bucket.texture1}
      );
    }
    const std::vector<Colour> single = gpu.Picture();

    std::vector<Candidate> candidates;
    char addresses[kTextureCount]{};
    for (const TestBucket& bucket : buckets) {
      const Variant* const variant = techniques.Find(bucket.technique);
      ASSERT_NE(variant, nullptr) << bucket.technique;
      candidates.push_back(
        Candidate{
          variant->family,
          variant->flags | (bucket.drag ? kDrag : 0U),
          &addresses[bucket.texture0],
          &addresses[bucket.texture1],
          static_cast<std::uint32_t>(bucket.particles.size() / kInstanceFloats),
          true,
        }
      );
    }
    gpu.constants["DragEnabled"] = {std::nanf("")}; // the merged shaders don't read it
    gpu.Clear();
    draws = 0U;
    Group group;
    for (std::uint32_t first = 0U; first < candidates.size(); first = group.end) {
      MakeGroup(candidates, first, group);
      std::vector<float> particles;
      for (std::uint32_t index = group.first; index < group.end; ++index) {
        particles.insert(particles.end(), buckets[index].particles.begin(), buckets[index].particles.end());
      }
      std::vector<int> textures;
      for (std::uint32_t index = 0U; index < group.textures; ++index) {
        const TestBucket& from = buckets[group.sources[index].candidate];
        textures.push_back(group.sources[index].ramp ? from.texture1 : from.texture0);
      }
      gpu.constants["ScfaMergeRuns"].assign(group.table.begin(), group.table.end());
      gpu.Draw(
        functions, PassOf(source, techniques.families[static_cast<std::size_t>(group.family)]), particles, textures
      );
      ++draws;
    }
    const std::vector<Colour> merged = gpu.Picture();

    ASSERT_EQ(single.size(), merged.size());
    ASSERT_FALSE(single.empty());
    std::size_t drawn = 0U;
    std::size_t differing = 0U;
    float largest = 0.0F;
    for (std::size_t pixel = 0U; pixel < single.size(); ++pixel) {
      const auto away = [](const Colour& a, const Colour& b) {
        const float most =
          std::max({std::fabs(a.r - b.r), std::fabs(a.g - b.g), std::fabs(a.b - b.b), std::fabs(a.a - b.a)});
        return std::isfinite(most) ? most : 1.0e9F;
      };
      drawn += away(single[pixel], ground[pixel]) > 0.02F ? 1U : 0U;
      const float difference = away(single[pixel], merged[pixel]);
      differing += difference > 0.0F ? 1U : 0U;
      largest = std::max(largest, difference);
    }
    std::printf(
      "%zu buckets, %zu merged draws: %zu of %zu pixels drawn, %zu differ, by %g at most\n",
      buckets.size(),
      draws,
      drawn,
      single.size(),
      differing,
      static_cast<double>(largest)
    );
    EXPECT_GT(drawn, single.size() / 10U);
    EXPECT_LT(largest, ramp ? kRampStep : 1.0F / 1024.0F);
  }

  /**
   * Buckets of every technique in `names`, those of one blend next to each other, as the engine sorts them.
   */
  [[nodiscard]] std::vector<TestBucket> Scene(
    const std::vector<std::string>& names,
    const int particles
  )
  {
    std::mt19937 random(11U);
    std::vector<TestBucket> buckets;
    for (const std::string& name : names) {
      for (const bool drag : {false, true}) {
        buckets.push_back(
          TestBucket{
            name,
            drag,
            static_cast<int>(random() % kTextureCount),
            static_cast<int>(random() % kTextureCount),
            Particles(random, 1 + static_cast<int>(random() % static_cast<unsigned>(particles))),
          }
        );
      }
    }
    return buckets;
  }

  [[nodiscard]] std::vector<std::string> Names(
    const std::vector<std::string>& tags,
    const std::vector<std::string>& endings
  )
  {
    std::vector<std::string> names;
    for (const std::string& ending : endings) {
      for (const std::string& tag : tags) {
        names.push_back(tag + ending);
      }
    }
    return names;
  }

  const std::vector<std::string> kOwnTags{
    "TRamp",
    "TRampAnimate",
    "TRampFlat",
    "TRampAlign",
    "TRampAnimateAlignToBone",
  };
  const std::vector<std::string> kStockTags{
    "TRamp",
    "TRampAnimate",
    "TRampAlign",
    "TRampAnimateAlign",
    "TRampAnimateAlignToBone",
    "TRampAlignToBone",
    "TRampFlat",
    "TRampAnimateFlat",
  };

  void CompareAll(
    const std::string& original,
    const std::vector<std::string>& tags
  )
  {
    Gpu gpu;
    ASSERT_TRUE(gpu.Good()) << "no WARP device";
    SetCamera(gpu);
    std::size_t draws = 0U;
    const std::vector<std::string> plain{
      "_ALPHABLEND",
      "_MODULATEINVERSE",
      "_MODULATE2XINVERSE",
      "_ADD",
      "_PREMODALPHA",
    };
    for (const bool ramp : {false, true}) {
      SCOPED_TRACE(ramp ? "ramps from the vertex shader" : "ramps from the pixel shader");
      {
        SCOPED_TRACE("the file's own shaders");
        ComparePictures(gpu, original, Scene(Names(tags, plain), 6), false, ramp, draws);
        EXPECT_LT(draws, 2U * tags.size() * plain.size() / 2U);
      }
      {
        SCOPED_TRACE("soft particles");
        ComparePictures(gpu, original, Scene(Names(tags, plain), 6), true, ramp, draws);
      }
      {
        SCOPED_TRACE("over a bright frame");
        ComparePictures(
          gpu,
          original,
          Scene(Names(tags, {"_ALPHABLEND", "_MODULATE2XINVERSE_HDR", "_ADD_HDR", "_PREMODALPHA"}), 6),
          true,
          ramp,
          draws
        );
      }
      for (const std::string& name : Names(tags, plain)) {
        SCOPED_TRACE(name + " alone");
        ComparePictures(gpu, original, Scene({name, name, name}, 24), true, ramp, draws);
      }
    }
  }

  /**
   * The merged techniques of `original` on their way to Direct3D 12, up to compiled shaders.
   */
  void CompileMerged(
    const std::string& original,
    const bool soft,
    const bool ramp,
    const bool coarse = false
  )
  {
    Techniques techniques;
    // Every state is its own on Direct3D 12 as well; here they only have to parse.
    const std::string source = "#define AlphaState(name)\n#define DepthState(name)\n#define RasterizerState(name)\n" +
      MergedSource(original, soft, ramp, techniques, coarse);
    ComPtr<ID3DBlob> preprocessed;
    ComPtr<ID3DBlob> errors;
    ASSERT_TRUE(
      SUCCEEDED(D3DPreprocess(source.data(), source.size(), "particle.fx", nullptr, nullptr, &preprocessed, &errors))
    ) << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
    const std::string_view text(
      static_cast<const char*>(preprocessed->GetBufferPointer()), preprocessed->GetBufferSize() - 1U
    );
    auto translated = scfa::gal::d3d11::TranslateEffectSource(text, true, {});
    using scfa::gal::effects::EffectProgram;
    const auto program = std::make_shared<EffectProgram>(
      "particle.fx", std::move(translated.source), scfa::gal::effects::ShaderTarget::Dxil, source
    );
    EXPECT_EQ(program->Modern().textureList, kMaxTextures);
    const auto& described = program->Description().techniques;
    std::size_t compiled = 0U;
    for (std::uint32_t index = 0U; index < described.size(); ++index) {
      const bool merged = std::find(techniques.families.begin(), techniques.families.end(), described[index].name) !=
        techniques.families.end();
      if (!merged && !described[index].name.starts_with("TRamp_")) {
        continue;
      }
      const auto& entries = program->Entries(index, 0U);
      std::uint64_t slots = 0U;
      for (const std::int32_t entry : {entries.vertex, entries.pixel}) {
        ASSERT_GE(entry, 0) << described[index].name;
        const auto& shader = program->Shader(static_cast<std::uint32_t>(entry));
        EXPECT_TRUE(shader.succeeded) << described[index].name;
        slots |= shader.textureSlots;
      }
      EXPECT_EQ((slots >> scfa::gal::effects::kTextureListSlot) != 0U, merged) << described[index].name;
      compiled += merged ? 1U : 0U;
    }
    EXPECT_EQ(compiled, techniques.families.size());
  }
} // namespace

TEST(
  ParticleMergeShaders,
  TheSamePictureAsBucketByBucket
)
{
  CompareAll(particle_merge::Source(), kOwnTags);
}

TEST(
  ParticleMergeShaders,
  TheSamePictureWithTheGamesShaders
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  CompareAll(original, kStockTags);
}

TEST(
  ParticleMergeShaders,
  CompileForDirect3D12
)
{
  for (const bool ramp : {false, true}) {
    CompileMerged(particle_merge::Source(), false, ramp);
    CompileMerged(particle_merge::Source(), true, ramp);
    CompileMerged(particle_merge::Source(), true, ramp, true); // with their shading rates (ren_ParticleCoarse)
  }
}

TEST(
  ParticleMergeShaders,
  TheGamesShadersCompileForDirect3D12
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  for (const bool ramp : {false, true}) {
    CompileMerged(original, false, ramp);
    CompileMerged(original, true, ramp);
    CompileMerged(original, true, ramp, true);
  }
}
