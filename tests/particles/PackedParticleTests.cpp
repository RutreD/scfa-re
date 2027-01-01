// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A beat's particles sorted and packed away from the frame (moho/particles/PackedParticles.cpp, moho/sim/BeatAhead.cpp,
// the switch wld_BeatAhead): none is lost or changed, their order stays, and their textures die on the main thread.

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "moho/particles/PackedParticles.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/particles/SWorldParticle.h"
#include "moho/resource/CParticleTexture.h"
#include "moho/sim/BeatAhead.h"
#include "moho/sim/SimDriver.h"

namespace
{
  using namespace moho;

  [[nodiscard]] SWorldParticle Particle(
    const int id
  )
  {
    SWorldParticle particle;
    particle.mPos = {static_cast<float>(id), 3.0f, 4.0f};
    particle.mBeginSize = 1.0f;
    particle.mEndSize = 3.0f;
    particle.mLifetime = 10.0f;
    particle.mInterop = 0.25f;
    particle.mBlendMode = SWorldParticle::BlendMode::Mode3;
    return particle;
  }

  [[nodiscard]] CountedPtr_CParticleTexture Texture(
    const char* const path
  )
  {
    CountedPtr_CParticleTexture texture;
    texture.reset(new CParticleTexture(path));
    return texture;
  }

  /**
   * The ids of the packed particles from `first` on.
   */
  [[nodiscard]] std::vector<int> Ids(
    const PackedParticles& packed,
    const std::uint32_t first,
    const std::uint32_t count
  )
  {
    std::vector<int> ids;
    for (std::uint32_t index = first; index < first + count; ++index) {
      ids.push_back(static_cast<int>(packed.instances[index].posX));
    }
    return ids;
  }

  [[nodiscard]] std::vector<int> Ids(
    const PackedParticles& packed,
    const PackedParticles::Group& group
  )
  {
    return Ids(packed, group.first, group.count);
  }

  TEST(
    PackedParticles,
    AGroupHasThoseThatLookAlikeInTheirOrder
  )
  {
    const auto fire = Texture("/textures/particles/fire.dds");
    const auto fireAgain = Texture("/textures/particles/fire.dds"); // another emitter's, of the same file
    const auto smoke = Texture("/textures/particles/smoke.dds");
    std::vector<SWorldParticle> particles;
    for (int id = 0; id < 12; ++id) {
      SWorldParticle& particle = particles.emplace_back(Particle(id));
      particle.mTexture = id % 3 == 0 ? fire : id % 3 == 1 ? smoke : fireAgain;
    }
    const auto packed = PackParticles(particles);
    ASSERT_EQ(packed->groups.size(), 2U);
    EXPECT_EQ(Ids(*packed, packed->groups[0]), (std::vector<int>{0, 2, 3, 5, 6, 8, 9, 11}));
    EXPECT_EQ(Ids(*packed, packed->groups[1]), (std::vector<int>{1, 4, 7, 10}));
    EXPECT_EQ(packed->order, (std::vector<std::uint32_t>{0, 2, 3, 5, 6, 8, 9, 11, 1, 4, 7, 10}));
    EXPECT_EQ(packed->groupOf, (std::vector<std::uint32_t>{0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0}));
    EXPECT_EQ(packed->textures.size(), 3U);
  }

  TEST(
    PackedParticles,
    WhateverABucketGoesByMakesAGroup
  )
  {
    std::vector<SWorldParticle> particles(7, Particle(0));
    particles[1].mSortOrder = 1.0f;
    particles[2].mBlendMode = SWorldParticle::BlendMode::Mode2;
    particles[3].mZMode = static_cast<SWorldParticle::ZMode>(std::to_underlying(particles[0].mZMode) + 1);
    particles[4].mDragEnabled = !particles[0].mDragEnabled;
    particles[5].mTypeTag.assign_owned("TLight");
    particles[6].mRampTexture = Texture("/textures/particles/ramp.dds");
    EXPECT_EQ(PackParticles(particles)->groups.size(), 7U);
    // And nothing else does.
    std::vector<SWorldParticle> alike(3, Particle(0));
    alike[1].mValue1 = 5.0f;
    alike[2].mLifetime = 7.0f;
    EXPECT_EQ(PackParticles(alike)->groups.size(), 1U);
    EXPECT_TRUE(PackParticles({})->groups.empty());
  }

  TEST(
    PackedParticles,
    OfTwoGroupsInOneBucketComeInTheirCommonOrder
  )
  {
    std::vector<SWorldParticle> particles;
    for (int id = 0; id < 9; ++id) {
      SWorldParticle& particle = particles.emplace_back(Particle(id));
      particle.mTypeTag.assign_owned(id % 3 == 0 ? "a" : "b");
    }
    const auto packed = PackParticles(particles);
    ASSERT_EQ(packed->groups.size(), 2U);
    const PackedParticleRun a{packed, packed->groups[0].first, packed->groups[0].count};
    const PackedParticleRun b{packed, packed->groups[1].first, packed->groups[1].count};
    for (const PackedParticleRun& both : {MergePackedRuns(a, b), MergePackedRuns(b, a)}) {
      EXPECT_EQ(Ids(*both.packed, both.first, both.count), (std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8}));
    }
    const PackedParticleRun one = PackOneRun(particles);
    EXPECT_EQ(Ids(*one.packed, one.first, one.count), (std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8}));
  }

  /**
   * The threads that textures were freed on.
   */
  struct Freed
  {
    std::mutex mutex;
    std::vector<std::thread::id> threads;
  };

  class WatchedTexture final : public CParticleTexture
  {
  public:
    explicit WatchedTexture(
      Freed& freed
    )
      : CParticleTexture("")
      , mFreed(freed)
    {}

    ~WatchedTexture() override
    {
      const std::lock_guard lock(mFreed.mutex);
      mFreed.threads.push_back(std::this_thread::get_id());
    }

  private:
    Freed& mFreed;
  };

  [[nodiscard]] std::shared_ptr<SParticleBuffer> Batch(
    const int first,
    const int count,
    Freed& freed
  )
  {
    auto batch = std::make_shared<SParticleBuffer>();
    for (int id = first; id < first + count; ++id) {
      SWorldParticle particle = Particle(id);
      if (id % 100 == 0) {
        particle.mTexture.reset(new WatchedTexture(freed));
      }
      batch->mParticles.push_back(particle);
    }
    return batch;
  }

  TEST(
    BeatAhead,
    EachBeatGetsItsOwnParticlesAndTheMainThreadFreesTheirTextures
  )
  {
    constexpr int kBeats = 40;
    constexpr int kEach = 500;
    int taken = 0;
    Freed freed;
    beat_ahead::Clear();
    for (int beat = 0; beat < kBeats; ++beat) {
      auto synced = std::make_unique<SSyncData>();
      synced->mParticleBuffer = Batch(beat * kEach, kEach, freed);
      if (beat % 4 != 3) { // some come from elsewhere, and the thread knows nothing of them
        beat_ahead::Queued(*synced);
        std::this_thread::sleep_for(std::chrono::microseconds(beat % 3 * 100)); // some are done by then, some begun
      }
      if (beat % 5 == 4) {
        continue; // and some are never taken
      }
      auto packed = beat_ahead::Take(std::static_pointer_cast<const SParticleBuffer>(synced->mParticleBuffer));
      if (beat % 4 == 3) {
        EXPECT_EQ(packed, nullptr) << "the frame spreads what the thread never had";
      }
      if (packed != nullptr) {
        ++taken;
        ASSERT_EQ(packed->instances.size(), static_cast<std::size_t>(kEach));
        std::set<int> ids;
        for (const SParticleInstance& instance : packed->instances) {
          ids.insert(static_cast<int>(instance.posX));
        }
        EXPECT_EQ(ids.size(), static_cast<std::size_t>(kEach));
        EXPECT_EQ(*ids.begin(), beat * kEach);
      }
      beat_ahead::GiveBack(std::move(synced), std::move(packed));
    }
    // On a busy machine the thread may not have had a turn yet: a beat it does get.
    Freed late;
    for (int turn = 0; turn < 5000 && taken == 0; ++turn) {
      SSyncData synced;
      synced.mParticleBuffer = Batch(0, kEach, late);
      beat_ahead::Queued(synced);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      taken += beat_ahead::Take(std::static_pointer_cast<const SParticleBuffer>(synced.mParticleBuffer)) != nullptr;
    }
    beat_ahead::Clear();
    EXPECT_GT(taken, 0);
    const std::lock_guard lock(freed.mutex);
    EXPECT_EQ(
      freed.threads,
      std::vector<std::thread::id>(static_cast<std::size_t>(kBeats * kEach / 100), std::this_thread::get_id())
    );
  }
} // namespace
