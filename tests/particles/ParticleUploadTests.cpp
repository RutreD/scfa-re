// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// How new particles get into the pooled buffers and from there to the card (ParticleRenderBuckets.cpp,
// SParticleBuffer.cpp, CWorldParticles.cpp): no particle is lost, doubled, changed or kept alive, and the gathered
// draws of ren_ParticleBatch send what the draws buffer by buffer send. The engine's own functions run, on a device in
// main memory (tests/gal/RecordingDevice.h).

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <numeric>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../gal/RecordingDevice.h"
#include "ParticleTrimTexture.h"
#include "moho/particles/CWorldParticles.h"
#include "moho/particles/BeamRenderHelpers.h"
#include "moho/particles/PackedParticles.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleMerge.h"
#include "scfa/gal/PipelineDefer.h"
#include "moho/particles/ParticleRenderBuckets.h"
#include "moho/particles/ParticleRenderWorkItem.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/particles/SWorldParticle.h"
#include "moho/particles/SWorldTrail.h"
#include "moho/render/SParticleBuffer.h"
#include "moho/render/ScreenCover.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/render/d3d/ShaderVar.h"
#include "scfa/gal/backends/common/DynamicResolution.h"
#include "scfa/gal/DepthStencilTarget.hpp"
#include "scfa/gal/DepthStencilTargetContext.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/GpuDriven.h"

namespace moho
{
  extern int ren_ParticleLinearUpload;
  extern int ren_ParticleBatch;
  extern bool ren_ParticleCoarse;
  extern float ren_ParticleCoarseSteps;
  extern int ren_ParticleMerge;
  extern int ren_ParticleTrim;
  extern int ren_ParticleVertices;
  extern bool ren_LargeParticlePools;
  extern bool ren_TrailBatch;
  extern float efx_ParticleWaterSurface;

  void ForgetGatheredParticles(const SParticleRenderBucket& bucket);
} // namespace moho

namespace
{
  using namespace moho;
  using scfa::gal::MohoD3DLockFlags;
  using scfa::gal::recording::IndexedDraw;
  using scfa::gal::recording::RecordingDevice;

  constexpr int kBufferSize = 200; // what CWorldParticles gives its buffers; TheWorldsOwnBuffers... checks it
  constexpr std::size_t kInstance = sizeof(ParticleBuffer::Instanced);
  constexpr std::uint32_t kInstanceFormat = 19U; // the vertex format of ParticleBuffer
  constexpr std::uint32_t kTrailFormat = 12U;    // and of a trail
  constexpr std::uint32_t kTrailVertex = 13U * sizeof(float);
  constexpr float kLife = 100.0f;
  const std::string kLongTag = "a-type-tag-too-long-for-the-string-itself-"; // so that a lost one leaks

  using InstanceBytes = std::vector<std::uint8_t>;

  /**
   * A particle whose every value differs from the others', so that two swapped ones show.
   */
  [[nodiscard]] SWorldParticle Particle(
    const int id,
    const float life = kLife
  )
  {
    SWorldParticle particle;
    particle.mPos = {static_cast<float>(id), 3.0f, 4.0f};
    particle.mDir = {5.0f, 6.0f, 7.0f};
    particle.mAccel = {8.0f, 9.0f, 10.0f};
    particle.mBeginSize = 1.0f;
    particle.mEndSize = 2.0f;
    particle.mAngle = 11.0f;
    particle.mRotationCurve = 12.0f;
    particle.mLifetime = life;
    particle.mFramerate = 13.0f;
    particle.mValue1 = 14.0f;
    particle.mTextureSelection = 15.0f;
    particle.mRampSelection = 16.0f;
    particle.mValue3 = 17.0f;
    particle.mResistance = 2.0f;
    return particle;
  }

  /**
   * What the vertex shader reads for `Particle(id)`, in the order of its vertex format, put in at `frame`.
   */
  [[nodiscard]] InstanceBytes Expected(
    const int id,
    const float frame
  )
  {
    const std::array<float, 23> values{
      static_cast<float>(id),
      3.0f, // position
      4.0f,
      11.0f, // angle
      1.0f,  // size at its birth
      0.01f, // and what is added per frame
      5.0f,  // velocity
      6.0f,
      7.0f,
      12.0f, // rotation curve
      8.0f,  // acceleration
      9.0f,
      10.0f,
      frame, // birth
      kLife,
      13.0f, // frame rate
      14.0f,
      15.0f, // texture and ramp
      16.0f,
      17.0f,
      2.0f, // resistance, 1 / it, 1 / its square
      0.5f,
      0.25f
    };
    static_assert(sizeof(values) == kInstance);
    InstanceBytes bytes(kInstance);
    std::memcpy(bytes.data(), values.data(), kInstance);
    return bytes;
  }

  [[nodiscard]] int IdOf(
    const std::uint8_t* const instance
  )
  {
    float id = 0.0f;
    std::memcpy(&id, instance, sizeof(id));
    return static_cast<int>(id);
  }

  [[nodiscard]] std::vector<int> Sequence(
    const int first,
    const int count
  )
  {
    std::vector<int> ids(static_cast<std::size_t>(count));
    std::iota(ids.begin(), ids.end(), first);
    return ids;
  }

  /**
   * A pool of `buffers` buffers and buckets that take from it.
   */
  class Pool
  {
  public:
    explicit Pool(
      const int buffers
    )
    {
      for (int index = 0; index < buffers; ++index) {
        ParticleBuffer& buffer = *mBuffers.emplace_back(std::make_unique<ParticleBuffer>());
        buffer.mMaxParticles = kBufferSize;
        mWorld.ReleaseParticleBuffer(&buffer);
      }
    }

    ~Pool()
    {
      for (const auto& bucket : mBuckets) {
        DestroyParticleRenderBucket(*bucket);
      }
    }

    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;

    [[nodiscard]] SParticleRenderBucket& Bucket()
    {
      SParticleRenderBucket& bucket = *mBuckets.emplace_back(std::make_unique<SParticleRenderBucket>());
      bucket.owner = &mWorld;
      bucket.tag.assign_owned("Test");
      return bucket;
    }

    /**
     * How many buffers no bucket holds.
     */
    [[nodiscard]] std::size_t Free()
    {
      std::vector<ParticleBuffer*> taken;
      while (ParticleBuffer* const buffer = mWorld.AcquireParticleBuffer()) {
        taken.push_back(buffer);
      }
      const std::size_t count = taken.size();
      while (!taken.empty()) {
        mWorld.ReleaseParticleBuffer(taken.back());
        taken.pop_back();
      }
      return count;
    }

    /**
     * The buffer taken next.
     */
    [[nodiscard]] ParticleBuffer& Next()
    {
      return *mBuffers.back();
    }

  private:
    std::vector<std::unique_ptr<ParticleBuffer>> mBuffers;
    CWorldParticles mWorld;
    std::vector<std::unique_ptr<SParticleRenderBucket>> mBuckets;
  };

  /**
   * Lets `count` particles with ids from `first` wait in the bucket; `texture` is both of their textures.
   */
  void AddPending(
    SParticleRenderBucket& bucket,
    const int count,
    const int first = 1,
    CParticleTexture* const texture = nullptr,
    const float life = kLife
  )
  {
    for (int index = 0; index < count; ++index) {
      SWorldParticle particle = Particle(first + index, life);
      if (texture != nullptr) {
        particle.mTexture.reset(texture);
        particle.mRampTexture.reset(texture);
      }
      particle.mTypeTag.assign_owned(kLongTag.c_str());
      bucket.pendingParticles.push_back(particle);
    }
  }

  [[nodiscard]] const ParticleBuffer& BufferOf(
    const SParticleRenderWorkItem& item
  )
  {
    return *static_cast<const ParticleBuffer*>(item.mParticleBuffer);
  }

  /**
   * The ids of everything that was put into the bucket's buffers, oldest first.
   */
  [[nodiscard]] std::vector<int> UploadedIds(
    const SParticleRenderBucket& bucket
  )
  {
    std::vector<int> ids;
    for (const SParticleRenderWorkItem* const item : bucket.activeWorkItems) {
      for (std::uint32_t index = 0; index < item->mRenderStartIndex; ++index) {
        ids.push_back(IdOf(BufferOf(*item).Instances()[index].data));
      }
    }
    return ids;
  }

  /**
   * A texture that says when it is deleted.
   */
  class LoggedTexture final : public CParticleTexture
  {
  public:
    LoggedTexture(
      const int id,
      std::vector<int>& deleted
    )
      : CParticleTexture("")
      , mId(id)
      , mDeleted(deleted)
    {}

    ~LoggedTexture() override
    {
      mDeleted.push_back(mId);
    }

  private:
    int mId;
    std::vector<int>& mDeleted;
  };

  /**
   * Puts the recording device in place, and the switches back afterwards.
   */
  class ParticleTest : public testing::Test
  {
  protected:
    void SetUp() override
    {
      device = new RecordingDevice();
      scfa::gal::Device::Install(device);
      device->strides[kTrailFormat] = kTrailVertex; // the engine keeps a format from one test to the next
      ren_ParticleBatch = 0;
      ren_ParticleVertices = 0;
    }

    void TearDown() override
    {
      scfa::gal::Device::DestroyInstance();
      ren_ParticleLinearUpload = mLinear;
      ren_ParticleBatch = mBatch;
      ren_ParticleVertices = mVertices;
      SetParticleVerticesReady(false);
    }

    /**
     * Calls `call` each time a buffer is used for the first time, with how many were before it.
     */
    template <class Call>
    void OnNewBuffer(
      Call call
    )
    {
      device->beforeVertexFormat = [call, buffers = 0](const std::uint32_t formatCode) mutable {
        if (formatCode == kInstanceFormat) {
          call(buffers++);
        }
      };
    }

    RecordingDevice* device = nullptr; // Device's instance owns it

  private:
    const int mLinear = ren_ParticleLinearUpload;
    const int mBatch = ren_ParticleBatch;
    const int mVertices = ren_ParticleVertices;
  };

  /**
   * Each test runs with `ren_ParticleLinearUpload` off and on: both give the same buffers.
   */
  class ParticleUpload : public ParticleTest, public testing::WithParamInterface<int>
  {
  protected:
    void SetUp() override
    {
      ParticleTest::SetUp();
      ren_ParticleLinearUpload = GetParam();
    }
  };

  INSTANTIATE_TEST_SUITE_P(
    LinearUpload,
    ParticleUpload,
    testing::Values(0, 1),
    [](const testing::TestParamInfo<int>& info) {
      return info.param != 0 ? "On" : "Off";
    }
  );

  /**
   * A depth target without a card: what it was made with.
   */
  class DepthTarget final : public scfa::gal::DepthStencilTarget
  {
  public:
    explicit DepthTarget(
      const bool sampled
    )
      : mContext(4U, 4U, 3U, sampled)
    {}

    scfa::gal::DepthStencilTargetContext* GetContext() override
    {
      return &mContext;
    }

  private:
    scfa::gal::DepthStencilTargetContext mContext;
  };

  /**
   * The map editor's particle preview draws soft particles over a depth target that no shader can read:
   * there they need a copy of it, whatever the device allows.
   */
  TEST(
    SharedDepth,
    OnlyATargetMadeForSamplingIsReadInPlace
  )
  {
    scfa::gal::recording::RecordingDevice device;
    const auto readable = std::make_shared<DepthTarget>(true);
    const auto plain = std::make_shared<DepthTarget>(false);
    EXPECT_FALSE(device.SamplesDepth(readable));
    device.samplesBoundDepth = true;
    EXPECT_TRUE(device.SamplesDepth(readable));
    EXPECT_FALSE(device.SamplesDepth(plain));
    EXPECT_FALSE(device.SamplesDepth(nullptr));
  }

  TEST_P(
    ParticleUpload,
    EveryParticleLandsOnceInOrderWithAllItsValues
  )
  {
    for (const int before : {0, 1, 199, 200}) {
      for (const int added : {0, 1, 199, 200, 201, 399, 400, 401, 1000, 4000}) {
        SCOPED_TRACE(std::to_string(added) + " particles behind " + std::to_string(before));
        Pool pool(32);
        SParticleRenderBucket& bucket = pool.Bucket();
        AddPending(bucket, before, 10000);
        ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 0.0f));
        AddPending(bucket, added);
        ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));

        EXPECT_TRUE(bucket.pendingParticles.empty());
        EXPECT_EQ(bucket.activeWorkItems.size(), static_cast<std::size_t>((before + added + 199) / 200));
        int seen = 0;
        for (const SParticleRenderWorkItem* const item : bucket.activeWorkItems) {
          ASSERT_EQ(item->mIntervals.size(), item->mRenderStartIndex);
          for (std::uint32_t index = 0; index < item->mRenderStartIndex; ++index, ++seen) {
            const bool old = seen < before;
            const float frame = old ? 0.0f : 7.0f;
            const std::uint8_t* const instance = BufferOf(*item).Instances()[index].data;
            ASSERT_EQ(
              InstanceBytes(instance, instance + kInstance), Expected(old ? 10000 + seen : seen - before + 1, frame)
            ) << "particle "
              << seen;
            EXPECT_EQ(item->mIntervals[index].beginFrame, frame);
            EXPECT_EQ(item->mIntervals[index].lifeFrames, kLife);
          }
        }
        EXPECT_EQ(seen, before + added);
      }
    }
  }

  TEST_P(
    ParticleUpload,
    AParticleWithoutResistanceGetsNoInfinity
  )
  {
    Pool pool(1);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 1);
    bucket.pendingParticles[0].mResistance = 0.0f;
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 0.0f));
    float drag[3] = {-1.0f, -1.0f, -1.0f};
    std::memcpy(drag, BufferOf(*bucket.activeWorkItems[0]).Instances()[0].data + 20 * sizeof(float), sizeof(drag));
    EXPECT_EQ(drag[0], 0.0f);
    EXPECT_EQ(drag[1], 0.0f);
    EXPECT_EQ(drag[2], 0.0f);
  }

  TEST_P(
    ParticleUpload,
    TexturesAreLetGoWithTheBatchThatNeededThem
  )
  {
    CountedPtr_CParticleTexture texture;
    texture.reset(new CParticleTexture(""));
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 401, 1, texture.tex);
    std::vector<int> references;
    OnNewBuffer([&](int) {
      references.push_back(texture.tex->mRefCount);
    });
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));
    EXPECT_EQ(references, (std::vector<int>{803, 403, 3})); // two of each waiting particle, and this test's
    EXPECT_EQ(texture.tex->mRefCount, 1);
  }

  TEST_P(
    ParticleUpload,
    EachTexturesLastReferenceDeletesItOnce
  )
  {
    std::vector<int> deleted;
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 401);
    for (int index = 0; index < 401; ++index) {
      bucket.pendingParticles[index].mTexture.reset(new LoggedTexture(2 * index, deleted));
      bucket.pendingParticles[index].mRampTexture.reset(new LoggedTexture(2 * index + 1, deleted));
    }
    std::vector<std::size_t> deletedBefore;
    OnNewBuffer([&](int) {
      deletedBefore.push_back(deleted.size());
    });
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));
    EXPECT_EQ(deletedBefore, (std::vector<std::size_t>{0, 400, 800}));
    std::sort(deleted.begin(), deleted.end());
    EXPECT_EQ(deleted, Sequence(0, 802));
  }

  TEST_P(
    ParticleUpload,
    WithoutAFreeBufferTheRestIsDropped
  )
  {
    CountedPtr_CParticleTexture texture;
    texture.reset(new CParticleTexture(""));
    Pool pool(1);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 401, 1, texture.tex);
    EXPECT_FALSE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));
    EXPECT_EQ(UploadedIds(bucket), Sequence(1, 200));
    EXPECT_TRUE(bucket.pendingParticles.empty());
    EXPECT_EQ(texture.tex->mRefCount, 1);
  }

  TEST_P(
    ParticleUpload,
    ABufferIsFreeAgainOnlyWithItsLastParticle
  )
  {
    Pool pool(1);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 199, 1, nullptr, 1.0f);
    AddPending(bucket, 1, 200);
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 0.0f));
    PruneExpiredParticleBucketWorkItems(bucket, 10.0f);
    ASSERT_EQ(bucket.activeWorkItems.size(), 1U);
    EXPECT_EQ(bucket.activeWorkItems[0]->mIntervalCursor, 199U);

    // One particle still lives in it, so a new one finds no room.
    AddPending(bucket, 1, 9000);
    EXPECT_FALSE(EnsureAndFillParticleBucketWorkItems(bucket, 10.0f));
    EXPECT_EQ(UploadedIds(bucket), Sequence(1, 200));
    EXPECT_EQ(pool.Free(), 0U);

    PruneExpiredParticleBucketWorkItems(bucket, kLife);
    EXPECT_TRUE(bucket.activeWorkItems.empty());
    EXPECT_EQ(pool.Free(), 1U);
    AddPending(bucket, 1, 9000);
    EXPECT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, kLife));
    EXPECT_EQ(UploadedIds(bucket), (std::vector<int>{9000}));
  }

  TEST_P(
    ParticleUpload,
    ABufferThatCannotBeWrittenDropsWhatWaitsAndHoldsNothing
  )
  {
    CountedPtr_CParticleTexture texture;
    texture.reset(new CParticleTexture(""));
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 1);
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 0.0f));
    AddPending(bucket, 401, 2, texture.tex);
    pool.Next().Reset(); // as on a device reset, and then there is no device to make its buffers on
    scfa::gal::Device::DestroyInstance();
    EXPECT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));
    EXPECT_TRUE(bucket.pendingParticles.empty());
    EXPECT_EQ(texture.tex->mRefCount, 1);
    ASSERT_EQ(bucket.activeWorkItems.size(), 1U);
    EXPECT_TRUE(bucket.activeWorkItems[0]->mIntervals.empty());
    EXPECT_EQ(bucket.activeWorkItems[0]->mRenderStartIndex, 0U);
    PruneExpiredParticleBucketWorkItems(bucket, 8.0f);
    EXPECT_EQ(pool.Free(), 3U);
  }

  TEST_P(
    ParticleUpload,
    ALaterBufferThatCannotBeWrittenKeepsTheFirstBatch
  )
  {
    CountedPtr_CParticleTexture texture;
    texture.reset(new CParticleTexture(""));
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    ASSERT_NE(pool.Next().Lock(1), nullptr); // the first buffer is ready, the others can't be without a device
    scfa::gal::Device::DestroyInstance();
    AddPending(bucket, 401, 1, texture.tex);
    EXPECT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));
    ASSERT_EQ(bucket.activeWorkItems.size(), 2U);
    EXPECT_EQ(UploadedIds(bucket), Sequence(1, 200));
    EXPECT_TRUE(bucket.activeWorkItems[1]->mIntervals.empty());
    EXPECT_TRUE(bucket.pendingParticles.empty());
    EXPECT_EQ(texture.tex->mRefCount, 1);
  }

  TEST_P(
    ParticleUpload,
    AfterAnErrorOnlyWhatIsNotUploadedWaitsWithItsOwnTexturesAndTag
  )
  {
    std::vector<int> deleted;
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 401);
    std::vector<const CParticleTexture*> textures;
    for (int index = 0; index < 401; ++index) {
      SWorldParticle& particle = bucket.pendingParticles[index];
      particle.mTexture.reset(new LoggedTexture(2 * index, deleted));
      particle.mRampTexture.reset(new LoggedTexture(2 * index + 1, deleted));
      particle.mTypeTag.assign_owned((kLongTag + std::to_string(index)).c_str());
      textures.push_back(particle.mTexture.tex);
      textures.push_back(particle.mRampTexture.tex);
    }
    OnNewBuffer([](const int buffersBefore) {
      if (buffersBefore == 1) {
        throw std::runtime_error("no memory on the card");
      }
    });
    EXPECT_THROW((void)EnsureAndFillParticleBucketWorkItems(bucket, 7.0f), std::runtime_error);

    EXPECT_EQ(deleted.size(), 400U);
    ASSERT_EQ(bucket.pendingParticles.size(), 201U);
    for (int index = 0; index < 201; ++index) {
      const SWorldParticle& particle = bucket.pendingParticles[index];
      EXPECT_EQ(particle.mPos.x, static_cast<float>(201 + index));
      EXPECT_EQ(particle.mInterop, 0.0f);
      EXPECT_EQ(particle.mTexture.tex, textures[400 + 2 * index]);
      EXPECT_EQ(particle.mRampTexture.tex, textures[401 + 2 * index]);
      EXPECT_EQ(std::string(particle.mTypeTag.c_str()), kLongTag + std::to_string(200 + index));
    }

    // The next frame takes them, in the item that got nothing.
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 8.0f));
    EXPECT_EQ(UploadedIds(bucket), Sequence(1, 401));
    std::sort(deleted.begin(), deleted.end());
    EXPECT_EQ(deleted, Sequence(0, 802));
  }

  /**
   * Lets the waiting particles of the bucket wait as packed runs of `each` instead (`wld_BeatAhead`).
   */
  void PackPending(
    SParticleRenderBucket& bucket,
    const std::size_t each
  )
  {
    const std::vector<SWorldParticle> particles(bucket.pendingParticles.begin(), bucket.pendingParticles.end());
    bucket.pendingParticles.clear();
    for (std::size_t first = 0; first < particles.size(); first += each) {
      bucket.pendingRuns.push_back(
        PackOneRun(std::span(particles).subspan(first, std::min(each, particles.size() - first)))
      );
    }
  }

  TEST_P(
    ParticleUpload,
    PackedRunsGiveTheSameBuffersAndGoInFirst
  )
  {
    Pool pool(4);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 401);
    PackPending(bucket, 150);
    AddPending(bucket, 100, 402);
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));
    EXPECT_TRUE(bucket.pendingRuns.empty());
    EXPECT_TRUE(bucket.pendingParticles.empty());
    ASSERT_EQ(bucket.activeWorkItems.size(), 3U);
    EXPECT_EQ(UploadedIds(bucket), Sequence(1, 501));
    int id = 1;
    for (const SParticleRenderWorkItem* const item : bucket.activeWorkItems) {
      EXPECT_FALSE(item->mIntervals.empty());
      for (std::uint32_t index = 0; index < item->mRenderStartIndex; ++index, ++id) {
        const std::uint8_t* const bytes = BufferOf(*item).Instances()[index].data;
        ASSERT_EQ(InstanceBytes(bytes, bytes + kInstance), Expected(id, 7.0f)) << id;
      }
    }
  }

  TEST_P(
    ParticleUpload,
    AfterAnErrorOnlyThePackedParticlesThatAreNotUploadedWait
  )
  {
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 401);
    PackPending(bucket, 150);
    OnNewBuffer([](const int buffersBefore) {
      if (buffersBefore == 1) {
        throw std::runtime_error("no memory on the card");
      }
    });
    EXPECT_THROW((void)EnsureAndFillParticleBucketWorkItems(bucket, 7.0f), std::runtime_error);
    EXPECT_EQ(bucket.pendingRuns.size(), 2U);
    ASSERT_TRUE(EnsureAndFillParticleBucketWorkItems(bucket, 8.0f));
    EXPECT_EQ(UploadedIds(bucket), Sequence(1, 401));
  }

  TEST_P(
    ParticleUpload,
    WithoutAFreeBufferThePackedParticlesAreDroppedToo
  )
  {
    Pool pool(1);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 401);
    PackPending(bucket, 150);
    AddPending(bucket, 5, 402);
    EXPECT_FALSE(EnsureAndFillParticleBucketWorkItems(bucket, 7.0f));
    EXPECT_EQ(UploadedIds(bucket), Sequence(1, 200));
    EXPECT_TRUE(bucket.pendingRuns.empty());
    EXPECT_TRUE(bucket.pendingParticles.empty());
  }

  /**
   * The particles of one draw, one behind the other, whichever way it hands them to the card.
   */
  [[nodiscard]] InstanceBytes DrawnParticles(
    const IndexedDraw& draw
  )
  {
    const auto buffer = [&draw](const std::size_t stream) -> const std::vector<std::uint8_t>& {
      return static_cast<const scfa::gal::recording::RecordedVertexBuffer&>(*draw.streams[stream].buffer).bytes;
    };
    const bool asVertices = draw.formatCode == kParticleVerticesFormat;
    const std::size_t count = asVertices ? draw.vertexCount / 4U : static_cast<std::size_t>(draw.streams[0].frequency);
    const std::size_t step = asVertices ? ParticleVertices::kRecord : kInstance;
    const std::size_t start = asVertices
      ? ParticleVertices::kLead + static_cast<std::size_t>(draw.streams[0].startVertex) * ParticleVertices::kStride
      : static_cast<std::size_t>(draw.streams[1].startVertex) * kInstance;
    const std::vector<std::uint8_t>& from = buffer(asVertices ? 0U : 1U);
    const bool polygon = !asVertices && draw.vertexCount == 8U; // of ren_ParticleTrim: a fan of six triangles
    EXPECT_EQ(draw.indexCount, asVertices ? 6U * count : polygon ? 18U : 6U);
    InstanceBytes particles;
    particles.reserve(count * kInstance);
    for (std::size_t index = 0; index < count; ++index) {
      const std::size_t at = start + index * step;
      if (at + kInstance > from.size()) {
        ADD_FAILURE() << "the draw reads behind the end of its buffer";
        return particles;
      }
      particles.insert(particles.end(), from.begin() + at, from.begin() + at + kInstance);
    }
    return particles;
  }

  [[nodiscard]] std::vector<int> IdsOf(
    const InstanceBytes& particles
  )
  {
    std::vector<int> ids;
    for (std::size_t at = 0; at < particles.size(); at += kInstance) {
      ids.push_back(IdOf(particles.data() + at));
    }
    return ids;
  }

  /**
   * Adds an effect that has the techniques, and what each draw sent.
   */
  class ParticleDraw : public ParticleTest
  {
  protected:
    void SetUp() override
    {
      ParticleTest::SetUp();
      device->keepContents = false;
      device->onDraw = [this](const IndexedDraw& draw) {
        const InstanceBytes particles = DrawnParticles(draw);
        sent.insert(sent.end(), particles.begin(), particles.end());
        techniques.push_back(draw.technique);
      };
      effect.mName.assign_owned("particle");
      effect.mEffect = std::make_shared<scfa::gal::recording::RecordedEffect>(*device);
      (void)effect.mTechniques.insert(CD3DEffect::Technique(fa::string("Test_ALPHABLEND_XV")));
      (void)D3D_GetDevice()->SetCurEffect(&effect);
    }

    void TearDown() override
    {
      (void)D3D_GetDevice()->SetCurEffect(nullptr);
      effect.mCurrentTechnique.reset();
      effect.mEffect.reset();
      ParticleTest::TearDown();
    }

    /**
     * What drawing the prepared buckets sends to the card, with `batch` as `ren_ParticleBatch`.
     */
    [[nodiscard]] InstanceBytes Draw(
      const std::vector<SParticleRenderBucket*>& buckets,
      const int batch
    )
    {
      ren_ParticleBatch = batch;
      sent.clear();
      techniques.clear();
      for (SParticleRenderBucket* const bucket : buckets) {
        if (!bucket->activeWorkItems.empty()) {
          DrawParticleBucket(*bucket, ParticleDrawPass::Normal);
        }
      }
      return std::move(sent);
    }

    /**
     * A frame's uploads, as `CWorldParticles::RenderEffects` does them.
     */
    static void Prepare(
      const std::vector<SParticleRenderBucket*>& buckets,
      const int batch,
      const float frame
    )
    {
      ren_ParticleBatch = batch;
      for (SParticleRenderBucket* const bucket : buckets) {
        PrepareParticleBucketAhead(*bucket, frame);
      }
      GatherParticleBucketsAhead();
    }

    CD3DEffect effect;
    InstanceBytes sent;
    std::vector<std::string> techniques; // of the draws
  };

  TEST_F(
    ParticleDraw,
    ABuffersNewParticlesGoBehindTheOnesTheCardHas
  )
  {
    Pool pool(2);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 50);
    ASSERT_TRUE(PrepareParticleBucket(bucket, 0.0f));
    EXPECT_EQ(IdsOf(Draw({&bucket}, 0)), Sequence(1, 50));
    EXPECT_EQ(IdsOf(Draw({&bucket}, 0)), Sequence(1, 50));
    AddPending(bucket, 30, 51);
    ASSERT_TRUE(PrepareParticleBucket(bucket, 1.0f));
    EXPECT_EQ(IdsOf(Draw({&bucket}, 0)), Sequence(1, 80));

    // The quad's own buffer is the first one, the instances' the second.
    ASSERT_EQ(device->vertexBuffers.size(), 2U);
    const auto& locks = device->vertexBuffers[1]->locks;
    ASSERT_EQ(locks.size(), 2U) << "the second draw had nothing new to send";
    EXPECT_EQ(locks[0].offset, 0U);
    EXPECT_EQ(locks[0].size, 50U * kInstance);
    EXPECT_EQ(locks[0].flags, MohoD3DLockFlags::Discard);
    EXPECT_EQ(locks[1].offset, 50U * kInstance);
    EXPECT_EQ(locks[1].size, 30U * kInstance);
    EXPECT_EQ(locks[1].flags, MohoD3DLockFlags::NoOverwrite);
  }

  TEST_F(
    ParticleDraw,
    ExpiredParticlesAreNotDrawnAndTheNewestBufferGoesFirst
  )
  {
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    AddPending(bucket, 50, 1, nullptr, 5.0f);
    AddPending(bucket, 351, 51);
    ASSERT_TRUE(PrepareParticleBucket(bucket, 0.0f));
    ASSERT_TRUE(PrepareParticleBucket(bucket, 5.0f));
    std::vector<int> expected{401};
    for (const auto& [first, count] : {std::pair{201, 200}, std::pair{51, 150}}) {
      const std::vector<int> ids = Sequence(first, count);
      expected.insert(expected.end(), ids.begin(), ids.end());
    }
    EXPECT_EQ(IdsOf(Draw({&bucket}, 0)), expected);
    EXPECT_EQ(techniques, (std::vector<std::string>(3, "Test_ALPHABLEND")));
    Prepare({&bucket}, 1, 5.0f);
    EXPECT_EQ(IdsOf(Draw({&bucket}, 1)), expected);
    EXPECT_EQ(techniques, (std::vector<std::string>{"Test_ALPHABLEND"})); // one draw for the three
  }

  /**
   * `ren_ParticleBatch`, and whether its particles are drawn as plain vertices (`ren_ParticleVertices`).
   */
  class GatheredDraw : public ParticleDraw, public testing::WithParamInterface<std::pair<int, int>>
  {};

  INSTANTIATE_TEST_SUITE_P(
    Ways,
    GatheredDraw,
    testing::Values(std::pair{1, 0}, std::pair{2, 0}, std::pair{1, 1}, std::pair{2, 1}),
    [](const testing::TestParamInfo<std::pair<int, int>>& info) {
      return "Batch" + std::to_string(info.param.first) + (info.param.second != 0 ? "Vertices" : "Instances");
    }
  );

  /**
   * Five buckets over 120 frames: they gain and lose particles, stand still, run dry and come back, and the store is
   * full every few frames. After each frame's gathered draws the same state is drawn buffer by buffer.
   */
  TEST_P(
    GatheredDraw,
    EachFrameSendsWhatTheBuffersSend
  )
  {
    const auto [batch, vertices] = GetParam();
    ren_ParticleVertices = vertices;
    SetParticleVerticesReady(true);
    Pool pool(500);
    std::vector<SParticleRenderBucket*> buckets;
    for (int index = 0; index < 5; ++index) {
      buckets.push_back(&pool.Bucket());
    }
    int id = 1;
    std::size_t gatheredDraws = 0;
    for (int frame = 0; frame < 120; ++frame) {
      SCOPED_TRACE("frame " + std::to_string(frame));
      for (int index = 0; index < 5; ++index) {
        const int added = (frame + index) % 7 == 0 ? 0 : index == 4 && frame % 40 > 15 ? 0 : 60 + 677 * index;
        const float life = static_cast<float>(1 + (frame * 5 + index * 3) % 9);
        AddPending(*buckets[index], added, id, nullptr, life);
        id += added;
      }
      Prepare(buckets, batch, static_cast<float>(frame));
      const InstanceBytes gathered = Draw(buckets, batch);
      gatheredDraws += techniques.size();
      // A run of plain vertices is one draw per 0x4000 quads, as far as 16-bit indices reach.
      const std::size_t further = vertices != 0 ? gathered.size() / kInstance / 0x4000U : 0U;
      EXPECT_LE(techniques.size(), 5U + further) << "a bucket was not drawn at once";
      for (const std::string& technique : techniques) {
        EXPECT_EQ(technique, vertices != 0 ? "Test_ALPHABLEND_XV" : "Test_ALPHABLEND");
      }
      const InstanceBytes single = Draw(buckets, 0);
      ASSERT_EQ(gathered.size(), single.size());
      ASSERT_TRUE(gathered == single);
    }
    EXPECT_GT(gatheredDraws, 400U);
  }

  TEST_F(
    ParticleDraw,
    AGatheredRunIsWrittenOnlyWhenItsBucketChanged
  )
  {
    Pool pool(8);
    std::vector<SParticleRenderBucket*> buckets{&pool.Bucket(), &pool.Bucket()};
    AddPending(*buckets[0], 300, 1);
    AddPending(*buckets[1], 100, 1000, nullptr, 5.0f);
    AddPending(*buckets[1], 100, 1100);
    const auto written = [&](const float frame) {
      Prepare(buckets, 1, frame);
      std::vector<std::size_t> sizes;
      for (const auto& buffer : device->vertexBuffers) {
        if (buffer->bytes.size() > kInstance * kBufferSize) { // the store's
          for (const auto& lock : buffer->locks) {
            sizes.push_back(lock.size / kInstance);
          }
          buffer->locks.clear();
        }
      }
      return sizes;
    };
    EXPECT_EQ(written(0.0f), (std::vector<std::size_t>{500}));
    EXPECT_EQ(written(1.0f), (std::vector<std::size_t>{}));
    AddPending(*buckets[0], 10, 301);
    EXPECT_EQ(written(2.0f), (std::vector<std::size_t>{310}));
    EXPECT_EQ(written(5.0f), (std::vector<std::size_t>{100})) << "half of the second bucket has expired";
    EXPECT_EQ(IdsOf(Draw({buckets[1]}, 1)), Sequence(1100, 100));
  }

  TEST_P(
    GatheredDraw,
    TwoPassesOverTheOldLimitShareOneRound
  )
  {
    const auto [batch, vertices] = GetParam();
    ren_ParticleVertices = vertices;
    SetParticleVerticesReady(true);
    constexpr int kPerPass = 132000;
    Pool pool(2 * kPerPass / kBufferSize);
    SParticleRenderBucket& first = pool.Bucket();
    SParticleRenderBucket& second = pool.Bucket();
    AddPending(first, kPerPass);
    AddPending(second, kPerPass, kPerPass + 1);
    Prepare({&first}, batch, 0.0f);
    Prepare({&second}, batch, 0.0f);
    // Going back to the first pass must leave the second pass in place.
    Prepare({&first}, batch, 1.0f);
    const InstanceBytes gathered = Draw({&first, &second}, batch);
    EXPECT_EQ(techniques.size(), vertices ? 18U : 2U);
    EXPECT_EQ(gathered.size(), 2U * kPerPass * kInstance);
    EXPECT_TRUE(gathered == Draw({&first, &second}, 0));
  }

  TEST_P(
    GatheredDraw,
    D3D11KeepsTheLastFittingGatherAndDrawsTheExcessPerBuffer
  )
  {
    const auto [batch, vertices] = GetParam();
    ren_ParticleVertices = vertices;
    SetParticleVerticesReady(true);
    // The recording device reports no dedicated memory. Model a driver rejecting a larger buffer
    // with an ordinary device error, not OutOfMemory.
    device->GetDeviceContext()->mDeviceType = scfa::gal::DeviceApi::Direct3D11;
    constexpr std::uint32_t kBytes = 128U << 20U;
    const int limit = static_cast<int>(
      vertices ? (kBytes / ParticleVertices::kStride - ParticleVertices::VertexCount(0U)) / 4U : kBytes / kInstance
    );
    const auto stride = vertices ? ParticleVertices::kStride : kInstance;
    std::size_t largest = 0U;
    device->allowVertexBuffer = [&](const std::uint32_t count) {
      largest = std::max(largest, count * static_cast<std::size_t>(stride));
      if (largest > kBytes) {
        throw scfa::gal::Error{};
      }
      return true;
    };

    Pool pool(limit / kBufferSize + 2);
    SParticleRenderBucket& first = pool.Bucket();
    SParticleRenderBucket& second = pool.Bucket();
    for (int begin = 0; begin < limit; begin += 128 * kBufferSize) {
      AddPending(first, std::min(128 * kBufferSize, limit - begin), begin + 1);
      ASSERT_TRUE(PrepareParticleBucket(first, 0.0f));
    }
    ASSERT_NO_THROW(Prepare({&first}, batch, 0.0f));
    EXPECT_LE(largest, kBytes);
    EXPECT_GT(largest, kBytes - ParticleVertices::kRecord);
    AddPending(second, 1, limit + 1);
    ASSERT_NO_THROW(Prepare({&second}, batch, 0.0f));
    EXPECT_EQ(Draw({&second}, batch), Expected(limit + 1, 0.0f));
    // Count the first pass without keeping a second copy of its 128 MiB.
    std::size_t draws = 0U;
    device->onDraw = [&](const IndexedDraw&) {
      ++draws;
    };
    (void)Draw({&first}, batch);
    EXPECT_EQ(draws, vertices ? (static_cast<std::size_t>(limit) + 0x3FFFU) / 0x4000U : 1U);
  }

  TEST_P(
    GatheredDraw,
    D3D10DrawsAPassPastItsBufferLimitPerBuffer
  )
  {
    const auto [batch, vertices] = GetParam();
    ren_ParticleVertices = vertices;
    SetParticleVerticesReady(true);
    device->GetDeviceContext()->mDeviceType = scfa::gal::DeviceApi::Direct3D10;
    constexpr std::size_t kBytes = 128U << 20U;
    const auto stride = vertices ? ParticleVertices::kStride : kInstance;
    device->allowVertexBuffer = [&](const std::uint32_t count) {
      if (count * static_cast<std::size_t>(stride) > kBytes) {
        throw scfa::gal::Error{};
      }
      return true;
    };
    const int count = static_cast<int>(kBytes / (vertices ? ParticleVertices::kRecord : kInstance)) + 1;
    Pool pool(count / kBufferSize + 2);
    SParticleRenderBucket& bucket = pool.Bucket();
    for (int begin = 0; begin < count; begin += 128 * kBufferSize) {
      AddPending(bucket, std::min(128 * kBufferSize, count - begin), begin + 1);
      ASSERT_TRUE(PrepareParticleBucket(bucket, 0.0f));
    }
    ASSERT_NO_THROW(Prepare({&bucket}, batch, 0.0f));
    std::size_t draws = 0U;
    device->onDraw = [&](const IndexedDraw&) {
      ++draws;
    };
    (void)Draw({&bucket}, batch);
    EXPECT_GE(draws, static_cast<std::size_t>(count / kBufferSize)) << "each pooled buffer draws its own";
  }

  TEST_F(
    ParticleDraw,
    FailedGrowthLeavesTheEarlierPassUsable
  )
  {
    Pool pool(1400);
    SParticleRenderBucket& first = pool.Bucket();
    SParticleRenderBucket& second = pool.Bucket();
    AddPending(first, 1000);
    Prepare({&first}, 1, 0.0f);
    int attempts = 0;
    device->allowVertexBuffer = [&](const std::uint32_t count) {
      if (count > 0x40000U) {
        ++attempts;
        throw std::bad_alloc{};
      }
      return true;
    };
    AddPending(second, 262000, 1001);
    Prepare({&second}, 1, 0.0f);
    Prepare({&second}, 1, 1.0f);
    EXPECT_EQ(attempts, 1);
    const InstanceBytes gathered = Draw({&first, &second}, 1);
    EXPECT_EQ(techniques.size(), 1U + second.activeWorkItems.size());
    EXPECT_TRUE(gathered == Draw({&first, &second}, 0));
  }

  TEST_F(
    ParticleDraw,
    SmallerGatherCanRecoverImmediatelyAfterFirstAllocationFails
  )
  {
    Pool pool(610);
    SParticleRenderBucket& bucket = pool.Bucket();
    int attempts = 0;
    device->allowVertexBuffer = [&](const std::uint32_t count) {
      return count <= kBufferSize || ++attempts != 1;
    };
    AddPending(bucket, 120000, 1, nullptr, 1.0f);
    Prepare({&bucket}, 1, 0.0f);
    AddPending(bucket, 1000, 120001);
    Prepare({&bucket}, 1, 2.0f);
    EXPECT_EQ(attempts, 2);
    const InstanceBytes recovered = Draw({&bucket}, 1);
    EXPECT_EQ(techniques.size(), 1U);
    EXPECT_EQ(recovered.size(), 1000U * kInstance);
    EXPECT_TRUE(recovered == Draw({&bucket}, 0));
  }

  TEST_F(
    ParticleDraw,
    SameSizeRetriesAfterABoundedPause
  )
  {
    Pool pool(8);
    SParticleRenderBucket& bucket = pool.Bucket();
    int attempts = 0;
    device->allowVertexBuffer = [&](const std::uint32_t count) {
      if (count > kBufferSize && ++attempts == 1) {
        throw scfa::gal::OutOfMemory{};
      }
      return true;
    };
    AddPending(bucket, 1000);
    for (int pass = 0; pass < 16; ++pass) {
      Prepare({&bucket}, 1, 0.0f);
    }
    EXPECT_EQ(attempts, 1);
    const InstanceBytes fallback = Draw({&bucket}, 1);
    EXPECT_EQ(techniques.size(), bucket.activeWorkItems.size());
    EXPECT_TRUE(fallback == Draw({&bucket}, 0));
    for (int pass = 0; pass < 64; ++pass) {
      Prepare({&bucket}, 1, 0.0f);
    }
    EXPECT_EQ(attempts, 2);
    EXPECT_TRUE(fallback == Draw({&bucket}, 1));
    EXPECT_EQ(techniques.size(), 1U);
  }

  TEST_F(
    ParticleDraw,
    ALastingShortageIsTriedLessAndLessOften
  )
  {
    Pool pool(8);
    SParticleRenderBucket& bucket = pool.Bucket();
    int attempts = 0;
    bool refuse = true;
    device->allowVertexBuffer = [&](const std::uint32_t count) {
      if (count > kBufferSize && refuse) {
        ++attempts;
        throw scfa::gal::OutOfMemory{};
      }
      return true;
    };
    AddPending(bucket, 1000);
    for (int pass = 0; pass < 1000; ++pass) {
      Prepare({&bucket}, 1, 0.0f);
    }
    EXPECT_EQ(attempts, 5); // after 64, 128, 256 and 512 more gathers
    refuse = false;
    for (int pass = 0; pass < 1024; ++pass) {
      Prepare({&bucket}, 1, 0.0f);
    }
    const InstanceBytes recovered = Draw({&bucket}, 1);
    EXPECT_EQ(techniques.size(), 1U);
    EXPECT_TRUE(recovered == Draw({&bucket}, 0));
  }

  TEST_P(
    GatheredDraw,
    FailedUploadFallsBackWithoutPublishingPartialRuns
  )
  {
    const auto [batch, vertices] = GetParam();
    ren_ParticleVertices = vertices;
    SetParticleVerticesReady(true);
    Pool pool(20);
    SParticleRenderBucket& first = pool.Bucket();
    SParticleRenderBucket& second = pool.Bucket();
    SParticleRenderBucket& third = pool.Bucket();
    AddPending(first, 600);
    Prepare({&first}, batch, 0.0f);
    const auto buffer = device->vertexBuffers.back();
    ASSERT_GT(buffer->bytes.size(), kInstance * kBufferSize);
    buffer->onUnlock = [] {
      throw scfa::gal::OutOfMemory{};
    };
    AddPending(second, 1000, 601);
    AddPending(third, 400, 1601);
    ASSERT_NO_THROW(Prepare({&second, &third}, batch, 0.0f));
    const std::vector<SParticleRenderBucket*> buckets{&first, &second, &third};
    const InstanceBytes fallback = Draw(buckets, batch);
    EXPECT_EQ(techniques.size(), 10U);
    EXPECT_TRUE(fallback == Draw(buckets, 0));
    for (int pass = 0; pass < 65; ++pass) {
      Prepare(buckets, batch, 1.0f);
    }
    EXPECT_TRUE(fallback == Draw(buckets, batch));
    EXPECT_EQ(techniques.size(), 3U);
  }

  TEST_F(
    ParticleDraw,
    LockFailureDiscardsTheBatchAndLeavesTheNextPassClean
  )
  {
    Pool pool(1320);
    SParticleRenderBucket& first = pool.Bucket();
    SParticleRenderBucket& second = pool.Bucket();
    AddPending(first, 262200);
    Prepare({&first}, 1, 0.0f);
    device->vertexBuffers.back()->onLock = [] {
      throw std::bad_alloc{};
    };
    AddPending(second, 800, 262201);
    ASSERT_NO_THROW(Prepare({&second}, 1, 1.0f));
    const InstanceBytes fallback = Draw({&first, &second}, 1);
    EXPECT_EQ(techniques.size(), first.activeWorkItems.size() + second.activeWorkItems.size());
    EXPECT_TRUE(fallback == Draw({&first, &second}, 0));
    for (int pass = 0; pass < 65; ++pass) {
      Prepare({&first}, 1, 1.0f);
    }
    EXPECT_TRUE(fallback == Draw({&first, &second}, 1));
    EXPECT_EQ(techniques.size(), 5U);
  }

  TEST_F(
    ParticleDraw,
    OtherDeviceErrorsPropagateAndClearThePendingPass
  )
  {
    Pool pool(12);
    SParticleRenderBucket& first = pool.Bucket();
    SParticleRenderBucket& second = pool.Bucket();
    AddPending(first, 600);
    device->allowVertexBuffer = [](const std::uint32_t count) {
      if (count > kBufferSize) {
        throw scfa::gal::Error{};
      }
      return true;
    };
    EXPECT_THROW(Prepare({&first}, 1, 0.0f), scfa::gal::Error);
    device->allowVertexBuffer = {};
    AddPending(second, 800, 601);
    Prepare({&second}, 1, 1.0f);
    const auto buffer = device->vertexBuffers.back();
    ASSERT_GT(buffer->bytes.size(), kInstance * kBufferSize);
    const InstanceBytes mixed = Draw({&first, &second}, 1);
    EXPECT_EQ(techniques.size(), 4U);
    EXPECT_TRUE(mixed == Draw({&first, &second}, 0));
    buffer->onUnlock = [] {
      throw scfa::gal::Error{};
    };
    EXPECT_THROW(Prepare({&first}, 1, 1.0f), scfa::gal::Error);
    const InstanceBytes after = Draw({&first, &second}, 1);
    EXPECT_EQ(techniques.size(), 7U);
    EXPECT_TRUE(after == mixed);
  }

  TEST_F(
    ParticleDraw,
    AFullPoolFitsAndAnExtraBufferStillDraws
  )
  {
    constexpr int kBuffers = CWorldParticles::kMaxPooledParticleBufferCount;
    Pool pool(kBuffers + 1);
    SParticleRenderBucket& bucket = pool.Bucket();
    // Fill in pieces to keep the pending list small even on x86.
    for (int first = 0; first < kBuffers; first += 128) {
      AddPending(bucket, 128 * kBufferSize, first * kBufferSize + 1);
      ASSERT_TRUE(PrepareParticleBucket(bucket, 0.0f));
    }
    // A whole draw now spans hundreds of MiB. Compare it to the source a buffer at a time so this also
    // fits on x86 without keeping two more copies of the pool.
    const auto check = [&](const int batch, const std::size_t draws) {
      // The newest work item draws first, with the instances inside it in upload order.
      std::size_t remaining = bucket.activeWorkItems.size();
      std::size_t calls = 0U;
      device->onDraw = [&](const IndexedDraw& draw) {
        ++calls;
        const InstanceBytes bytes = DrawnParticles(draw);
        std::size_t offset = 0U;
        while (offset < bytes.size()) {
          ASSERT_GT(remaining, 0U);
          const auto& item = *bucket.activeWorkItems[--remaining];
          const std::size_t size = item.mRenderStartIndex * kInstance;
          ASSERT_EQ(item.mRenderStartIndex, remaining < kBuffers ? kBufferSize : 1);
          ASSERT_LE(offset + size, bytes.size());
          ASSERT_EQ(std::memcmp(bytes.data() + offset, BufferOf(item).Instances(), size), 0);
          offset += size;
        }
      };
      (void)Draw({&bucket}, batch);
      device->onDraw = {};
      EXPECT_EQ(calls, draws);
      EXPECT_EQ(remaining, 0U);
    };

    Prepare({&bucket}, 1, 0.0f);
    ASSERT_EQ(bucket.activeWorkItems.size(), kBuffers);
    check(1, 1U);
    check(0, kBuffers);

    AddPending(bucket, 1, kBuffers * kBufferSize + 1);
    Prepare({&bucket}, 1, 1.0f);
    ASSERT_EQ(bucket.activeWorkItems.size(), kBuffers + 1);
    check(1, kBuffers + 1);
    check(0, kBuffers + 1);
  }

  TEST_F(
    ParticleDraw,
    TheAutomaticSettingFollowsWhatTheDeviceIsVerifiedFor
  )
  {
    ren_ParticleBatch = -1;
    EXPECT_FALSE(ParticleBatchActive());
    device->verifiedPaths = scfa::gal::kGpuPathParticleBatch;
    EXPECT_TRUE(ParticleBatchActive());
  }

  /**
   * A texture sheet with a texture of its own that nobody may use.
   */
  class NamedSheet final : public RD3DTextureResource
  {
  public:
    NamedSheet()
      : RD3DTextureResource("")
    {}

    [[nodiscard]] scfa::gal::Texture* Address()
    {
      return reinterpret_cast<scfa::gal::Texture*>(&mPlace);
    }

    TextureHandle& GetTexture(
      TextureHandle& outTexture
    ) override
    {
      outTexture = TextureHandle(std::shared_ptr<void>(), Address());
      return outTexture;
    }

  private:
    void* mPlace = nullptr;
  };

  /**
   * `ren_ParticleMerge` on a device that can do it, with merged techniques for two blends of the tag Test.
   */
  class MergedDraw : public ParticleDraw
  {
  protected:
    void SetUp() override
    {
      ParticleDraw::SetUp();
      device->features = scfa::gal::kGpuFeatureEffectTextureList;
      device->onDraw = [this](const IndexedDraw& draw) {
        const bool lacks = building || (ownBuilding && !draw.technique.starts_with("Merged"));
        if (lacks && scfa::gal::gPipelineDeferDepth > 0) {
          ++scfa::gal::gDeferredDraws;
          techniques.emplace_back("left out");
          return;
        }
        const InstanceBytes particles = DrawnParticles(draw);
        sent.insert(sent.end(), particles.begin(), particles.end());
        techniques.push_back(draw.technique);
        if (draw.technique.starts_with("Merged")) {
          CheckTable(draw);
        } else {
          EXPECT_TRUE(draw.textureList.empty()) << "the list is only there for the merged draws";
        }
      };
      auto recorded = std::make_shared<scfa::gal::recording::RecordedEffect>(*device);
      recorded->variables["ScfaMergeRuns"] = runs;
      recorded->state = scfa::gal::Effect::TechniqueState::Ready;
      effect.mEffect = recorded;
      drawing = recorded.get();
      D3D_GetDevice()->mResources.mEffects.push_back(&effect);
      GetParticleMergeRunsShaderVar().mEffectLink.ResetFromObject(nullptr);
      particlemerge::SetBuiltTechniques(
        {{{"Test_ALPHABLEND", 0, 0U}, {"Test_ADD", 1, 16U}, {"Test_PREMODALPHA", 1, 32U}}, {"MergedAlpha", "MergedAdd"}}
      );
      ren_ParticleMerge = 1;
    }

    void TearDown() override
    {
      particlemerge::SetBuiltTechniques({});
      GetParticleMergeRunsShaderVar().mEffectLink.ResetFromObject(nullptr);
      GetParticleMergeRunsShaderVar().mEffectVariable.reset();
      D3D_GetDevice()->mResources.mEffects.clear();
      ren_ParticleMerge = mMerge;
      scfa::gal::gFramePacing = {};
      ParticleDraw::TearDown();
    }

    /**
     * Finds each particle's bucket by its id, and compares what the shaders would look up with it.
     */
    void CheckTable(
      const IndexedDraw& draw
    )
    {
      const std::vector<int> ids = IdsOf(DrawnParticles(draw));
      ASSERT_EQ(runs->values.size(), 2U * particlemerge::kMaxRuns);
      std::size_t run = 0;
      for (std::size_t instance = 0; instance < ids.size(); ++instance) {
        while (run + 1U < particlemerge::kMaxRuns && runs->values[2U * run + 2U] <= static_cast<float>(instance)) {
          ++run;
        }
        const SParticleRenderBucket& bucket = *bucketOf[static_cast<std::size_t>(ids[instance])];
        const auto packed = static_cast<std::uint32_t>(runs->values[2U * run + 1U]);
        ASSERT_LT(packed % 64U, draw.textureList.size());
        ASSERT_LT(packed / 64U % 64U, draw.textureList.size());
        scfa::gal::Texture* const first = static_cast<NamedSheet&>(*bucket.texture0).Address();
        scfa::gal::Texture* const second = static_cast<NamedSheet&>(*bucket.texture1).Address();
        ASSERT_EQ(draw.textureList[packed % 64U].get(), first);
        ASSERT_EQ(draw.textureList[packed / 64U % 64U].get(), second);
        ASSERT_EQ((packed >> 12U & particlemerge::kDrag) != 0U, bucket.dragEnabled);
        ASSERT_EQ(packed >> 16U, static_cast<std::uint32_t>(bucket.blendMode == 0 ? 0 : bucket.blendMode == 3 ? 1 : 2));
      }
    }

    [[nodiscard]] SParticleRenderBucket& Bucket(
      Pool& pool,
      const int blendMode,
      const int texture0,
      const int texture1,
      const bool drag = false
    )
    {
      SParticleRenderBucket& bucket = pool.Bucket();
      bucket.blendMode = static_cast<decltype(bucket.blendMode)>(blendMode);
      bucket.texture0 = sheets[static_cast<std::size_t>(texture0)];
      bucket.texture1 = sheets[static_cast<std::size_t>(texture1)];
      bucket.dragEnabled = drag;
      return bucket;
    }

    void Fill(
      SParticleRenderBucket& bucket,
      const int count,
      const float life = kLife
    )
    {
      AddPending(bucket, count, static_cast<int>(bucketOf.size()), nullptr, life);
      bucketOf.insert(bucketOf.end(), static_cast<std::size_t>(count), &bucket);
    }

    std::shared_ptr<scfa::gal::recording::RecordedVectors> runs =
      std::make_shared<scfa::gal::recording::RecordedVectors>();
    scfa::gal::recording::RecordedEffect* drawing = nullptr;
    std::vector<std::shared_ptr<NamedSheet>> sheets{
      std::make_shared<NamedSheet>(),
      std::make_shared<NamedSheet>(),
      std::make_shared<NamedSheet>()
    };
    std::vector<const SParticleRenderBucket*> bucketOf; // by a particle's id
    bool building = false;                              // draws that may wait for their pipeline have to
    bool ownBuilding = false;                           // those with a bucket's own technique have to

  private:
    const int mMerge = ren_ParticleMerge;
  };

  TEST_F(
    MergedDraw,
    EachFrameSendsWhatTheBuffersSend
  )
  {
    for (const int batch : {1, 2}) {
      Pool pool(300);
      std::vector<SParticleRenderBucket*> buckets;
      for (const auto& [blend, first, second, drag] :
           {std::array{0, 0, 1, 0},
            std::array{0, 0, 2, 1},
            std::array{0, 1, 1, 0},
            std::array{3, 1, 2, 0},
            std::array{4, 2, 0, 1},
            std::array{0, 2, 1, 0}}) {
        buckets.push_back(&Bucket(pool, blend, first, second, drag != 0));
      }
      std::size_t most = 0;
      for (int frame = 0; frame < 60; ++frame) {
        SCOPED_TRACE("frame " + std::to_string(frame));
        for (int index = 0; index < 6; ++index) {
          const int added = (frame + index) % 5 == 0 || (index == 1 && frame % 20 > 8) ? 0 : 30 + 97 * index;
          Fill(*buckets[index], added, static_cast<float>(1 + (frame * 5 + index * 3) % 7));
        }
        Prepare(buckets, batch, static_cast<float>(frame));
        const InstanceBytes merged = Draw(buckets, batch);
        ASSERT_FALSE(HasFailure());
        EXPECT_LE(techniques.size(), 3U);
        most = std::max(most, techniques.size());
        const InstanceBytes single = Draw(buckets, 0);
        ASSERT_TRUE(merged == single);
      }
      EXPECT_EQ(most, 3U);
    }
  }

  TEST_F(
    MergedDraw,
    BucketsDrawThemselvesWhereTheyCannotShare
  )
  {
    Pool pool(8);
    std::vector<SParticleRenderBucket*> buckets;
    for (int index = 0; index < 3; ++index) {
      buckets.push_back(&Bucket(pool, 0, index, 0));
      Fill(*buckets.back(), 10);
    }
    const std::vector<std::string> each(3, "Test_ALPHABLEND");
    const std::vector<std::string> together{"MergedAlpha"};
    const auto drawn = [&] {
      Prepare(buckets, 1, 1.0f);
      EXPECT_EQ(Draw(buckets, 1).size(), 30U * kInstance);
      return techniques;
    };
    using State = scfa::gal::Effect::TechniqueState;
    drawing->state = State::Preparing;
    EXPECT_EQ(drawn(), each) << "the shaders are still being compiled";
    drawing->state = State::Ready;
    building = true;
    EXPECT_EQ(drawn(), (std::vector<std::string>{"left out", each[0], each[0], each[0]})) << "its pipeline is built";
    building = false;
    EXPECT_EQ(drawn(), together);
    ren_ParticleMerge = 0;
    EXPECT_EQ(drawn(), each);
    ren_ParticleMerge = 1;
    device->features = 0U;
    EXPECT_EQ(drawn(), each) << "no texture list on this device";
    device->features = scfa::gal::kGpuFeatureEffectTextureList;
    ren_ParticleVertices = 1;
    SetParticleVerticesReady(true);
    EXPECT_EQ(drawn(), std::vector<std::string>(3, "Test_ALPHABLEND_XV"));
    ren_ParticleVertices = 0;
    EXPECT_EQ(drawn(), together);
    particlemerge::SetBuiltTechniques({}); // the effect was built anew, without them
    EXPECT_EQ(drawn(), each);
  }

  /**
   * The frames wait for the card: the buckets draw themselves, and share again once they don't.
   */
  TEST_F(
    MergedDraw,
    BucketsShareOnlyWhileTheFramesDoNotWaitForTheCard
  )
  {
    Pool pool(8);
    std::vector<SParticleRenderBucket*> buckets;
    for (int index = 0; index < 3; ++index) {
      buckets.push_back(&Bucket(pool, 0, index, 0));
      Fill(*buckets.back(), 10);
    }
    const std::vector<std::string> each(3, "Test_ALPHABLEND");
    const std::vector<std::string> together{"MergedAlpha"};
    const auto after = [&](const float cardWaitMs, const int frames) {
      for (int frame = 0; frame < frames; ++frame) {
        scfa::gal::gFramePacing = {100.0f, cardWaitMs, scfa::gal::gFramePacing.frame + 1U};
        Prepare(buckets, 1, 1.0f);
        const InstanceBytes sent = Draw(buckets, 1);
        EXPECT_EQ(sent.size(), 30U * kInstance);
        EXPECT_TRUE(sent == Draw(buckets, 0));
        Prepare(buckets, 1, 1.0f); // a second view of the same frame
        EXPECT_EQ(Draw(buckets, 1).size(), 30U * kInstance);
      }
      return techniques;
    };
    EXPECT_EQ(after(0.0f, 5), together);
    ownBuilding = true;
    EXPECT_EQ(
      after(50.0f, 100),
      (std::vector<std::string>{"left out", "MergedAlpha", "left out", "MergedAlpha", "left out", "MergedAlpha"})
    ) << "the merged pipeline stands in while a bucket's own is built";
    ownBuilding = false;
    EXPECT_EQ(after(50.0f, 1), each);
    for (const int always : {2, 3}) {
      ren_ParticleMerge = always;
      EXPECT_EQ(after(50.0f, 1), together) << always;
    }
    ren_ParticleMerge = 1;
    EXPECT_EQ(after(50.0f, 1), each);
    EXPECT_EQ(after(0.0f, 200), together);
  }

  TEST_F(
    MergedDraw,
    ABucketThatIsGoneTakesNoOtherAlong
  )
  {
    Pool pool(8);
    std::vector<SParticleRenderBucket*> buckets;
    for (int index = 0; index < 4; ++index) {
      buckets.push_back(&Bucket(pool, 0, index % 3, 0));
      Fill(*buckets.back(), 10);
    }
    Prepare(buckets, 1, 1.0f);
    ForgetGatheredParticles(*buckets[0]);
    buckets.erase(buckets.begin());
    EXPECT_EQ(Draw(buckets, 1).size(), 30U * kInstance);
    EXPECT_EQ(techniques, std::vector<std::string>(3, "Test_ALPHABLEND"));
    Prepare(buckets, 1, 2.0f);
    EXPECT_EQ(Draw(buckets, 1).size(), 30U * kInstance);
    EXPECT_EQ(techniques, (std::vector<std::string>{"MergedAlpha"}));

    // Without the first of the draw the others go on their own.
    const std::vector<SParticleRenderBucket*> rest{buckets[1], buckets[2]};
    Prepare(buckets, 1, 3.0f);
    EXPECT_EQ(Draw(rest, 1).size(), 20U * kInstance);
    EXPECT_EQ(techniques, std::vector<std::string>(2, "Test_ALPHABLEND"));
  }

  TEST_F(
    MergedDraw,
    ABucketThatDoesNotJoinBeginsAnotherDraw
  )
  {
    Pool pool(8);
    std::vector<SParticleRenderBucket*> buckets;
    for (int index = 0; index < 4; ++index) {
      buckets.push_back(&Bucket(pool, 0, index % 3, 0));
      Fill(*buckets.back(), 10);
    }
    ren_ParticleBatch = 1;
    for (std::size_t index = 0; index < buckets.size(); ++index) {
      EXPECT_TRUE(PrepareParticleBucketAhead(*buckets[index], 1.0f, index != 2U));
    }
    GatherParticleBucketsAhead();
    EXPECT_EQ(Draw(buckets, 1).size(), 40U * kInstance);
    EXPECT_EQ(techniques, std::vector<std::string>(2, "MergedAlpha"));
  }

  /**
   * `ren_ParticleTrim` with the two techniques, and textures of which a different part shows.
   */
  class TrimmedDraw : public MergedDraw
  {
  protected:
    static constexpr std::size_t kFloats = std::size_t{4U} * particletrim::kVectors;

    static void TearDownTestSuite()
    {
      particletrim::StopShapes();
    }

    void SetUp() override
    {
      MergedDraw::SetUp();
      device->GetDeviceContext()->mDeviceType = scfa::gal::DeviceApi::Direct3D12;
      drawing->variables["ScfaTrimHulls"] = hulls;
      GetParticleShapesShaderVar().mEffectLink.ResetFromObject(nullptr);
      particletrim::SetBuiltTechniques(
        {{"Test_ALPHABLEND", particletrim::Shown::Alpha, false}, {"Test_ADD", particletrim::Shown::Both, true}}
      );
      ren_ParticleTrim = 1;
      ren_ParticleMerge = 0;
      device->onDraw = [this, record = device->onDraw](const IndexedDraw& draw) {
        record(draw);
        corners.push_back(draw.vertexCount);
        if (draw.vertexCount == 8U) {
          tables.push_back(hulls->values);
          CheckFan(draw);
        }
      };
      folder = std::filesystem::temp_directory_path() / "scfa_trimmed_draw";
      std::filesystem::create_directories(folder);
      for (std::uint32_t index = 0U; index < sheets.size(); ++index) {
        particle_trim::Rgba8Image image = particle_trim::Image(64U, 64U);
        for (std::uint32_t texel = 0U; texel < 64U; ++texel) {
          particle_trim::Set(image, 8U * index + texel % 8U, 16U + texel / 8U, {255, 255, 255, 255});
        }
        files.push_back(particle_trim::DdsOf(particle_trim::Levels(std::move(image))));
        const std::string path = (folder / ("shape" + std::to_string(index) + ".dds")).string();
        std::ofstream(path, std::ios::binary)
          .write(reinterpret_cast<const char*>(files.back().data()), static_cast<std::streamsize>(files.back().size()));
        sheets[index]->mContext.location_.assign_owned(path.c_str());
        sheets[index]->mBaseTex = NamedSheet::TextureHandle(std::shared_ptr<void>(), sheets[index]->Address());
      }
    }

    void TearDown() override
    {
      particletrim::SetBuiltTechniques({});
      GetParticleShapesShaderVar().mEffectLink.ResetFromObject(nullptr);
      GetParticleShapesShaderVar().mEffectVariable.reset();
      ren_ParticleTrim = mTrim;
      MergedDraw::TearDown();
      std::error_code error;
      std::filesystem::remove_all(folder, error);
    }

    /**
     * The corners are numbered from 2, and the triangles use them all.
     */
    static void CheckFan(
      const IndexedDraw& draw
    )
    {
      const auto& vertices = static_cast<const scfa::gal::recording::RecordedVertexBuffer&>(*draw.streams[0].buffer);
      const auto& indices = static_cast<const scfa::gal::recording::RecordedIndexBuffer&>(*draw.indices);
      ASSERT_EQ(vertices.bytes.size(), 16U * sizeof(float));
      ASSERT_EQ(indices.words.size(), 18U);
      std::array<float, 16U> corner;
      std::memcpy(corner.data(), vertices.bytes.data(), sizeof(corner));
      for (std::size_t vertex = 0U; vertex < 8U; ++vertex) {
        EXPECT_EQ(corner[2U * vertex], static_cast<float>(vertex + 2U));
      }
      for (std::int16_t triangle = 0; triangle < 6; ++triangle) {
        const std::size_t at = 3U * static_cast<std::size_t>(triangle);
        EXPECT_EQ(indices.words[at], 0);
        EXPECT_EQ(indices.words[at + 1U], triangle + 1);
        EXPECT_EQ(indices.words[at + 2U], triangle + 2);
      }
    }

    /**
     * What the shader's table should have for a texture.
     */
    [[nodiscard]] std::vector<float> TableOf(
      const std::size_t sheet,
      const particletrim::Shown shown,
      const particletrim::Frames frames = {}
    ) const
    {
      std::vector<float> floats(kFloats);
      const particletrim::Shape shape = particletrim::FindShape(files[sheet], shown, frames);
      EXPECT_TRUE(shape.Trims());
      particletrim::WriteShape(&shape, floats.data());
      return floats;
    }

    /**
     * Draws until the thread has the shapes of all; the ids that were drawn last.
     */
    std::vector<int> DrawTrimmed(
      const std::vector<SParticleRenderBucket*>& buckets
    )
    {
      InstanceBytes drawn;
      for (int attempt = 0; attempt < 1000; ++attempt) {
        corners.clear();
        tables.clear();
        drawn = Draw(buckets, 1);
        if (
          std::ranges::all_of(
            buckets,
            [](const SParticleRenderBucket* const bucket) {
          const auto shown = bucket->blendMode == 0 ? particletrim::Shown::Alpha : particletrim::Shown::Both;
          const auto frames = bucket->blendMode == 0 ? particletrim::Frames{} : bucket->frames.frames;
          const RD3DTextureResource& sheet = *bucket->texture0;
          return particletrim::FindShapeOf(sheet.mContext.location_.c_str(), shown, frames, 0U) != nullptr;
        }
          ) &&
          attempt > 0
        ) {
          corners.clear();
          tables.clear();
          return IdsOf(Draw(buckets, 1));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      ADD_FAILURE() << "the shapes never came";
      return IdsOf(drawn);
    }

    std::shared_ptr<scfa::gal::recording::RecordedVectors> hulls =
      std::make_shared<scfa::gal::recording::RecordedVectors>();
    std::filesystem::path folder;
    std::vector<std::vector<std::uint8_t>> files; // of the sheets
    std::vector<std::uint32_t> corners;           // of the draws
    std::vector<std::vector<float>> tables;       // of the draws with polygons

  private:
    const int mTrim = ren_ParticleTrim;
  };

  TEST_F(
    TrimmedDraw,
    EachDrawHasTheShapesOfItsTextures
  )
  {
    Pool pool(8);
    std::vector<SParticleRenderBucket*> buckets;
    for (const int index : {2, 0, 1}) {
      buckets.push_back(&Bucket(pool, 0, index, 0));
      Fill(*buckets.back(), 10);
    }
    Prepare(buckets, 1, 1.0f);
    const std::vector<int> ids = DrawTrimmed(buckets);
    EXPECT_EQ(ids, Sequence(0, 30));
    EXPECT_EQ(corners, std::vector<std::uint32_t>(3, 8U));
    ASSERT_EQ(tables.size(), 3U);
    std::vector<float> together;
    for (const std::size_t index : {0U, 1U, 2U}) {
      const std::vector<float> one = TableOf((index + 2U) % 3U, particletrim::Shown::Alpha);
      EXPECT_EQ(tables[index], one);
      together.insert(together.end(), one.begin(), one.end());
    }

    ren_ParticleMerge = 1;
    Prepare(buckets, 1, 2.0f);
    EXPECT_EQ(DrawTrimmed(buckets), ids);
    EXPECT_EQ(techniques, (std::vector<std::string>{"MergedAlpha"}));
    EXPECT_EQ(corners, (std::vector<std::uint32_t>{8U}));
    ASSERT_EQ(tables.size(), 1U);
    EXPECT_EQ(tables[0], together) << "in the order of the runs";

    ren_ParticleTrim = 0;
    EXPECT_EQ(IdsOf(Draw(buckets, 1)), ids);
    EXPECT_EQ(corners.back(), 4U);
    ren_ParticleTrim = 1;
    particletrim::SetBuiltTechniques({}); // the effect was built anew, without the shaders
    EXPECT_EQ(IdsOf(Draw(buckets, 1)), ids);
    EXPECT_EQ(corners.back(), 4U);
  }

  /**
   * ren_ParticleCoarse
   */
  TEST_F(
    TrimmedDraw,
    ALargeViewDrawsSoftParticlesInBlocksOfPixels
  )
  {
    using scfa::gal::CoarseShading;
    Pool pool(8);
    std::vector<SParticleRenderBucket*> buckets;
    for (const int index : {2, 0, 1}) {
      buckets.push_back(&Bucket(pool, 0, index, 0));
      Fill(*buckets.back(), 10);
    }
    ren_ParticleBatch = 1; // on before the first view is told
    ren_ParticleMerge = 1;
    device->features |= scfa::gal::kGpuFeatureShadingRates;
    particlemerge::Techniques built = particlemerge::BuiltTechniques();
    built.coarse = true;
    std::vector<CoarseShading> rates;
    device->onDraw = [&rates, record = device->onDraw](const IndexedDraw& draw) {
      record(draw);
      rates.push_back(draw.coarse);
    };
    const auto look = [&](const std::uint32_t width, const std::uint32_t height) {
      device->viewport[0] = width;
      device->viewport[1] = height;
      BindParticleTrimView();
    };
    const auto table = [&](const float steps) {
      std::vector<float> together;
      for (const std::size_t index : {2U, 0U, 1U}) {
        std::vector<float> one(kFloats);
        const particletrim::Shape shape = particletrim::FindShape(files[index], particletrim::Shown::Alpha, {});
        particletrim::WriteShape(&shape, one.data(), steps);
        together.insert(together.end(), one.begin(), one.end());
      }
      return together;
    };
    float at = 1.0f;
    const auto drawn = [&] {
      Prepare(buckets, 1, at += 1.0f);
      EXPECT_EQ(DrawTrimmed(buckets), Sequence(0, 30));
      EXPECT_EQ(tables.size(), 1U);
      rates.erase(rates.begin(), rates.end() - 1);
      return std::pair(rates.back(), tables.back());
    };
    using Drawn = std::pair<CoarseShading, std::vector<float>>;

    look(3840U, 2160U);
    EXPECT_TRUE(ParticleCoarseWanted());
    EXPECT_EQ(drawn(), Drawn(CoarseShading::Off, table(0.0f))) << "not built yet";
    particlemerge::SetBuiltTechniques(built);
    EXPECT_EQ(drawn(), Drawn(CoarseShading::Drawn, table(6.0f)));
    EXPECT_EQ(drawn().first, CoarseShading::Drawn) << "each draw says so anew";

    look(1920U, 1080U); // a small second view
    EXPECT_TRUE(ParticleCoarseWanted()) << "the effect isn't built anew for it";
    EXPECT_EQ(drawn(), Drawn(CoarseShading::Off, table(0.0f)));
    look(3840U, 2160U);
    ren_ParticleCoarseSteps = 12.0f;
    EXPECT_EQ(drawn(), Drawn(CoarseShading::Drawn, table(12.0f)));
    ren_ParticleCoarseSteps = 6.0f;
    ren_ParticleCoarse = false;
    EXPECT_EQ(drawn(), Drawn(CoarseShading::Off, table(0.0f)));
    ren_ParticleCoarse = true;
    device->features = scfa::gal::kGpuFeatureEffectTextureList;
    EXPECT_FALSE(ParticleCoarseWanted()) << "the card shades every pixel";
    EXPECT_EQ(drawn().first, CoarseShading::Off);
    ren_ParticleMerge = 0;
    device->features |= scfa::gal::kGpuFeatureShadingRates;
    EXPECT_FALSE(ParticleCoarseWanted());
    look(640U, 480U); // the next test's
  }

  TEST_F(
    TrimmedDraw,
    AnAnimationNeedsParticlesWithTheSameFrames
  )
  {
    Pool pool(8);
    SParticleRenderBucket& bucket = Bucket(pool, 3, 0, 1);
    const auto add = [&](const float width, const float height, const float strip) {
      const std::size_t before = bucket.pendingParticles.size();
      Fill(bucket, 5);
      for (std::size_t index = before; index < bucket.pendingParticles.size(); ++index) {
        SWorldParticle& particle = bucket.pendingParticles[index];
        particle.mValue1 = width;
        particle.mValue3 = height;
        particle.mTextureSelection = strip;
      }
    };
    add(0.25f, 0.5f, 0.5f);
    add(0.25f, 0.5f, 0.0f);
    Prepare({&bucket}, 1, 1.0f);
    EXPECT_EQ(bucket.frames.frames, (particletrim::Frames{4U, 2U}));
    EXPECT_EQ(DrawTrimmed({&bucket}), Sequence(0, 10));
    EXPECT_EQ(corners, (std::vector<std::uint32_t>{8U}));
    ASSERT_EQ(tables.size(), 1U);
    EXPECT_EQ(tables[0], TableOf(0U, particletrim::Shown::Both, {4U, 2U}));

    add(0.5f, 0.5f, 0.0f);
    Prepare({&bucket}, 1, 2.0f);
    EXPECT_EQ(Draw({&bucket}, 1).size(), 15U * kInstance);
    EXPECT_EQ(corners.back(), 4U) << "one shape can't hold for both";
  }

  /**
   * The game's own world of particles, with the effect among the device's.
   */
  class WorldParticles : public ParticleDraw
  {
  protected:
    void SetUp() override
    {
      ParticleDraw::SetUp();
      ren_LargeParticlePools = false;
      efx_ParticleWaterSurface = 0.0f;
      D3D_GetDevice()->mResources.mEffects.push_back(&effect);
    }

    void TearDown() override
    {
      sWorldParticles.ClearRenderBuckets();
      DestroyWorldParticlesSingleton();
      DestroySharedTrailQuadIndexSheet();
      D3D_GetDevice()->mResources.mEffects.clear();
      ren_LargeParticlePools = mLargePools;
      efx_ParticleWaterSurface = mWaterSurface;
      ParticleDraw::TearDown();
    }

    static void Add(
      const int count,
      const int first,
      const float sortOrder,
      const int blendMode
    )
    {
      for (int index = 0; index < count; ++index) {
        SWorldParticle particle = Particle(first + index);
        particle.mSortOrder = sortOrder;
        particle.mBlendMode = static_cast<SWorldParticle::BlendMode>(blendMode);
        particle.mTypeTag.assign_owned("Test");
        sWorldParticles.AddWorldParticle(particle, nullptr);
      }
    }

  private:
    const bool mLargePools = ren_LargeParticlePools;
    const float mWaterSurface = efx_ParticleWaterSurface;
  };

  TEST_F(
    WorldParticles,
    EachPassDrawsItsOwnParticlesWithBothWays
  )
  {
    for (const int batch : {0, 1}) {
      SCOPED_TRACE("ren_ParticleBatch " + std::to_string(batch));
      sWorldParticles.ClearRenderBuckets();
      ren_ParticleBatch = batch;
      Add(3, 1, -1.0f, 0);  // under the water
      Add(3, 101, 1.0f, 3); // above it
      Add(3, 201, 2.0f, 0); // above it, in front of those
      Add(3, 301, 1.0f, 5); // these bend what is behind them
      Add(2, 104, 1.0f, 3);
      const auto drawn = [&](const auto& pass) {
        sent.clear();
        techniques.clear();
        pass();
        return std::pair{IdsOf(sent), techniques};
      };
      using Drawn = std::pair<std::vector<int>, std::vector<std::string>>;
      EXPECT_EQ(
        drawn([] {
        (void)sWorldParticles.RenderEffects(nullptr, 1, 0, 1, 0.0f);
      }),
        (Drawn{{1, 2, 3}, {"Test_ALPHABLEND"}})
      );
      EXPECT_EQ(
        drawn([] {
        (void)sWorldParticles.RenderEffects(nullptr, 0, 0, 1, 0.0f);
      }),
        (Drawn{{101, 102, 103, 104, 105, 201, 202, 203}, {"Test_ADD", "Test_ALPHABLEND"}})
      );
      EXPECT_EQ(
        drawn([] {
        sWorldParticles.RenderRefractingEffects(nullptr, 1, 0.0f, {});
      }),
        (Drawn{{301, 302, 303}, {"Test_REFRACT"}})
      );
    }
  }

  TEST_F(
    WorldParticles,
    TheWorldsOwnBuffersHoldTwoHundredEach
  )
  {
    Add(1, 1, 1.0f, 0);
    ASSERT_FALSE(sWorldParticles.PooledBuffers().empty());
    for (const ParticleBuffer* const buffer : sWorldParticles.PooledBuffers()) {
      ASSERT_EQ(buffer->Size(), kBufferSize);
    }
  }

  TEST_F(
    WorldParticles,
    TheOriginalPoolStaysFixedEvenIfTheSettingChanges
  )
  {
    sWorldParticles.Init();
    ren_LargeParticlePools = true;
    ASSERT_EQ(sWorldParticles.PooledBuffers().size(), 400U);
    for (int index = 0; index < 400; ++index) {
      ASSERT_NE(sWorldParticles.AcquireParticleBuffer(), nullptr);
    }
    EXPECT_EQ(sWorldParticles.AcquireParticleBuffer(), nullptr);
  }

  TEST_F(
    WorldParticles,
    TheLargePoolGrowsOnlyWhenEmptyAndReusesItsExtraBuffers
  )
  {
    ren_LargeParticlePools = true;
    sWorldParticles.Init();
    ren_LargeParticlePools = false;
    const auto& owned = sWorldParticles.PooledBuffers();
    constexpr int initial = CWorldParticles::kLargePooledParticleBufferCount;
    ASSERT_EQ(owned.size(), initial);
    ParticleBuffer* const first = sWorldParticles.AcquireParticleBuffer();
    ASSERT_NE(first, nullptr);
    ASSERT_NE(first->Lock(1), nullptr);
    first->UnlockInstanceBuffer();
    for (int index = 1; index < initial; ++index) {
      ASSERT_NE(sWorldParticles.AcquireParticleBuffer(), nullptr);
    }
    ASSERT_EQ(owned.size(), initial);

    ParticleBuffer* const extra = sWorldParticles.AcquireParticleBuffer();
    ASSERT_NE(extra, nullptr);
    EXPECT_EQ(owned.size(), initial + 1);
    EXPECT_EQ(owned.back(), extra);
    EXPECT_EQ(extra->Size(), kBufferSize);
    ASSERT_NE(extra->Lock(1), nullptr);
    extra->UnlockInstanceBuffer();
    EXPECT_NE(first->Instances(), extra->Instances());
    EXPECT_EQ(first->mQuadVertexBuffer, extra->mQuadVertexBuffer);
    EXPECT_EQ(first->mQuadIndexBuffer, extra->mQuadIndexBuffer);
    sWorldParticles.ReleaseParticleBuffer(extra);
    EXPECT_EQ(sWorldParticles.AcquireParticleBuffer(), extra);
    EXPECT_EQ(owned.size(), initial + 1);

    constexpr int limit = CWorldParticles::kMaxPooledParticleBufferCount;
    for (int index = initial + 1; index < limit; ++index) {
      ASSERT_NE(sWorldParticles.AcquireParticleBuffer(), nullptr);
    }
    EXPECT_EQ(sWorldParticles.AcquireParticleBuffer(), nullptr);
    EXPECT_EQ(owned.size(), limit);
    extra->Reset();
    ASSERT_NE(extra->Lock(1), nullptr);
    extra->UnlockInstanceBuffer();
    EXPECT_NE(first->Instances(), extra->Instances());
    sWorldParticles.ReleaseParticleBuffer(extra);
    EXPECT_EQ(sWorldParticles.AcquireParticleBuffer(), extra);
  }

  /**
   * The game's trails, on its own buffers of a hundred segments each: `ren_TrailBatch` and what the card gets.
   */
  class WorldTrails : public WorldParticles
  {
  protected:
    void SetUp() override
    {
      WorldParticles::SetUp();
      ren_LargeParticlePools = true; // 400 buffers
      device->onDraw = [this](const IndexedDraw& draw) {
        Take(draw);
      };
    }

    void TearDown() override
    {
      WorldParticles::TearDown();
      ren_TrailBatch = mBatch;
    }

    /**
     * Trail segments with ids from `first`: the id is where they start.
     */
    void Add(
      const int count,
      const int first,
      const float life = kLife
    )
    {
      for (int index = 0; index < count; ++index) {
        SWorldTrail trail;
        trail.mStartPos = {static_cast<float>(first + index), 2.0f, 3.0f};
        trail.mEndPos = {static_cast<float>(first + index), 4.0f, 5.0f};
        trail.mLifetime = life;
        trail.mTypeTag = "TPolyTrail";
        sWorldParticles.AddTrail(trail, &mBucket);
      }
    }

    /**
     * The ids of the segments drawn in a frame, in the order the card draws them.
     */
    [[nodiscard]] const std::vector<int>& Draw(
      const float frame
    )
    {
      ids.clear();
      drawCalls = 0;
      (void)RenderTrailBucket(*mBucket, frame, false); // false when all have faded
      return ids;
    }

    std::vector<int> ids;
    int drawCalls = 0;

  private:
    void Take(
      const IndexedDraw& draw
    )
    {
      ++drawCalls;
      const auto& vertices = static_cast<const scfa::gal::recording::RecordedVertexBuffer&>(*draw.streams[0].buffer);
      const auto& indices = static_cast<const scfa::gal::recording::RecordedIndexBuffer&>(*draw.indices);
      ASSERT_LE(draw.startIndex + draw.indexCount, indices.words.size());
      for (std::uint32_t at = draw.startIndex; at < draw.startIndex + draw.indexCount; at += 6U) {
        const auto corner = static_cast<std::uint16_t>(indices.words[at]);
        ASSERT_LT(corner + 3U, draw.vertexCount);
        const std::size_t from = (static_cast<std::size_t>(draw.baseVertex) + corner) * kTrailVertex;
        ASSERT_LE(from + 4U * kTrailVertex, vertices.bytes.size());
        const int id = IdOf(vertices.bytes.data() + from);
        for (std::size_t other = 1; other < 4U; ++other) {
          ASSERT_EQ(IdOf(vertices.bytes.data() + from + other * kTrailVertex), id);
        }
        ids.push_back(id);
      }
    }

    STrailRenderBucket* mBucket = nullptr;
    const bool mBatch = ren_TrailBatch;
  };

  TEST_F(
    WorldTrails,
    MoreThanOneSheetOfSegmentsIsDrawnInTheSameOrder
  )
  {
    ren_TrailBatch = true;
    Add(250, 1, 5.0f); // these go first, and leave the third buffer half used
    Add(150, 251);
    const std::vector<int> few = Draw(0.0f);
    EXPECT_EQ(few.size(), 400U);
    EXPECT_EQ(drawCalls, 1);
    Add(33000, 401); // the sheet grows, and two more follow
    std::vector<int> gathered = Draw(1.0f);
    EXPECT_EQ(gathered.size(), 33400U);
    EXPECT_EQ(drawCalls, 3); // of 16,384 segments at most
    ren_TrailBatch = false;
    EXPECT_TRUE(Draw(1.0f) == gathered);
    EXPECT_EQ(drawCalls, 334);

    ren_TrailBatch = true;
    gathered = Draw(20.0f);
    EXPECT_EQ(gathered.size(), 33150U) << "the short-lived ones are gone";
    ren_TrailBatch = false;
    EXPECT_TRUE(Draw(20.0f) == gathered);
  }

  TEST_F(
    WorldTrails,
    SwitchedOnLaterItWaitsForTheTrailsWithoutACopy
  )
  {
    ren_TrailBatch = false;
    Add(150, 1, 5.0f);
    EXPECT_EQ(Draw(0.0f).size(), 150U);
    EXPECT_EQ(drawCalls, 2);

    ren_TrailBatch = true;
    Add(250, 151);
    std::vector<int> drawn = Draw(1.0f);
    std::sort(drawn.begin(), drawn.end());
    EXPECT_EQ(drawn, Sequence(1, 400));
    EXPECT_EQ(drawCalls, 4) << "a buffer that was begun before has no copy to gather from";

    drawn = Draw(20.0f);
    std::sort(drawn.begin(), drawn.end());
    EXPECT_EQ(drawn, Sequence(151, 250));
    EXPECT_EQ(drawCalls, 3) << "the second buffer still holds later segments";

    drawn = Draw(200.0f + kLife);
    EXPECT_TRUE(drawn.empty());
    Add(250, 401);
    drawn = Draw(201.0f + kLife);
    std::sort(drawn.begin(), drawn.end());
    EXPECT_EQ(drawn, Sequence(401, 250));
    EXPECT_EQ(drawCalls, 1);
  }

  TEST_F(
    WorldTrails,
    GatheredTrailsComeBackAfterTheirSheetsAreLost
  )
  {
    ren_TrailBatch = true;
    Add(300, 1);
    const std::vector<int> before = Draw(0.0f);
    ASSERT_EQ(before.size(), 300U);
    // A change of resolution: every buffer that is written at run time starts again empty.
    for (const auto& buffer : device->vertexBuffers) {
      buffer->bytes.assign(buffer->bytes.size(), scfa::gal::recording::RecordedVertexBuffer::kUnwritten);
    }
    ClearAllGatheredTrails();
    EXPECT_EQ(Draw(0.0f), before);
    EXPECT_EQ(drawCalls, 1);
  }
} // namespace

// ren_RefractionCopyRect: the frame is copied only where refracting particles are drawn, so every corner of every quad
// the vertex shader makes has to lie in the rectangle, for particles of all ages, with and without drag.
TEST(
  ParticleFrames,
  AreKnownWhileAllParticlesHaveTheSame
)
{
  using State = ParticleFrames::State;
  const auto noted = [](const std::vector<std::array<float, 3U>>& particles) {
    ParticleFrames frames;
    for (const auto& [width, height, strip] : particles) {
      SWorldParticle particle = Particle(1);
      particle.mValue1 = width;
      particle.mValue3 = height;
      particle.mTextureSelection = strip;
      frames.Note(particle);
    }
    return frames;
  };
  EXPECT_EQ(noted({}).state, State::None);
  const ParticleFrames strips = noted({{0.125f, 0.25f, 0.0f}, {0.125f, 0.25f, 0.75f}, {0.125f, 0.25f, 0.25f}});
  EXPECT_EQ(strips.state, State::Alike);
  EXPECT_EQ(strips.frames, (particletrim::Frames{8U, 4U}));
  EXPECT_EQ(noted({{1.0f / 3.0f, 1.0f, 0.0f}}).frames, (particletrim::Frames{3U, 1U}));
  EXPECT_EQ(noted({{0.25f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.0f}, {0.25f, 0.5f, 0.0f}}).state, State::Unlike);
  EXPECT_EQ(noted({{0.3f, 1.0f, 0.0f}}).state, State::Unlike) << "no whole number of frames";
  EXPECT_EQ(noted({{0.25f, 0.5f, 0.3f}}).state, State::Unlike) << "between two strips";
  EXPECT_EQ(noted({{0.25f, 0.5f, 1.0f}}).state, State::Unlike) << "past the last strip";
  EXPECT_EQ(noted({{0.25f, 0.5f, -0.5f}}).state, State::Unlike);
  EXPECT_EQ(noted({{0.0f, 1.0f, 0.0f}}).state, State::Unlike);
  EXPECT_EQ(noted({{-0.5f, 1.0f, 0.0f}}).state, State::Unlike);
}

TEST_F(
  ParticleTest,
  RefractingParticlesStayInsideTheirCover
)
{
  constexpr int kWidth = 3840;
  constexpr int kHeight = 2160;
  // looks along z from 100 behind the origin
  constexpr float kToClip[16] = {1.2f, 0, 0, 0, 0, 2.1f, 0, 0, 0, 0, 1, 1, 0, 0, 0, 100};
  constexpr float kEye[3] = {0.0f, 0.0f, -100.0f};
  std::mt19937 random(5U);
  const auto dice = [&random](const float low, const float high) {
    return std::uniform_real_distribution<float>(low, high)(random);
  };
  int corners = 0;
  int outside = 0;
  int cut = 0;
  int empty = 0;
  int views = 0;
  for (int round = 0; round < 60; ++round) {
    Pool pool(3);
    SParticleRenderBucket& bucket = pool.Bucket();
    bucket.blendMode = 5;
    bucket.tag.assign_owned(round % 3 == 0 ? "TRampFlat" : "TRamp");
    bucket.dragEnabled = round % 2 == 0;
    const bool flat = round % 3 == 0;
    std::vector<SWorldParticle> made;
    const float place[3] = {dice(-150.0f, 150.0f), dice(-90.0f, 90.0f), dice(-60.0f, 200.0f)};
    // Four times new particles, the first of which are gone by the last: buffers go back and are taken again.
    for (int wave = 0; wave < 4; ++wave) {
      const float tick = static_cast<float>(wave) * 40.0f;
      const int count = wave == 1 ? 150 : 90;
      for (int index = 0; index < count; ++index) {
        SWorldParticle particle = Particle(made.empty() ? 1 : static_cast<int>(made.size()) + 1, dice(5.0f, 70.0f));
        particle.mPos = {place[0] + dice(-5.0f, 5.0f), place[1] + dice(-5.0f, 5.0f), place[2] + dice(-5.0f, 5.0f)};
        particle.mDir = {dice(-0.3f, 0.3f), dice(-0.3f, 0.3f), dice(-0.3f, 0.3f)};
        particle.mAccel = {dice(-0.01f, 0.01f), dice(-0.01f, 0.01f), dice(-0.01f, 0.01f)};
        particle.mResistance = index % 9 == 0 ? 0.0f : std::pow(10.0f, dice(-3.0f, 0.5f));
        particle.mInterop = dice(0.0f, 1.0f);
        particle.mBeginSize = dice(0.0f, 3.0f);
        particle.mEndSize = dice(0.0f, 6.0f);
        bucket.pendingParticles.push_back(particle);
        particle.mInterop += tick; // as the upload does
        made.push_back(particle);
      }
      (void)PrepareParticleBucket(bucket, tick);
      ASSERT_TRUE(bucket.pendingParticles.empty());
      for (const float time : {tick + 0.4f, tick + 13.7f, tick + 39.9f}) {
        ScreenCover cover(kToClip, kEye);
        CoverRefractingBucket(bucket, time, cover);
        const ScreenRect rect = cover.Pixels(0, 0, kWidth, kHeight);
        ++views;
        empty += rect.Empty() ? 1 : 0;
        cut += !rect.Empty() && !(rect == ScreenRect{0, 0, kWidth, kHeight}) ? 1 : 0;
        for (const SWorldParticle& p : made) {
          const double t = static_cast<double>(time) - p.mInterop;
          if (t / p.mLifetime >= 1.0) {
            continue;
          }
          const double drag = p.mResistance;
          const double inverse = drag != 0.0 ? 1.0 / drag : 0.0;
          const auto middle = [&](const double from, const double speed, const double push) {
            return bucket.dragEnabled
              ? (inverse * inverse * push - inverse * speed) * (std::exp(-drag * t) - 1.0) + inverse * push * t + from
              : from + speed * t + 0.5 * push * t * t;
          };
          const double size = p.mBeginSize + (p.mEndSize - p.mBeginSize) / p.mLifetime * t;
          const double turn = dice(0.0f, 6.28f);
          for (int corner = 0; corner < 4; ++corner) {
            const double angle = turn + corner * 1.5707963267948966;
            const double across = std::cos(angle) * 1.4142135623730951 * size;
            const double other = std::sin(angle) * 1.4142135623730951 * size;
            const double x = middle(p.mPos.x, p.mDir.x, p.mAccel.x) + across;
            const double y = middle(p.mPos.y, p.mDir.y, p.mAccel.y) + (flat ? 0.0 : other);
            const double w = middle(p.mPos.z, p.mDir.z, p.mAccel.z) + (flat ? other : 0.0) + 100.0;
            const double right = x * kToClip[0] / w;
            const double up = y * kToClip[5] / w;
            if (w <= 0.0 || std::fabs(right) > 1.0 || std::fabs(up) > 1.0) {
              continue;
            }
            ++corners;
            const double pixelX = (right * 0.5 + 0.5) * kWidth;
            const double pixelY = (0.5 - up * 0.5) * kHeight;
            outside += pixelX < rect.left || pixelX > rect.right || pixelY < rect.top || pixelY > rect.bottom ? 1 : 0;
          }
        }
      }
    }
  }
  EXPECT_EQ(outside, 0);
  EXPECT_GT(corners, 100000);
  EXPECT_GT(cut, views / 4);
  EXPECT_GT(empty, 10);
}

TEST_F(
  ParticleTest,
  RefractingParticlesCoverNothingWithoutAnyAndAllWhenUnknown
)
{
  constexpr float kToClip[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 100};
  constexpr float kEye[3] = {0.0f, 0.0f, -100.0f};
  const auto coverOf = [&](SParticleRenderBucket& bucket, const float time) {
    ScreenCover cover(kToClip, kEye);
    CoverRefractingBucket(bucket, time, cover);
    return cover;
  };
  Pool pool(2);
  SParticleRenderBucket& bucket = pool.Bucket();
  bucket.blendMode = 5;
  bucket.tag.assign_owned("TRamp");
  EXPECT_TRUE(coverOf(bucket, 0.0f).Pixels(0, 0, 100, 100).Empty());

  SWorldParticle particle = Particle(1, 10.0f);
  particle.mPos = {0.0f, 0.0f, 0.0f};
  particle.mDir = {0.0f, 0.0f, 0.0f};
  particle.mAccel = {0.0f, 0.0f, 0.0f};
  particle.mInterop = 0.0f;
  particle.mBeginSize = 1.0f;
  particle.mEndSize = 1.0f;
  bucket.pendingParticles.push_back(particle);
  ASSERT_TRUE(PrepareParticleBucket(bucket, 0.0f));
  EXPECT_FALSE(coverOf(bucket, 5.0f).IsWholeView());
  EXPECT_FALSE(coverOf(bucket, 5.0f).Pixels(0, 0, 100, 100).Empty());
  EXPECT_TRUE(coverOf(bucket, 10.5f).Pixels(0, 0, 100, 100).Empty());

  // the estimate of the low-resolution path dropping its copies leaves these alone
  ReleaseParticleEstimates();
  EXPECT_FALSE(coverOf(bucket, 5.0f).IsWholeView());

  bucket.tag.assign_owned("TRampAlign"); // reads the frame at a place that isn't its own
  EXPECT_TRUE(coverOf(bucket, 5.0f).IsWholeView());

  SParticleRenderBucket& unknown = pool.Bucket();
  unknown.tag.assign_owned("TRamp"); // drawn another way, so nothing was kept of its particles
  AddPending(unknown, 3);
  ASSERT_TRUE(PrepareParticleBucket(unknown, 0.0f));
  EXPECT_TRUE(coverOf(unknown, 5.0f).IsWholeView());
}
