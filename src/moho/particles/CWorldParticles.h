// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/Map.h"
#include <memory>
#include "moho/particles/ParticleRenderBuckets.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/particles/BeamRenderHelpers.h"
#include "moho/particles/SWorldBeam.h"
#include "moho/particles/SWorldParticle.h"

namespace scfa::gal
{
  class Texture;
}

namespace moho
{
  class ID3DRenderTarget;
  struct GeomCamera3;
  class ID3DIndexSheet;

  /**
   * Stores beam render-bucket state on `CWorldParticles`.
   */
  struct SBeamBucketContainer
  {
    CD3DVertexSheet* mVertexSheet = nullptr;
    BeamBucketMap mBuckets;

    /**
     * It used to live as `CWorldParticles::ShutdownBeamBuckets`, called explicitly from the destructor body -- and
     * since `mBeams` is an ordinary member, the compiler emitted this teardown again afterwards.
     */
    ~SBeamBucketContainer()
    {
      delete mVertexSheet;
    }
  };

  /**
   * Ordering of the render buckets: ascending `sortScalar`, then the state
   * byte, blend and z modes, the two texture handles and the tag.
   */
  struct ParticleBucketKeyLess
  {
    [[nodiscard]] static bool operator()(
      const SParticleBucketKey& lhs,
      const SParticleBucketKey& rhs
    ) noexcept
    {
      return IsParticleBucketKeyRhsLessThanLhs(rhs, lhs);
    }
  };

  /**
   * The render-bucket map.
   */
  using ParticleBucketMap = fa::map<SParticleBucketKey, SParticleRenderBucket*, ParticleBucketKeyLess>;

  /**
   * Same ordering for the trail buckets.
   */
  struct TrailBucketKeyLess
  {
    [[nodiscard]] static bool operator()(
      const STrailBucketKey& lhs,
      const STrailBucketKey& rhs
    ) noexcept
    {
      return IsTrailBucketKeyRhsLessThanLhs(rhs, lhs);
    }
  };

  using TrailBucketMap = fa::map<STrailBucketKey, STrailRenderBucket*, TrailBucketKeyLess>;

  extern int ren_RefractionCopyRect; // added in our engine implementation

  class CWorldParticles
  {
  public:
    /**
     * The default starts at FAF's size. Bound both its growth and one gathered copy of the live instances.
     */
    static constexpr int kLargePooledParticleBufferCount = 4096;
    static constexpr int kMaxPooledParticleBufferCount = 4 * kLargePooledParticleBufferCount;
    static constexpr int kParticleBufferCapacity = 200;

    /**
     * Initializes global world-particle pool/map sentinel lanes and key scratch
     * storage.
     */
    CWorldParticles();

    /**
     * Tears down the singleton world-particles state, including beam buckets and pooled render storage. Declaring it
     * virtual put a phantom slot in front of the eight real ones and shifted every one of them down a place.
     */
    ~CWorldParticles();

    /**
     * Lazily allocates particle and trail pooled buffers used by world-particle
     * render bucket upload paths.
     */
    void Init();

    /**
     * Takes a free buffer, growing an exhausted default pool one buffer at a time.
     * Returns nullptr at the limit or if growth fails.
     */
    [[nodiscard]] ParticleBuffer* AcquireParticleBuffer();

    /**
     * Returns one particle buffer to the available pool
     * (`mAvailableParticleBuffers.push_back`).
     */
    void ReleaseParticleBuffer(ParticleBuffer* particleBuffer);

    /**
     * Takes the lowest-addressed pooled trail-segment buffer out of
     * `mTrailSegmentPool`; `nullptr` when the pool is empty.
     */
    [[nodiscard]] STrailSegmentBuffer* AcquireTrailSegmentBuffer();

    /**
     * Returns one trail-segment buffer to `mTrailSegmentPool`.
     */
    void ReleaseTrailSegmentBuffer(STrailSegmentBuffer* segmentBuffer);

  public:
    // ---- the eight virtuals, in vtable order -------------------------------
    //
    // The pure-virtual base they implement is `IWorldParticles`, whose own
    // table is eight consecutive `_purecall` slots.

    /**
     * Clears the runtime particle, refracting-particle and trail bucket lanes this instance owns, deleting each bucket
     * payload before its node and dropping the two cached bucket pointers and lookup keys.
     */
    virtual void ClearRenderBuckets();

    /**
     * Inserts one beam into the persistent beam render-bucket map.
     */
    virtual void AddBeam(const SWorldBeam& beam);

    /**
     * Resolves/creates the world-particle bucket for one particle payload and appends that payload into the bucket
     * pending vector.
     */
    virtual void AddWorldParticle(const SWorldParticle& particle, SParticleRenderBucket** bucketCacheSlot);

    /**
     * Resolves/creates the trail bucket for one trail payload and appends that
     * payload into the bucket pending vector.
     */
    virtual void AddTrail(const SWorldTrail& trail, STrailRenderBucket** bucketCacheSlot);

    /**
     * Dispatches one submit-buffer payload into world-particle, trail, and beam
     * append paths in original order.
     */
    virtual void AddParticles(const SParticleBuffer& batch);

    /**
     * Added in our engine implementation (ren_ParticlesPerFrame): AddParticles for a beat's batch, with the particles
     * over that number left for the next frames. The batch stays alive until they are added.
     */
    void AddParticlesOverFrames(std::shared_ptr<const SParticleBuffer> batch);

    /**
     * Added in our engine implementation: adds the next share of what AddParticlesOverFrames left; `all` adds the
     * rest. Once per frame.
     */
    void AddWaitingParticles(bool all);

    /**
     * Added in our engine implementation (`wld_BeatAhead`): AddParticles for a batch whose particles are packed
     * already. Each group goes to its bucket as one run, so its number of particles costs this thread nothing.
     */
    void AddPackedParticles(const SParticleBuffer& batch, const std::shared_ptr<const PackedParticles>& packed);

    /**
     * Sets particle camera shader variables, optionally renders beams, then
     * renders particle buckets on the correct side of the water-surface gate.
     */
    virtual char
    RenderEffects(GeomCamera3* camera, char renderWaterSurface, char suppressTLight, int tick, float frameAlpha);

    /**
     * Renders the refracting particle-bucket lane with the particle background
     * texture bound and camera shader state initialized.
     */
    virtual void RenderRefractingEffects(
      GeomCamera3* camera,
      int tick,
      float frameDelta,
      const std::shared_ptr<ID3DRenderTarget>& backgroundTexture
    );

    /**
     * Added in our engine implementation (`ren_RefractionCopyRect`): adds to `cover` what `RenderRefractingEffects`
     * will draw at this tick and `frameDelta`. Uploads the waiting particles, as that call would.
     */
    void CoverRefractingEffects(ScreenCover& cover, int tick, float frameDelta);

    /**
     * Advances beat counter and clears transient beam bucket contents.
     */
    virtual void AdvancementBeat();

    /**
     * Every pooled particle buffer, including the ones currently bound to a render work item. The D3D device's reset
     * path walks this to drop every buffer's GPU handles (inlined there).
     */
    [[nodiscard]] const fa::list<ParticleBuffer*>& PooledBuffers() const noexcept
    {
      return mParticleBuffers;
    }

  private:
    friend void DestroyWorldParticlesSingleton();

    /**
     * The render bucket of `particle`, made when there is none.
     */
    [[nodiscard]] SParticleRenderBucket& BucketOf(const SWorldParticle& particle);

    /**
     * Lets each group wait in its bucket, as one run.
     */
    void AddPackedGroups(const std::shared_ptr<const PackedParticles>& packed);

    /**
     * Every pooled particle buffer and the subset not bound to a render work
     * item. Both list heads are bought by the member constructors (`_Buy_head`)
     * before the constructor body runs; `~CWorldParticles` tears them down
     * through `_Tidy`.
     */
    fa::list<ParticleBuffer*> mParticleBuffers;
    fa::list<ParticleBuffer*> mAvailableParticleBuffers;
    /**
     * Pooled trail-segment vertex buffers.
     */
    fa::set<STrailSegmentBuffer*> mTrailSegmentPool;

    /**
     * The three render-bucket maps, and beside each the scratch key the lookup
     * builds and the bucket that key last resolved to -- so a run of particles
     * sharing one key skips the tree walk entirely.
     */
    ParticleBucketMap mParticleBuckets;
    ParticleBucketMap mRefractingParticleBuckets;
    TrailBucketMap mTrailBuckets;
    SParticleBucketKey mParticleBucketLookupKey;
    SParticleRenderBucket* mCachedParticleBucket = nullptr;
    STrailBucketKey mTrailBucketLookupKey;
    STrailRenderBucket* mCachedTrailBucket = nullptr;

    std::int32_t mBeatsSincePause = 0;
    bool mInstantiated = false;
    SBeamBucketContainer mBeams;
  };

  extern CWorldParticles sWorldParticles;

  /**
   * Destroys the world-particles singleton runtime storage and resets the
   * pooled bucket/list state.
   */
  void DestroyWorldParticlesSingleton();

  /**
   * Returns the shared trail-quad index sheet used by trail bucket draw
   * helpers.
   */
  [[nodiscard]] ID3DIndexSheet* GetSharedTrailQuadIndexSheet() noexcept;

  /**
   * Releases the shared trail-quad index-sheet singleton and clears its global
   * ownership lane.
   */
  void DestroySharedTrailQuadIndexSheet() noexcept;

  /**
   * Rebuilds the shared trail-quad index sheet and populates one 4-vertex /
   * 6-index quad pattern for `0x4000` quads.
   */
  int RebuildSharedTrailQuadIndexSheet();
} // namespace moho
