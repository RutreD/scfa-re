// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/VisionRenderer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <future>
#include <vector>

#include "platform/PlatformDefines.h"
#if SCFA_PLATFORM_POSIX
#include "platform/posix/SystemPosix.h"
#endif
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/DrawIndexedContext.hpp"
#include "scfa/gal/Head.hpp"
#include "scfa/gal/IndexBufferContext.hpp"
#include "scfa/gal/VertexBufferContext.hpp"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/IndexBuffer.hpp"
#include "scfa/gal/VertexBuffer.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/app/UserWorkerPool.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/GpuArrayStream.h"
#include "moho/render/GpuPathSettings.h"
#include "moho/render/VisionCover.h"
#include "moho/render/VisionShader.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "moho/vision/VisionDB.h"
#include "moho/math/AxisAlignedBox3.h"
#include "moho/math/Box2.h"
#include "moho/math/Circle2.h"
#include "moho/math/GeomQueries.h"
#include "moho/math/Vector2.h"

namespace
{
  constexpr std::uint32_t kVisionSegmentCount = 45u;
  constexpr std::uint32_t kVisionVertexCount = (kVisionSegmentCount * 2u) + 2u; // 92
  constexpr std::uint32_t kVisionIndexCount = kVisionSegmentCount * 12u;        // 540
  constexpr float kVisionAngleStep = 0.13962634f;                               // 2*pi/45

  /**
   * Capacity, in whole `moho::math::Circle2f` instances, of the dynamic per-instance
   * vertex buffer allocated by `VisionRenderer::Init` and used as the batch size
   * limit by `RenderFogOfWar` and the ring wrap point in `LockVisionInstanceRange`.
   */
  constexpr std::uint32_t kVisionInstanceRingCapacity = 0x3000u;

  /**
   * GAL lock flags the shipped ring allocator passes: 4 = `NoOverwrite` on the
   * append path and 1 = `Discard` on the wrap path.
   */
  constexpr auto kVisionRingAppendLock = scfa::gal::MohoD3DLockFlags::NoOverwrite;
  constexpr auto kVisionRingWrapLock = scfa::gal::MohoD3DLockFlags::Discard;

  /**
   * Cached `"Vision_Total"` engine-stat slot (`sEngineStat_Vision_Total`),
   * resolved lazily on the first fog-of-war frame.
   */
  moho::StatItem* sEngineStatVisionTotal = nullptr;

  /**
   * Added in our engine implementation (`ren_GpuFog`): how many vision cylinders
   * `VisionRenderer::Init` has written. The GPU path keeps its own copy of the cylinder and compares
   * this count, not the vertex buffer's
   * be allocated at the same address. A copy with the previous map's heights misses the terrain
   * (fog everywhere) or meets it only in part.
   */
  std::atomic<std::uint64_t> sVisionCylinderGeneration{0U};

  /**
   * Sub-allocates `circleCount` instance slots from the vision renderer's dynamic vertex buffer, appending behind the
   * ring cursor while the request fits and otherwise discarding the whole buffer and restarting at slot 0.
   */
  [[nodiscard]] bool LockVisionInstanceRange(
    moho::VisionRenderer& renderer,
    const std::uint32_t circleCount,
    moho::math::Circle2f*& outMapped,
    std::uint32_t& outBaseInstance
  )
  {
    constexpr std::uint32_t kCircleStride = 12u; // sizeof(moho::math::Circle2f)

    const std::uint32_t cursor = renderer.mInstanceRingCursor;
    if ((cursor + circleCount) < kVisionInstanceRingCapacity) {
      outMapped = static_cast<moho::math::Circle2f*>(
        renderer.mVertexBuffer2->Lock(kCircleStride * cursor, kCircleStride * circleCount, kVisionRingAppendLock)
      );
      if (outMapped == nullptr) {
        return false;
      }

      outBaseInstance = renderer.mInstanceRingCursor;
      renderer.mInstanceRingCursor += circleCount;
      return true;
    }

    if (circleCount > kVisionInstanceRingCapacity) {
      return false;
    }

    renderer.mInstanceRingCursor = circleCount;
    outBaseInstance = 0u;
    outMapped = static_cast<moho::math::Circle2f*>(
      renderer.mVertexBuffer2->Lock(0u, kCircleStride * circleCount, kVisionRingWrapLock)
    );
    return outMapped != nullptr;
  }

  static_assert(
    sizeof(moho::VisionDB::EmitterCircles) == 24,
    "emitters are uploaded as VisionEmitter (previous center and radius, current center and radius)"
  );

  /**
   * Added in our engine implementation (`ren_GpuFog`): CastVision as one instanced draw of
   * every vision emitter from a persistent structured buffer (VisionShader.h), with the pass'
   * own depth/stencil state. The emitters are collected from the vision tree only when it
   * changed (`VisionDB::EmitterStateVersion`), and only the blocks of the buffer that differ
   * are uploaded; the per-frame interpolation and footprint test run in the vertex shader. The
   * CPU walk this replaces interpolated and box-tested the tree every frame. Emitters whose circle the others cover
   * aren't drawn (`ren_FogCover`, VisionCover.h); a large army's are sorted out on a worker while the frame draws.
   */
  class GpuVisionCaster
  {
  public:
    [[nodiscard]] static GpuVisionCaster& Get()
    {
      [[clang::no_destroy]] static GpuVisionCaster sCaster;
      return sCaster;
    }

    /**
     * `ren_GpuFog` is on and the backend can draw this path (built on first use).
     */
    [[nodiscard]] bool IsActive();

    /**
     * Collects the emitters of `db` when they changed and starts to sort out the covered ones.
     */
    void Collect(const moho::VisionDB& db);

    /**
     * Brings the emitter buffer up to date with `db` (a no-op while its state version is
     * unchanged). False when this path cannot draw.
     */
    [[nodiscard]] bool Prepare(moho::VisionRenderer& renderer, const moho::VisionDB& db);

    /**
     * How many emitters `TryAdd` would emit for `box` and `interpolant` (the `Vision_Total` stat).
     */
    [[nodiscard]] std::int32_t CountVisible(const moho::math::Box2f& box, float interpolant) const;

    /**
     * Stencils the prepared emitters as CastVision does.
     */
    void Cast(
      moho::VisionRenderer& renderer,
      const moho::GeomCamera3& camera,
      const moho::math::Box2f& box,
      float interpolant
    );

  private:
    [[nodiscard]] bool RefreshCylinder(moho::VisionRenderer& renderer);

    /**
     * Waits for the worker; until then only it may touch `mEmitters`, `mMerged`, `mNeeded` and `mCover`.
     */
    void FinishReduce();

    struct Constants
    {
      scfa::gal::Matrix view;
      scfa::gal::Matrix projection;
      float boxCenter[2];
      float boxExtent[2];
      float interpolant;
      float unused[3];
    };
    static_assert(sizeof(Constants) == 160, "VisionConstants");

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mCylinder;
    const scfa::gal::VertexBuffer* mCylinderSource = nullptr;
    std::uint64_t mCylinderGeneration = ~0ULL; // sVisionCylinderGeneration of the copy
    const moho::VisionDB* mEmitterSource = nullptr;
    std::uint64_t mEmitterVersion = ~0ull;
    std::vector<moho::VisionDB::EmitterCircles> mEmitters;
    moho::VisionCover mCover;
    std::vector<moho::VisionDB::EmitterCircles> mMerged; // reused scratch for VisionCover::Reduce
    std::vector<moho::VisionDB::EmitterCircles> mNeeded; // the emitters in the buffer while mReduced
    std::future<void> mReducing;
    bool mReduced = false;
    bool mUploaded = false; // the buffer holds the emitters collected last
    float mClusterEps = 0.0f;
    std::uint32_t mDrawn = 0U;           // how many emitters the buffer holds
    std::uint64_t mRebuildCount = 0U;    // throttles [FogCover] log lines
    std::uint64_t mCountedFrame = ~0ULL; // ensures per-frame fog.* counters count once per frame
    scfa::gal::GpuBuffer* mEmitterBuffer = nullptr;
    moho::GpuArrayStream mEmitterStream{"VisionEmitters", sizeof(moho::VisionDB::EmitterCircles)};
  };
} // namespace

namespace moho
{
  int ren_GpuFog = -1;

  TConVar<int> gTConVar_ren_GpuFog(
    "ren_GpuFog",
    "Stencil the fog-of-war vision circles with one instanced draw from a persistent GPU buffer instead "
    "of the vision effect. -1 (auto, the default) turns it on where the backend has verified this path, 1 wherever it "
    "can, 0 never.",
    &ren_GpuFog
  );

  bool ren_FogCover = true;

  TConVar<bool> gTConVar_ren_FogCover(
    "ren_FogCover",
    "With ren_GpuFog: 1 (the default) leaves out the vision circles that others cover wholly, as in an army that "
    "stands together. The picture is the same. 0 draws every circle.",
    &ren_FogCover
  );

  float ren_FogClusterEps = 0.0f;

  TConVar<float> gTConVar_ren_FogClusterEps(
    "ren_FogClusterEps",
    "With ren_FogCover: maximum radius expansion (in map units, capped at 5% of the cluster's base radius) allowed "
    "when merging nearby vision emitters into one cluster. 0 (the default) keeps the exact sight outline; 1.0 draws "
    "far fewer circles for a dense swarm, and its outline can move by a unit from beat to beat.",
    &ren_FogClusterEps
  );
} // namespace moho

namespace
{
  bool GpuVisionCaster::IsActive()
  {
    if (!moho::GpuPathEnabled(moho::ren_GpuFog, scfa::gal::kGpuPathFogOfWar, scfa::gal::kGpuFeatureVertexPulling)) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      mDevice = device;
      mProgram.reset();
      mCylinder.reset();
      mCylinderSource = nullptr;
      mCylinderGeneration = ~0ULL;
      mEmitterStream.Reset();
      mEmitterBuffer = nullptr;
      mEmitterSource = nullptr;
      mEmitterVersion = ~0ull;
      mSupported = false;
      if ((device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U) {
        scfa::gal::GpuProgramDesc desc{};
        desc.name = "CastVision";
        desc.source = moho::kVisionShaderSource;
        desc.sourceBytes = sizeof(moho::kVisionShaderSource) - 1U;
        desc.vertexEntry = "CastVisionVS";
        desc.pixelEntry = "CastVisionPS";
        // CastVision: no colour writes, cull none, depth test less without writes, two-sided
        // stencil counting z-failures (+1 front, -1 back, wrapping), reference 0, clipped to
        // near/far as D3D9 always clips.
        desc.blend = scfa::gal::GpuBlend::Opaque;
        desc.colorWriteMask = 0x00U;
        desc.depthTest = true;
        desc.depthWrite = false;
        desc.depthFunc = scfa::gal::GpuCompare::Less;
        desc.depthClip = true;
        desc.cullBackFaces = false;
        desc.stencil.enable = true;
        desc.stencil.readMask = 0xFFU;
        desc.stencil.writeMask = 0xFFU;
        desc.stencil.reference = 0U;
        desc.stencil.front = {
          scfa::gal::GpuStencilOp::Keep,
          scfa::gal::GpuStencilOp::Increment,
          scfa::gal::GpuStencilOp::Keep,
          scfa::gal::GpuCompare::Always
        };
        desc.stencil.back = {
          scfa::gal::GpuStencilOp::Keep,
          scfa::gal::GpuStencilOp::Decrement,
          scfa::gal::GpuStencilOp::Keep,
          scfa::gal::GpuCompare::Always
        };
        mProgram = device->CreateGpuProgram(desc);
        mSupported = mProgram != nullptr;
      }
    }
    return mSupported;
  }

  bool GpuVisionCaster::RefreshCylinder(
    moho::VisionRenderer& renderer
  )
  {
    scfa::gal::VertexBuffer* const source = renderer.mGeometry.mVertexBuffer.get();
    if (source == nullptr) {
      return false;
    }
    const std::uint64_t generation = sVisionCylinderGeneration.load(std::memory_order_acquire);
    if (source == mCylinderSource && generation == mCylinderGeneration && mCylinder != nullptr) {
      return true;
    }
    // The cylinder exactly as `VisionRenderer::Init` wrote it: read back from the buffer the
    // effect path draws, so it carries the same map heights.
    const auto vertexCount = static_cast<std::uint32_t>(renderer.mVertexCount);
    const void* const vertices = source->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::ReadOnly);
    if (vertices == nullptr) {
      return false;
    }
    scfa::gal::GpuBufferDesc desc{};
    desc.name = "VisionCylinder";
    desc.stride = 12U;
    desc.capacity = vertexCount;
    mCylinder = mDevice->CreateGpuBuffer(desc);
    if (mCylinder != nullptr) {
      mDevice->UpdateGpuBuffer(*mCylinder, 0U, vertexCount, vertices);
    }
    source->Unlock();
    mCylinderSource = source;
    mCylinderGeneration = generation;
    return mCylinder != nullptr;
  }

  void GpuVisionCaster::FinishReduce()
  {
    if (mReducing.valid()) {
      const scfa::gal::RenderProfileScope profile("FogCoverWait"); // render profile: the worker wasn't done yet
      mReducing.get();
    }
  }

  void GpuVisionCaster::Collect(
    const moho::VisionDB& db
  )
  {
    const std::uint64_t version = moho::VisionDB::EmitterStateVersion();
    const float clusterEps =
      std::isfinite(moho::ren_FogClusterEps) ? std::clamp(moho::ren_FogClusterEps, 0.0f, 16.0f) : 0.0f;
    if (
      &db == mEmitterSource && version == mEmitterVersion && mReduced == moho::ren_FogCover && mClusterEps == clusterEps
    ) {
      return;
    }
    FinishReduce();
    const scfa::gal::RenderProfileScope profile("FogCover");
    db.CollectEmitters(mEmitters);
    mEmitterSource = &db;
    mEmitterVersion = version;
    mReduced = moho::ren_FogCover;
    mClusterEps = clusterEps;
    mUploaded = false;
    if (!mReduced) {
      return;
    }
    // Up to this many are sorted out in less time than handing them over is worth.
    constexpr std::size_t kInlineMost = 128U;
    if (mEmitters.size() > kInlineMost && moho::CUserWorkerPool::ConfiguredWorkerCount() != 0U) {
      mReducing = std::async(std::launch::async, [this, clusterEps] {
#if SCFA_PLATFORM_POSIX // the frame waits for it, and on macOS a new thread stands below the simulation
        platform::posix::SetThreadWork(platform::posix::ThreadWork::Frame);
#endif
        mCover.Reduce(mEmitters, mNeeded, mMerged, clusterEps);
      });
    } else {
      mCover.Reduce(mEmitters, mNeeded, mMerged, clusterEps);
    }
  }

  bool GpuVisionCaster::Prepare(
    moho::VisionRenderer& renderer,
    const moho::VisionDB& db
  )
  {
    if (!RefreshCylinder(renderer) || renderer.mGeometry.mIndexBuffer == nullptr) {
      return false;
    }
    Collect(db);
    FinishReduce();
    if (!mUploaded || mEmitterBuffer == nullptr) {
      const std::vector<moho::VisionDB::EmitterCircles>& drawn = mReduced ? mNeeded : mEmitters;
      mDrawn = static_cast<std::uint32_t>(drawn.size());
      if (scfa::gal::RenderProfiler::Enabled() && (mRebuildCount++ % 10U) == 0U && !mEmitters.empty()) {
        const std::size_t total = mEmitters.size();
        const std::size_t kept = drawn.size();
        const double keptPct = (static_cast<double>(kept) * 100.0) / static_cast<double>(total);
        scfa::Logf(
          "[FogCover] reduce=%d eps=%.2f emitters=%zu drawn=%zu culled=%zu (%.1f%% drawn)",
          mReduced ? 1 : 0,
          mClusterEps,
          total,
          kept,
          total > kept ? (total - kept) : 0U,
          keptPct
        );
      }
      mEmitterBuffer = mEmitterStream.Update(drawn.data(), drawn.size());
      mUploaded = true;
    }
    return mEmitterBuffer != nullptr;
  }

  std::int32_t GpuVisionCaster::CountVisible(
    const moho::math::Box2f& box,
    const float interpolant
  ) const
  {
    const auto countRange = [&](const std::size_t begin, const std::size_t end) {
      std::int32_t visible = 0;
      for (std::size_t index = begin; index < end; ++index) {
        const moho::VisionDB::EmitterCircles& emitter = mEmitters[index];
        // `EvaluateVisionEntry`'s interpolation and test (VisionDB.cpp).
        const moho::math::Circle2f sampled{
          moho::math::Vector2f{
            emitter.mPrevious.Center.x + ((emitter.mCurrent.Center.x - emitter.mPrevious.Center.x) * interpolant),
            emitter.mPrevious.Center.y + ((emitter.mCurrent.Center.y - emitter.mPrevious.Center.y) * interpolant)
          },
          ((emitter.mCurrent.Radius - emitter.mPrevious.Radius) * interpolant) + emitter.mPrevious.Radius
        };
        if (moho::math::TestBox2Circle2(box, sampled)) {
          ++visible;
        }
      }
      return visible;
    };
    // Only a count (the `Vision_Total` stat), so large emitter sets are counted on workers.
    constexpr std::size_t kParallelMin = 4096U;
    constexpr std::size_t kChunk = 2048U;
    const std::size_t count = mEmitters.size();
    if (count < kParallelMin || moho::CUserWorkerPool::ConfiguredWorkerCount() == 0U) {
      return countRange(0U, count);
    }
    static std::vector<std::int32_t> sPartial;
    sPartial.assign((count + kChunk - 1U) / kChunk, 0);
    moho::CUserWorkerPool::Get().ParallelFor(count, kChunk, [&](const std::size_t begin, const std::size_t end) {
      sPartial[begin / kChunk] = countRange(begin, end);
    });
    std::int32_t visible = 0;
    for (const std::int32_t part : sPartial) {
      visible += part;
    }
    return visible;
  }

  void GpuVisionCaster::Cast(
    moho::VisionRenderer& renderer,
    const moho::GeomCamera3& camera,
    const moho::math::Box2f& box,
    const float interpolant
  )
  {
    if (mEmitters.empty()) {
      return;
    }
    Constants constants{};
    constants.view = camera.view;
    constants.projection = camera.projection;
    constants.boxCenter[0] = box.Center.x;
    constants.boxCenter[1] = box.Center.y;
    const float margin = mReduced ? mCover.BoxMargin() : 0.0f;
    constants.boxExtent[0] = box.Extent[0] + margin;
    constants.boxExtent[1] = box.Extent[1] + margin;
    constants.interpolant = interpolant;

    scfa::gal::GpuDrawCall call{};
    call.program = mProgram.get();
    call.bindings.constants = &constants;
    call.bindings.constantBytes = sizeof(constants);
    call.bindings.readBuffers[0] = mCylinder.get();
    call.bindings.readBuffers[1] = mEmitterBuffer;
    call.indexBuffer = renderer.mGeometry.mIndexBuffer.get();
    call.vertexCountPerInstance = static_cast<std::uint32_t>(renderer.mIndexCount);
    call.instanceCount = mDrawn;
    const std::uint64_t frame = scfa::gal::RenderProfiler::Get().GetSummary().frames;
    if (frame != mCountedFrame) {
      mCountedFrame = frame;
      SCFA_PROFILE_COUNT("fog.emitters", mEmitters.size());
      SCFA_PROFILE_COUNT("fog.drawn", mDrawn);
      SCFA_PROFILE_COUNT("fog.culled", mEmitters.size() > mDrawn ? (mEmitters.size() - mDrawn) : 0U);
    }
    mDevice->DrawGpuProgram(call);
  }
} // namespace

bool moho::REN_PrepareGpuVisionCaster()
{
  return GpuVisionCaster::Get().IsActive();
}

namespace moho
{
  /**
   * Resolves one `"vision"` D3D effect from device resources and returns its
   * base GAL effect handle.
   */
  std::shared_ptr<scfa::gal::Effect> AcquireVisionBaseEffect()
  {
    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();
    CD3DEffect* const effect = resources->FindEffect("vision");
    return effect->GetBaseEffect();
  }

  VisionRenderer::VisionRenderer()
    : mIndexCount(0)
    , mVertexCount(0)
    , mGeometry()
    , mInstanceRingCursor(0)
    , mVertexBuffer2()
    , mFrame()
  {}

  VisionRenderer::~VisionRenderer()
  {
    ResetRenderResources();
  }

  void VisionRenderer::ResetRenderResources() noexcept
  {
    mFrame.ResetTransientResources();
    mGeometry.Reset();
    mVertexBuffer2.reset();
    mIndexCount = 0;
    mVertexCount = 0;
  }

  void VisionRenderer::Init()
  {
    ResetRenderResources();

    auto* const device = scfa::gal::Device::GetInstance();
    if (!device) {
      return;
    }

    mGeometry.mVertexFormat = device->CreateVertexFormat(18u);

    mVertexCount = kVisionVertexCount;
    mIndexCount = kVisionIndexCount;

    scfa::gal::VertexBufferContext vertexBuffer1Context{};
    vertexBuffer1Context.vertexCount_ = mVertexCount;
    vertexBuffer1Context.stride_ = 12u;
    vertexBuffer1Context.type_ = 2u;
    vertexBuffer1Context.usage_ = 1u;
    mGeometry.mVertexBuffer = device->CreateVertexBuffer(&vertexBuffer1Context);

    scfa::gal::VertexBufferContext vertexBuffer2Context{};
    vertexBuffer2Context.vertexCount_ = kVisionInstanceRingCapacity;
    vertexBuffer2Context.stride_ = 12u;
    vertexBuffer2Context.type_ = 3u;
    vertexBuffer2Context.usage_ = 2u;
    mVertexBuffer2 = device->CreateVertexBuffer(&vertexBuffer2Context);

    mInstanceRingCursor = 0;

    scfa::gal::IndexBufferContext indexBufferContext{};
    indexBufferContext.format_ = 1u;
    indexBufferContext.size_ = mIndexCount;
    indexBufferContext.type_ = 1u;
    mGeometry.mIndexBuffer = device->CreateIndexBuffer(&indexBufferContext);

    if (mGeometry.mVertexBuffer) {
      float* const vertexData =
        static_cast<float*>(mGeometry.mVertexBuffer->Lock(0u, 0u, static_cast<scfa::gal::MohoD3DLockFlags>(0)));
      if (vertexData) {
        for (std::uint32_t i = 0; i < kVisionSegmentCount; ++i) {
          const float angle = static_cast<float>(i) * kVisionAngleStep;
          const float cosValue = std::cos(angle);
          const float sinValue = std::sin(angle);

          // Vertical extents come from the map's own height range, published by
          // Sim::Create_exxt.
          const float upperCapHeight = moho::patch_maxMapHeight;
          const float lowerCapHeight = moho::patch_minMapHeight;

          const std::uint32_t topBase = i * 3u;
          vertexData[topBase + 0u] = cosValue;
          vertexData[topBase + 1u] = upperCapHeight;
          vertexData[topBase + 2u] = sinValue;

          const std::uint32_t bottomBase = (kVisionSegmentCount * 3u) + (i * 3u);
          vertexData[bottomBase + 0u] = cosValue;
          vertexData[bottomBase + 1u] = lowerCapHeight;
          vertexData[bottomBase + 2u] = sinValue;
        }

        const std::uint32_t topCenterBase = (kVisionSegmentCount * 2u) * 3u;
        vertexData[topCenterBase + 0u] = 0.0f;
        vertexData[topCenterBase + 1u] = moho::patch_maxMapHeight;
        vertexData[topCenterBase + 2u] = 0.0f;

        const std::uint32_t bottomCenterBase = topCenterBase + 3u;
        vertexData[bottomCenterBase + 0u] = 0.0f;
        vertexData[bottomCenterBase + 1u] = moho::patch_minMapHeight;
        vertexData[bottomCenterBase + 2u] = 0.0f;
      }

      mGeometry.mVertexBuffer->Unlock();
    }

    if (mGeometry.mIndexBuffer) {
      std::int16_t* const indexData = mGeometry.mIndexBuffer->Lock(0u, 0u, static_cast<scfa::gal::MohoD3DLockFlags>(0));
      if (indexData) {
        std::uint32_t outIndex = 0u;

        for (std::uint32_t i = 0; i < kVisionSegmentCount; ++i) {
          const std::uint16_t next = static_cast<std::uint16_t>((i + 1u) % kVisionSegmentCount);
          const std::uint16_t current = static_cast<std::uint16_t>(i);
          const std::uint16_t currentBottom = static_cast<std::uint16_t>(i + kVisionSegmentCount);
          const std::uint16_t nextBottom = static_cast<std::uint16_t>(next + kVisionSegmentCount);

          indexData[outIndex++] = static_cast<std::int16_t>(current);
          indexData[outIndex++] = static_cast<std::int16_t>(currentBottom);
          indexData[outIndex++] = static_cast<std::int16_t>(next);
          indexData[outIndex++] = static_cast<std::int16_t>(nextBottom);
          indexData[outIndex++] = static_cast<std::int16_t>(next);
          indexData[outIndex++] = static_cast<std::int16_t>(currentBottom);
        }

        for (std::uint32_t i = 0; i < kVisionSegmentCount; ++i) {
          const std::uint16_t next = static_cast<std::uint16_t>((i + 1u) % kVisionSegmentCount);
          const std::uint16_t current = static_cast<std::uint16_t>(i);
          const std::uint16_t nextBottom = static_cast<std::uint16_t>(next + kVisionSegmentCount);
          const std::uint16_t currentBottom = static_cast<std::uint16_t>(i + kVisionSegmentCount);

          indexData[outIndex++] = static_cast<std::int16_t>(next);
          indexData[outIndex++] = static_cast<std::int16_t>(90u);
          indexData[outIndex++] = static_cast<std::int16_t>(current);
          indexData[outIndex++] = static_cast<std::int16_t>(nextBottom);
          indexData[outIndex++] = static_cast<std::int16_t>(91u);
          indexData[outIndex++] = static_cast<std::int16_t>(currentBottom);
        }
      }

      mGeometry.mIndexBuffer->Unlock();
    }
    sVisionCylinderGeneration.fetch_add(
      1U, std::memory_order_release
    ); // Added in our engine implementation, see the counter
  }

  /**
   * Renders one fog-of-war frame: gathers every visible vision circle whose
   * interpolated footprint overlaps the terrain area the camera frustum covers,
   * publishes the count as the `Vision_Total` engine stat, stencils the circles
   * through the `"CastVision"` technique in ring-buffer sized batches, and
   * composites the stencil with the renderer's `"Vision"` frame pass.
   */
  bool ren_CacheFogFootprint = true;

  TConVar<bool> gTConVar_ren_CacheFogFootprint(
    "ren_CacheFogFootprint",
    "Keep the fog pass's terrain footprint of each camera (a walk of the height field) until the camera "
    "or the terrain changes, instead of recomputing it every frame (the default). 0 recomputes it.",
    &ren_CacheFogFootprint
  );

  namespace
  {
    /**
     * Changed in our engine implementation: `CHeightField::ConvexIntersection` of a camera solid.
     */
    [[nodiscard]] moho::math::AxisAlignedBox3f TerrainFootprintOf(
      const CHeightField& field,
      const CGeomSolid3& solid
    )
    {
      if (!ren_CacheFogFootprint) {
        return field.ConvexIntersection(solid);
      }
      struct Entry
      {
        const CHeightField* mField = nullptr;
        std::uint64_t mRevision = ~0ULL;
        std::vector<moho::math::Plane3f> mPlanes;
        moho::math::AxisAlignedBox3f mFootprint{};
      };
      static Entry sEntries[4];
      static std::uint32_t sNext = 0U;
      const std::uint64_t revision = HeightFieldRevision(&field);
      const std::size_t planeCount = solid.planes_.size();
      for (const Entry& entry : sEntries) {
        if (
          entry.mField == &field && entry.mRevision == revision && entry.mPlanes.size() == planeCount &&
          (planeCount == 0U ||
           std::memcmp(entry.mPlanes.data(), &*solid.planes_.begin(), planeCount * sizeof(moho::math::Plane3f)) == 0)
        ) {
          return entry.mFootprint;
        }
      }
      Entry& entry = sEntries[sNext];
      sNext = (sNext + 1U) % 4U;
      entry.mField = &field;
      entry.mRevision = revision;
      entry.mPlanes.assign(solid.planes_.begin(), solid.planes_.end());
      entry.mFootprint = field.ConvexIntersection(solid);
      return entry.mFootprint;
    }
  } // namespace

  void PrepareFogOfWar(
    const CWldSession& session
  )
  {
    GpuVisionCaster& gpuCaster = GpuVisionCaster::Get();
    if (gpuCaster.IsActive()) {
      gpuCaster.Collect(session.mVisionDb);
    }
  }

  void RenderFogOfWar(
    CWldSession& session,
    VisionRenderer& renderer,
    const unsigned int headIndex,
    const GeomCamera3& camera,
    const float interpolant
  )
  {
    auto* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::Head& head = device->GetDeviceContext()->GetHead(headIndex);

    const std::shared_ptr<scfa::gal::Effect> effect = AcquireVisionBaseEffect();
    const std::shared_ptr<scfa::gal::EffectTechnique> technique = effect->GetTechnique("CastVision");

    VisionDB& visionDb = session.mVisionDb;
    const CHeightField* const heightField = session.GetSTIMap()->mHeightField.get();

    // Terrain footprint of the camera's far frustum solid, flattened to the XZ
    // plane: the box the vision tree is queried with is axis-aligned.
    const moho::math::AxisAlignedBox3f terrainFootprint = TerrainFootprintOf(*heightField, camera.solid2);

    static const moho::math::Vector2f kUnitBoxAxes[2] = {
      moho::math::Vector2f{1.0f, 0.0f}, moho::math::Vector2f{0.0f, 1.0f}
    };

    moho::math::Box2f footprintBox;
    footprintBox.Center.x = (terrainFootprint.Min.x + terrainFootprint.Max.x) * 0.5f;
    footprintBox.Center.y = (terrainFootprint.Min.z + terrainFootprint.Max.z) * 0.5f;
    footprintBox.Axis[0] = kUnitBoxAxes[0];
    footprintBox.Axis[1] = kUnitBoxAxes[1];
    footprintBox.Extent[0] = terrainFootprint.Max.x - footprintBox.Center.x;
    footprintBox.Extent[1] = terrainFootprint.Max.z - footprintBox.Center.y;

    // Added in our engine implementation (`ren_GpuFog`): with the GPU path the tree is not walked
    // here; the emitters are kept in a GPU buffer and the shader does the per-frame interpolation
    // and test.
    GpuVisionCaster& gpuCaster = GpuVisionCaster::Get();
    const bool castOnGpu = gpuCaster.IsActive() && gpuCaster.Prepare(renderer, visionDb);

    scfa::fastvector_n<moho::math::Circle2f, VisionDB::kVisibleCircleInlineCapacity> visibleCircles;
    std::int32_t visibleCircleCount = 0;
    if (castOnGpu) {
      visibleCircleCount = gpuCaster.CountVisible(footprintBox, interpolant);
    } else {
      visionDb.CollectVisibleCircles(visibleCircles, footprintBox, interpolant);
      visibleCircleCount = static_cast<std::int32_t>(visibleCircles.size());
    }

    if (sEngineStatVisionTotal == nullptr) {
      EngineStats* const engineStats = GetEngineStats();
      sEngineStatVisionTotal = engineStats->GetItem("Vision_Total", true);
      static_cast<void>(sEngineStatVisionTotal->Release(0));
    }
    static_cast<void>(sEngineStatVisionTotal->SetInt(&visibleCircleCount));

    device->Clear(false, false, true, 0xFFFFFFFFu, 1.0f, 0);

    const std::shared_ptr<scfa::gal::EffectVariable> viewMatrix = effect->GetVariable("viewMatrix");
    const std::shared_ptr<scfa::gal::EffectVariable> projMatrix = effect->GetVariable("projMatrix");
    viewMatrix->SetMatrix4x4(&camera.view);
    projMatrix->SetMatrix4x4(&camera.projection);

    // Added in our engine implementation (`ren_GpuFog`): every emitter in one instanced
    // draw, then the same composite pass.
    if (castOnGpu) {
      {
        const scfa::gal::RenderProfileScope profile("FogCast"); // render profile: the vision volumes
        gpuCaster.Cast(renderer, camera, footprintBox, interpolant);
      }
      const scfa::gal::RenderProfileScope profile("FogComposite"); // render profile: the full-screen fog pass
      const auto width = static_cast<std::int32_t>(head.mWidth);
      const auto height = static_cast<std::int32_t>(head.mHeight);
      renderer.mFrame.InitTransformedVerts(static_cast<float>(width), static_cast<float>(height));
      renderer.mFrame.mName = "Vision";
      renderer.mFrame.Render(width, height);
      return;
    }

    // Stream 0 carries the shared cylinder geometry, replayed once per circle:
    // its stream frequency is the instance count. Stream 1 is bound per batch
    // below with the circle payload itself.
    device->SetVertexDeclaration(renderer.mGeometry.mVertexFormat);
    device->SetVertexBuffer(0u, renderer.mGeometry.mVertexBuffer, visibleCircleCount, 0);
    device->SetBufferIndices(renderer.mGeometry.mIndexBuffer);

    for (std::int32_t emitted = 0; emitted < visibleCircleCount;) {
      std::int32_t batchSize = visibleCircleCount - emitted;
      if (batchSize >= static_cast<std::int32_t>(kVisionInstanceRingCapacity)) {
        batchSize = static_cast<std::int32_t>(kVisionInstanceRingCapacity);
      }
      if (batchSize < 0) {
        batchSize = 0;
      }

      moho::math::Circle2f* mappedInstances = nullptr;
      std::uint32_t baseInstance = 0u;
      if (LockVisionInstanceRange(renderer, static_cast<std::uint32_t>(batchSize), mappedInstances, baseInstance)) {
        // Raw GPU upload: circle instance blob into the mapped instances buffer.
        std::copy_n(visibleCircles.begin() + emitted, static_cast<std::size_t>(batchSize), mappedInstances);
        static_cast<void>(renderer.mVertexBuffer2->Unlock());

        device->SetVertexBuffer(1u, renderer.mVertexBuffer2, 1, static_cast<int>(baseInstance));

        const int passCount = technique->BeginTechnique();
        for (int pass = 0; pass < passCount; ++pass) {
          technique->BeginPass(pass);

          const scfa::gal::DrawIndexedContext draw{
            scfa::gal::DrawContext::TOPOLOGY_TRIANGLELIST,
            static_cast<std::uint32_t>(renderer.mVertexCount),
            static_cast<std::uint32_t>(renderer.mIndexCount),
            0,
            0
          };
          static_cast<void>(device->DrawIndexedPrimitive(&draw));

          technique->EndPass();
        }
        technique->EndTechnique();
      }

      emitted += batchSize;
    }

    const auto headWidth = static_cast<std::int32_t>(head.mWidth);
    const auto headHeight = static_cast<std::int32_t>(head.mHeight);

    const scfa::gal::RenderProfileScope profile("FogComposite"); // render profile: the full-screen fog pass
    renderer.mFrame.InitTransformedVerts(static_cast<float>(headWidth), static_cast<float>(headHeight));
    renderer.mFrame.mName = "Vision";
    renderer.mFrame.Render(headWidth, headHeight);
  }
} // namespace moho
