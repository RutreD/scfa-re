// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleRenderBuckets.h"

#include <utility>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/particles/BeamRenderHelpers.h"
#include "moho/particles/CParticleTextureCountedPtr.h"
#include "moho/particles/CWorldParticles.h"
#include "moho/particles/PackedParticles.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleLowRes.h"
#include "moho/particles/ParticleMerge.h"
#include "moho/particles/ParticleRenderWorkItem.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/particles/SWorldBeam.h"
#include "moho/particles/SWorldParticle.h"
#include "moho/particles/SWorldTrail.h"
#include "moho/particles/TrailGather.h"
#include "moho/render/EffectCover.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/render/ID3DVertexSheet.h"
#include "moho/render/ID3DVertexStream.h"
#include "moho/render/ScreenCover.h"
#include "moho/render/SParticleBuffer.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/VertexBuffer.hpp"
#include "scfa/gal/VertexBufferContext.hpp"
#include "scfa/gal/backends/common/DynamicResolution.h"
#include "moho/console/CConCommand.h"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/PipelineDefer.h"
#include "moho/render/GpuPathSettings.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace
{
  constexpr std::int32_t kTrailVerticesPerSegment = 4;
  constexpr std::int32_t kTrailIndicesPerSegment = 6;
  constexpr std::int32_t kSharedTrailQuadCapacity = 0x4000;
  constexpr std::int32_t kTriangleListPrimitiveType = 4;

  /**
   * Returns the max trail-segment capacity lane from one pooled trail-segment
   * render buffer.
   */
  [[nodiscard]] std::uint32_t GetTrailSegmentBufferMaxSegments(
    const moho::STrailSegmentBuffer& segmentBuffer
  ) noexcept
  {
    return segmentBuffer.maxSegments;
  }

  bool ren_TrailCopyWritten = true;

  moho::TConVar<bool> gTConVar_ren_TrailCopyWritten(
    "ren_TrailCopyWritten",
    "Direct3D 12 / Vulkan: a buffer of trails has only its filled part copied for each frame that draws it (1, the "
    "default), or all of it (0). Taken up as a buffer is filled anew. The picture is the same.",
    &ren_TrailCopyWritten
  );

  /**
   * Locks one trail-segment vertex-stream range from start vertex `0` and
   * stores the mapped pointer on the pooled segment buffer lane.
   */
  void* LockTrailSegmentVertexRangeFromStart(
    moho::STrailSegmentBuffer& segmentBuffer,
    const std::int32_t segmentCount
  )
  {
    moho::ID3DVertexStream* const vertexStream = segmentBuffer.vertexSheet->GetVertStream(0U);
    // Added in our engine implementation: the segments go in one behind the other, and a draw reads only those.
    moho::ID3DVertexStream::BufferHandle buffer;
    if (
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      device != nullptr && vertexStream->GetBuffer(buffer).get() != nullptr
    ) {
      device->CopyWrittenOnly(*buffer, ren_TrailCopyWritten);
    }
    void* const mappedRange = vertexStream->Lock(0, 4 * segmentCount, false, true);
    segmentBuffer.mappedVertexData = mappedRange;
    return mappedRange;
  }

  /**
   * Locks one trail-segment vertex-stream subrange and stores the mapped
   * pointer on the pooled segment buffer lane.
   */
  void* LockTrailSegmentVertexRangeSubspan(
    moho::STrailSegmentBuffer& segmentBuffer,
    const std::int32_t startSegmentIndex,
    const std::int32_t segmentCount
  )
  {
    moho::ID3DVertexStream* const vertexStream = segmentBuffer.vertexSheet->GetVertStream(0U);
    void* const mappedRange = vertexStream->Lock(4 * startSegmentIndex, 4 * segmentCount, true, false);
    segmentBuffer.mappedVertexData = mappedRange;
    return mappedRange;
  }

  /**
   * Draws one trail segment batch from a pooled trail-segment vertex sheet by
   * binding shared quad indices and issuing one triangle-list draw call.
   */
  void DrawTrailSegmentBatch(
    const moho::STrailSegmentBuffer& segmentBuffer,
    const std::int32_t segmentCount,
    const std::int32_t startSegmentIndex
  )
  {
    if (segmentCount <= 0) {
      return;
    }

    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    moho::ID3DIndexSheet* const sharedTrailIndexSheet = moho::GetSharedTrailQuadIndexSheet();
    if (device == nullptr || sharedTrailIndexSheet == nullptr) {
      return;
    }

    moho::SD3DVertexRange vertexSheetView{};
    vertexSheetView.sheet = segmentBuffer.vertexSheet;
    vertexSheetView.startVertex = 0;
    vertexSheetView.baseVertex = kTrailVerticesPerSegment * startSegmentIndex;
    vertexSheetView.endVertex = (kTrailVerticesPerSegment * segmentCount) - 1;

    moho::SD3DIndexRange indexSheetView{};
    indexSheetView.sheet = sharedTrailIndexSheet;
    indexSheetView.startIndex = kTrailIndicesPerSegment * (kSharedTrailQuadCapacity - segmentCount);
    indexSheetView.indexCount = kTrailIndicesPerSegment * segmentCount;

    std::int32_t primitiveType = kTriangleListPrimitiveType;
    (void)device->DrawTriangleList(&vertexSheetView, &indexSheetView, &primitiveType);
  }

  [[nodiscard]] bool AppendInterval(
    moho::SParticleRenderWorkItem& workItem,
    const float beginFrame,
    const float lifeFrames
  )
  {
    // `fa::vector<SParticleRenderInterval>::push_back`.
    const moho::SParticleRenderInterval intervalValue{beginFrame, lifeFrames};
    workItem.mIntervals.push_back(intervalValue);
    return true;
  }

  /**
   * One vertex of a trail ribbon quad, 13 floats wide. Four of these are
   * emitted per `SWorldTrail`: the two ribbon ends, each duplicated for the two
   * sides of the ribbon, which the two sides distinguish by the sign of
   * `tangent` and by `texV`.
   */
  struct STrailVertex
  {
    moho::math::Vector3<float> position; // the ribbon end this vertex sits on
    moho::math::Vector3<float> tangent;  // that end's tangent, negated on one side
    float age = 0.0f;                    // that end's age in frames
    float lifetime = 0.0f;               // SWorldTrail::mLifetime
    float texU = 0.0f;                   // that end's texture coordinate
    float size = 0.0f;                   // SWorldTrail::mSize
    float reserved = 0.0f;               // always zero
    float texV = 0.0f;                   // 1 on the negated side, 0 on the other
    float emitterAge = 0.0f;             // SWorldTrail::mEmitterAge
  };

  static_assert(sizeof(STrailVertex) == 0x34, "STrailVertex size must be 0x34");

  /**
   * Vertices emitted per trail segment: two ribbon ends, two sides each.
   */
  inline constexpr std::size_t kTrailSegmentVertexCount = 4U;

  /**
   * Expands one trail segment into its four ribbon vertices. vertex 0 : start end, negated tangent, texV 1 vertex 1 :
   * end end,   negated tangent, texV 1 vertex 2 : end end,   plain tangent,   texV 0 vertex 3 : start end.
   */
  void PackTrailSegmentQuadVertices(
    STrailVertex* const outVertices,
    const moho::SWorldTrail& trail
  )
  {
    const auto emit = [&trail, outVertices](
                        const std::size_t index,
                        const moho::math::Vector3<float>& position,
                        const moho::math::Vector3<float>& tangent,
                        const float age,
                        const float texU,
                        const float texV
                      ) noexcept {
      STrailVertex& vertex = outVertices[index];
      vertex.position = position;
      vertex.tangent = tangent;
      vertex.age = age;
      vertex.lifetime = trail.mLifetime;
      vertex.texU = texU;
      vertex.size = trail.mSize;
      vertex.reserved = 0.0f;
      vertex.texV = texV;
      vertex.emitterAge = trail.mEmitterAge;
    };

    const moho::math::Vector3<float> startTangent = trail.mStartTangent;
    const moho::math::Vector3<float> endTangent = trail.mEndTangent;
    const moho::math::Vector3<float> negatedStartTangent{-startTangent.x, -startTangent.y, -startTangent.z};
    const moho::math::Vector3<float> negatedEndTangent{-endTangent.x, -endTangent.y, -endTangent.z};

    emit(0U, trail.mStartPos, negatedStartTangent, trail.mStartAge, trail.mTexCoordStart, 1.0f);
    emit(1U, trail.mEndPos, negatedEndTangent, trail.mEndAge, trail.mTexCoordEnd, 1.0f);
    emit(2U, trail.mEndPos, endTangent, trail.mEndAge, trail.mTexCoordEnd, 0.0f);
    emit(3U, trail.mStartPos, startTangent, trail.mStartAge, trail.mTexCoordStart, 0.0f);
  }

} // namespace

namespace moho
{
  /**
   * Initializes one particle render bucket key/runtime lane from one world
   * particle payload and stores owner context.
   */
  SParticleRenderBucket* InitializeParticleRenderBucketFromWorldParticle(
    SParticleRenderBucket& bucket,
    const SWorldParticle& particle,
    CWorldParticles* const owner
  )
  {
    bucket.texture0.reset();
    bucket.texture1.reset();
    bucket.tag = fa::string{};
    bucket.blendMode = 0;
    bucket.zMode = 0;
    bucket.pendingParticles.clear();
    bucket.activeWorkItems.clear();
    bucket.owner = owner;

    bucket.dragEnabled = particle.mDragEnabled;

    CParticleTexture::TextureResourceHandle texture0{};
    if (particle.mTexture.tex != nullptr) {
      particle.mTexture.tex->GetTexture(texture0);
    }
    bucket.texture0 = texture0;

    CParticleTexture::TextureResourceHandle texture1{};
    if (particle.mRampTexture.tex != nullptr) {
      particle.mRampTexture.tex->GetTexture(texture1);
    }
    bucket.texture1 = texture1;

    bucket.tag.assign(particle.mTypeTag, 0U, fa::string::npos);
    bucket.blendMode = std::to_underlying(particle.mBlendMode);
    bucket.zMode = std::to_underlying(particle.mZMode);
    return &bucket;
  }

  /**
   * Initializes one trail render bucket key/runtime lane from one trail payload
   * and stores owner context.
   */
  STrailRenderBucket* InitializeTrailRenderBucketFromTrail(
    STrailRenderBucket& bucket,
    const SWorldTrail& trail,
    CWorldParticles* const owner
  )
  {
    bucket.texture0.reset();
    bucket.texture1.reset();
    bucket.tag = fa::string{};
    bucket.blendMode = 0;
    bucket.renderStartIndex = 0U;
    bucket.pendingTrails.clear();
    bucket.activeWorkItems.clear();
    bucket.owner = owner;

    CParticleTexture::TextureResourceHandle texture0{};
    if (trail.mTexture.tex != nullptr) {
      trail.mTexture.tex->GetTexture(texture0);
    }
    bucket.texture0 = texture0;

    CParticleTexture::TextureResourceHandle texture1{};
    if (trail.mRampTexture.tex != nullptr) {
      trail.mRampTexture.tex->GetTexture(texture1);
    }
    bucket.texture1 = texture1;

    bucket.tag.assign_owned(trail.mTypeTag != nullptr ? trail.mTypeTag : "");
    bucket.blendMode = trail.mBlendMode;
    return &bucket;
  }

  namespace
  {
    /**
     * Added in our engine implementation (the low-resolution particle path): what the CPU needs of each uploaded
     * particle to say, per frame, which quads are large and where they are on the screen - the vertex shader's inputs
     * (position, velocity, acceleration, drag, start, size), kept beside the pooled buffer by instance index. The
     * vertex shader is still the one that decides each quad (ParticleEffectPatch.h); this is only the estimate that
     * decides whether the extra passes are worth their cost.
     */
    struct ShadowParticle
    {
      float position[3];
      float velocity[3];
      float acceleration[3];
      float drag[3]; // resistance, 1/resistance, 1/resistance^2
      float start;
      float lifetime;
      float size;
      float sizeDelta;
      float largestHalf; // the largest half size it has in its life
      float reach;       // how far from `position` it can get in its life
    };

    struct ParticleBufferShadow
    {
      std::vector<ShadowParticle> particles;
      bool hasLarge = false; // as of the last ParticleBucketLargeStats
    };

    std::unordered_map<const ParticleBuffer*, ParticleBufferShadow> sParticleShadows;
    /**
     * The refracting particles', always kept: the frame copy they read is made only around them
     * (ren_RefractionCopyRect).
     */
    std::unordered_map<const ParticleBuffer*, ParticleBufferShadow> sRefractingParticles;

    constexpr std::int32_t kRefractingBlendMode = 5;

    void StoreShadow(
      ParticleBufferShadow& shadow,
      const std::size_t at,
      const SParticleInstance& particle
    )
    {
      if (shadow.particles.size() <= at) {
        shadow.particles.resize(at + 1U);
      }
      ShadowParticle& out = shadow.particles[at];
      out.position[0] = particle.posX;
      out.position[1] = particle.posY;
      out.position[2] = particle.posZ;
      out.velocity[0] = particle.dirX;
      out.velocity[1] = particle.dirY;
      out.velocity[2] = particle.dirZ;
      out.acceleration[0] = particle.accelX;
      out.acceleration[1] = particle.accelY;
      out.acceleration[2] = particle.accelZ;
      out.drag[0] = particle.resistance;
      out.drag[1] = particle.inverseResistance;
      out.drag[2] = particle.inverseResistanceSq;
      out.start = particle.interop;
      out.lifetime = particle.lifetime;
      out.size = particle.beginSize;
      out.sizeDelta = particle.sizeDeltaPerFrame;
      const float endSize = particle.beginSize + particle.sizeDeltaPerFrame * particle.lifetime;
      out.largestHalf = std::max(std::fabs(particle.beginSize), std::fabs(endSize));
      // Without drag; drag only shortens the way.
      const float speed = std::hypot(particle.dirX, particle.dirY, particle.dirZ);
      const float acceleration = std::hypot(particle.accelX, particle.accelY, particle.accelZ);
      out.reach = (speed + 0.5f * acceleration * particle.lifetime) * particle.lifetime;
    }

    /**
     * Where the vertex shader puts the particle's middle, `t` after its start (particle.fx WorldVS).
     */
    void PlaceShadow(
      const ShadowParticle& p,
      const bool drag,
      const float t,
      float (&position)[3]
    )
    {
      if (drag) {
        const float decay = std::exp(-p.drag[0] * t) - 1.0f;
        for (int axis = 0; axis < 3; ++axis) {
          position[axis] = (p.drag[2] * p.acceleration[axis] - p.drag[1] * p.velocity[axis]) * decay +
            p.drag[1] * p.acceleration[axis] * t + p.position[axis];
        }
      } else {
        for (int axis = 0; axis < 3; ++axis) {
          position[axis] = p.position[axis] + p.velocity[axis] * t + 0.5f * p.acceleration[axis] * t * t;
        }
      }
    }
  } // namespace

  void ParticleFrames::Note(
    const SWorldParticle& particle
  ) noexcept
  {
    Note(particle.mValue1, particle.mValue3, particle.mTextureSelection);
  }

  void ParticleFrames::Note(
    const float particleWidth,
    const float particleHeight,
    const float particleStrip
  ) noexcept
  {
    if (
      state == State::Unlike ||
      (state == State::Alike && particleWidth == width && particleHeight == height && particleStrip == strip)
    ) {
      return;
    }
    // How many of `size` a texture has; 0 when it isn't a whole number.
    const auto countOf = [](const float size) {
      const float count = size > 0.0F ? std::round(1.0F / size) : 0.0F;
      const bool whole = count >= 1.0F && count <= static_cast<float>(particletrim::kMostFrames) &&
        std::fabs(count * size - 1.0F) < 1.0e-4F;
      return static_cast<std::uint16_t>(whole ? count : 0.0F);
    };
    const particletrim::Frames these{countOf(particleWidth), countOf(particleHeight)};
    const float place = particleStrip * static_cast<float>(these.down);
    const bool known = these.across != 0U && these.down != 0U && std::fabs(place - std::round(place)) < 1.0e-3F &&
      place > -0.5F && place < static_cast<float>(these.down) - 0.5F;
    if (!known || (state == State::Alike && these != frames)) {
      state = State::Unlike;
      return;
    }
    width = particleWidth;
    height = particleHeight;
    strip = particleStrip;
    frames = these;
    state = State::Alike;
  }

  void ForgetParticleEstimate(const ParticleBuffer& particleBuffer);
  void GatheredParticlesChanged(const SParticleRenderBucket& bucket);
  void ForgetGatheredParticles(const SParticleRenderBucket& bucket);

  int ren_ParticleLinearUpload = 1;

  TConVar<int> gTConVar_ren_ParticleLinearUpload(
    "ren_ParticleLinearUpload",
    "Consume pending particle uploads without repeatedly moving the remaining vector. "
    "1 (the default) enables linear consumption; 0 keeps the original per-batch erase. "
    "Sampled once per upload call. Render-only; does not change particle pool limits.",
    &ren_ParticleLinearUpload
  );

  namespace
  {
    /**
     * Added in our engine implementation: consume a bucket linearly instead of
     * moving its whole remaining vector after every 200-particle upload. The
     * public one-batch entry point uses the same guard and keeps its
     * consumed-prefix contract.
     */
    struct ParticlePendingCursor
    {
      fa::vector<SWorldParticle>& particles;
      /**
       * Capture the switch once: a callback cannot change cursor semantics mid-call.
       */
      const bool linearUpload;
      std::size_t consumed = 0U;

      /**
       * Vector3<float> is trivially copyable (moho/math/Vector3.h), so only the
       * owning members can make a particle move throw: they are checked here.
       */
      static_assert(
        std::is_nothrow_move_assignable_v<decltype(SWorldParticle::mTexture)> &&
          std::is_nothrow_move_assignable_v<decltype(SWorldParticle::mRampTexture)> &&
          std::is_nothrow_move_assignable_v<decltype(SWorldParticle::mTypeTag)> &&
          std::is_nothrow_destructible_v<SWorldParticle> &&
          std::is_same_v<decltype(SWorldParticle::mPos), moho::math::Vector3<float>> &&
          std::is_same_v<decltype(SWorldParticle::mDir), moho::math::Vector3<float>> &&
          std::is_same_v<decltype(SWorldParticle::mAccel), moho::math::Vector3<float>>,
        "a particle member's move or destructor can throw, or a vector member changed type"
      );

      ~ParticlePendingCursor() noexcept
      {
        if (consumed != 0U) {
          (void)particles.erase(particles.begin(), particles.begin() + consumed);
        }
      }

      [[nodiscard]] std::size_t Left() const noexcept
      {
        return particles.size() - consumed;
      }

      void Read(
        const std::size_t index,
        SParticleInstance& instance
      ) const noexcept
      {
        PackParticle(particles[consumed + index], instance);
      }

      void Consume(
        const std::size_t count
      ) noexcept
      {
        const std::size_t end = consumed + count;
        // A short remaining tail is no more work to move than this batch was
        // to upload. Keep the original erase path there. Across the whole
        // call these moves total at most the number of uploaded particles.
        if (!linearUpload || particles.size() - end <= count) {
          (void)particles.erase(particles.begin(), particles.begin() + end);
          consumed = 0U;
          return;
        }
        // Keep the batch's texture references and tag allocations released
        // before Unlock, as with the old per-batch erase. Only empty
        // payload storage remains until the guard compacts once on exit.
        for (std::size_t index = consumed; index < consumed + count; ++index) {
          auto& particle = particles[index];
          particle.mTexture.reset();
          particle.mRampTexture.reset();
          particle.mTypeTag = fa::string{};
        }
        consumed += count;
      }

      void Discard() noexcept
      {
        particles.clear();
        consumed = 0U;
      }
    };

    /**
     * Added in our engine implementation (`wld_BeatAhead`): the same for the packed runs, one of them at a time.
     */
    struct PackedRunCursor
    {
      std::vector<PackedParticleRun>& runs;
      std::size_t done = 0U; // how many of them are through

      ~PackedRunCursor()
      {
        runs.erase(runs.begin(), runs.begin() + static_cast<std::ptrdiff_t>(done));
      }

      [[nodiscard]] std::size_t Left() const noexcept
      {
        return done < runs.size() ? runs[done].count : 0U;
      }

      void Read(
        const std::size_t index,
        SParticleInstance& instance
      ) const noexcept
      {
        instance = runs[done].packed->instances[runs[done].first + index];
      }

      void Consume(
        const std::size_t count
      ) noexcept
      {
        PackedParticleRun& run = runs[done];
        run.first += static_cast<std::uint32_t>(count);
        run.count -= static_cast<std::uint32_t>(count);
        if (run.count == 0U) {
          ++done;
        }
      }

      void Discard() noexcept
      {
        done = runs.size();
      }
    };

    template <class Source>
    void UploadPendingParticleRangeIntoWorkItem(
      SParticleRenderWorkItem& workItem,
      const float frameDelta,
      Source& pending,
      const bool refracting,
      ParticleFrames& frames
    )
    {
      const std::size_t pendingCount = pending.Left();
      if (pendingCount == 0U) {
        return;
      }

      const std::size_t intervalCount = workItem.mIntervals.size();

      std::size_t maxUploadCount = pendingCount;
      if (workItem.mIntervalCapacityHint > intervalCount) {
        maxUploadCount =
          std::min(maxUploadCount, static_cast<std::size_t>(workItem.mIntervalCapacityHint) - intervalCount);
      } else {
        maxUploadCount = 0U;
      }

      if (maxUploadCount == 0U) {
        return;
      }

      auto* const particleBuffer = static_cast<ParticleBuffer*>(workItem.mParticleBuffer);
      if (particleBuffer == nullptr) {
        pending.Discard();
        workItem.mIntervalCursor = 0U;
        workItem.mRenderStartIndex = 0U;
        workItem.mIntervals.clear();
        return;
      }

      ParticleBuffer::Instanced* lockedInstances = nullptr;
      if (workItem.mRenderStartIndex != 0U) {
        lockedInstances =
          particleBuffer->Lock(static_cast<int>(workItem.mRenderStartIndex), static_cast<int>(maxUploadCount));
      } else {
        lockedInstances = particleBuffer->Lock(static_cast<int>(maxUploadCount));
      }

      if (lockedInstances == nullptr) {
        pending.Discard();
        workItem.mIntervalCursor = 0U;
        workItem.mRenderStartIndex = 0U;
        workItem.mIntervals.clear();
        return;
      }

      // The copy for the large-quad estimate is made only while the low-resolution path can use it (a viewport below
      // ren_ParticleLowResMinViewport, the usual one, or the path off, never takes it).
      ParticleBufferShadow* const bufferShadow =
        particlelowres::EstimateWanted() ? &sParticleShadows[particleBuffer] : nullptr;
      ParticleBufferShadow* const refractingShadow = refracting ? &sRefractingParticles[particleBuffer] : nullptr;
      const std::size_t firstInstance = workItem.mRenderStartIndex;
      for (std::size_t index = 0U; index < maxUploadCount; ++index) {
        // Worked out beside the card's memory, which may be slow to read back.
        SParticleInstance instance;
        pending.Read(index, instance);
        instance.interop += frameDelta;
        frames.Note(instance.value1, instance.value3, instance.textureSelection);
        if (bufferShadow != nullptr) {
          StoreShadow(*bufferShadow, firstInstance + index, instance);
        }
        if (refractingShadow != nullptr) {
          StoreShadow(*refractingShadow, firstInstance + index, instance);
        }
        (void)AppendInterval(workItem, instance.interop, instance.lifetime);
        static_assert(sizeof(instance) == sizeof(ParticleBuffer::Instanced));
        std::memcpy(lockedInstances + index, &instance, sizeof(instance));
      }

      workItem.mRenderStartIndex += static_cast<std::uint32_t>(maxUploadCount);
      pending.Consume(maxUploadCount);
      particleBuffer->UnlockInstanceBuffer();
    }
  } // namespace

  /**
   * Returns active particle work-item buffers to the owner pool and destroys
   * the work-item objects.
   */
  void RecycleAndDestroyParticleBucketWorkItems(
    SParticleRenderBucket& bucket
  )
  {
    for (SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
      if (workItem == nullptr) {
        continue;
      }
      ForgetParticleEstimate(
        *static_cast<const ParticleBuffer*>(workItem->mParticleBuffer)
      ); // Added in our engine implementation
      bucket.owner->ReleaseParticleBuffer(static_cast<ParticleBuffer*>(workItem->mParticleBuffer));
      (void)DestroyParticleRenderWorkItem(workItem);
    }
    bucket.activeWorkItems.clear();
  }

  /**
   * Releases one particle render bucket runtime lane including key state,
   * pending payload lanes, and active work-item lanes.
   */
  void DestroyParticleRenderBucket(
    SParticleRenderBucket& bucket
  )
  {
    RecycleAndDestroyParticleBucketWorkItems(bucket);
    ForgetGatheredParticles(bucket); // Added in our engine implementation
    // The two vectors' `_Tidy`.
    bucket.activeWorkItems.tidy();
    std::vector<PackedParticleRun>().swap(bucket.pendingRuns); // as tidy() below: no destructor runs
    bucket.pendingParticles.tidy();

    bucket.tag.tidy(true, 0U);
    bucket.texture1.reset();
    bucket.texture0.reset();
  }

  /**
   * Returns active trail work-item segment buffers to the owner pool and
   * destroys the work-item objects.
   */
  void RecycleAndDestroyTrailBucketWorkItems(
    STrailRenderBucket& bucket
  )
  {
    for (SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
      if (workItem == nullptr) {
        continue;
      }
      if (bucket.owner != nullptr && workItem->mParticleBuffer != nullptr) {
        auto* const segmentBuffer = static_cast<STrailSegmentBuffer*>(workItem->mParticleBuffer);
        bucket.owner->ReleaseTrailSegmentBuffer(segmentBuffer);
      }

      ResetParticleRenderWorkItemIntervals(*workItem);
      ::operator delete(workItem);
    }
    bucket.activeWorkItems.clear();
  }

  /**
   * Releases one trail render bucket runtime lane including key state,
   * pending trail payload lanes, and active work-item lanes.
   */
  void DestroyTrailRenderBucket(
    STrailRenderBucket& bucket
  )
  {
    ForgetGatheredTrails(bucket);
    RecycleAndDestroyTrailBucketWorkItems(bucket);
    // The two vectors' `_Tidy`.
    bucket.activeWorkItems.tidy();
    bucket.pendingTrails.tidy();

    bucket.tag.tidy(true, 0U);
    bucket.texture1.reset();
    bucket.texture0.reset();
  }

  /**
   * Advances active particle work items to the target frame and compacts the
   * active lane while recycling expired entries.
   */
  void PruneExpiredParticleBucketWorkItems(
    SParticleRenderBucket& bucket,
    const float frameValue
  )
  {
    if (bucket.activeWorkItems.empty()) {
      return;
    }
    SParticleRenderWorkItem** writeIt = bucket.activeWorkItems.begin();
    for (SParticleRenderWorkItem** readIt = bucket.activeWorkItems.begin(); readIt != bucket.activeWorkItems.end();
         ++readIt) {
      SParticleRenderWorkItem* const workItem = *readIt;
      if (workItem == nullptr) {
        continue;
      }

      if (AdvanceParticleRenderWorkItemCursorToFrame(*workItem, frameValue)) {
        ForgetParticleEstimate(
          *static_cast<const ParticleBuffer*>(workItem->mParticleBuffer)
        ); // Added in our engine implementation
        bucket.owner->ReleaseParticleBuffer(static_cast<ParticleBuffer*>(workItem->mParticleBuffer));
        (void)DestroyParticleRenderWorkItem(workItem);
        continue;
      }

      *writeIt = workItem;
      ++writeIt;
    }

    // Pointer elements: dropping the tail is `erase(writeIt, end())`.
    (void)bucket.activeWorkItems.erase(writeIt, bucket.activeWorkItems.end());
  }

  namespace
  {
    /**
     * Uploads all that `pending` has, into the bucket's last work item and new ones; false without a free buffer.
     */
    template <class Source>
    bool FillParticleBucketFrom(
      SParticleRenderBucket& bucket,
      const float frameDelta,
      Source& pending
    )
    {
      const bool refracting = bucket.blendMode == kRefractingBlendMode;
      while (pending.Left() != 0U) {
        SParticleRenderWorkItem* workItem = bucket.activeWorkItems.empty() ? nullptr : bucket.activeWorkItems.back();
        if (workItem == nullptr || workItem->mIntervals.size() >= workItem->mIntervalCapacityHint) {
          ParticleBuffer* const pooledBuffer = bucket.owner->AcquireParticleBuffer();
          if (pooledBuffer == nullptr) {
            // FAF hot-patch (FA-Binary-Patches CameraPerf): the "Particle cap exceeded" log call
            // is NOPed out; the excess is still discarded.
            pending.Discard();
            return false;
          }
          workItem = static_cast<SParticleRenderWorkItem*>(::operator new(sizeof(SParticleRenderWorkItem)));
          (void)InitializeParticleRenderWorkItem(
            *workItem, static_cast<std::uint32_t>(pooledBuffer->mMaxParticles), pooledBuffer
          );
          bucket.activeWorkItems.push_back(workItem);
        }
        UploadPendingParticleRangeIntoWorkItem(*workItem, frameDelta, pending, refracting, bucket.frames);
      }
      return true;
    }
  } // namespace

  /**
   * Ensures active work items exist for pending particle payload and uploads
   * data batches until payload is consumed or pool capacity is exhausted.
   */
  bool EnsureAndFillParticleBucketWorkItems(
    SParticleRenderBucket& bucket,
    const float frameDelta
  )
  {
    if (!bucket.pendingParticles.empty() || !bucket.pendingRuns.empty()) {
      GatheredParticlesChanged(bucket); // Added in our engine implementation
    }
    if (bucket.activeWorkItems.empty()) {
      bucket.frames = {};
    }
    PackedRunCursor runs{bucket.pendingRuns};
    ParticlePendingCursor pending{bucket.pendingParticles, ren_ParticleLinearUpload > 0};
    if (!FillParticleBucketFrom(bucket, frameDelta, runs)) {
      pending.Discard();
      return false;
    }
    return FillParticleBucketFrom(bucket, frameDelta, pending);
  }

  int ren_ParticleBatch = -1;

  TConVar<int> gTConVar_ren_ParticleBatch(
    "ren_ParticleBatch",
    "Draw each particle bucket with one instanced draw: every pooled 200-particle buffer's live range is copied, "
    "in the original draw order, into a run of one instance buffer on the card, and copied again only when the "
    "particles the bucket draws change. Same particles, same order, same blending. -1 (auto, the default) turns it "
    "on where the backend has verified this path, 1 everywhere, 0 never. 2 is a check for developers: as 1, and "
    "every gathered run is compared at its draw with what the per-buffer draws would send, a difference logged.",
    &ren_ParticleBatch
  );

  bool ParticleBatchActive()
  {
    return GpuPathEnabled(ren_ParticleBatch, scfa::gal::kGpuPathParticleBatch, 0U);
  }

  int ren_ParticleVertices = -1;

  TConVar<int> gTConVar_ren_ParticleVertices(
    "ren_ParticleVertices",
    "Draw the gathered particles (ren_ParticleBatch) as plain triangles instead of one instance each: the same "
    "particles in the same order, for GPUs that take their time over each instance. -1 (auto, the default) turns it "
    "on where the backend reports such a GPU (Vulkan on Android), 1 with Direct3D 11, 12 and Vulkan, 0 never. "
    "Turning it on in a game builds the particle effect anew, with the shaders for it.",
    &ren_ParticleVertices
  );

  bool ParticleVerticesWanted()
  {
    return ParticleBatchActive() && GpuPathEnabled(ren_ParticleVertices, scfa::gal::kGpuPathParticleVertices, 0U) &&
      !ParticleAdditionsDisabled();
  }

  int ren_ParticleMerge = 1;

  TConVar<int> gTConVar_ren_ParticleMerge(
    "ren_ParticleMerge",
    "Draw gathered particle buckets (ren_ParticleBatch) that follow one another and blend alike with one instanced "
    "draw, which looks each bucket's textures up in a list: the same particles in the same order. That saves processor "
    "time and costs the card some. 1 (the default) with Direct3D 12, except while the frames wait for the card; 0 "
    "never, 3 with Direct3D 12 in every frame. 2 is as 3, with a count of buckets and draws in the log now and then. "
    "Turning it on in a game builds the particle effect anew, with the shaders for it.",
    &ren_ParticleMerge
  );

  bool ParticleMergeWanted()
  {
    if (ren_ParticleMerge <= 0 || ParticleAdditionsDisabled() || !ParticleBatchActive() || ParticleVerticesWanted()) {
      return false;
    }
    const scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    return device != nullptr && (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureEffectTextureList) != 0U;
  }

  int ren_ParticleTrim = SCFA_PLATFORM_ANDROID != 0 ? 0 : 1; // not timed on a phone's card

  TConVar<int> gTConVar_ren_ParticleTrim(
    "ren_ParticleTrim",
    "Draw gathered particles (ren_ParticleBatch) as polygons of up to eight corners round the part of their texture "
    "that shows, in place of whole squares, so the card shades fewer empty pixels. The picture stays the same. 0 "
    "(the default on Android) never, 1 (the default elsewhere) with Direct3D 11, 12 and Vulkan. The polygons are "
    "worked out in the background as textures "
    "come up; until then, and where the texture fills its square, the square is drawn. Turning it on in a game builds "
    "the particle effect anew, with the shaders for it.",
    &ren_ParticleTrim
  );

  bool ParticleTrimWanted()
  {
    if (ren_ParticleTrim <= 0 || ParticleAdditionsDisabled() || !ParticleBatchActive() || ParticleVerticesWanted()) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
    return context != nullptr && scfa::gal::UsesD3D10EffectDialect(context->mDeviceType);
  }

  bool ren_ParticleRampOnce = SCFA_PLATFORM_ANDROID == 0; // not timed on a phone's card

  TConVar<bool> gTConVar_ren_ParticleRampOnce(
    "ren_ParticleRampOnce",
    "Read the colour a particle has at its age (its ramp texture) once for each of its corners instead of for every "
    "pixel, and leave out the particles that have faded away before their end. The picture stays the same. Direct3D "
    "11, 12 and Vulkan; off by default on Android. Changing it in a game builds the particle effect anew.",
    &ren_ParticleRampOnce
  );

  bool ParticleRampWanted()
  {
    if (!ren_ParticleRampOnce || ParticleAdditionsDisabled()) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
    return context != nullptr && scfa::gal::UsesD3D10EffectDialect(context->mDeviceType);
  }

  bool ren_ParticleCoarse = true;
  float ren_ParticleCoarseSteps = 6.0f;

  TConVar<bool> gTConVar_ren_ParticleCoarse(
    "ren_ParticleCoarse",
    "Shade particles once for a block of 2x2 pixels where that can't be seen: those whose picture is soft at the size "
    "they have on the screen, as smoke, dust and glows are. Sparks and other sharp ones, and the edges of all of them, "
    "keep every pixel. On views of 5 million pixels and more (4K), with Direct3D 12 on cards that can shade in blocks, "
    "and with ren_ParticleMerge and ren_ParticleTrim on. Turning it on in a game builds the particle effect anew.",
    &ren_ParticleCoarse
  );

  TConVar<float> gTConVar_ren_ParticleCoarseSteps(
    "ren_ParticleCoarseSteps",
    "How much a particle that ren_ParticleCoarse shades in blocks may differ from one shaded for every pixel, in steps "
    "of 255, but for a few of its pixels. The default is 6; 0 shades every pixel, 1000 nearly all particles in blocks.",
    &ren_ParticleCoarseSteps
  );

  namespace
  {
    /**
     * Added in our engine implementation (`ren_ParticleCoarse`): smaller views have too few pixels to save, and there a
     * block of them is a larger part of the picture.
     */
    constexpr float kCoarseViewPixels = 5.0e6f;
    bool sCoarseView = false;     // of the pass that is drawn now
    bool sCoarseViewSeen = false; // of any so far

    /**
     * The steps of 255 that particles may change by in the pass that is drawn now; 0: every pixel is shaded.
     */
    [[nodiscard]] float CoarseSteps()
    {
      return sCoarseView && particlemerge::BuiltTechniques().coarse && ParticleCoarseWanted() ? ren_ParticleCoarseSteps
                                                                                              : 0.0f;
    }

    /**
     * While it lives, draws are shaded as coarsely as their vertex shader says.
     */
    class CoarseDraws
    {
    public:
      explicit CoarseDraws(
        scfa::gal::Device* const device
      )
        : mDevice(device)
      {
        if (mDevice != nullptr) {
          mDevice->SetCoarseShading(scfa::gal::CoarseShading::Drawn);
        }
      }
      CoarseDraws(const CoarseDraws&) = delete;
      CoarseDraws& operator=(const CoarseDraws&) = delete;
      ~CoarseDraws()
      {
        if (mDevice != nullptr) {
          mDevice->SetCoarseShading(scfa::gal::CoarseShading::Off);
        }
      }

    private:
      scfa::gal::Device* mDevice; // nullptr: every pixel is shaded
    };
  } // namespace

  bool ParticleCoarseWanted()
  {
    if (!ren_ParticleCoarse || !(ren_ParticleCoarseSteps > 0.0f) || !ParticleMergeWanted() || !ParticleTrimWanted()) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if ((device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureShadingRates) == 0U) {
      return false;
    }
    if (sCoarseViewSeen) {
      return true;
    }
    // Until a large view was drawn the window's size stands in, so that the effect is built once.
    const scfa::gal::DeviceContext* const context = device->GetDeviceContext();
    if (context == nullptr || context->GetHeadCount() <= 0) {
      return false;
    }
    const scfa::gal::Head& head = context->GetHead(0U);
    return static_cast<float>(head.mWidth) * static_cast<float>(head.mHeight) >= kCoarseViewPixels;
  }

  void BindParticleTrimView()
  {
    if (ParticleTrimWanted() && particletrim::TechniquesBuilt()) {
      D3DVIEWPORT9 viewport{};
      scfa::gal::Device::GetInstance()->GetViewport(&viewport);
      const auto width = static_cast<float>(viewport.Width);
      const auto height = static_cast<float>(viewport.Height);
      SetParticleTrimView(width, height);
      sCoarseView = width * height >= kCoarseViewPixels;
      sCoarseViewSeen = sCoarseViewSeen || sCoarseView;
    }
  }

  namespace
  {
    /**
     * Added in our engine implementation (`ren_ParticleBatch`): where a bucket's particles are, in draw order, in the
     * gathered buffer. The run is the bucket's for as long as the bucket would draw the same particles buffer by
     * buffer.
     */
    struct GatheredParticles
    {
      std::uint32_t first = 0U;
      std::uint32_t count = 0U;
      std::uint32_t round = 0U; // the store's round the run was written in; 0 for none
      std::uint32_t asked = 0U; // the store's gather that last asked for the run
      bool mirrored = false;    // `ren_ParticleBatch 2`: the store's `written` holds this run too
      // `ren_ParticleMerge`: the draw the bucket shares since the store's last gather, counted from 1; 0 for its own.
      std::uint32_t shared = 0U;
      /**
       * And its technique among the merged ones, as looked up for `variantOf` (VariantKey).
       */
      std::uint32_t variantOf = 0U;
      std::int32_t family = -1;
      std::uint32_t flags = 0U;
      /**
       * `ren_ParticleTrim`: its technique, as looked up for `shownOf`, and the shape of its texture; none yet: nullptr.
       */
      std::uint32_t shownOf = 0U;
      particletrim::Shown shown = particletrim::Shown::Unknown;
      bool animated = false;
      particletrim::Frames frames;
      const particletrim::Shape* shape = nullptr;
    };

    /**
     * Added in our engine implementation (`ren_ParticleMerge`): buckets that are drawn together.
     */
    struct SharedDraw : particlemerge::Group
    {
      bool drawn = false;
    };

    std::uint32_t GatherParticleRanges(
      const SParticleRenderBucket& bucket,
      void* out,
      std::size_t step = sizeof(ParticleBuffer::Instanced)
    );

    /**
     * Added in our engine implementation (`ren_ParticleBatch`): one buffer on the card that the buckets' runs are
     * written into one behind the other. When a run no longer fits, a new round starts at the buffer's front and every
     * bucket is gathered anew. With more than `kLargest` particles live, what does not fit is drawn buffer by buffer.
     */
    struct ParticleGatherStore
    {
      static constexpr std::uint32_t kSmallest = 0x10000U;
      static constexpr std::uint32_t kNormal = 0x40000U;
      static constexpr std::uint32_t kLargest =
        CWorldParticles::kMaxPooledParticleBufferCount * CWorldParticles::kParticleBufferCapacity;
      static constexpr std::uint32_t kStride = sizeof(ParticleBuffer::Instanced);
      static constexpr std::uint32_t kFirstPause = 64U;     // gathers between a failure and the next try
      static constexpr std::uint32_t kLongestPause = 4096U; // where the pause stops doubling
      static constexpr std::uint32_t kDrawn = 32U; // gathers after which a bucket nobody asked for needs no room

      scfa::gal::Device* device = nullptr;
      std::shared_ptr<scfa::gal::VertexBuffer> buffer;
      std::uint32_t capacity = 0U;
      std::uint32_t byteLimit = 0U; // queried only on the first growth beyond 128 MiB
      std::uint32_t failedSize = 0U;
      std::uint32_t failedAt = 0U;
      std::uint32_t pause = 0U;              // how long the last failure waits
      std::uint32_t nextPause = kFirstPause; // doubles with each failure in a row
      std::uint32_t next = 0U;
      std::uint32_t round = 1U;
      bool asVertices = false; // the buffer holds what `vertices` draws, not instances
      ParticleVertices vertices;
      std::unordered_map<const SParticleRenderBucket*, GatheredParticles> buckets;
      std::vector<const SParticleRenderBucket*> ahead;    // the buckets the coming draws are of
      std::vector<particlemerge::Candidate> candidates;   // `ren_ParticleMerge`: the same, as the grouping sees them;
                                                          // kept for the draws, until the next bucket comes
      std::vector<const SParticleRenderBucket*> gathered; // the buckets of the last gather, in their order
      std::vector<SharedDraw> shared;                     // and those of its draws that are of several of them
      const scfa::gal::Effect* mergedEffect = nullptr;    // what `mergedStates` was asked of, and at which build
      std::uint32_t mergedVersion = 0U;
      std::vector<scfa::gal::Effect::TechniqueState> mergedStates; // of BuiltTechniques().families
      particlemerge::Payoff payoff;
      std::uint32_t pacedFrame = 0U;     // the last one `payoff` was told of
      bool apart = false;                // the buckets of the last gather could share draws, but it doesn't pay now
      std::uint64_t talliedBuckets = 0U; // `ren_ParticleMerge 2`
      std::uint64_t talliedDraws = 0U;
      std::uint32_t gathers = 0U; // GatherParticleBucketsAhead calls so far
      bool saidOverfull = false;  // it is in the log that not every run fits
      // `ren_ParticleBatch 2` only: what was written to the buffer, at the same places, and the tally of its compares.
      std::vector<ParticleBuffer::Instanced> written;
      std::vector<ParticleBuffer::Instanced> fresh;
      std::uint64_t compared = 0U;
      std::uint64_t differed = 0U;

      /**
       * A smaller allocation can work immediately, even if the first allocation of the world failed.
       */
      void BackOff(
        const std::uint32_t size
      )
      {
        failedSize = size;
        failedAt = gathers;
        pause = nextPause;
        nextPause = std::min(nextPause * 2U, kLongestPause);
        scfa::Warnf("particle batch: out of memory gathering %u particles, drawing per buffer", size);
      }

      /**
       * Direct3D 10 and 11 can reject a buffer beyond the resource size they guarantee with a device error other than
       * OOM. Direct3D 10 guarantees the minimum and no more, whatever the card has.
       */
      [[nodiscard]] std::uint32_t LimitGrowth(
        const std::uint32_t wanted
      )
      {
        constexpr std::uint32_t kMinimum = 128U << 20U;
        const auto extra = asVertices ? ParticleVertices::VertexCount(0U) * ParticleVertices::kStride : 0U;
        if (wanted * Step() + extra <= kMinimum) {
          return wanted;
        }
        if (byteLimit == 0U) {
          const auto* const context = device->GetDeviceContext();
          const auto api = context != nullptr ? context->mDeviceType : scfa::gal::DeviceApi::Unset;
          if (api == scfa::gal::DeviceApi::Direct3D10) {
            byteLimit = kMinimum;
          } else if (api == scfa::gal::DeviceApi::Direct3D11) {
            scfa::gal::DeviceRuntimeInfo info{};
            const auto quarter = device->GetRuntimeInfo(info) ? info.dedicatedVideoMemory / 4U : 0U;
            byteLimit = static_cast<std::uint32_t>(std::clamp<std::uint64_t>(quarter, kMinimum, 2048U << 20U));
          } else {
            byteLimit = std::numeric_limits<std::uint32_t>::max();
          }
        }
        return std::min(wanted, (byteLimit - extra) / Step());
      }

      /**
       * Whether `count` more instances fit behind the last run.
       */
      [[nodiscard]] bool Fits(
        const std::uint32_t count
      ) const noexcept
      {
        return buffer != nullptr && count <= capacity - next;
      }

      /**
       * Leave room for the passes that shared the last round. WriteGatheredRuns has already marked every
       * incoming bucket with this gather, so only earlier gathers can add to the incoming count.
       */
      [[nodiscard]] bool NewRound(
        const std::uint32_t count
      )
      {
        std::uint64_t live = count;
        for (const auto& [bucket, gathered] : buckets) {
          const auto age = gathers - gathered.asked;
          if (age != 0U && age < kDrawn) {
            live += GatherParticleRanges(*bucket, nullptr);
          }
        }
        if (live > kLargest) {
          if (!std::exchange(saidOverfull, true)) {
            scfa::Logf(
              "particle batch: %llu particles are live and the gather limit is %u; drawing the excess per buffer",
              static_cast<unsigned long long>(live),
              kLargest
            );
          }
          return false;
        }

        // Keep the normal four rounds of headroom. Above that, pay for a block at a time, only when the
        // live ranges need it. A single pass can be small even when the passes together need a larger buffer.
        std::uint32_t wanted = kSmallest;
        while (wanted / 4U < count && wanted < kNormal) {
          wanted *= 2U;
        }
        while (wanted < live) {
          wanted = std::min(wanted + kSmallest, kLargest);
        }
        if (wanted > capacity) {
          wanted = LimitGrowth(wanted);
          if (live > wanted) {
            return false; // Leave the earlier passes intact. Draw this pass from its pooled buffers.
          }
        }
        if (failedSize != 0U && wanted >= failedSize && gathers - failedAt < pause) {
          if (live > capacity) {
            return false;
          }
          wanted = capacity;
        }
        if (wanted > capacity) {
          scfa::gal::VertexBufferContext context{};
          context.type_ = 3U;
          context.usage_ = 1U;
          context.stride_ = asVertices ? ParticleVertices::kStride : kStride;
          context.vertexCount_ = asVertices ? ParticleVertices::VertexCount(wanted) : wanted;
          std::shared_ptr<scfa::gal::VertexBuffer> replacement;
          try {
            const scfa::MayBeRefused without(scfa::RefusableRequest::EffectBatch);
            replacement = device->CreateVertexBuffer(&context);
          } catch (const scfa::gal::OutOfMemory&) {
            // A missing replacement below keeps the earlier passes and pauses further growth.
          } catch (const std::bad_alloc&) {}
          if (!replacement) {
            BackOff(wanted);
            return false;
          }
          if (wanted >= failedSize) {
            failedSize = 0U;
          }
          if (wanted > kNormal) {
            scfa::Logf(
              "particle batch: %llu live particles, growing the gathered buffer to %u",
              static_cast<unsigned long long>(live),
              wanted
            );
          }
          buffer = std::move(replacement);
          capacity = wanted;
        }
        ForgetRuns();
        return true;
      }

      /**
       * From one particle to the next in the buffer, in bytes.
       */
      [[nodiscard]] std::uint32_t Step() const noexcept
      {
        return asVertices ? ParticleVertices::kRecord : kStride;
      }

      /**
       * Where the buffer's first particle lies, in bytes.
       */
      [[nodiscard]] std::uint32_t Lead() const noexcept
      {
        return asVertices ? ParticleVertices::kLead : 0U;
      }

      /**
       * Every run is out of date, and the next goes to the front.
       */
      void ForgetRuns() noexcept
      {
        next = 0U;
        if (++round == 0U) {
          round = 1U;
        }
      }

      /**
       * Takes up `ren_ParticleVertices`, with a new buffer when it changed.
       */
      void FollowSwitch()
      {
        const bool wanted = ParticleVerticesWanted() && ParticleVerticesReady();
        if (wanted == asVertices) {
          return;
        }
        asVertices = wanted;
        ResetBuffer();
      }

      void ResetBuffer()
      {
        ForgetRuns();
        buffer.reset();
        capacity = 0U;
        failedSize = 0U;
        saidOverfull = false;
      }

      void FailedUpload()
      {
        // The backend may still hold a lock or an incomplete copy. Retire it along with every tentative run.
        const auto size = capacity;
        ResetBuffer();
        BackOff(size);
      }
    };

    ParticleGatherStore sParticleGather;

    /**
     * `RenderParticleBucket`'s drawn range of one work item, with `ParticleBuffer::Render`'s own clamp.
     */
    [[nodiscard]] int DrawnParticleCount(
      const SParticleRenderWorkItem& workItem,
      const ParticleBuffer& particleBuffer
    )
    {
      const std::uint32_t startIndex = workItem.mIntervalCursor;
      const std::uint32_t renderCount =
        (workItem.mRenderStartIndex > startIndex) ? (workItem.mRenderStartIndex - startIndex) : 0U;
      return std::min(static_cast<int>(renderCount), particleBuffer.mMaxParticles - static_cast<int>(startIndex));
    }

    /**
     * The bucket's drawn ranges, newest pooled buffer first as the per-buffer draws go: copied to `out` unless that is
     * nullptr, `step` bytes from one to the next. Returns their total.
     */
    std::uint32_t GatherParticleRanges(
      const SParticleRenderBucket& bucket,
      void* const out,
      const std::size_t step
    )
    {
      std::uint32_t total = 0U;
      for (std::size_t index = bucket.activeWorkItems.size(); index > 0U; --index) {
        const SParticleRenderWorkItem* const workItem = bucket.activeWorkItems[index - 1U];
        if (workItem == nullptr || workItem->mParticleBuffer == nullptr) {
          continue;
        }
        const auto* const particleBuffer = static_cast<const ParticleBuffer*>(workItem->mParticleBuffer);
        const int count = DrawnParticleCount(*workItem, *particleBuffer);
        if (count <= 0 || particleBuffer->Instances() == nullptr) {
          continue;
        }
        if (out != nullptr) {
          constexpr std::size_t kSize = sizeof(ParticleBuffer::Instanced);
          const ParticleBuffer::Instanced* const from = particleBuffer->Instances() + workItem->mIntervalCursor;
          auto* const to = static_cast<std::uint8_t*>(out) + total * step;
          if (step == kSize) {
            std::memcpy(to, from, static_cast<std::size_t>(count) * kSize);
          } else {
            for (std::size_t particle = 0U; particle < static_cast<std::size_t>(count); ++particle) {
              std::memcpy(to + particle * step, from + particle, kSize);
            }
          }
        }
        total += static_cast<std::uint32_t>(count);
      }
      return total;
    }

    /**
     * The gather store on the current device, emptied when that changed; nullptr without a device.
     */
    [[nodiscard]] ParticleGatherStore* CurrentGatherStore()
    {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      if (device != sParticleGather.device) {
        // The buckets of the coming draws are no device's: without them the first frame would draw buffer by buffer.
        std::vector<const SParticleRenderBucket*> ahead = std::move(sParticleGather.ahead);
        std::vector<particlemerge::Candidate> candidates = std::move(sParticleGather.candidates);
        sParticleGather = ParticleGatherStore{};
        sParticleGather.device = device;
        sParticleGather.ahead = std::move(ahead);
        sParticleGather.candidates = std::move(candidates);
        ReleaseParticlePolygon();
      }
      if (device == nullptr) {
        return nullptr;
      }
      sParticleGather.FollowSwitch();
      return &sParticleGather;
    }

    /**
     * Whether the run was written this round and holds exactly what the bucket draws now. New particles reset the
     * round; without them the drawn ranges only lose particles, so the same total means the same particles.
     */
    [[nodiscard]] bool GatheredRunCurrent(
      const ParticleGatherStore& store,
      const GatheredParticles& gathered,
      const SParticleRenderBucket& bucket
    )
    {
      return gathered.round == store.round && GatherParticleRanges(bucket, nullptr) == gathered.count;
    }

    /**
     * Writes the runs of those of `buckets` whose run is out of date, with one upload; false when it could not, and
     * those runs stay out of date.
     */
    bool WriteGatheredRuns(
      ParticleGatherStore& store,
      const SParticleRenderBucket* const* const buckets,
      const std::size_t bucketCount
    )
    {
      std::uint32_t total = 0U;
      for (std::size_t index = 0U; index < bucketCount; ++index) {
        GatheredParticles& gathered = store.buckets[buckets[index]];
        gathered.asked = store.gathers;
        if (!GatheredRunCurrent(store, gathered, *buckets[index])) {
          total += GatherParticleRanges(*buckets[index], nullptr);
        }
      }
      if (total != 0U && !store.Fits(total)) {
        // A new round: the buckets that were up to date are not any more.
        total = 0U;
        for (std::size_t index = 0U; index < bucketCount; ++index) {
          total += GatherParticleRanges(*buckets[index], nullptr);
        }
        if (!store.NewRound(total)) {
          return false;
        }
      }
      // Buckets with nothing to draw need no memory: their runs are empty ones.
      std::uint8_t* locked = nullptr;
      if (total != 0U) {
        if (ren_ParticleBatch == 2) {
          store.written.resize(store.capacity);
        }
        locked = static_cast<std::uint8_t*>(store.buffer->Lock(
          store.Lead() + store.next * store.Step(), total * store.Step(), scfa::gal::MohoD3DLockFlags::None
        ));
        if (locked == nullptr) {
          store.FailedUpload();
          return false;
        }
      }
      std::uint32_t written = 0U;
      for (std::size_t index = 0U; index < bucketCount; ++index) {
        GatheredParticles& gathered = store.buckets[buckets[index]];
        if (GatheredRunCurrent(store, gathered, *buckets[index])) {
          continue;
        }
        gathered.first = store.next + written;
        gathered.count =
          total != 0U ? GatherParticleRanges(*buckets[index], locked + written * store.Step(), store.Step()) : 0U;
        gathered.round = store.round;
        gathered.mirrored = ren_ParticleBatch == 2 && gathered.count != 0U;
        if (gathered.mirrored) {
          (void)GatherParticleRanges(*buckets[index], store.written.data() + gathered.first);
        }
        written += gathered.count;
      }
      if (locked != nullptr) {
        store.buffer->Unlock();
      }
      // Only the prefix ending at next is drawable. Unlock may itself allocate the upload.
      store.next += written;
      if (total != 0U && store.failedSize == 0U) {
        store.nextPause = ParticleGatherStore::kFirstPause;
      }
      return true;
    }

    /**
     * `ren_ParticleBatch 2`: compares the run about to be drawn with what the per-buffer draws would send now, and
     * logs a difference (the first twenty) and a tally now and then.
     */
    void CheckGatheredRun(
      ParticleGatherStore& store,
      const GatheredParticles& gathered,
      const SParticleRenderBucket& bucket
    )
    {
      store.fresh.resize(gathered.count);
      const std::uint32_t now = GatherParticleRanges(bucket, store.fresh.data());
      const bool same = now == gathered.count &&
        std::memcmp(
          store.fresh.data(),
          store.written.data() + gathered.first,
          static_cast<std::size_t>(gathered.count) * sizeof(ParticleBuffer::Instanced)
        ) == 0;
      if (!same && store.differed++ < 20U) {
        scfa::Warnf(
          "particle batch: a gathered run of %u particles at %u is not what its bucket draws now (%u)",
          gathered.count,
          gathered.first,
          now
        );
      }
      if ((++store.compared & 0xFFFFU) == 1U) {
        scfa::Logf(
          "particle batch: %llu gathered runs compared with fresh ones, %llu differed (ren_ParticleBatch 2)",
          static_cast<unsigned long long>(store.compared),
          static_cast<unsigned long long>(store.differed)
        );
      }
    }

    /**
     * Added in our engine implementation: brings `mergedStates` up to date with the effect that draws.
     */
    void FollowMergedTechniques(
      ParticleGatherStore& store
    )
    {
      using State = scfa::gal::Effect::TechniqueState;
      const std::vector<std::string>& families = particlemerge::BuiltTechniques().families;
      CD3DEffect* const current = D3D_GetDevice()->GetCurEffect();
      const std::shared_ptr<scfa::gal::Effect> effect = current != nullptr ? current->GetBaseEffect() : nullptr;
      if (
        effect.get() != store.mergedEffect || particlemerge::BuiltVersion() != store.mergedVersion ||
        families.size() != store.mergedStates.size()
      ) {
        store.mergedEffect = effect.get();
        store.mergedVersion = particlemerge::BuiltVersion();
        store.mergedStates.assign(families.size(), effect != nullptr ? State::Preparing : State::Missing);
      }
      for (std::size_t family = 0U; family < families.size(); ++family) {
        if (store.mergedStates[family] == State::Preparing) {
          store.mergedStates[family] = effect->CheckTechnique(families[family].c_str());
        }
      }
    }

    /**
     * Added in our engine implementation: fills in what the grouping needs to know of a bucket about to be drawn.
     */
    void DescribeCandidate(
      ParticleGatherStore& store,
      const SParticleRenderBucket& bucket,
      particlemerge::Candidate& candidate
    )
    {
      GatheredParticles& gathered = store.buckets[&bucket];
      gathered.shared = 0U;
      // The technique's name is put together only when the effect or the choice of its twin has changed.
      const std::uint32_t key =
        1U + 2U * particlemerge::BuiltVersion() + (effectcover::UsesTwin(bucket.blendMode) ? 1U : 0U);
      if (gathered.variantOf != key) {
        const particlemerge::Variant* const variant =
          particlemerge::BuiltTechniques().Find(bucket.TechniqueName(ParticleTechnique::Plain));
        // Buckets with this tag are drawn alone in one of the passes (RenderParticleBucket).
        const bool shares = variant != nullptr && bucket.tag.compare(0U, bucket.tag.size(), "TLight", 6U) != 0;
        gathered.variantOf = key;
        gathered.family = shares ? variant->family : -1;
        gathered.flags = shares ? variant->flags | (bucket.dragEnabled ? particlemerge::kDrag : 0U) : 0U;
      }
      const bool ready = gathered.family >= 0 &&
        store.mergedStates[static_cast<std::size_t>(gathered.family)] == scfa::gal::Effect::TechniqueState::Ready;
      candidate.family = ready ? gathered.family : -1;
      candidate.flags = gathered.flags;
      candidate.texture0 = bucket.texture0.get();
      candidate.texture1 = bucket.texture1.get();
      candidate.count = GatherParticleRanges(bucket, nullptr);
    }

    /**
     * Added in our engine implementation (`ren_ParticleMerge`): whether the frame drawn now merges. Where the last pass
     * was shaded in blocks of pixels (`ren_ParticleCoarse`) it does: they come with the merged draws and spare the card
     * more.
     */
    [[nodiscard]] bool MergesNow(
      ParticleGatherStore& store
    )
    {
      const scfa::gal::FramePacing& pacing = scfa::gal::gFramePacing;
      if (std::exchange(store.pacedFrame, pacing.frame) != pacing.frame) {
        store.payoff.Frame(pacing.frameMs, pacing.gpuWaitMs);
      }
      return ren_ParticleMerge != 1 || store.payoff.Merges() || CoarseSteps() > 0.0f;
    }

    /**
     * Added in our engine implementation (`ren_ParticleMerge`): which of the coming draws take several buckets. Their
     * runs have to lie one behind the other: where they don't, all of them are to be written again.
     */
    void PlanSharedDraws(
      ParticleGatherStore& store
    )
    {
      store.apart = false;
      if (!ParticleMergeWanted() || store.asVertices || particlemerge::BuiltTechniques().families.empty()) {
        return;
      }
      FollowMergedTechniques(store);
      for (std::size_t index = 0U; index < store.ahead.size(); ++index) {
        DescribeCandidate(store, *store.ahead[index], store.candidates[index]);
      }
      if (!MergesNow(store)) {
        store.apart = true;
        return;
      }
      std::uint32_t end = 0U;
      for (std::uint32_t first = 0U; first < store.ahead.size(); first = end) {
        SharedDraw& draw = store.shared.emplace_back();
        particlemerge::MakeGroup(store.candidates, first, draw);
        end = draw.end;
        store.talliedBuckets += draw.runs;
        store.talliedDraws += draw.runs != 0U ? 1U : 0U;
        if (draw.runs < 2U) {
          store.shared.pop_back();
          continue;
        }
        bool together = true;
        std::uint32_t next = 0U;
        for (std::uint32_t index = first, run = 0U; index < end; ++index) {
          const std::uint32_t count = store.candidates[index].count;
          if (count == 0U) {
            continue;
          }
          GatheredParticles& gathered = store.buckets[store.ahead[index]];
          gathered.shared = static_cast<std::uint32_t>(store.shared.size());
          together = together && gathered.round == store.round && gathered.count == count &&
            (run++ == 0U || gathered.first == next);
          next = gathered.first + count;
        }
        for (std::uint32_t index = first; index < end && !together; ++index) {
          store.buckets[store.ahead[index]].round = 0U;
        }
      }
      if (ren_ParticleMerge == 2 && store.gathers % 1024U == 0U) {
        scfa::Logf(
          "ParticleMerge: %llu buckets in %llu draws since the last count",
          static_cast<unsigned long long>(store.talliedBuckets),
          static_cast<unsigned long long>(store.talliedDraws)
        );
        store.talliedBuckets = 0U;
        store.talliedDraws = 0U;
      }
    }

    /**
     * Added in our engine implementation (`ren_ParticleTrim`): what the bucket's particles are drawn as; nullptr for
     * the square, also while their texture's shape is being worked out. With `coarse` (`ren_ParticleCoarse`) also a
     * shape that is the square, for how soft its texture is.
     */
    [[nodiscard]] const particletrim::Shape* ShapeOf(
      GatheredParticles& gathered,
      const SParticleRenderBucket& bucket,
      const bool coarse = false
    )
    {
      const std::uint32_t key =
        1U + 2U * particletrim::BuiltVersion() + (effectcover::UsesTwin(bucket.blendMode) ? 1U : 0U);
      if (gathered.shownOf != key) {
        const particletrim::Technique* const technique =
          particletrim::FindTechnique(bucket.TechniqueName(ParticleTechnique::Plain));
        gathered.shownOf = key;
        gathered.shown = technique != nullptr ? technique->shown : particletrim::Shown::Unknown;
        gathered.animated = technique != nullptr && technique->animated;
        gathered.shape = nullptr;
      }
      if (
        gathered.shown == particletrim::Shown::Unknown || bucket.texture0 == nullptr ||
        (gathered.animated && bucket.frames.state != ParticleFrames::State::Alike)
      ) {
        return nullptr;
      }
      const particletrim::Frames frames = gathered.animated ? bucket.frames.frames : particletrim::Frames{};
      if (gathered.shape == nullptr || gathered.frames != frames) {
        const RD3DTextureResource& sheet = *bucket.texture0;
        gathered.frames = frames;
        // The levels it lacks are known once it is made, by its first draw.
        gathered.shape = sheet.IsOnCard()
          ? particletrim::FindShapeOf(
              sheet.mContext.location_.c_str(), gathered.shown, frames, sheet.mContext.reserved0x44_ & 0x1FU
            )
          : nullptr;
      }
      const particletrim::Shape* const shape = gathered.shape;
      return shape != nullptr && (shape->Trims() || (coarse && shape->softness.levels != 0U)) ? shape : nullptr;
    }

    /**
     * Added in our engine implementation (`ren_ParticleMerge`): draws the buckets of `draw` at once, from the runs of
     * the last gather. False when they aren't all there: each then draws on its own.
     */
    bool DrawSharedBuckets(
      ParticleGatherStore& store,
      const SharedDraw& draw
    )
    {
      const GatheredParticles* start = nullptr;
      ParticleBuffer* quad = nullptr;
      std::uint32_t next = 0U;
      const bool trims = ParticleTrimWanted() && particletrim::TechniquesBuilt();
      const float coarse = trims ? CoarseSteps() : 0.0f;
      constexpr std::size_t kShapeFloats = std::size_t{4U} * particletrim::kVectors;
      std::array<float, kShapeFloats * particlemerge::kMaxRuns> shapes; // of the runs, when it trims
      std::uint32_t run = 0U;
      ParticleMesh mesh = ParticleMesh::Square;
      for (std::uint32_t index = draw.first; index < draw.end; ++index) {
        const std::uint32_t count = store.candidates[index].count;
        if (count == 0U) {
          continue;
        }
        const SParticleRenderBucket& bucket = *store.gathered[index];
        const auto found = store.buckets.find(&bucket);
        if (
          found == store.buckets.end() || !GatheredRunCurrent(store, found->second, bucket) ||
          found->second.count != count || (start != nullptr && found->second.first != next)
        ) {
          return false;
        }
        next = found->second.first + count;
        if (trims) {
          const particletrim::Shape* const shape = ShapeOf(found->second, bucket, coarse > 0.0f);
          particletrim::WriteShape(shape, shapes.data() + kShapeFloats * run++, coarse);
          mesh = shape != nullptr ? ParticleMesh::Polygon : mesh;
        }
        if (start == nullptr) {
          start = &found->second;
          for (const SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
            if (quad == nullptr && workItem != nullptr) {
              quad = static_cast<ParticleBuffer*>(workItem->mParticleBuffer);
            }
          }
        }
        if (ren_ParticleBatch == 2 && found->second.mirrored) {
          CheckGatheredRun(store, found->second, bucket);
        }
      }
      if (start == nullptr || quad == nullptr || next > store.next) {
        return false;
      }
      std::array<ID3DTextureSheet::TextureHandle, particlemerge::kMaxTextures> textures;
      for (std::uint32_t index = 0U; index < draw.textures; ++index) {
        const SParticleRenderBucket& from = *store.gathered[draw.sources[index].candidate];
        const CParticleTexture::TextureResourceHandle& sheet = draw.sources[index].ramp ? from.texture1 : from.texture0;
        if (sheet != nullptr) {
          (void)sheet->GetTexture(textures[index]);
        }
      }
      const std::string& technique = particlemerge::BuiltTechniques().families[static_cast<std::size_t>(draw.family)];
      if (!SelectMergedParticleTechnique(technique.c_str(), draw.table.data(), particlemerge::kMaxRuns)) {
        return false;
      }
      if (mesh == ParticleMesh::Polygon && !SetParticleShapes(shapes.data(), run)) {
        mesh = ParticleMesh::Square;
      }
      store.device->SetEffectTextureList(textures.data(), draw.textures);
      // While the driver builds the merged pipeline on another thread the draw is left out, and the buckets draw on
      // their own.
      const std::uint32_t waited = scfa::gal::gDeferredDraws;
      {
        const scfa::gal::PipelineDeferScope mayWait;
        const CoarseDraws rates(coarse > 0.0f && mesh == ParticleMesh::Polygon ? store.device : nullptr);
        quad->RenderInstances(store.buffer, static_cast<int>(draw.count), static_cast<int>(start->first), mesh);
      }
      store.device->SetEffectTextureList(nullptr, 0U);
      return scfa::gal::gDeferredDraws == waited;
    }

    /**
     * Added in our engine implementation (`ren_ParticleMerge`): draws one bucket of the last gather with the merged
     * technique, while the pipeline of its own is being built.
     */
    bool DrawBucketMerged(
      ParticleGatherStore& store,
      const SParticleRenderBucket& bucket
    )
    {
      const auto found = std::find(store.gathered.begin(), store.gathered.end(), &bucket);
      const auto index = static_cast<std::size_t>(found - store.gathered.begin());
      if (index >= store.gathered.size() || index >= store.candidates.size()) {
        return false;
      }
      SharedDraw draw;
      particlemerge::MakeGroup(std::span(store.candidates).first(index + 1U), static_cast<std::uint32_t>(index), draw);
      return DrawSharedBuckets(store, draw);
    }

    /**
     * Added in our engine implementation (`ren_ParticleBatch`): `DrawParticleBucket`'s per-buffer draws as one, from
     * the run `GatherParticleBucketsAhead` wrote. False without a current run: the caller draws buffer by buffer.
     */
    bool DrawParticleBucketGathered(
      const SParticleRenderBucket& bucket
    )
    {
      ParticleGatherStore* const store = CurrentGatherStore();
      if (store == nullptr) {
        return false;
      }
      const auto found = store->buckets.find(&bucket);
      if (found == store->buckets.end() || !GatheredRunCurrent(*store, found->second, bucket)) {
        return false;
      }
      if (found->second.first + found->second.count > store->next) {
        return false;
      }
      if (found->second.count == 0U) {
        return true;
      }
      if (
        found->second.shared != 0U && found->second.shared <= store->shared.size() &&
        found->second.asked == store->gathers
      ) {
        // The first bucket draws for all of them; one of the others whose first didn't come draws itself.
        SharedDraw& draw = store->shared[found->second.shared - 1U];
        if (store->gathered[draw.sources[0].candidate] == &bucket) {
          draw.drawn = DrawSharedBuckets(*store, draw);
        }
        if (draw.drawn) {
          return true;
        }
      }
      if (ren_ParticleBatch == 2 && found->second.mirrored) {
        CheckGatheredRun(*store, found->second, bucket);
      }
      if (store->asVertices) {
        return bucket.SelectTechnique(ParticleTechnique::Vertices) &&
          store->vertices.Render(store->buffer, found->second.first, found->second.count);
      }
      for (const SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
        if (workItem != nullptr && workItem->mParticleBuffer != nullptr) {
          (void)bucket.SelectTechnique(ParticleTechnique::Plain);
          ParticleMesh mesh = ParticleMesh::Square;
          if (ParticleTrimWanted() && particletrim::TechniquesBuilt()) {
            if (const particletrim::Shape* const shape = ShapeOf(found->second, bucket); shape != nullptr) {
              std::array<float, std::size_t{4U} * particletrim::kVectors> floats;
              particletrim::WriteShape(shape, floats.data());
              mesh = SetParticleShapes(floats.data(), 1U) ? ParticleMesh::Polygon : mesh;
            }
          }
          // Where merging has just stopped, the pipeline of its own may be missing: it is built beside the game, and
          // the merged one, which has drawn so far, stands in.
          const bool mayWait = store->apart && found->second.family >= 0 &&
            store->mergedStates[static_cast<std::size_t>(found->second.family)] ==
              scfa::gal::Effect::TechniqueState::Ready;
          const std::uint32_t waited = scfa::gal::gDeferredDraws;
          {
            std::optional<scfa::gal::PipelineDeferScope> scope;
            if (mayWait) {
              scope.emplace();
            }
            static_cast<ParticleBuffer*>(workItem->mParticleBuffer)
              ->RenderInstances(
                store->buffer, static_cast<int>(found->second.count), static_cast<int>(found->second.first), mesh
              );
          }
          return scfa::gal::gDeferredDraws == waited || DrawBucketMerged(*store, bucket);
        }
      }
      return false;
    }
  } // namespace

  bool PrepareParticleBucketAhead(
    SParticleRenderBucket& bucket,
    const float frameValue,
    const bool joins
  )
  {
    if (!PrepareParticleBucket(bucket, frameValue)) {
      return false;
    }
    if (sParticleGather.ahead.empty()) {
      sParticleGather.candidates.clear();
      sParticleGather.shared.clear();
    }
    sParticleGather.ahead.push_back(&bucket);
    sParticleGather.candidates.emplace_back().joins = joins;
    return true;
  }

  void GatherParticleBucketsAhead()
  {
    ParticleGatherStore* const store = CurrentGatherStore();
    sParticleGather.shared.clear();
    sParticleGather.gathered.clear();
    if (store != nullptr && !sParticleGather.ahead.empty()) {
      ++store->gathers;
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::EffectBatch);
        PlanSharedDraws(*store);
        (void)WriteGatheredRuns(*store, sParticleGather.ahead.data(), sParticleGather.ahead.size());
      } catch (const scfa::gal::OutOfMemory&) {
        store->FailedUpload();
      } catch (const std::bad_alloc&) {
        store->FailedUpload();
      } catch (...) {
        store->ResetBuffer();
        store->ahead.clear();
        store->shared.clear();
        throw;
      }
    }
    std::swap(sParticleGather.ahead, sParticleGather.gathered);
  }

  /**
   * Added in our engine implementation: `bucket` is getting new particles, so its gathered copy is out of date.
   */
  void GatheredParticlesChanged(
    const SParticleRenderBucket& bucket
  )
  {
    if (sParticleGather.buckets.empty()) {
      return;
    }
    const auto found = sParticleGather.buckets.find(&bucket);
    if (found != sParticleGather.buckets.end()) {
      found->second.round = 0U;
    }
  }

  /**
   * Added in our engine implementation: `bucket` is ending, and so does what is known of its gathered run.
   */
  void ForgetGatheredParticles(
    const SParticleRenderBucket& bucket
  )
  {
    ParticleGatherStore& store = sParticleGather;
    store.buckets.erase(&bucket);
    store.shared.clear(); // it may be in one of them: until the next gather every bucket draws itself
    store.apart = false;
    for (std::size_t index = store.ahead.size(); index > 0U; --index) {
      const auto at = static_cast<std::ptrdiff_t>(index - 1U);
      if (store.ahead[index - 1U] != &bucket) {
        continue;
      }
      if (index < store.ahead.size()) {
        store.candidates[index].joins = store.candidates[index].joins && store.candidates[index - 1U].joins;
      }
      store.ahead.erase(store.ahead.begin() + at);
      store.candidates.erase(store.candidates.begin() + at);
    }
    if (sParticleGather.buckets.empty()) {
      // The last bucket of a world: the buffer goes too, and the next world makes one of its own size.
      sParticleGather.ResetBuffer();
      sParticleGather.nextPause = ParticleGatherStore::kFirstPause;
      sParticleGather.byteLimit = 0U;
      ReleaseParticlePolygon();
    }
  }

  /**
   * Added in our engine implementation: drops the per-particle copies of the large-quad estimate (it
   * is no longer made).
   */
  void ReleaseParticleEstimates()
  {
    sParticleShadows.clear();
    sParticleShadows.rehash(0U);
  }

  /**
   * Added in our engine implementation: `particleBuffer` is about to go back to the pool, so the copy the
   * large-quad estimate keeps of its particles goes too.
   */
  void ForgetParticleEstimate(
    const ParticleBuffer& particleBuffer
  )
  {
    sParticleShadows.erase(&particleBuffer);
    sRefractingParticles.erase(&particleBuffer);
  }

  /**
   * Selects the particle technique, then renders active particle work items in
   * reverse order when the current bucket is allowed to draw.
   */
  bool RenderParticleBucket(
    SParticleRenderBucket& bucket,
    const float frameValue,
    const bool onlyTLight
  )
  {
    if (!PrepareParticleBucket(bucket, frameValue)) {
      return false;
    }

    if (onlyTLight && bucket.tag.compare(0U, bucket.tag.size(), "TLight", 6U) != 0) {
      return false;
    }

    DrawParticleBucket(bucket, ParticleDrawPass::Normal);
    return true;
  }

  bool PrepareParticleBucket(
    SParticleRenderBucket& bucket,
    const float frameValue
  )
  {
    PruneExpiredParticleBucketWorkItems(bucket, frameValue);
    (void)EnsureAndFillParticleBucketWorkItems(bucket, frameValue);
    return !bucket.activeWorkItems.empty();
  }

  void CoverRefractingBucket(
    const SParticleRenderBucket& bucket,
    const float time,
    ScreenCover& cover
  )
  {
    // Quads turned to the camera or flat on the ground. The other techniques leave the place they read the frame at 0.
    const std::string_view tag(bucket.tag.data(), bucket.tag.size());
    if (tag != "TRamp" && tag != "TRampAnimate" && tag != "TRampFlat" && tag != "TRampAnimateFlat") {
      cover.AddWholeView();
      return;
    }
    for (const SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
      if (workItem == nullptr || workItem->mParticleBuffer == nullptr) {
        continue;
      }
      const auto found = sRefractingParticles.find(static_cast<const ParticleBuffer*>(workItem->mParticleBuffer));
      if (found == sRefractingParticles.end() || found->second.particles.size() < workItem->mRenderStartIndex) {
        cover.AddWholeView();
        return;
      }
      for (std::size_t index = workItem->mIntervalCursor; index < workItem->mRenderStartIndex; ++index) {
        const ShadowParticle& p = found->second.particles[index];
        const float t = time - p.start;
        if (p.lifetime > 0.0f && t > p.lifetime * 1.001f) {
          continue; // drawn as nothing
        }
        float position[3];
        PlaceShadow(p, bucket.dragEnabled, t, position);
        // To the quad's corners, and as far as a flash is pulled towards the camera. With little drag the shader's sum
        // takes one large number from another, so its rounding counts.
        constexpr float kCorner = 1.4143f;
        constexpr float kFlashPull = 1.0f;
        float radius = (kCorner + kFlashPull) * 1.01f * std::fabs(p.size + p.sizeDelta * t) + 0.05f;
        if (bucket.dragEnabled) {
          for (int axis = 0; axis < 3; ++axis) {
            radius += 1.0e-5f *
              (std::fabs(p.drag[2] * p.acceleration[axis] - p.drag[1] * p.velocity[axis]) +
               std::fabs(p.drag[1] * p.acceleration[axis] * t));
          }
        }
        cover.AddBall(position, radius);
      }
    }
  }

  std::uint32_t ParticleBucketCount(
    const SParticleRenderBucket& bucket
  )
  {
    return GatherParticleRanges(bucket, nullptr);
  }

  void ParticleBucketLargeStats(
    const SParticleRenderBucket& bucket,
    const LargeQuadGate& gate,
    const float time,
    LargeQuadStats& stats
  )
  {
    const float* const m = gate.viewProjection;
    // A quad of half size h is large only within h * largeDepth of the camera, along the view axis. Most particles are
    // far too small for their distance, and that is known without working out where they are (an exp() each with drag).
    const float largeDepth = gate.area > 0.0f ? 2.0f * std::sqrt(std::fabs(gate.scaleX * gate.scaleY) / gate.area)
                                              : std::numeric_limits<float>::infinity();
    for (const SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
      if (workItem == nullptr || workItem->mParticleBuffer == nullptr) {
        continue;
      }
      const auto* const buffer = static_cast<const ParticleBuffer*>(workItem->mParticleBuffer);
      const auto found = sParticleShadows.find(buffer);
      if (found == sParticleShadows.end()) {
        continue;
      }
      ParticleBufferShadow& shadow = found->second;
      shadow.hasLarge = false;
      const std::size_t first = workItem->mIntervalCursor;
      const std::size_t end = std::min<std::size_t>(workItem->mRenderStartIndex, shadow.particles.size());
      for (std::size_t index = first; index < end; ++index) {
        const ShadowParticle& p = shadow.particles[index];
        const float t = time - p.start;
        if (!(t < p.lifetime) || t < 0.0f) {
          continue;
        }
        const float startDepth = p.position[0] * m[3] + p.position[1] * m[7] + p.position[2] * m[11] + m[15];
        if (startDepth - p.reach > p.largestHalf * largeDepth) {
          continue;
        }
        float position[3];
        PlaceShadow(p, bucket.dragEnabled, t, position);
        const float w = position[0] * m[3] + position[1] * m[7] + position[2] * m[11] + m[15];
        if (w < 0.25f) {
          continue; // behind the camera, or on top of it
        }
        const float half = std::fabs(p.size + p.sizeDelta * t);
        const float width = 2.0f * half * gate.scaleX / w;
        const float height = 2.0f * half * gate.scaleY / w;
        const float area = width * height;
        if (area < gate.area) {
          continue;
        }
        // On the screen (viewport pixels): the quad's centre and a radius that holds it at any rotation.
        const float x = (position[0] * m[0] + position[1] * m[4] + position[2] * m[8] + m[12]) / w;
        const float y = (position[0] * m[1] + position[1] * m[5] + position[2] * m[9] + m[13]) / w;
        const float centerX = (x + 1.0f) * 0.5f * gate.viewportWidth;
        const float centerY = (1.0f - y) * 0.5f * gate.viewportHeight;
        const float radius = 0.72f * std::max(width, height);
        const float left = std::max(centerX - radius, 0.0f);
        const float right = std::min(centerX + radius, gate.viewportWidth);
        const float top = std::max(centerY - radius, 0.0f);
        const float bottom = std::min(centerY + radius, gate.viewportHeight);
        if (right <= left || bottom <= top) {
          continue; // off the screen
        }
        shadow.hasLarge = true;
        ++stats.count;
        stats.pixels +=
          (right - left) * (bottom - top) * std::min(1.0f, area / std::max((right - left) * (bottom - top), 1.0f));
        stats.left = std::min(stats.left, left);
        stats.right = std::max(stats.right, right);
        stats.top = std::min(stats.top, top);
        stats.bottom = std::max(stats.bottom, bottom);
      }
    }
  }

  void DrawParticleBucket(
    SParticleRenderBucket& bucket,
    const ParticleDrawPass pass
  )
  {
    const std::size_t activeWorkItemCount = bucket.activeWorkItems.size();
    // The extra passes choose their pooled buffers anew every frame, so those are drawn one by one.
    if (pass == ParticleDrawPass::Normal && ParticleBatchActive() && DrawParticleBucketGathered(bucket)) {
      return;
    }
    (void)bucket.SelectTechnique(
      pass == ParticleDrawPass::LowResolution ? ParticleTechnique::LowResolution : ParticleTechnique::Plain
    );
    if (pass == ParticleDrawPass::SmallOnly) {
      particlelowres::SelectQuads(true); // the loop sets its own
    }

    for (std::size_t index = activeWorkItemCount; index > 0U; --index) {
      SParticleRenderWorkItem* const workItem = bucket.activeWorkItems[index - 1U];
      if (workItem == nullptr || workItem->mParticleBuffer == nullptr) {
        continue;
      }

      auto* const particleBuffer = static_cast<ParticleBuffer*>(workItem->mParticleBuffer);
      if (pass != ParticleDrawPass::Normal) {
        const auto shadow = sParticleShadows.find(particleBuffer);
        const bool large = shadow == sParticleShadows.end() || shadow->second.hasLarge;
        if (pass == ParticleDrawPass::LowResolution && !large) {
          continue;
        }
        if (pass == ParticleDrawPass::SmallOnly) {
          particlelowres::SelectQuads(large);
        }
      }
      const std::uint32_t startIndex = workItem->mIntervalCursor;
      const std::uint32_t renderCount =
        (workItem->mRenderStartIndex > startIndex) ? (workItem->mRenderStartIndex - startIndex) : 0U;
      if (renderCount > 0) {
        particleBuffer->Render(static_cast<int>(renderCount), static_cast<int>(startIndex));
      }
    }
  }

  bool ren_TrailBatch = false;
  TConVar<bool> gTConVar_ren_TrailBatch(
    "ren_TrailBatch",
    "Gather active trail segments of each bucket into one shared GPU vertex sheet to cut EffTrails draw calls. "
    "0 (the default) keeps one draw call per pooled STrailSegmentBuffer.",
    &ren_TrailBatch
  );

  /**
   * Uploads a bounded batch of pending trail payloads into one trail work-item
   * instance stream for the current frame.
   */
  bool UploadPendingTrailsIntoWorkItem(
    SParticleRenderWorkItem& workItem,
    const float frameDelta,
    fa::vector<SWorldTrail>& pendingTrails
  )
  {
    const std::size_t pendingCount = pendingTrails.size();
    if (pendingCount == 0U) {
      return false;
    }

    const std::size_t intervalCount = workItem.mIntervals.size();

    std::size_t maxUploadCount = pendingCount;
    if (workItem.mIntervalCapacityHint > intervalCount) {
      maxUploadCount =
        std::min(maxUploadCount, static_cast<std::size_t>(workItem.mIntervalCapacityHint) - intervalCount);
    } else {
      maxUploadCount = 0U;
    }

    if (maxUploadCount == 0U) {
      return pendingCount != 0U;
    }

    auto* const segmentBuffer = static_cast<STrailSegmentBuffer*>(workItem.mParticleBuffer);
    if (segmentBuffer == nullptr) {
      pendingTrails.clear();
      workItem.mIntervalCursor = 0U;
      workItem.mRenderStartIndex = 0U;
      workItem.mIntervals.clear();
      return false;
    }

    void* lockedVertices = nullptr;
    if (workItem.mRenderStartIndex != 0U) {
      lockedVertices = LockTrailSegmentVertexRangeSubspan(
        *segmentBuffer, static_cast<int>(workItem.mRenderStartIndex), static_cast<int>(maxUploadCount)
      );
    } else {
      lockedVertices = LockTrailSegmentVertexRangeFromStart(*segmentBuffer, static_cast<int>(maxUploadCount));
    }

    if (lockedVertices == nullptr) {
      pendingTrails.clear();
      workItem.mIntervalCursor = 0U;
      workItem.mRenderStartIndex = 0U;
      workItem.mIntervals.clear();
      return false;
    }

    auto* out = static_cast<STrailVertex*>(lockedVertices);
    // Only from the buffer's first segment on: a copy begun later would miss the earlier ones.
    if (
      ren_TrailBatch && segmentBuffer->cpuVertices == nullptr && segmentBuffer->maxSegments > 0U &&
      workItem.mRenderStartIndex == 0U
    ) {
      segmentBuffer->cpuVertices = ::operator new(
        static_cast<std::size_t>(segmentBuffer->maxSegments) * kTrailSegmentVertexCount * sizeof(STrailVertex)
      );
    }
    const std::size_t cpuCapacity = segmentBuffer->maxSegments;
    const bool canCopyCpu = segmentBuffer->cpuVertices != nullptr && workItem.mRenderStartIndex < cpuCapacity;
    auto* cpuOut = canCopyCpu
      ? static_cast<STrailVertex*>(segmentBuffer->cpuVertices) + (workItem.mRenderStartIndex * kTrailSegmentVertexCount)
      : nullptr;
    std::size_t cpuRemaining = canCopyCpu ? (cpuCapacity - workItem.mRenderStartIndex) : 0U;
    if (canCopyCpu) {
      ++segmentBuffer->writeGeneration;
    }
    SWorldTrail* const trailEnd = pendingTrails.begin() + maxUploadCount;

    for (SWorldTrail* trail = pendingTrails.begin(); trail != trailEnd; ++trail) {
      // The work-item interval opens at the older of the two ends and runs one
      // frame past the segment's lifetime.
      const float beginFrame = std::max(trail->mStartAge, trail->mEndAge) + frameDelta;
      const float lifeFrames = trail->mLifetime + 2.0f;
      (void)AppendInterval(workItem, beginFrame, lifeFrames);

      // Age the segment by this frame before it is packed: both ribbon ends and
      // the emitter-age lane, but not the lifetime.
      const float frameStep = frameDelta + 1.0f;
      trail->mStartAge += frameStep;
      trail->mEndAge += frameStep;
      trail->mEmitterAge += frameStep;

      if (cpuOut != nullptr && cpuRemaining > 0U) {
        // Packed in our own memory first: on Direct3D 9 and 11 `out` is the card's, which is slow to read.
        PackTrailSegmentQuadVertices(cpuOut, *trail);
        std::memcpy(out, cpuOut, kTrailSegmentVertexCount * sizeof(STrailVertex));
        cpuOut += kTrailSegmentVertexCount;
        --cpuRemaining;
      } else {
        PackTrailSegmentQuadVertices(out, *trail);
      }
      out += kTrailSegmentVertexCount;
    }

    workItem.mRenderStartIndex += static_cast<std::uint32_t>(maxUploadCount);
    // `erase(first, last)`: the uploaded prefix goes.
    (void)pendingTrails.erase(pendingTrails.begin(), pendingTrails.begin() + maxUploadCount);

    if (segmentBuffer->mappedVertexData != nullptr) {
      if (
        moho::ID3DVertexStream* const vertexStream = segmentBuffer->vertexSheet->GetVertStream(0U);
        vertexStream != nullptr
      ) {
        vertexStream->Unlock();
      }
      segmentBuffer->mappedVertexData = nullptr;
    }

    return true;
  }

  /**
   * Advances active trail work items to the target frame and compacts the
   * active lane while recycling expired entries.
   */
  void PruneExpiredTrailBucketWorkItems(
    STrailRenderBucket& bucket,
    const float frameValue
  )
  {
    if (bucket.activeWorkItems.empty()) {
      return;
    }
    SParticleRenderWorkItem** writeIt = bucket.activeWorkItems.begin();
    for (SParticleRenderWorkItem** readIt = bucket.activeWorkItems.begin(); readIt != bucket.activeWorkItems.end();
         ++readIt) {
      SParticleRenderWorkItem* const workItem = *readIt;
      if (workItem == nullptr) {
        continue;
      }

      if (AdvanceParticleRenderWorkItemCursorToFrame(*workItem, frameValue)) {
        if (bucket.owner != nullptr && workItem->mParticleBuffer != nullptr) {
          bucket.owner->ReleaseTrailSegmentBuffer(static_cast<STrailSegmentBuffer*>(workItem->mParticleBuffer));
        }

        (void)DestroyParticleRenderWorkItem(workItem);
        continue;
      }

      *writeIt = workItem;
      ++writeIt;
    }

    // Pointer elements: dropping the tail is `erase(writeIt, end())`.
    (void)bucket.activeWorkItems.erase(writeIt, bucket.activeWorkItems.end());
  }

  /**
   * Ensures active trail work items exist for pending trail payloads and uploads
   * data batches until payload is consumed or pool capacity is exhausted.
   */
  bool EnsureAndFillTrailBucketWorkItems(
    STrailRenderBucket& bucket,
    const float frameDelta
  )
  {
    const std::size_t workItemCount = bucket.activeWorkItems.size();
    if (workItemCount != 0U) {
      SParticleRenderWorkItem* const tailWorkItem = bucket.activeWorkItems.back();
      if (tailWorkItem != nullptr) {
        (void)UploadPendingTrailsIntoWorkItem(*tailWorkItem, frameDelta, bucket.pendingTrails);
      }
    }

    while (!bucket.pendingTrails.empty()) {
      STrailSegmentBuffer* const pooledBuffer = bucket.owner->AcquireTrailSegmentBuffer();
      if (pooledBuffer == nullptr) {
        // FAF hot-patch (FA-Binary-Patches CameraPerf): the "Ran out of segment buffers" log
        // call is NOPed out; the segments are still discarded.
        bucket.pendingTrails.clear();
        return false;
      }
      auto* const newWorkItem = static_cast<SParticleRenderWorkItem*>(::operator new(sizeof(SParticleRenderWorkItem)));
      (void)InitializeParticleRenderWorkItem(
        *newWorkItem, GetTrailSegmentBufferMaxSegments(*pooledBuffer), pooledBuffer
      );

      bucket.activeWorkItems.push_back(newWorkItem);

      (void)UploadPendingTrailsIntoWorkItem(*newWorkItem, frameDelta, bucket.pendingTrails);
    }

    return true;
  }

  namespace
  {
    struct TrailGatherChunk
    {
      ID3DVertexSheet* sheet = nullptr;
      std::int32_t segCount = 0;
      std::int32_t capacity = 0; // segments the sheet has room for
    };

    struct TrailGatherCache
    {
      std::uint64_t signature = 0U;
      std::size_t activeChunks = 0U;
      std::vector<TrailGatherChunk> chunks;
    };

    std::uint64_t ComputeTrailBucketSignature(
      const STrailRenderBucket& bucket
    )
    {
      // FNV-1a over active work-item pointers, CPU buffers, write generation (ABA-safe), and live cursors.
      std::uint64_t hash = 14695981039346656037ULL;
      const auto mix = [&hash](const std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ULL;
      };
      for (const SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
        if (workItem == nullptr || workItem->mParticleBuffer == nullptr) {
          continue;
        }
        const auto* const buf = static_cast<const STrailSegmentBuffer*>(workItem->mParticleBuffer);
        mix(reinterpret_cast<std::uintptr_t>(workItem));
        mix(reinterpret_cast<std::uintptr_t>(buf->cpuVertices));
        mix(buf->writeGeneration);
        mix((static_cast<std::uint64_t>(workItem->mIntervalCursor) << 32U) | workItem->mRenderStartIndex);
      }
      return hash;
    }

    std::unordered_map<const STrailRenderBucket*, TrailGatherCache>& TrailGatherCaches()
    {
      // Never destroyed: the world's buckets go when the program ends, and each still asks to be forgotten here.
      static auto* const sCaches = new std::unordered_map<const STrailRenderBucket*, TrailGatherCache>();
      return *sCaches;
    }

    CD3DDevice*& TrailGatherDevice()
    {
      static CD3DDevice* sGatherDevice = nullptr;
      return sGatherDevice;
    }

    void ReleaseTrailGatherCache(
      TrailGatherCache& cache
    ) noexcept
    {
      for (TrailGatherChunk& chunk : cache.chunks) {
        delete chunk.sheet;
      }
      cache.chunks.clear();
      cache.activeChunks = 0U;
      cache.signature = 0U;
    }

    bool DrawTrailBucketGathered(
      STrailRenderBucket& bucket
    )
    {
      CD3DDevice* const device = D3D_GetDevice();
      ID3DIndexSheet* const sharedTrailIndexSheet = GetSharedTrailQuadIndexSheet();
      if (device == nullptr || sharedTrailIndexSheet == nullptr) {
        return false;
      }
      ID3DDeviceResources* const resources = device->GetResources();
      if (resources == nullptr) {
        return false;
      }

      auto& caches = TrailGatherCaches();
      CD3DDevice*& gatherDevice = TrailGatherDevice();
      if (gatherDevice != device) {
        for (auto& entry : caches) {
          ReleaseTrailGatherCache(entry.second);
        }
        caches.clear();
        gatherDevice = device;
      }

      auto found = caches.find(&bucket);
      const std::uint64_t signature = ComputeTrailBucketSignature(bucket);
      if (found == caches.end()) {
        found = caches.emplace(&bucket, TrailGatherCache{}).first;
      }
      TrailGatherCache& cache = found->second;
      if (cache.signature != signature || cache.activeChunks == 0U) {
        CD3DVertexFormat* const format = resources->GetVertexFormat(12);
        if (format == nullptr) {
          return false;
        }

        // The live segments of each buffer, clamped to what it can hold.
        std::vector<TrailRun> runs;
        std::vector<const STrailVertex*> sources;
        for (const SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
          if (workItem == nullptr || workItem->mParticleBuffer == nullptr) {
            continue;
          }
          const auto* const buf = static_cast<const STrailSegmentBuffer*>(workItem->mParticleBuffer);
          const std::uint32_t end = std::min(workItem->mRenderStartIndex, buf->maxSegments);
          if (workItem->mIntervalCursor >= end) {
            continue;
          }
          if (buf->cpuVertices == nullptr) {
            return false; // filled while the switch was off: no copy to gather from
          }
          runs.push_back({workItem->mIntervalCursor, end - workItem->mIntervalCursor});
          sources.push_back(static_cast<const STrailVertex*>(buf->cpuVertices));
        }

        // A sheet has room for what the bucket holds, not for the largest draw: every trail type has its own, and
        // Direct3D 12 and Vulkan copy a dynamic buffer again for each frame that draws it.
        const auto ensureChunk = [&](const std::size_t index, const std::int32_t segments) -> TrailGatherChunk* {
          while (cache.chunks.size() <= index) {
            cache.chunks.push_back(TrailGatherChunk{});
          }
          TrailGatherChunk& chunk = cache.chunks[index];
          if (chunk.sheet == nullptr || chunk.capacity < segments) {
            const auto room = static_cast<std::int32_t>(std::min(
              std::bit_ceil(static_cast<std::uint32_t>(std::max(segments, 256))),
              static_cast<std::uint32_t>(kSharedTrailQuadCapacity)
            ));
            delete chunk.sheet;
            chunk.capacity = 0;
            chunk.sheet = resources->NewVertexSheet(1U, static_cast<int>(room * kTrailVerticesPerSegment), format);
            if (chunk.sheet == nullptr) {
              return nullptr;
            }
            chunk.capacity = room;
            if (ID3DVertexStream* const made = chunk.sheet->GetVertStream(0U); made != nullptr) {
              ID3DVertexStream::BufferHandle buffer;
              if (made->GetBuffer(buffer).get() != nullptr) {
                scfa::gal::Device::GetInstance()->CopyWrittenOnly(
                  *buffer
                ); // a draw reads only the segments locked below
              }
            }
          }
          return &chunk;
        };

        std::size_t chunkIndex = 0U;
        TrailGatherChunk* activeChunk = nullptr;
        ID3DVertexStream* stream = nullptr;
        STrailVertex* dst = nullptr;
        const bool gathered = GatherTrailRuns(
          runs, static_cast<std::uint32_t>(kSharedTrailQuadCapacity), [&](const std::uint32_t segments) {
          activeChunk = ensureChunk(chunkIndex, static_cast<std::int32_t>(segments));
          stream = activeChunk != nullptr ? activeChunk->sheet->GetVertStream(0U) : nullptr;
          // Discard: the card may still draw the last frame from the old contents.
          dst = stream != nullptr
            ? static_cast<STrailVertex*>(
                stream->Lock(0, static_cast<int>(segments * kTrailVerticesPerSegment), false, true)
              )
            : nullptr;
          return dst != nullptr;
        }, [&](const std::size_t buffer, const std::uint32_t from, const std::uint32_t to, const std::uint32_t count) {
          std::memcpy(
            dst + static_cast<std::size_t>(to) * kTrailSegmentVertexCount,
            sources[buffer] + static_cast<std::size_t>(from) * kTrailSegmentVertexCount,
            static_cast<std::size_t>(count) * kTrailSegmentVertexCount * sizeof(STrailVertex)
          );
        }, [&](const std::uint32_t segments) {
          stream->Unlock();
          activeChunk->segCount = static_cast<std::int32_t>(segments);
          ++chunkIndex;
        }
        );
        if (!gathered) {
          cache.activeChunks = 0U;
          cache.signature = 0U;
          return false;
        }
        cache.activeChunks = chunkIndex;
        cache.signature = signature;
      }

      for (std::size_t i = 0U; i < cache.activeChunks; ++i) {
        const TrailGatherChunk& chunk = cache.chunks[i];
        if (chunk.sheet == nullptr || chunk.segCount <= 0) {
          continue;
        }
        SD3DVertexRange vertexSheetView{};
        vertexSheetView.sheet = chunk.sheet;
        vertexSheetView.startVertex = 0;
        vertexSheetView.baseVertex = 0;
        vertexSheetView.endVertex = (kTrailVerticesPerSegment * chunk.segCount) - 1;

        SD3DIndexRange indexSheetView{};
        indexSheetView.sheet = sharedTrailIndexSheet;
        indexSheetView.startIndex = kTrailIndicesPerSegment * (kSharedTrailQuadCapacity - chunk.segCount);
        indexSheetView.indexCount = kTrailIndicesPerSegment * chunk.segCount;

        std::int32_t primitiveType = kTriangleListPrimitiveType;
        (void)device->DrawTriangleList(&vertexSheetView, &indexSheetView, &primitiveType);
      }
      return true;
    }
  } // namespace

  void ForgetGatheredTrails(
    const STrailRenderBucket& bucket
  )
  {
    auto& caches = TrailGatherCaches();
    if (const auto found = caches.find(&bucket); found != caches.end()) {
      ReleaseTrailGatherCache(found->second);
      caches.erase(found);
    }
  }

  void ClearAllGatheredTrails()
  {
    auto& caches = TrailGatherCaches();
    for (auto& entry : caches) {
      ReleaseTrailGatherCache(entry.second);
    }
    caches.clear();
    TrailGatherDevice() = nullptr;
  }

  /**
   * Selects the trail technique, then renders active trail work items in order
   * when the current bucket is allowed to draw.
   */
  bool RenderTrailBucket(
    STrailRenderBucket& bucket,
    const float frameValue,
    const bool onlyTLight
  )
  {
    PruneExpiredTrailBucketWorkItems(bucket, frameValue);
    (void)EnsureAndFillTrailBucketWorkItems(bucket, frameValue);

    const std::size_t activeWorkItemCount = bucket.activeWorkItems.size();
    if (activeWorkItemCount == 0U || onlyTLight) {
      return false;
    }

    bucket.SelectTechnique();

    if (ren_TrailBatch && activeWorkItemCount > 1U && DrawTrailBucketGathered(bucket)) {
      return true;
    }

    for (SParticleRenderWorkItem* const workItem : bucket.activeWorkItems) {
      if (workItem == nullptr || workItem->mParticleBuffer == nullptr) {
        continue;
      }

      const std::uint32_t startIndex = workItem->mIntervalCursor;
      const std::uint32_t segmentCount =
        (workItem->mRenderStartIndex > startIndex) ? (workItem->mRenderStartIndex - startIndex) : 0U;
      if (segmentCount == 0U) {
        continue;
      }

      DrawTrailSegmentBatch(
        *static_cast<STrailSegmentBuffer*>(workItem->mParticleBuffer),
        static_cast<std::int32_t>(segmentCount),
        static_cast<std::int32_t>(startIndex)
      );
    }

    return true;
  }
} // namespace moho
