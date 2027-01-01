// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <memory>
#include "moho/particles/CWorldParticles.h"

#include <optional>

#include "scfa/gal/RenderProfiler.h"

#include <cstring>
#include <cstdlib>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/particles/ParticleLowRes.h"
#include "moho/particles/MovementDust.h"
#include "moho/particles/MovementDustProfile.h"
#include "legacy/containers/AutoPtr.h"
#include "scfa/gal/EffectVariable.hpp"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/console/CConCommand.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/ID3DIndexSheet.h"
#include "moho/render/SParticleBuffer.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DIndexSheet.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/particles/ParticleRenderBuckets.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace moho
{
  // The eighteen particle shader-vars below are defined ahead of the
  // bootstrap object further down in this file: C++ constructs a translation
  // unit's namespace-scope objects in definition order, so each one is
  // default-constructed before its registrar runs `RegisterShaderVar` on it.
  // No other translation unit reads them during static initialization.

  /**
   * The particle `ViewMatrix` shader-var.
   */
  ShaderVar shaderVarParticleViewMatrix;

  /**
   * The particle `Projection` shader-var.
   */
  ShaderVar shaderVarParticleProjection;

  /**
   * The particle `WorldToProjection` shader-var.
   */
  ShaderVar shaderVarParticleWorldToProjection;

  /**
   * The particle `InverseViewMatrix` shader-var.
   */
  ShaderVar shaderVarParticleInverseViewMatrix;

  /**
   * The particle `ParticleSystemPosition` shader-var.
   */
  ShaderVar shaderVarParticleParticleSystemPosition;

  /**
   * The particle `time` shader-var.
   */
  ShaderVar shaderVarParticleTime;

  /**
   * The particle `ParticleSystemShape` shader-var.
   */
  ShaderVar shaderVarParticleParticleSystemShape;

  /**
   * The particle `ParticleSpread` shader-var.
   */
  ShaderVar shaderVarParticleParticleSpread;

  /**
   * The particle `ParticleSpeed` shader-var.
   */
  ShaderVar shaderVarParticleParticleSpeed;

  /**
   * The particle `ParticleSystemHeight` shader-var.
   */
  ShaderVar shaderVarParticleParticleSystemHeight;

  /**
   * The particle `ParticleSize` shader-var.
   */
  ShaderVar shaderVarParticleParticleSize;

  /**
   * The particle `DragEnabled` shader-var.
   */
  ShaderVar shaderVarParticleDragEnabled;

  /**
   * The particle `DragCoeff` shader-var.
   */
  ShaderVar shaderVarParticleDragCoeff;

  /**
   * The particle `invDragCoeff` shader-var.
   */
  ShaderVar shaderVarParticleInvDragCoeff;

  /**
   * The particle `invDragCoeffSq` shader-var.
   */
  ShaderVar shaderVarParticleInvDragCoeffSq;

  /**
   * The particle `BackgroundTexture` shader-var.
   */
  ShaderVar shaderVarParticleBackgroundTexture;

  /**
   * The particle `ParticleTexture0` shader-var.
   */
  ShaderVar shaderVarParticleParticleTexture0;

  /**
   * The particle `ParticleTexture1` shader-var.
   */
  ShaderVar shaderVarParticleParticleTexture1;

  extern float efx_ParticleWaterSurface;
} // namespace moho

namespace
{

  constexpr int kPooledParticleBufferCount = 400;
  constexpr int kPooledTrailSegmentBufferCount = 100;
  constexpr std::uint32_t kTrailSegmentCapacity = 100U;

  /**
   * FAF FA-Binary-Patches #165 (Increase particle and segment render-buffer pool capacities):
   * the pools `Init` fills, 4096 particle buffers (was 400) and 400 trail-segment buffers (was 100).
   */
  constexpr int kLargePooledTrailSegmentBufferCount = 400;

  constexpr int kTrailVertexFormatToken = 12;
  constexpr std::uint32_t kTrailVertexSheetUsageToken = 1U;
  constexpr int kTrailVertexSheetFrequencyToken = 400;

  constexpr int kSharedTrailIndexSheetSize = 0x18000;
  constexpr std::uint32_t kSharedTrailQuadCount = 0x4000U;
  constexpr std::uint32_t kIndicesPerTrailQuad = 6U;

  /**
   * Owns the shared trail-quad index sheet.
   */
  fa::auto_ptr<moho::ID3DIndexSheet> sSharedTrailQuadIndexSheet;

  moho::TConVar<float> gTConVar_efx_ParticleWaterSurface(
    "efx_ParticleWaterSurface",
    "Sort order at which particles start rendering under water",
    &moho::efx_ParticleWaterSurface
  );

  void register_ShaderVarParticleWorldToProjection()
  {
    moho::RegisterShaderVar("WorldToProjection", &moho::shaderVarParticleWorldToProjection, "particle");
  }

  void register_ShaderVarParticleViewMatrix()
  {
    moho::RegisterShaderVar("ViewMatrix", &moho::shaderVarParticleViewMatrix, "particle");
  }

  void register_ShaderVarParticleInverseViewMatrix()
  {
    moho::RegisterShaderVar("InverseViewMatrix", &moho::shaderVarParticleInverseViewMatrix, "particle");
  }

  void register_ShaderVarParticleProjection()
  {
    moho::RegisterShaderVar("Projection", &moho::shaderVarParticleProjection, "particle");
  }

  void register_ShaderVarParticleParticleSystemPosition()
  {
    moho::RegisterShaderVar("ParticleSystemPosition", &moho::shaderVarParticleParticleSystemPosition, "particle");
  }

  void register_ShaderVarParticleTime()
  {
    moho::RegisterShaderVar("time", &moho::shaderVarParticleTime, "particle");
  }

  void register_ShaderVarParticleParticleSystemShape()
  {
    moho::RegisterShaderVar("ParticleSystemShape", &moho::shaderVarParticleParticleSystemShape, "particle");
  }

  void register_ShaderVarParticleParticleSpread()
  {
    moho::RegisterShaderVar("ParticleSpread", &moho::shaderVarParticleParticleSpread, "particle");
  }

  void register_ShaderVarParticleParticleSpeed()
  {
    moho::RegisterShaderVar("ParticleSpeed", &moho::shaderVarParticleParticleSpeed, "particle");
  }

  void register_ShaderVarParticleParticleSystemHeight()
  {
    moho::RegisterShaderVar("ParticleSystemHeight", &moho::shaderVarParticleParticleSystemHeight, "particle");
  }

  void register_ShaderVarParticleParticleSize()
  {
    moho::RegisterShaderVar("ParticleSize", &moho::shaderVarParticleParticleSize, "particle");
  }

  void register_ShaderVarParticleDragEnabled()
  {
    moho::RegisterShaderVar("DragEnabled", &moho::shaderVarParticleDragEnabled, "particle");
  }

  void register_ShaderVarParticleDragCoeff()
  {
    moho::RegisterShaderVar("DragCoeff", &moho::shaderVarParticleDragCoeff, "particle");
  }

  void register_ShaderVarParticleInvDragCoeff()
  {
    moho::RegisterShaderVar("invDragCoeff", &moho::shaderVarParticleInvDragCoeff, "particle");
  }

  void register_ShaderVarParticleInvDragCoeffSq()
  {
    moho::RegisterShaderVar("invDragCoeffSq", &moho::shaderVarParticleInvDragCoeffSq, "particle");
  }

  void register_ShaderVarParticleBackgroundTexture()
  {
    moho::RegisterShaderVar("BackgroundTexture", &moho::shaderVarParticleBackgroundTexture, "particle");
  }

  void register_ShaderVarParticleParticleTexture0()
  {
    moho::RegisterShaderVar("ParticleTexture0", &moho::shaderVarParticleParticleTexture0, "particle");
  }

  void register_ShaderVarParticleParticleTexture1()
  {
    moho::RegisterShaderVar("ParticleTexture1", &moho::shaderVarParticleParticleTexture1, "particle");
  }

  struct ParticleShaderVarBootstrap
  {
    ParticleShaderVarBootstrap()
    {
      register_ShaderVarParticleWorldToProjection();
      register_ShaderVarParticleViewMatrix();
      register_ShaderVarParticleInverseViewMatrix();
      register_ShaderVarParticleProjection();
      register_ShaderVarParticleParticleSystemPosition();
      register_ShaderVarParticleTime();
      register_ShaderVarParticleParticleSystemShape();
      register_ShaderVarParticleParticleSpread();
      register_ShaderVarParticleParticleSpeed();
      register_ShaderVarParticleParticleSystemHeight();
      register_ShaderVarParticleParticleSize();
      register_ShaderVarParticleDragEnabled();
      register_ShaderVarParticleDragCoeff();
      register_ShaderVarParticleInvDragCoeff();
      register_ShaderVarParticleInvDragCoeffSq();
      register_ShaderVarParticleBackgroundTexture();
      register_ShaderVarParticleParticleTexture0();
      register_ShaderVarParticleParticleTexture1();
    }
  };

  ParticleShaderVarBootstrap gParticleShaderVarBootstrap;

  // A `ResolveParticleTechniqueSuffix(blendMode, allowRefract, assertLine)` free
  // function previously lived here, byte-for-byte identical (same switch, same case
  // strings) to moho/particles/BeamRenderHelpers.cpp's own
  // `ResolveParticleTechniqueSuffix` (called for real there: BuildBeamTechniqueName
  // and two selection-technique builders). This file has no
  // blend-mode-to-technique-name construction of its own -- no caller -- so it was
  // a speculative. Removed; BeamRenderHelpers.cpp's copy is the evidenced one.

  void BindParticleCameraShaderState(
    moho::GeomCamera3* const camera,
    const int tick,
    const float frameDelta
  )
  {
    if (camera == nullptr) {
      return;
    }

    if (moho::shaderVarParticleViewMatrix.Exists()) {
      moho::shaderVarParticleViewMatrix.mEffectVariable->SetMatrix4x4(&camera->view);
    }

    if (moho::shaderVarParticleProjection.Exists()) {
      moho::shaderVarParticleProjection.mEffectVariable->SetMatrix4x4(&camera->projection);
    }

    if (moho::shaderVarParticleWorldToProjection.Exists()) {
      moho::shaderVarParticleWorldToProjection.mEffectVariable->SetMatrix4x4(&camera->viewProjection);
    }

    if (moho::shaderVarParticleInverseViewMatrix.Exists()) {
      moho::shaderVarParticleInverseViewMatrix.mEffectVariable->SetMatrix4x4(&camera->inverseView);
    }

    const float time = static_cast<float>(tick) + frameDelta;
    if (moho::shaderVarParticleTime.Exists()) {
      moho::shaderVarParticleTime.mEffectVariable->SetFloat(time);
    }
  }

  /**
   * Frees the buffers the pool owns.
   */
  void ReleaseTrailSegmentPoolBuffers(
    moho::TrailSegmentPool& pool
  ) noexcept
  {
    for (moho::STrailSegmentBuffer* const segmentBuffer : pool) {
      if (segmentBuffer == nullptr) {
        continue;
      }

      delete segmentBuffer->vertexSheet;
      segmentBuffer->vertexSheet = nullptr;
      ::operator delete(segmentBuffer->cpuVertices);
      segmentBuffer->cpuVertices = nullptr;
      ::operator delete(segmentBuffer);
    }
  }

} // namespace

namespace moho
{
  /**
   * FAF FA-Binary-Patches #165 switch: 0 brings back the original pool sizes. Read when the pools are filled.
   */
  int ren_RefractionCopyRect = 1;
  TConVar<int> gTConVar_ren_RefractionCopyRect(
    "ren_RefractionCopyRect",
    "Refracting effects (heat haze): 1 (the default) the copy of the frame they bend is made only around them, and not "
    "at "
    "all without one in view; 0 of the whole view, as before. The picture is the same.",
    &ren_RefractionCopyRect
  );

  bool ren_LargeParticlePools = true;
  TConVar<bool> gTConVar_ren_LargeParticlePools(
    "ren_LargeParticlePools",
    "Start with 4096 particle buffers (up to 16384 on demand) and 400 trail-segment buffers. "
    "0 keeps the original fixed 400 and 100. Read once, when the first "
    "world particle is drawn, so set it at startup (/con ren_LargeParticlePools=0).",
    &ren_LargeParticlePools
  );

  /**
   * Added in our engine implementation: the particles of one beat added per frame at most (0: all at
   * once, as the original).
   */
  int ren_ParticlesPerFrame = 6000;
  TConVar<int> gTConVar_ren_ParticlesPerFrame(
    "ren_ParticlesPerFrame",
    "At most this many new particles of a game tick are added to the screen per frame; the rest follow in the next "
    "frames "
    "of the tick, in the same order (0: all in one frame).",
    &ren_ParticlesPerFrame
  );

  namespace
  {
    /**
     * What AddParticlesOverFrames left. Client only, main thread.
     */
    struct WaitingParticles
    {
      std::shared_ptr<const SParticleBuffer> batch;
      std::size_t next = 0U;
      std::size_t share = 0U;
    };

    WaitingParticles sWaitingParticles;
  } // namespace

  /**
   * Added in our engine implementation: switch for AddWorldParticle's cached-bucket shortcut
   * (ParticleMatchesBucketKey). Live.
   */
  bool ren_ParticleKeyShortcut = true;
  TConVar<bool> gTConVar_ren_ParticleKeyShortcut(
    "ren_ParticleKeyShortcut",
    "Reuse the cached particle bucket when the particle's key would match, without building the key (same buckets).",
    &ren_ParticleKeyShortcut
  );
} // namespace moho

namespace
{
  /**
   * Added in our engine implementation: whether `texture`'s already resolved resource is the handle `keyHandle` holds
   * (the raw pointer `AreParticleBucketKeysEquivalent` compares).
   */
  [[nodiscard]] bool ParticleTextureMatchesKey(
    const moho::CParticleTexture* const texture,
    const moho::TextureSheetHandle& keyHandle
  ) noexcept
  {
    if (texture == nullptr) {
      return keyHandle.get() == nullptr;
    }
    return texture->mTextureResource &&
      static_cast<const void*>(texture->mTextureResource.get()) == static_cast<const void*>(keyHandle.get());
  }

  /**
   * Added in our engine implementation: whether the key `InitializeParticleBucketKeyFromWorldParticle` would build for
   * `particle` is equivalent (`AreParticleBucketKeysEquivalent`) to `key`, without building it.
   */
  [[nodiscard]] bool ParticleMatchesBucketKey(
    const moho::SParticleBucketKey& key,
    const moho::SWorldParticle& particle
  )
  {
    return key.sortScalar == particle.mSortOrder && key.dragEnabled == particle.mDragEnabled &&
      key.blendMode == std::to_underlying(particle.mBlendMode) && key.zMode == std::to_underlying(particle.mZMode) &&
      ParticleTextureMatchesKey(particle.mTexture.tex, key.texture0) &&
      ParticleTextureMatchesKey(particle.mRampTexture.tex, key.texture1) && key.tag == particle.mTypeTag;
  }

  [[nodiscard]] moho::SParticleBucketKey* InitializeParticleBucketKeyFromWorldParticle(
    moho::SParticleBucketKey* const key,
    const moho::SWorldParticle& particle
  )
  {
    if (key == nullptr) {
      return nullptr;
    }

    key->texture0.reset();
    key->texture1.reset();
    key->tag = fa::string{};

    key->sortScalar = particle.mSortOrder;
    key->dragEnabled = particle.mDragEnabled;

    moho::CParticleTexture::TextureResourceHandle texture0{};
    if (particle.mTexture.tex != nullptr) {
      particle.mTexture.tex->GetTexture(texture0);
    }
    key->texture0 = texture0;

    moho::CParticleTexture::TextureResourceHandle texture1{};
    if (particle.mRampTexture.tex != nullptr) {
      particle.mRampTexture.tex->GetTexture(texture1);
    }
    key->texture1 = texture1;

    key->tag.assign(particle.mTypeTag, 0U, fa::string::npos);
    key->blendMode = std::to_underlying(particle.mBlendMode);
    key->zMode = std::to_underlying(particle.mZMode);
    return key;
  }

  // They were transcribed here as `ParticleBucketKeyValueRuntime` /
  // `TrailBucketKeyValueRuntime` plus four free `CopyConstruct*` helpers, two
  // of which had no caller at all.

} // namespace

namespace moho
{
  // `efx_ParticleWaterSurface` is defined in moho/effects/rendering/CEfxEmitter.cpp
  // (plan WPL.4: the simulation's emitters read it); its console variable is above.

  CWorldParticles sWorldParticles{};

  ID3DIndexSheet* GetSharedTrailQuadIndexSheet() noexcept
  {
    return sSharedTrailQuadIndexSheet.get();
  }

  /**
   * Releases the shared trail-quad index-sheet singleton and clears its global
   * ownership lane.
   */
  void DestroySharedTrailQuadIndexSheet() noexcept
  {
    sSharedTrailQuadIndexSheet.reset();
  }

  /**
   * Rebuilds the shared trail-quad index sheet and populates one 4-vertex /
   * 6-index quad pattern for `0x4000` quads.
   */
  int RebuildSharedTrailQuadIndexSheet()
  {
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();

    sSharedTrailQuadIndexSheet =
      fa::auto_ptr<ID3DIndexSheet>(resources->CreateIndexSheet(false, kSharedTrailIndexSheetSize));

    if (sSharedTrailQuadIndexSheet.get() == nullptr) {
      return 0;
    }

    const std::uint32_t indexCount = sSharedTrailQuadIndexSheet->GetSize();
    std::int16_t* const mappedIndices = sSharedTrailQuadIndexSheet->Lock(0U, indexCount, false, false);
    if (mappedIndices == nullptr) {
      return 0;
    }

    // That ordering is what makes `DrawTrailSegmentBatch` work: it draws `6 * segmentCount` indices starting at `6 *
    // (0x4000 - segmentCount)`, i.e. the TAIL of the sheet, which holds exactly quads 0..segmentCount-1. Filling front
    // to front instead left that tail holding quads 0x4000-N..0x3FFF, whose vertex numbers run to ~65532 - thousands of
    // vertices past the end of the trail's own buffer - so every ribbon quad collapsed and a polytrail rendered as a
    // line of disconnected specks instead of a continuous strip.
    for (std::uint32_t quadIndex = 0U; quadIndex < kSharedTrailQuadCount; ++quadIndex) {
      const std::uint16_t baseVertex = static_cast<std::uint16_t>(quadIndex * 4U);
      const std::uint32_t indexBase = (kSharedTrailQuadCount - 1U - quadIndex) * kIndicesPerTrailQuad;

      mappedIndices[indexBase + 0U] = static_cast<std::int16_t>(baseVertex + 0U);
      mappedIndices[indexBase + 1U] = static_cast<std::int16_t>(baseVertex + 1U);
      mappedIndices[indexBase + 2U] = static_cast<std::int16_t>(baseVertex + 2U);
      mappedIndices[indexBase + 3U] = static_cast<std::int16_t>(baseVertex + 0U);
      mappedIndices[indexBase + 4U] = static_cast<std::int16_t>(baseVertex + 2U);
      mappedIndices[indexBase + 5U] = static_cast<std::int16_t>(baseVertex + 3U);
    }

    sSharedTrailQuadIndexSheet->Unlock();
    return 1;
  }

  /**
   * Initializes global world-particle pool/map sentinel lanes and key scratch
   * storage.
   */
  CWorldParticles::CWorldParticles()
  {
    // Every member above is built by its own constructor before this body runs,
    // the three bucket maps' header sentinels likewise, and the two lookup
    // keys' string and handle lanes.
    mBeatsSincePause = 0;
    mInstantiated = false;
    mBeams.mVertexSheet = nullptr;
    mBeams.mBuckets.clear();
  }

  /**
   * Tears down the singleton world-particles state, including beam buckets
   * and pooled render storage.
   */
  CWorldParticles::~CWorldParticles()
  {
    DestroyWorldParticlesSingleton();

    // What followed here -- release the trail lookup key, then the particle
    // lookup key, then the three bucket maps -- is reverse declaration order,
    // so it is the member teardown MSVC emits, not a source line.
    // `ResetParticleBucketKeyResources` and its trail twin are those keys'
    // implicit destructors; they stay named because the scratch-key lookups
    // below call them deliberately. mBeams, mTrailSegmentPool
    // (`erase(begin(), end())` + head free), mAvailableParticleBuffers and
    // mParticleBuffers are destroyed by their member destructors after this
    // body.
  }

  ParticleBuffer* CWorldParticles::AcquireParticleBuffer()
  {
    if (mAvailableParticleBuffers.empty()) {
      // Init chose the pool size. A later console change must not grow the original 400-buffer pool.
      const auto count = mParticleBuffers.size();
      if (count >= kLargePooledParticleBufferCount && count < kMaxPooledParticleBufferCount) {
        try {
          const scfa::MayBeRefused without(scfa::RefusableRequest::EffectBatch);
          auto buffer = mParticleBuffers.back()->MakeSibling();
          mParticleBuffers.push_back(buffer.get());
          return buffer.release();
        } catch (const std::bad_alloc&) {
          // A cosmetic work item can still give up its buffer.
        }
      }
      // Prioritise ordinary effects even if the shortage occurs between dust updates.
      if (!movementdust::FreeDustBuffers() || mAvailableParticleBuffers.empty())
        return nullptr;
    }

    // Changed in our engine implementation: the buffer released last. A buffer makes its GPU buffers on first use
    // and keeps them (ParticleBuffer::Initialize), so oldest-first walks the whole pool: with FAF's 4096 buffers
    // (FA-Binary-Patches #165) every play reached about 11 never-used ones, each new buffer's memory kept to the
    // end (WPE.16). Last-released-first keeps reusing the ones already made. Particles are drawn only, and each
    // use refills its buffer with a discard lock, so the order shows nowhere.
    ParticleBuffer* const particleBuffer = mAvailableParticleBuffers.back();
    mAvailableParticleBuffers.pop_back();
    return particleBuffer;
  }

  /**
   * Returns one particle buffer to the available pool.
   */
  void CWorldParticles::ReleaseParticleBuffer(
    ParticleBuffer* const particleBuffer
  )
  {
    mAvailableParticleBuffers.push_back(particleBuffer);
  }

  /**
   * Takes the lowest-addressed pooled trail-segment buffer out of
   * `mTrailSegmentPool`; `nullptr` when the pool is empty.
   */
  STrailSegmentBuffer* CWorldParticles::AcquireTrailSegmentBuffer()
  {
    if (mTrailSegmentPool.empty()) {
      return nullptr;
    }

    const auto first = mTrailSegmentPool.begin();
    STrailSegmentBuffer* const segmentBuffer = *first;
    (void)mTrailSegmentPool.erase(first);
    return segmentBuffer;
  }

  /**
   * Returns one trail-segment buffer to `mTrailSegmentPool` (`set::insert`).
   */
  void CWorldParticles::ReleaseTrailSegmentBuffer(
    STrailSegmentBuffer* const segmentBuffer
  )
  {
    (void)mTrailSegmentPool.insert(segmentBuffer);
  }

  /**
   * Inserts one beam into the persistent beam render-bucket map.
   */
  void CWorldParticles::AddBeam(
    const SWorldBeam& beam
  )
  {
    AddBeamToTextureBuckets(mBeams.mBuckets, beam);
  }

  /**
   * Resolves/creates one world-particle render bucket and appends one world
   * particle payload into its pending vector.
   */
  void CWorldParticles::AddWorldParticle(
    const SWorldParticle& particle,
    SParticleRenderBucket** const bucketCacheSlot
  )
  {
    if (mBeatsSincePause > 5) {
      return;
    }

    Init();
    if (bucketCacheSlot != nullptr && *bucketCacheSlot != nullptr) {
      (*bucketCacheSlot)->pendingParticles.push_back(particle);
      return;
    }

    SParticleRenderBucket& bucket = BucketOf(particle);
    bucket.pendingParticles.push_back(particle);
    if (bucketCacheSlot != nullptr && &bucket == mCachedParticleBucket) {
      *bucketCacheSlot = &bucket;
    }
  }

  SParticleRenderBucket& CWorldParticles::BucketOf(
    const SWorldParticle& particle
  )
  {
    // Added in our engine implementation: the cached bucket's key matches without
    // building a new key (see ParticleMatchesBucketKey); the path below would land in
    // the same bucket.
    if (
      ren_ParticleKeyShortcut && std::to_underlying(particle.mBlendMode) != 5 && mCachedParticleBucket != nullptr &&
      ParticleMatchesBucketKey(mParticleBucketLookupKey, particle)
    ) {
      return *mCachedParticleBucket;
    }

    SParticleBucketKey lookupKey{};
    (void)InitializeParticleBucketKeyFromWorldParticle(&lookupKey, particle);

    if (std::to_underlying(particle.mBlendMode) == 5) {
      auto bucketEntry = mRefractingParticleBuckets.find(lookupKey);
      if (bucketEntry == mRefractingParticleBuckets.end()) {
        // Must be constructed, not just allocated: the bucket owns two
        // shared_ptr texture handles, an fa::string and two vectors, and
        // InitializeParticleRenderBucketFromWorldParticle's first act is to
        // `reset()` those handles.
        auto* const newBucket = new SParticleRenderBucket();
        (void)InitializeParticleRenderBucketFromWorldParticle(*newBucket, particle, this);
        bucketEntry = mRefractingParticleBuckets.insert({lookupKey, newBucket}).first;
      }

      ResetParticleBucketKeyResources(lookupKey);
      return *bucketEntry->second;
    }

    if (mCachedParticleBucket != nullptr && AreParticleBucketKeysEquivalent(mParticleBucketLookupKey, lookupKey)) {
      ResetParticleBucketKeyResources(lookupKey);
      return *mCachedParticleBucket;
    }

    auto bucketEntry = mParticleBuckets.find(lookupKey);
    if (bucketEntry == mParticleBuckets.end()) {
      auto* const newBucket = new SParticleRenderBucket();
      (void)InitializeParticleRenderBucketFromWorldParticle(*newBucket, particle, this);
      bucketEntry = mParticleBuckets.insert({lookupKey, newBucket}).first;
    }

    (void)CopyParticleBucketKey(&mParticleBucketLookupKey, &lookupKey);
    mCachedParticleBucket = bucketEntry->second;
    ResetParticleBucketKeyResources(lookupKey);
    return *mCachedParticleBucket;
  }

  /**
   * Resolves/creates one trail render bucket and appends one trail payload into
   * its pending vector.
   */
  void CWorldParticles::AddTrail(
    const SWorldTrail& trail,
    STrailRenderBucket** const bucketCacheSlot
  )
  {
    if (mBeatsSincePause > 5) {
      return;
    }

    Init();
    if (bucketCacheSlot != nullptr && *bucketCacheSlot != nullptr) {
      (*bucketCacheSlot)->pendingTrails.push_back(trail);
      return;
    }

    STrailBucketKey lookupKey{};
    (void)InitializeTrailBucketKeyFromTrail(&lookupKey, trail);

    if (mCachedTrailBucket != nullptr && AreTrailBucketKeysEquivalent(mTrailBucketLookupKey, lookupKey)) {
      mCachedTrailBucket->pendingTrails.push_back(trail);
      ResetTrailBucketKeyResources(lookupKey);
      return;
    }

    auto bucketEntry = mTrailBuckets.find(lookupKey);
    if (bucketEntry == mTrailBuckets.end()) {
      auto* const newBucket = new STrailRenderBucket();
      (void)InitializeTrailRenderBucketFromTrail(*newBucket, trail, this);
      bucketEntry = mTrailBuckets.insert({lookupKey, newBucket}).first;
    }

    STrailRenderBucket* const bucket = bucketEntry->second;
    bucket->pendingTrails.push_back(trail);
    (void)CopyTrailBucketKey(&mTrailBucketLookupKey, &lookupKey);
    mCachedTrailBucket = bucket;

    if (bucketCacheSlot != nullptr) {
      *bucketCacheSlot = bucket;
    }

    ResetTrailBucketKeyResources(lookupKey);
  }

  /**
   * Dispatches one submit-buffer payload into world-particle, trail, and beam
   * append paths in original order.
   */
  void CWorldParticles::AddParticles(
    const SParticleBuffer& batch
  )
  {
    movementdust::Submit(*this, batch, 0, batch.mParticles.size());

    for (const SWorldTrail& trail : batch.mTrails) {
      AddTrail(trail, nullptr);
    }

    for (const SWorldBeam& beam : batch.mBeams) {
      AddBeam(beam);
    }
  }

  void CWorldParticles::AddParticlesOverFrames(
    std::shared_ptr<const SParticleBuffer> batch
  )
  {
    AddWaitingParticles(true); // the last beat's, so every list keeps its order
    const std::size_t count = batch->mParticles.size();
    const auto limit = static_cast<std::size_t>(std::max(ren_ParticlesPerFrame, 0));
    if (limit == 0U || count <= limit) {
      AddParticles(*batch);
      return;
    }
    movementdust::Submit(*this, *batch, 0, limit);
    for (const SWorldTrail& trail : batch->mTrails) {
      AddTrail(trail, nullptr);
    }
    for (const SWorldBeam& beam : batch->mBeams) {
      AddBeam(beam);
    }
    // At least a quarter of the rest per frame, so a very large batch is in within four frames.
    sWaitingParticles = {std::move(batch), limit, std::max(limit, (count - limit + 3U) / 4U)};
  }

  void CWorldParticles::AddPackedParticles(
    const SParticleBuffer& batch,
    const std::shared_ptr<const PackedParticles>& packed
  )
  {
    AddWaitingParticles(true); // from a beat with the switch off
    if (mBeatsSincePause <= 5) {
      Init();
      AddPackedGroups(packed);
      // Each bucket received one run for this beat. Preserve the worker's
      // immutable copy (also read by lights) and any earlier runs in the bucket.
      // Only mixed runs need a new array of instances.
      const auto hidden = movementdust::ReplacedIndices(batch);
      if (!hidden.empty()) {
        std::unordered_map<SParticleRenderBucket*, std::vector<std::uint32_t>> omit;
        std::vector<SParticleRenderBucket*> buckets(packed->groups.size());
        for (const auto index : hidden) {
          const auto group = packed->groupOf[index];
          auto*& bucket = buckets[group];
          if (!bucket)
            bucket = &BucketOf(packed->groups[group].like);
          omit[bucket].push_back(index);
        }
        for (const auto& [bucket, skip] : omit) {
          auto& run = bucket->pendingRuns.back();
          if (run.count == skip.size()) {
            bucket->pendingRuns.pop_back();
            continue;
          }
          auto kept = std::make_shared<PackedParticles>();
          kept->instances.reserve(run.count - skip.size());
          const auto order = std::span(run.packed->order).subspan(run.first, run.count);
          movementdust::KeepPackedParticles(order, skip, [&](std::size_t i) {
            kept->instances.push_back(run.packed->instances[run.first + i]);
          });
          run = {.packed = std::move(kept), .first = 0U, .count = run.count - static_cast<std::uint32_t>(skip.size())};
        }
      }
    }
    for (const SWorldTrail& trail : batch.mTrails) {
      AddTrail(trail, nullptr);
    }
    for (const SWorldBeam& beam : batch.mBeams) {
      AddBeam(beam);
    }
  }

  void CWorldParticles::AddPackedGroups(
    const std::shared_ptr<const PackedParticles>& packed
  )
  {
    // Groups with other paths can still share a bucket, so what a bucket gets is put together before it goes in.
    std::vector<std::pair<SParticleRenderBucket*, PackedParticleRun>> runs;
    std::unordered_map<const SParticleRenderBucket*, std::size_t> runOf;
    runs.reserve(packed->groups.size());
    for (const PackedParticles::Group& group : packed->groups) {
      SParticleRenderBucket* const bucket = &BucketOf(group.like);
      PackedParticleRun run{.packed = packed, .first = group.first, .count = group.count};
      const auto [known, isNew] = runOf.try_emplace(bucket, runs.size());
      if (isNew) {
        runs.emplace_back(bucket, std::move(run));
      } else {
        PackedParticleRun& same = runs[known->second].second;
        same = MergePackedRuns(same, run);
      }
    }
    for (auto& [bucket, run] : runs) {
      // Runs go in before single particles, so those that wait already become a run too.
      if (!bucket->pendingParticles.empty()) {
        bucket->pendingRuns.push_back(PackOneRun({bucket->pendingParticles.begin(), bucket->pendingParticles.end()}));
        bucket->pendingParticles.clear();
      }
      bucket->pendingRuns.push_back(std::move(run));
    }
  }

  void CWorldParticles::AddWaitingParticles(
    const bool all
  )
  {
    if (sWaitingParticles.batch == nullptr) {
      return;
    }
    const fa::vector<SWorldParticle>& particles = sWaitingParticles.batch->mParticles;
    const std::size_t left = particles.size() - sWaitingParticles.next;
    const std::size_t end = sWaitingParticles.next + (all ? left : std::min(left, sWaitingParticles.share));
    movementdust::Submit(*this, *sWaitingParticles.batch, sWaitingParticles.next, end);
    sWaitingParticles.next = end;
    if (end == particles.size()) {
      sWaitingParticles = {};
    }
  }

  /**
   * Advances beat counter and clears transient beam bucket contents.
   */
  void CWorldParticles::AdvancementBeat()
  {
    ++mBeatsSincePause;
    mBeams.mBuckets.clear();
  }

  /**
   * Sets particle camera shader variables, optionally renders beams, then
   * renders particle buckets on the correct side of the water-surface gate.
   */
  char CWorldParticles::RenderEffects(
    GeomCamera3* const camera,
    const char renderWaterSurface,
    const char suppressTLight,
    const int tick,
    const float frameAlpha
  )
  {
    Init();
    mBeatsSincePause = 0;

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("particle");

    BindParticleCameraShaderState(camera, tick, frameAlpha);

    if (renderWaterSurface == 0) {
      device->SetColorWriteState(true, true);

      const scfa::gal::RenderProfileScope profileBeams("EffBeams"); // FAF instrumentation
      (void)DrawBeamParticle(mBeams, frameAlpha, suppressTLight != 0, camera);

      device->SetColorWriteState(true, false);
    }

    char renderResult = 0;
    const auto renderAboveSurface = renderWaterSurface == 0;
    const float waterSurface = efx_ParticleWaterSurface;

    std::optional<scfa::gal::RenderProfileScope> profileStep(std::in_place, "EffParticles"); // FAF instrumentation
    // Added in our engine implementation (ParticleLowRes.h): soft particles, and the large quads of a bucket in a
    // lower-resolution target. The faint-texel discard holds for every particle pass, Begin or not.
    moho::particlelowres::BindFaintDiscard();
    moho::BindParticleTrimView();
    const bool particlePass = suppressTLight == 0 && camera != nullptr && moho::particlelowres::Begin(*camera);
    const auto renderBucket = [&](SParticleRenderBucket& bucket) {
      const float frameValue = static_cast<float>(tick);
      if (!particlePass || !moho::particlelowres::RenderBucket(bucket, frameValue, frameAlpha)) {
        (void)moho::RenderParticleBucket(bucket, frameValue, suppressTLight != 0);
      }
    };
    // Added in our engine implementation (`ren_ParticleBatch`): the buckets this call draws take their new particles
    // and send their gathered copies to the card first, all uploads before all draws. Not those the two-resolution
    // path takes: it draws them buffer by buffer.
    if (moho::ParticleBatchActive()) {
      // `ren_ParticleMerge`: what may share a draw with the bucket before it. The layer at the surface is drawn below
      // it and above it, so it stays apart from the layers that are drawn once; a bucket left to the two-resolution
      // path draws between its neighbours; and the soft particles' depth is made ready by the first bucket of a draw.
      bool joins = false;
      bool lastSoft = false;
      float lastLayer = 0.0f;
      for (const auto& [bucketKey, bucket] : mParticleBuckets) {
        if (!renderAboveSurface && bucketKey.sortScalar > waterSurface) {
          break;
        }
        if (bucket == nullptr || (renderAboveSurface && bucketKey.sortScalar < waterSurface)) {
          continue;
        }
        const float layer = bucketKey.sortScalar;
        const bool soft = particlePass && ParticleLowResEligible(*bucket);
        if (
          particlePass && moho::particlelowres::MayTakeBucket(*bucket) &&
          moho::particlelowres::TakesBucket(*bucket, static_cast<float>(tick), frameAlpha)
        ) {
          joins = false;
        } else if (
          const bool alike = (layer == waterSurface) == (lastLayer == waterSurface) && (lastSoft || !soft);
          moho::PrepareParticleBucketAhead(*bucket, static_cast<float>(tick), joins && alike)
        ) {
          joins = true;
          lastSoft = soft;
          lastLayer = layer;
        }
      }
      moho::GatherParticleBucketsAhead();
    }
    for (const auto& [bucketKey, bucket] : mParticleBuckets) {
      if (renderAboveSurface) {
        if (bucketKey.sortScalar >= waterSurface && bucket != nullptr) {
          renderBucket(*bucket);
        }
      } else {
        if (bucketKey.sortScalar > waterSurface) {
          break;
        }
        if (bucket != nullptr) {
          renderBucket(*bucket);
        }
      }
    }
    if (renderAboveSurface && camera && !suppressTLight) {
      const auto held = mParticleBuffers.size();
      const auto limit =
        held < kLargePooledParticleBufferCount ? held : static_cast<std::size_t>(kMaxPooledParticleBufferCount);
      const auto headroom = mAvailableParticleBuffers.size() + (limit - held);
      movementdust::Draw(*camera, tick, headroom, limit);
    }
    if (particlePass) {
      moho::particlelowres::End();
    }

    profileStep.reset();
    profileStep.emplace("EffTrails");
    for (const auto& [bucketKey, bucket] : mTrailBuckets) {
      if (renderAboveSurface) {
        if (bucketKey.sortScalar >= waterSurface && bucket != nullptr) {
          renderResult =
            static_cast<char>(moho::RenderTrailBucket(*bucket, static_cast<float>(tick), suppressTLight != 0));
        }
      } else {
        if (bucketKey.sortScalar > waterSurface) {
          break;
        }
        if (bucket != nullptr) {
          renderResult =
            static_cast<char>(moho::RenderTrailBucket(*bucket, static_cast<float>(tick), suppressTLight != 0));
        }
      }
    }

    return renderResult;
  }

  /**
   * Renders the refracting particle-bucket lane with the particle background
   * texture bound and camera shader state initialized.
   */
  void CWorldParticles::RenderRefractingEffects(
    GeomCamera3* const camera,
    const int tick,
    const float frameDelta,
    const std::shared_ptr<ID3DRenderTarget>& backgroundTexture
  )
  {
    Init();

    CD3DDevice* const device = D3D_GetDevice();
    device->SelectFxFile("particle");

    BindParticleCameraShaderState(camera, tick, frameDelta);
    if (shaderVarParticleBackgroundTexture.Exists()) {
      shaderVarParticleBackgroundTexture.SetRenderTargetTexture(backgroundTexture);
    }

    // Added in our engine implementation (`ren_ParticleBatch`): as in RenderEffects, all uploads before all draws.
    if (moho::ParticleBatchActive()) {
      for (const auto& [bucketKey, bucket] : mRefractingParticleBuckets) {
        (void)bucketKey;
        if (bucket != nullptr) {
          moho::PrepareParticleBucketAhead(*bucket, static_cast<float>(tick));
        }
      }
      moho::GatherParticleBucketsAhead();
    }
    for (const auto& [bucketKey, bucket] : mRefractingParticleBuckets) {
      (void)bucketKey;
      if (bucket != nullptr) {
        (void)moho::RenderParticleBucket(*bucket, static_cast<float>(tick), false);
      }
    }
  }

  void CWorldParticles::CoverRefractingEffects(
    ScreenCover& cover,
    const int tick,
    const float frameDelta
  )
  {
    Init();
    for (const auto& [bucketKey, bucket] : mRefractingParticleBuckets) {
      (void)bucketKey;
      if (bucket != nullptr && PrepareParticleBucket(*bucket, static_cast<float>(tick))) {
        CoverRefractingBucket(*bucket, static_cast<float>(tick) + frameDelta, cover);
      }
    }
  }

  /**
   * Lazily allocates particle and trail pooled buffers used by world-particle render bucket upload paths (4096 and 400
   * of them since FAF FA-Binary-Patches #165, 400 and 100 originally).
   */
  void CWorldParticles::Init()
  {
    if (mInstantiated) {
      return;
    }

    mInstantiated = true;

    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();
    CD3DVertexFormat* const trailVertexFormat = resources->GetVertexFormat(kTrailVertexFormatToken);

    // FAF FA-Binary-Patches #165: 4096 particle and 400 trail-segment buffers instead of 400 and
    // 100. The original pools run out in big fights, which drops particles ("Particle cap exceeded")
    // and trail segments.
    const int particleBufferCount =
      ren_LargeParticlePools ? kLargePooledParticleBufferCount : kPooledParticleBufferCount;
    const int trailSegmentBufferCount =
      ren_LargeParticlePools ? kLargePooledTrailSegmentBufferCount : kPooledTrailSegmentBufferCount;

    for (int bufferIndex = 0; bufferIndex < particleBufferCount; ++bufferIndex) {
      auto* const particleBuffer = new ParticleBuffer();
      particleBuffer->Shutdown();
      particleBuffer->mMaxParticles = kParticleBufferCapacity;

      mAvailableParticleBuffers.push_back(particleBuffer);
      mParticleBuffers.push_back(particleBuffer);
    }

    for (int bufferIndex = 0; bufferIndex < trailSegmentBufferCount; ++bufferIndex) {
      auto* const segmentBuffer = static_cast<STrailSegmentBuffer*>(::operator new(sizeof(STrailSegmentBuffer)));
      std::memset(segmentBuffer, 0, sizeof(STrailSegmentBuffer));

      segmentBuffer->maxSegments = kTrailSegmentCapacity;
      segmentBuffer->vertexSheet =
        resources->NewVertexSheet(kTrailVertexSheetUsageToken, kTrailVertexSheetFrequencyToken, trailVertexFormat);

      if (sSharedTrailQuadIndexSheet.get() == nullptr) {
        (void)RebuildSharedTrailQuadIndexSheet();
      }

      (void)mTrailSegmentPool.insert(segmentBuffer);
    }
  }

  /**
   * Clears the runtime particle, refracting-particle, and trail bucket lanes
   * owned by one world-particles instance.
   */
  void CWorldParticles::ClearRenderBuckets()
  {
    CWorldParticles& worldParticles = *this;
    movementdust::Clear();
    sWaitingParticles = {}; // Added in our engine implementation (ren_ParticlesPerFrame)

    // Each entry owns its bucket, so the payload goes before the node.
    for (const auto& [bucketKey, bucket] : mParticleBuckets) {
      (void)bucketKey;
      DestroyParticleRenderBucket(*bucket);
      ::operator delete(bucket);
    }
    mParticleBuckets.clear();

    for (const auto& [bucketKey, bucket] : mRefractingParticleBuckets) {
      (void)bucketKey;
      DestroyParticleRenderBucket(*bucket);
      ::operator delete(bucket);
    }
    mRefractingParticleBuckets.clear();

    for (const auto& [bucketKey, bucket] : mTrailBuckets) {
      (void)bucketKey;
      DestroyTrailRenderBucket(*bucket);
      ::operator delete(bucket);
    }
    mTrailBuckets.clear();

    mCachedParticleBucket = nullptr;
    mCachedTrailBucket = nullptr;
    ResetParticleBucketKeyResources(mParticleBucketLookupKey);
    ResetTrailBucketKeyResources(mTrailBucketLookupKey);
    worldParticles.mBeams.mBuckets.clear();
  }

  /**
   * Destroys the world-particles singleton runtime storage and resets the
   * pooled bucket/list state.
   */
  void DestroyWorldParticlesSingleton()
  {
    for (ParticleBuffer* const particleBuffer : sWorldParticles.mParticleBuffers) {
      delete particleBuffer;
    }
    sWorldParticles.mParticleBuffers.clear();
    sWorldParticles.mAvailableParticleBuffers.clear();

    ReleaseTrailSegmentPoolBuffers(sWorldParticles.mTrailSegmentPool);
    sWorldParticles.mTrailSegmentPool.clear();
    ClearAllGatheredTrails();

    sWorldParticles.mBeatsSincePause = 0;
    sWorldParticles.mInstantiated = false;
  }

} // namespace moho
