// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of the merged particle draws (src/moho/particles/ParticleMerge.h), without a graphics card: which buckets
// share a draw and in what order, and the techniques written for them.

#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "ParticleMergeSource.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleMerge.h"
#include "moho/render/EffectCoverPatch.h"

namespace
{
  using namespace moho::particlemerge;

  /**
   * Stand-ins for textures: only their addresses count.
   */
  char gTextures[256];

  [[nodiscard]] Candidate Bucket(
    const int family,
    const std::uint32_t count,
    const int texture0,
    const int texture1,
    const std::uint32_t flags = 0U
  )
  {
    return Candidate{family, flags, &gTextures[texture0], &gTextures[texture1], count, true};
  }

  [[nodiscard]] std::vector<Group> AllGroups(
    const std::vector<Candidate>& candidates
  )
  {
    std::vector<Group> groups;
    for (std::uint32_t first = 0U; first < candidates.size(); first = groups.back().end) {
      MakeGroup(candidates, first, groups.emplace_back());
      EXPECT_GT(groups.back().end, first);
      if (groups.back().end <= first) {
        break;
      }
    }
    return groups;
  }

  [[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>> Ranges(
    const std::vector<Group>& groups
  )
  {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;
    for (const Group& group : groups) {
      ranges.emplace_back(group.first, group.end);
    }
    return ranges;
  }

  using RangeList = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

  /**
   * What the vertex shader finds for one instance: the run, as its search goes.
   */
  [[nodiscard]] std::uint32_t RunOf(
    const Group& group,
    const std::uint32_t instance
  )
  {
    std::uint32_t run = 0U;
    for (std::uint32_t jump = 32U; jump > 0U; jump >>= 1U) {
      if (group.table[2U * (run + jump)] <= static_cast<float>(instance)) {
        run += jump;
      }
    }
    return run;
  }

  /**
   * Every particle of the group is drawn with its own bucket's textures and flags, in the buckets' order.
   */
  void ExpectLookups(
    const std::vector<Candidate>& candidates,
    const Group& group
  )
  {
    std::uint32_t instance = 0U;
    for (std::uint32_t index = group.first; index < group.end; ++index) {
      const Candidate& candidate = candidates[index];
      for (const std::uint32_t at : {0U, candidate.count - 1U}) {
        if (candidate.count == 0U) {
          break;
        }
        const auto packed = static_cast<std::uint32_t>(group.table[2U * RunOf(group, instance + at) + 1U]);
        const auto texture = [&](const std::uint32_t place) {
          EXPECT_LT(place, group.textures);
          const TextureSource& source = group.sources[place];
          return source.ramp ? candidates[source.candidate].texture1 : candidates[source.candidate].texture0;
        };
        EXPECT_EQ(texture(packed & 63U), candidate.texture0) << "bucket " << index;
        EXPECT_EQ(texture((packed >> 6U) & 63U), candidate.texture1) << "bucket " << index;
        EXPECT_EQ(packed >> 12U, candidate.flags) << "bucket " << index;
      }
      instance += candidate.count;
    }
    EXPECT_EQ(instance, group.count);
  }
} // namespace

TEST(
  ParticleMergeGroups,
  NeighboursOfOneFamilyShareADraw
)
{
  const std::vector<Candidate> candidates{
    Bucket(0, 10, 0, 1, kDrag),
    Bucket(0, 1, 2, 1, kAnimated | kDrag),
    Bucket(0, 300, 0, 3, kAlign | (2U << kPixelShaderShift)),
    Bucket(1, 7, 0, 1),
    Bucket(0, 5, 0, 1),
  };
  const std::vector<Group> groups = AllGroups(candidates);
  EXPECT_EQ(Ranges(groups), (RangeList{{0, 3}, {3, 4}, {4, 5}})) << "a later bucket never moves ahead of another";
  EXPECT_EQ(groups[0].runs, 3U);
  EXPECT_EQ(groups[0].textures, 4U);
  EXPECT_EQ(groups[0].count, 311U);
  for (const Group& group : groups) {
    ExpectLookups(candidates, group);
  }
}

TEST(
  ParticleMergeGroups,
  UnknownTechniquesDrawAloneAndBreakTheRun
)
{
  const std::vector<Candidate> candidates{
    Bucket(-1, 4, 0, 1),
    Bucket(-1, 4, 0, 1),
    Bucket(2, 4, 0, 1),
    Bucket(-1, 4, 0, 1),
    Bucket(2, 4, 0, 1),
  };
  const std::vector<Group> groups = AllGroups(candidates);
  EXPECT_EQ(Ranges(groups), (RangeList{{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}}));
}

TEST(
  ParticleMergeGroups,
  ABucketBehindSomethingElseBeginsItsOwnDraw
)
{
  std::vector<Candidate> candidates(4, Bucket(0, 4, 0, 1));
  candidates[2].joins = false;
  EXPECT_EQ(Ranges(AllGroups(candidates)), (RangeList{{0, 2}, {2, 4}}));
  candidates[0].joins = false; // the first of all has nothing to join
  EXPECT_EQ(Ranges(AllGroups(candidates)), (RangeList{{0, 2}, {2, 4}}));
}

TEST(
  ParticleMergeGroups,
  EmptyBucketsTakeNoRunAndNoTexture
)
{
  const std::vector<Candidate> candidates{
    Bucket(0, 0, 9, 8),
    Bucket(0, 4, 0, 1),
    Bucket(0, 0, 7, 6),
    Bucket(0, 4, 2, 1),
    Bucket(0, 0, 5, 4),
  };
  const std::vector<Group> groups = AllGroups(candidates);
  ASSERT_EQ(Ranges(groups), (RangeList{{0, 5}}));
  EXPECT_EQ(groups[0].runs, 2U);
  EXPECT_EQ(groups[0].textures, 3U);
  EXPECT_EQ(groups[0].sources[0].candidate, 1U) << "the first texture is the first drawn bucket's";
  ExpectLookups(candidates, groups[0]);
}

TEST(
  ParticleMergeGroups,
  FullTextureListsAndRunTablesSplitTheDraw
)
{
  // Two new textures a bucket: 24 buckets fill the list.
  std::vector<Candidate> candidates;
  for (int index = 0; index < 60; ++index) {
    candidates.push_back(Bucket(0, 3, 2 * index, 2 * index + 1));
  }
  std::vector<Group> groups = AllGroups(candidates);
  EXPECT_EQ(Ranges(groups), (RangeList{{0, 24}, {24, 48}, {48, 60}}));
  for (const Group& group : groups) {
    EXPECT_LE(group.textures, kMaxTextures);
    ExpectLookups(candidates, group);
  }
  // 47 textures and a bucket that needs two more: it goes with the next draw, and leaves none of its own behind.
  candidates.clear();
  for (int index = 1; index < 47; ++index) {
    candidates.push_back(Bucket(0, 3, 0, index));
  }
  candidates.push_back(Bucket(0, 3, 100, 101));
  candidates.push_back(Bucket(0, 3, 0, 1));
  groups = AllGroups(candidates);
  EXPECT_EQ(Ranges(groups), (RangeList{{0, 46}, {46, 48}}));
  EXPECT_EQ(groups[0].textures, 47U);
  ExpectLookups(candidates, groups[1]);
  // The same two textures over and over: the runs are what is full.
  candidates.assign(150, Bucket(0, 3, 0, 0));
  groups = AllGroups(candidates);
  EXPECT_EQ(Ranges(groups), (RangeList{{0, 64}, {64, 128}, {128, 150}}));
  EXPECT_EQ(groups[0].textures, 1U);
  for (const Group& group : groups) {
    ExpectLookups(candidates, group);
  }
}

TEST(
  ParticleMergePatch,
  TechniquesOfOnePassStateShareOne
)
{
  std::string source = particle_merge::Source();
  const std::string original = source;
  Techniques techniques;
  ASSERT_TRUE(AddMergedParticleTechniques(source, techniques));
  EXPECT_TRUE(source.starts_with(original)) << "what was there stays as it is";
  EXPECT_EQ(techniques.families.size(), 5U); // one a blend
  EXPECT_EQ(techniques.variants.size(), 25U);
  for (const char* const alone : {"TRamp_REFRACT", "TLight_ADD", "TTwice_ADD", "TRamp", "TNone_ADD"}) {
    EXPECT_EQ(techniques.Find(alone), nullptr) << alone;
  }
  const Variant* const plain = techniques.Find("TRamp_ADD");
  const Variant* const bone = techniques.Find("TRampAnimateAlignToBone_ADD");
  const Variant* const flat = techniques.Find("TRampFlat_ALPHABLEND");
  ASSERT_TRUE(plain != nullptr && bone != nullptr && flat != nullptr);
  EXPECT_EQ(plain->flags, 0U);
  EXPECT_EQ(bone->flags, kAnimated | kSecond | kAlign);
  EXPECT_EQ(flat->flags, kSecond);
  EXPECT_EQ(plain->family, bone->family);
  EXPECT_NE(plain->family, flat->family);
  // Again on its own output: nothing to do.
  const std::string once = source;
  EXPECT_FALSE(AddMergedParticleTechniques(source, techniques));
  EXPECT_EQ(source, once);
  EXPECT_TRUE(techniques.variants.empty());
}

TEST(
  ParticleMergePatch,
  SoftAndCoveringShadersComeAlong
)
{
  std::string source = particle_merge::Source();
  ASSERT_TRUE(moho::PatchParticleEffect(source).patched);
  ASSERT_GT(moho::AddParticleVertices(source), 0);
  ASSERT_TRUE(moho::effectcover::PatchParticleCover(source).patched);
  Techniques techniques;
  ASSERT_TRUE(AddMergedParticleTechniques(source, techniques));
  EXPECT_EQ(techniques.variants.size(), 35U) << "and the twins that cover their ground, of two blends";
  EXPECT_EQ(techniques.families.size(), 5U) << "which blend as the premultiplied ones do";
  for (const char* const alone : {"TRamp_ADD_LR", "TRamp_ADD_XV", "TRamp_ADD_XV_HDR", "TRamp_ADD_LR_HDR"}) {
    EXPECT_EQ(techniques.Find(alone), nullptr) << alone;
  }
  // The flat ones skip the soft edge, so their family has two pixel shaders.
  const Variant* const soft = techniques.Find("TRamp_ADD_HDR");
  const Variant* const flat = techniques.Find("TRampFlat_ADD_HDR");
  ASSERT_TRUE(soft != nullptr && flat != nullptr);
  EXPECT_EQ(soft->family, flat->family);
  EXPECT_NE(soft->flags >> kPixelShaderShift, flat->flags >> kPixelShaderShift);
  const Variant* const premultiplied = techniques.Find("TRamp_PREMODALPHA");
  ASSERT_NE(premultiplied, nullptr);
  EXPECT_EQ(premultiplied->family, soft->family);
  EXPECT_TRUE(source.contains("PS_OUTPUT ScfaMerge_ScfaAdd_WorldPSFaint("));
  EXPECT_FALSE(source.contains("PS_OUTPUT ScfaMerge_WorldRefractPS("));
}

TEST(
  ParticleMergePatch,
  WhatIsNotKnownKeepsItsOwnDraws
)
{
  const auto patched = [](const std::string& from, const std::string& to) {
    std::string source = particle_merge::Source();
    const std::size_t at = source.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    source.replace(at, from.size(), to);
    const std::string before = source;
    Techniques techniques;
    const bool done = AddMergedParticleTechniques(source, techniques);
    EXPECT_EQ(done, !techniques.variants.empty());
    EXPECT_TRUE(done || source == before);
    return techniques;
  };
  // Another input of the vertex shader, or the drag flag read elsewhere: nothing at all.
  EXPECT_TRUE(patched("float3 dragCoeff : TEXCOORD5", "float4 dragCoeff : TEXCOORD5").variants.empty());
  EXPECT_TRUE(patched("return velocity * t", "return DragEnabled * velocity * t").variants.empty());
  EXPECT_TRUE(patched("float2 mTex2 : TEXCOORD2;", "float2 mTex2 : TEXCOORD6;").variants.empty());
  // A pixel shader that reads a texture at another place.
  EXPECT_TRUE(patched("inData.mTex0) * tex2D", "inData.mTex0 * 2) * tex2D").variants.empty());
  // One technique with its own state is a family of its own; one with an argument that isn't known has none.
  const Techniques own = patched("DepthState( Depth_Enable_Less_Write_None )", "DepthState( Depth_Always )");
  EXPECT_EQ(own.families.size(), 6U);
  EXPECT_EQ(patched("WorldVS(false,false)", "WorldVS(Flag,false)").variants.size(), 24U);
}

/**
 * Buckets share draws while the processor holds the frames back, and keep their own while the card does.
 */
TEST(
  ParticleMerge,
  PaysOnlyWhileNothingWaitsForTheCard
)
{
  Payoff payoff;
  EXPECT_TRUE(payoff.Merges()) << "nothing measured yet";
  const auto run = [&payoff](const int frames, const float frameMs, const float cardWaitMs) {
    int changes = 0;
    for (int frame = 0; frame < frames; ++frame) {
      const bool before = payoff.Merges();
      payoff.Frame(frameMs, cardWaitMs);
      changes += payoff.Merges() != before ? 1 : 0;
    }
    return changes;
  };
  EXPECT_EQ(run(500, 8.0f, -1.0f), 0) << "a device that does not measure the wait";
  EXPECT_EQ(run(1, 40.0f, 30.0f), 0) << "one slow frame";
  EXPECT_EQ(run(1, 900.0f, 850.0f), 0) << "one long stop";
  EXPECT_EQ(run(500, 16.0f, 12.0f), 1) << "the card is the limit";
  EXPECT_FALSE(payoff.Merges());
  EXPECT_EQ(run(500, 16.0f, 1.3f), 0) << "what is left of the wait at the limit once nothing is merged";
  EXPECT_FALSE(payoff.Merges());
  EXPECT_EQ(run(500, 5.0f, 0.1f), 1);
  EXPECT_TRUE(payoff.Merges());
  EXPECT_EQ(run(500, 5.0f, 1.2f), 0) << "the wait that merging itself brings";
  EXPECT_TRUE(payoff.Merges());
}

/**
 * A card that merging costs so much that the wait crosses both limits: ten minutes with few changes, and none missed
 * once the fight is another.
 */
TEST(
  ParticleMerge,
  TheChoiceDoesNotSwing
)
{
  Payoff payoff;
  int changes = 0;
  int last = 0;
  constexpr int kFrames = 30 * 60 * 10;
  for (int frame = 0; frame < kFrames; ++frame) {
    const bool before = payoff.Merges();
    payoff.Frame(33.0f, before ? 4.0f : 0.0f);
    if (payoff.Merges() != before) {
      ++changes;
      last = frame;
    }
  }
  EXPECT_LE(changes, 16);
  EXPECT_GT(last, kFrames / 2);
  for (int frame = 0; frame < 30 * 70; ++frame) {
    payoff.Frame(33.0f, 10.0f);
  }
  EXPECT_FALSE(payoff.Merges());
}

TEST(
  ParticleMergePatch,
  StockParticleFx
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  std::string source = original;
  Techniques techniques;
  ASSERT_TRUE(AddMergedParticleTechniques(source, techniques));
  EXPECT_EQ(techniques.variants.size(), 40U) << "8 tags in the five blends but REFRACT";
  source = original;
  ASSERT_TRUE(moho::PatchParticleEffect(source).patched);
  ASSERT_TRUE(moho::effectcover::PatchParticleCover(source).patched);
  ASSERT_TRUE(AddMergedParticleTechniques(source, techniques));
  EXPECT_EQ(techniques.variants.size(), 56U);
  std::set<std::string> named;
  for (const Variant& variant : techniques.variants) {
    EXPECT_TRUE(named.insert(variant.name).second) << variant.name;
    EXPECT_TRUE(variant.name.starts_with("TRamp")) << variant.name;
    EXPECT_LT(static_cast<std::size_t>(variant.family), techniques.families.size());
    EXPECT_LT(variant.flags, kMaxPixelShaders << kPixelShaderShift);
  }
  RecordProperty("families", static_cast<int>(techniques.families.size()));
}
