// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CD3DDevice.h"
#include "platform/EnvNames.h"
#include "scfa/core/profiling/Profiler.h"

#include <Windows.h>
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include <d3d9.h>
#endif

#include <algorithm>
#include <chrono>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/CursorContext.hpp"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/DisplayPace.h"
#include "scfa/gal/DrawIndexedContext.hpp"
#include "scfa/gal/DrawStatistics.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/Head.hpp"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
// The Direct3D 9 backend is Windows-only (the Linux client, issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d9/DeviceD3D9.hpp"
#endif
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "moho/resource/ResourceManager.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/ui/UiMapPreviewCache.h"
#include "moho/render/font/MsdfFontGpuCook.h"
#include "moho/render/font/MsdfFontRegistry.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/particles/CWorldParticles.h"
#include "moho/particles/ParticleRenderBuckets.h"
#include "moho/render/FrameLimiter.h"
#include "moho/render/RenderInfo.h"
#include "moho/render/d3d/CD3DDeviceResources.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/d3d/D3DSingletonCleanup.h"
#include "moho/render/SParticleBuffer.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/ID3DIndexSheet.h"
#include "moho/render/ID3DDepthStencil.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/ID3DVertexSheet.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/render/textures/DeviceExitListener.h"
#include "moho/math/Vector2.h"

namespace
{
  moho::StatItem* sEngineStatFrameTime = nullptr;
  moho::StatItem* sEngineStatFrameFps = nullptr;
  moho::StatItem* sEngineStatRenderPresentCount = nullptr;
  moho::StatItem* sEngineStatRenderPrimitiveCount = nullptr;
  moho::StatItem* sEngineStatRenderVertexCount = nullptr;
  moho::StatItem* sEngineStatRenderDrawPrimCalls = nullptr;
  moho::StatItem* sEngineStatRenderUnitPrimitiveCount = nullptr;
  moho::StatItem* sEngineStatRenderUnitVertexCount = nullptr;
  moho::StatItem* sEngineStatRenderQuadBatchCount = nullptr;
  moho::StatItem* sEngineStatRenderTextBatchCount = nullptr;
  moho::StatItem* sEngineStatRenderFlatDecals = nullptr;
  moho::StatItem* sEngineStatRenderDecals = nullptr;

  /**
   * Head 0 while the interface is drawn in the window's pixels (InterfaceInWindow.h); no image otherwise.
   */
  struct HeadInWindow
  {
    std::shared_ptr<scfa::gal::RenderTarget> image;
    moho::math::Vector2i size{0, 0};
  };
  HeadInWindow sHeadInWindow;

  float sDeltaFrame = 0.0f;
  float sWeightedFrameRate = 0.0f;
  std::int32_t sCurGameTick = 0;

  [[nodiscard]] std::int32_t FloatToBits(
    const float value
  ) noexcept
  {
    return static_cast<std::int32_t>(std::bit_cast<std::uint32_t>(value));
  }

  void PublishFloatStat(
    moho::StatItem* item,
    const float value
  )
  {
    if (item == nullptr) {
      return;
    }

    item->StorePrimaryBits(static_cast<std::int32_t>(FloatToBits(value)));
  }

  moho::StatItem* EnsureEngineIntStat(
    moho::StatItem*& slot,
    const char* const statName
  )
  {
    if (slot == nullptr) {
      if (moho::EngineStats* const stats = moho::GetEngineStats(); stats != nullptr) {
        slot = stats->GetItem2(statName);
        if (slot != nullptr) {
          (void)slot->Release(0);
        }
      }
    }
    return slot;
  }

  int ResetStatCounter(
    moho::StatItem* const item
  )
  {
    if (item == nullptr) {
      return 0;
    }

    return static_cast<int>(item->ExchangePrimaryBits(0));
  }

  int AddToStatCounter(
    moho::StatItem* const item,
    const unsigned int amount
  )
  {
    if (item == nullptr) {
      return 0;
    }

    return static_cast<int>(item->AddPrimaryBits(static_cast<std::int32_t>(amount)));
  }

  template <class T>
  std::shared_ptr<T>& CopyRetainedHandle(
    const std::shared_ptr<T>& source,
    std::shared_ptr<T>& out
  )
  {
    out = source;
    return out;
  }

  /**
   * Performs one resource-transition reset over tracked D3D object lanes: - notifies effects with `OnLost` - drops
   * retained surface/buffer handles from tracked sheet/target lists.
   */
  void ResetResourcesForContextTransition(
    moho::CD3DDeviceResources& resources,
    const bool destroyEffects
  )
  {
    moho::UI_ClearMapPreviewCache();
    for (moho::CD3DEffect* const effect : resources.mEffects) {
      if (effect != nullptr && effect->mEffect) {
        effect->mEffect->OnLost();
      }
    }

    for (auto* vertexSheet :
         resources.mVertexSheet2.mLink.owners_member<moho::CD3DVertexSheet, &moho::CD3DVertexSheet::mLink>()) {
      const std::uint32_t streamCount = static_cast<std::uint32_t>(vertexSheet->mStreams.size());
      for (std::uint32_t streamIndex = 0U; streamIndex < streamCount; ++streamIndex) {
        if (!vertexSheet->mOwnedStreamMask.TestBit(streamIndex)) {
          continue;
        }

        if (moho::CD3DVertexStream* const stream = vertexSheet->mStreams[streamIndex]; stream != nullptr) {
          stream->mBuffer.reset();
        }
      }
    }

    for (auto* indexSheet :
         resources.mIndexSheet2.mLink.owners_member<moho::CD3DIndexSheet, &moho::CD3DIndexSheet::mLink>()) {
      indexSheet->mBuffer.reset();
    }

    for (auto* renderTarget :
         resources.mRenderTarget.mLink.owners_member<moho::CD3DRenderTarget, &moho::CD3DRenderTarget::mLink>()) {
      renderTarget->mSurface.reset();
    }

    for (auto* depthStencil :
         resources.mDepthStencil.mLink.owners_member<moho::CD3DDepthStencil, &moho::CD3DDepthStencil::mLink>()) {
      depthStencil->mSurface.reset();
    }

    for (auto* dynamicSheet :
         resources.mTextureSheet.mLink
           .owners_member<moho::CD3DDynamicTextureSheet, &moho::CD3DDynamicTextureSheet::mLink>()) {
      dynamicSheet->mTexture.reset();
    }

    if (destroyEffects) {
      for (moho::CD3DEffect*& effect : resources.mEffects) {
        delete effect;
        effect = nullptr;
      }
      resources.mEffects.clear();
    }
  }

  /**
   * Clears all pooled world-particle buffer GPU handles during one device
   * reset transition, and the gathered trails: the next draw gathers them again.
   */
  void ResetWorldParticleBuffers()
  {
    for (moho::ParticleBuffer* const particleBuffer : moho::sWorldParticles.PooledBuffers()) {
      if (particleBuffer != nullptr) {
        particleBuffer->Reset();
      }
    }
    moho::ClearAllGatheredTrails();
  }

  /**
   * Seconds spent inside the backend's Present since the last stats line
   * (FAF instrumentation, see DrawStatisticsLog).
   */
  double sPresentSeconds = 0.0;

  /**
   * With SCFA_DRAW_STATS_LOG=<frames> in the environment, logs the draw calls,
   * primitives and vertices submitted per frame, averaged over every <frames>
   * frames: figures to compare renderer changes by without driving the UI.
   * An instanced draw counts once, with one instance's primitives.
   */
  class DrawStatisticsLog
  {
  public:
    void AddFrame(
      const scfa::gal::DrawStatistics& frame
    )
    {
      if (mInterval < 0) {
        mInterval = ReadInterval();
      }
      if (mInterval == 0) {
        return;
      }
      if (mFrames == 0) {
        mStart = std::chrono::steady_clock::now();
        sPresentSeconds = 0.0;
      }

      mDrawCalls += frame.drawCalls;
      mPrimitives += frame.primitives;
      mVertices += frame.vertices;
      mStateChanges += frame.stateChanges;
      mUploadBytes += frame.uploadBytes;
      if (++mFrames < mInterval) {
        return;
      }

      const double frames = static_cast<double>(mFrames);
      scfa::Logf(
        "Draw stats over %d frames: %.1f draw calls, %.0f primitives, %.0f vertices, %.1f state changes, %.1f KB "
        "uploaded per frame",
        mFrames,
        static_cast<double>(mDrawCalls) / frames,
        static_cast<double>(mPrimitives) / frames,
        static_cast<double>(mVertices) / frames,
        static_cast<double>(mStateChanges) / frames,
        static_cast<double>(mUploadBytes) / frames / 1024.0
      );
      // Wall time per frame, and the part not spent waiting in Present
      // (vsync), which is what a renderer change moves.
      const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - mStart).count();
      scfa::Logf(
        "Frame time over %d frames: %.2f ms/frame (%.1f fps), %.2f ms/frame outside Present",
        mFrames,
        1000.0 * seconds / frames,
        frames / seconds,
        1000.0 * (seconds - sPresentSeconds) / frames
      );
      LogEntityCounts();
      mFrames = 0;
      mDrawCalls = 0;
      mPrimitives = 0;
      mVertices = 0;
      mStateChanges = 0;
      mUploadBytes = 0;
    }

  private:
    /**
     * The id-based entity counts `EntityDB` keeps per family (reserve +1, `~Entity` -1) next to the live object counts
     * `InstanceCounter` keeps.
     */
    static void LogEntityCounts()
    {
      moho::EngineStats* const stats = moho::GetEngineStats();
      if (stats == nullptr) {
        return;
      }
      const auto value = [stats](const char* const path) {
        const moho::StatItem* const item = stats->GetItem(path, false);
        return item != nullptr ? static_cast<int>(item->mPrimaryValueBits) : -1;
      };
      scfa::Logf(
        "Entity counts: ids %d (unit %d, projectile %d, prop %d, blip %d, shield %d, other %d); "
        "live Entity %d, Unit %d, Projectile %d, Prop %d, ReconBlip %d",
        value("EntityCount"),
        value("EntityCount_Unit"),
        value("EntityCount_Projectile"),
        value("EntityCount_Prop"),
        value("EntityCount_Blip"),
        value("EntityCount_Shield"),
        value("EntityCount_Other"),
        value("Instance Counts_class moho::Entity"),
        value("Instance Counts_class moho::Unit"),
        value("Instance Counts_class moho::Projectile"),
        value("Instance Counts_class moho::Prop"),
        value("Instance Counts_class moho::ReconBlip")
      );
    }

    [[nodiscard]] static int ReadInterval() noexcept
    {
      char text[16] = {};
      std::size_t length = 0;
      if (::getenv_s(&length, text, sizeof(text), SCFA_ENV("DRAW_STATS_LOG")) != 0 || length == 0u) {
        return 0;
      }
      return std::max(0, std::atoi(text));
    }

    int mInterval = -1; // -1 until the environment has been read
    int mFrames = 0;
    std::chrono::steady_clock::time_point mStart{};
    std::uint64_t mDrawCalls = 0;
    std::uint64_t mPrimitives = 0;
    std::uint64_t mVertices = 0;
    std::uint64_t mStateChanges = 0;
    std::uint64_t mUploadBytes = 0;
  };

  DrawStatisticsLog sDrawStatisticsLog;
} // namespace

namespace moho
{
  /**
   * Destroys the device's members in reverse order.
   */
  CD3DDevice::~CD3DDevice() = default;

  /**
   * Initializes the device's state bytes and embedded resource owner: clear/initialized/scene-open cleared, cursor
   * shown and viewport background drawn by default, software-VP/direct-debug copied from the command-line overrides.
   */
  CD3DDevice::CD3DDevice()
    : mClearEnabled(0)
    , mReadiness(Readiness::None)
    , mViewport(nullptr)
    , mShowingCursor(1)
    , mDrawViewportBackground(1)
    , mSoftwareVP((d3d_ForceSoftwareVP || d3d_ForceDirect3DDebugEnabled) ? 1u : 0u)
    , mDirectDebug(d3d_ForceDirect3DDebugEnabled ? 1u : 0u)
    , mSceneStarted(0)
  {
    mCurEffect = nullptr;
    mResources.SetDevice(this);
  }

  /**
   * Returns the device's embedded resource owner.
   */
  ID3DDeviceResources* CD3DDevice::GetResources()
  {
    return &mResources;
  }

  /**
   * Rebinds one GAL device-context payload, rebuilds per-head writer locks, recreates tracked device resources, and
   * re-emits init callbacks/events.
   */
  bool CD3DDevice::InitContext(
    scfa::gal::DeviceContext* const context
  )
  {
    if (context == nullptr) {
      return false;
    }

    try {
      RebindContext(*context);
    } catch (const scfa::gal::Error& error) {
      scfa::Warnf("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
    }
    return mReadiness == Readiness::Ready;
  }

  /**
   * Lets go of all that belongs to the old context, resets the device and makes it all again. Both halves may run
   * again after a failure: what is gone is let go of once more, without effect.
   */
  void CD3DDevice::RebindContext(
    scfa::gal::DeviceContext& context
  )
  {
    mReadiness = Readiness::Failed;
    LosePicture();

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const int headCount = context.GetHeadCount();
    const std::size_t lockHeadCount = std::min(static_cast<std::size_t>(headCount), std::size(mRenderTargetLocks));

    // false = rebind, not shutdown: keep the batchers, only Reset the mesh
    // renderer. Everything else the viewport holds is released either way,
    // which is what lets `Reset`'s `IDirect3DDevice9::Reset` succeed.
    if (mViewport != nullptr) {
      mViewport->D3DWindowOnDeviceExit(false);
    }

    const moho::SD3DDeviceEvent deviceExitEvent{1u, false};
    BroadcastEvent(deviceExitEvent);
    ResetResourcesForContextTransition(mResources, false);
    ResetWorldParticleBuffers();

    for (std::size_t headIndex = 0U; headIndex < lockHeadCount; ++headIndex) {
      ReleaseHeadWriterLocks(headIndex);
    }

    if (device != nullptr) {
      device->Reset(&context);
    }

    for (std::size_t headIndex = 0U; headIndex < lockHeadCount; ++headIndex) {
      if (device == nullptr) {
        break;
      }

      // Slot 7, then a copy of the head's output context.
      const scfa::gal::OutputContext outputContext =
        *device->GetHeadOutputContext(static_cast<unsigned int>(headIndex));

      mRenderTargetLocks[headIndex].reset(new moho::CD3DRenderTarget(this, outputContext.surface));
      mDepthStencilLocks[headIndex].reset(new moho::CD3DDepthStencil(this, outputContext.depthStencil));
    }

    mResources.InitResources(false);

    if (mViewport != nullptr) {
      mViewport->D3DWindowOnDeviceInit(false);
    }

    const moho::SD3DDeviceEvent deviceInitEvent{0u, false};
    BroadcastEvent(deviceInitEvent);

    for (int headIndex = 1; headIndex < headCount; ++headIndex) {
      const scfa::gal::Head& head = context.GetHead(static_cast<unsigned int>(headIndex));
      ::ShowWindow(static_cast<HWND>(head.mWindow), SW_SHOWNORMAL);
    }

    if (mCursorContext.texture_.get() != nullptr && device != nullptr) {
      device->SetCursor(&mCursorContext);
    }

    mReadiness = Readiness::Ready;
  }

  /**
   * Emits device-exit callbacks/events, tears down tracked resources and per-head writer locks, resets cursor context
   * lanes, and dispatches backend destroy.
   */
  void CD3DDevice::Destroy()
  {
    try {
      mReadiness = Readiness::None;
      // true = app shutdown: the batchers and the map-imager border go too, and
      // the mesh renderer is fully shut down rather than reset.
      if (mViewport != nullptr) {
        mViewport->D3DWindowOnDeviceExit(true);
      }

      const moho::SD3DDeviceEvent deviceExitEvent{1u, true};
      BroadcastEvent(deviceExitEvent);
      ResetResourcesForContextTransition(mResources, true);
      mResources.ClearCachedVertexFormats();

      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      int headCount = 0;
      if (device != nullptr) {
        if (scfa::gal::DeviceContext* const context = device->GetDeviceContext(); context != nullptr) {
          headCount = context->GetHeadCount();
        }
      }

      const std::size_t lockHeadCount = std::min(static_cast<std::size_t>(headCount), std::size(mRenderTargetLocks));
      for (std::size_t headIndex = 0U; headIndex < lockHeadCount; ++headIndex) {
        ReleaseHeadWriterLocks(headIndex);
      }

      // copy-assigned over the device's.
      mCursorContext = scfa::gal::CursorContext();

      if (device != nullptr) {
        scfa::gal::Device::DestroyInstance();
      }
    } catch (const scfa::gal::Error& error) {
      scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
    }
  }

  /**
   * Drops one head's retained render-target and depth-stencil writer-lock wrappers, resetting their retained surfaces
   * first (then the handle released).
   */
  void CD3DDevice::ReleaseHeadWriterLocks(
    const std::size_t headIndex
  )
  {
    if (
      auto* const renderTarget = static_cast<CD3DRenderTarget*>(mRenderTargetLocks[headIndex].get());
      renderTarget != nullptr
    ) {
      renderTarget->mSurface.reset();
    }
    mRenderTargetLocks[headIndex].reset();

    if (
      auto* const depthStencil = static_cast<CD3DDepthStencil*>(mDepthStencilLocks[headIndex].get());
      depthStencil != nullptr
    ) {
      depthStencil->mSurface.reset();
    }
    mDepthStencilLocks[headIndex].reset();
  }

  /**
   * Returns the active gal device, or null before one exists.
   */
  scfa::gal::Device* CD3DDevice::GetGalDevice()
  {
    if (!scfa::gal::Device::IsReady()) {
      return nullptr;
    }
    return scfa::gal::Device::GetInstance();
  }

  /**
   * Binds the active render viewport, rebuilds per-head writer-lock wrappers from backend output contexts, refreshes
   * fidelity-support lanes, initializes device resources, and emits one device-init event.
   */
  void CD3DDevice::SetRenViewport(
    WRenViewport* const viewport
  )
  {
    mViewport = viewport;

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return;
    }

    scfa::gal::DeviceContext* const context = device->GetDeviceContext();
    if (context == nullptr) {
      return;
    }

    if (moho::CFG_GetArgOption("/softwareinstancing", 0, nullptr)) {
      context->mHWBasedInstancing = false;
    }

    // Every head must carry both formats. The first gates the high shadow
    // fidelity step, the second gates the advanced path outright.
    constexpr std::int32_t kShadowFidelityFormat = 7;
    constexpr std::int32_t kAdvancedFidelityFormat = 17;
    const int headCount = context->GetHeadCount();
    bool supportsAdvancedShadowFidelity = true;
    bool supportsAdvancedFidelity = true;
    if (headCount > 0) {
      for (int headIndex = 0; headIndex < headCount; ++headIndex) {
        const scfa::gal::Head& head = context->GetHead(static_cast<unsigned int>(headIndex));
        supportsAdvancedShadowFidelity = supportsAdvancedShadowFidelity && head.HasCapability1(kShadowFidelityFormat);
        supportsAdvancedFidelity = supportsAdvancedFidelity && head.HasCapability2(kAdvancedFidelityFormat);
      }
    }

    // A head missing the advanced format drops straight to the low branch.
    if (supportsAdvancedFidelity && context->mPixelShaderProfile > 5) {
      moho::graphics_FidelitySupported = 2;
      moho::shadow_FidelitySupported = supportsAdvancedShadowFidelity ? 3 : 1;
    } else {
      moho::graphics_FidelitySupported = 1;
      moho::shadow_FidelitySupported = supportsAdvancedShadowFidelity ? 2 : 1;
    }

    const std::size_t lockHeadCount = std::min(static_cast<std::size_t>(headCount), std::size(mRenderTargetLocks));
    for (std::size_t headIndex = 0U; headIndex < lockHeadCount; ++headIndex) {
      ReleaseHeadWriterLocks(headIndex);

      const scfa::gal::OutputContext outputContext =
        *device->GetHeadOutputContext(static_cast<unsigned int>(headIndex));

      mRenderTargetLocks[headIndex].reset(new moho::CD3DRenderTarget(this, outputContext.surface));
      mDepthStencilLocks[headIndex].reset(new moho::CD3DDepthStencil(this, outputContext.depthStencil));
    }

    mRenderTarget.reset(new moho::CD3DRenderTarget());
    mDepthStencil.reset(new moho::CD3DDepthStencil());

    mResources.InitResources(true);

    mDrawViewportBackground = 0u;
    const moho::SD3DDeviceEvent deviceInitEvent{0u, true};
    BroadcastEvent(deviceInitEvent);

    if (mViewport != nullptr) {
      mViewport->D3DWindowOnDeviceInit(true);
    }
    mReadiness = Readiness::Ready;
  }

  /**
   * Returns the currently bound render viewport pointer.
   */
  WRenViewport* CD3DDevice::GetViewport()
  {
    return mViewport;
  }

  /**
   * Triggers a viewport refresh for the active device window and reports success.
   */
  bool ren_DirectPaint = true;

  namespace
  {
    bool sDirectPaintPending = false;
    bool sPainted = false; // see D3D_TakePainted

    TConVar<bool> gTConVar_ren_DirectPaint(
      "ren_DirectPaint",
      "The main loop draws each frame directly (1, the default), or the frame draws in a WM_PAINT message "
      "as in the original (0). Read each frame.",
      &ren_DirectPaint
    );
  } // namespace

  bool CD3DDevice::Refresh()
  {
    MSDF_FlushPendingText();
    MSDF_TickGpuCook();
    if (WRenViewport* const viewport = GetViewport(); viewport != nullptr) {
      // A hidden window gets no WM_PAINT, so it draws nothing here either.
      const HWND window = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(viewport->GetHandle()));
      if (ren_DirectPaint && scfa::gal::Device::IsReady() && ::IsWindowVisible(window) != FALSE) {
        sDirectPaintPending = true;
        return true;
      }
      viewport->Refresh(true, nullptr);
    }
    return true;
  }

  bool D3D_IsDirectPaintPending() noexcept
  {
    return sDirectPaintPending;
  }

  bool D3D_RunDirectPaint()
  {
    if (!sDirectPaintPending) {
      return false;
    }
    sDirectPaintPending = false;
    if (WRenViewport* const viewport = D3D_GetDevice()->GetViewport(); viewport != nullptr) {
      viewport->PaintWithoutMessage();
    }
    return true;
  }

  void D3D_BeginFrame()
  {
    // A frame that the limiter holds back draws nothing yet, so it waits for its own picture.
    if (!ren_DirectPaint || sDirectPaintPending) {
      D3D_GetDevice()->BeginFrame(sDirectPaintPending);
    }
  }

  bool D3D_TakePainted() noexcept
  {
    return std::exchange(sPainted, false);
  }

  /**
   * Initializes this device by forwarding the active GAL device context to
   * the virtual `InitContext` lane.
   */
  void CD3DDevice::Init()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    scfa::gal::DeviceContext* const context = device->GetDeviceContext();
    (void)InitContext(context);
  }

  /**
   * unsigned int
   *
   * Returns one head width from the active GAL device context.
   */
  int CD3DDevice::GetHeadWidth(
    const unsigned int headIndex
  )
  {
    if (!scfa::gal::Device::IsReady()) {
      return 0;
    }
    if (sHeadInWindow.image != nullptr && headIndex == 0U) {
      return sHeadInWindow.size.x;
    }

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    scfa::gal::DeviceContext* const context = device->GetDeviceContext();
    return static_cast<int>(context->GetHead(headIndex).mWidth);
  }

  /**
   * unsigned int
   *
   * Returns one head height from the active GAL device context.
   */
  int CD3DDevice::GetHeadHeight(
    const unsigned int headIndex
  )
  {
    if (!scfa::gal::Device::IsReady()) {
      return 0;
    }
    if (sHeadInWindow.image != nullptr && headIndex == 0U) {
      return sHeadInWindow.size.y;
    }

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    scfa::gal::DeviceContext* const context = device->GetDeviceContext();
    return static_cast<int>(context->GetHead(headIndex).mHeight);
  }

  void D3D_ShowHeadInWindow(
    std::shared_ptr<scfa::gal::RenderTarget> image,
    const math::Vector2i size
  )
  {
    sHeadInWindow = {std::move(image), size};
  }

  /**
   * Re-applies the hardware cursor through the active gal device's slot 32 (`InitCursor`) when there is one. The
   * viewport's window procedure calls it for WM_SETCURSOR over the client area.
   */
  void D3D_InitCursor()
  {
    if (scfa::gal::Device::IsReady()) {
      scfa::gal::Device::GetInstance()->InitCursor();
    }
  }

  /**
   * Writes one `(width,height)` pair into caller-provided output vector.
   */
  moho::math::Vector2i* CD3DDevice::GetSize(
    moho::math::Vector2i* const outSize,
    const int headIndex
  )
  {
    const int height = GetHeadHeight(headIndex);
    outSize->x = GetHeadWidth(headIndex);
    outSize->y = height;
    return outSize;
  }

  /**
   * int
   *
   * Returns one head aspect ratio as `width / height`.
   */
  double CD3DDevice::GetAspectRatio(
    const int headIndex
  )
  {
    const float width = static_cast<float>(static_cast<unsigned int>(GetHeadWidth(headIndex)));
    return width / static_cast<double>(static_cast<unsigned int>(GetHeadHeight(headIndex)));
  }

  /**
   * Reads the active viewport and exports origin/size/depth range.
   */
  void CD3DDevice::GetView(
    moho::math::Vector2i* const outPos,
    moho::math::Vector2i* const outSize,
    float* const outMinZ,
    float* const outMaxZ
  )
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    D3DVIEWPORT9 viewport{};
    viewport.MaxZ = 1.0f;
    device->GetViewport(&viewport);

    outPos->x = static_cast<int>(viewport.X);
    outPos->y = static_cast<int>(viewport.Y);
    outSize->x = static_cast<int>(viewport.Width);
    outSize->y = static_cast<int>(viewport.Height);
    *outMinZ = viewport.MinZ;
    *outMaxZ = viewport.MaxZ;
  }

  /**
   * Applies one viewport payload onto the active GAL backend.
   */
  void CD3DDevice::SetViewport(
    moho::math::Vector2i* const pos,
    moho::math::Vector2i* const size,
    const float minZ,
    const float maxZ
  )
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    D3DVIEWPORT9 viewport{};
    viewport.X = static_cast<DWORD>(pos->x);
    viewport.Y = static_cast<DWORD>(pos->y);
    viewport.Width = static_cast<DWORD>(size->x);
    viewport.Height = static_cast<DWORD>(size->y);
    viewport.MinZ = minZ;
    viewport.MaxZ = maxZ;
    device->SetViewport(&viewport);
  }

  /**
   * boost::shared_ptr<moho::CD3DDynamicTextureSheet> &,boost::shared_ptr<moho::ID3DTextureSheet>,int,bool (the by-value
   * source arrives as its two words and is released by the callee) Creates one dynamic texture sheet from source.
   */
  std::shared_ptr<CD3DDynamicTextureSheet>& CD3DDevice::CreateDynamicTextureSheetFromSource(
    std::shared_ptr<CD3DDynamicTextureSheet>& outSheet,
    const std::shared_ptr<ID3DTextureSheet> sourceTextureSheet,
    const int format,
    const bool archiveMode
  )
  {
    outSheet.reset();

    if (sourceTextureSheet.get() != nullptr) {
      moho::math::Vector3f dimensions{};
      sourceTextureSheet->GetDimensions(&dimensions);

      ID3DDeviceResources* const resources = GetResources();
      if (resources != nullptr) {
        const int width = static_cast<int>(dimensions.x);
        const int height = static_cast<int>(dimensions.y);
        if (archiveMode) {
          (void)resources->CreateDynamicTextureSheet(outSheet, width, height, format);
        } else {
          (void)resources->NewDynamicTextureSheet(outSheet, width, height, format);
        }
      }

      if (
        scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
        device != nullptr && outSheet.get() != nullptr
      ) {
        ID3DTextureSheet::TextureHandle destinationTexture{};
        outSheet->GetTexture(destinationTexture);

        ID3DTextureSheet::TextureHandle sourceTexture{};
        sourceTextureSheet->GetTexture(sourceTexture);

        if (sourceTexture.get() != nullptr && destinationTexture.get() != nullptr) {
          device->UpdateSurface(sourceTexture, destinationTexture, nullptr, nullptr);
        }
      }
    }

    return outSheet;
  }

  /**
   * Points the hardware cursor at the sheet's texture with the given hotspot and hands the context to the device (slot
   * 31). The sheet's texture is fetched twice, once to test it and once to store it. `enlargement`:
   * scfa::gal::CursorContext::enlargement_.
   */
  bool CD3DDevice::SetCursor(
    const int hotspotX,
    const int hotspotY,
    const std::shared_ptr<ID3DTextureSheet> cursorTexture,
    const float enlargement
  )
  {
    bool isSet = false;
    try {
      ID3DTextureSheet::TextureHandle probe{};
      if (
        !scfa::gal::Device::IsReady() || cursorTexture.get() == nullptr ||
        cursorTexture->GetTexture(probe).get() == nullptr
      ) {
        return false;
      }

      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      mCursorContext.hotspotX_ = hotspotX;
      mCursorContext.hotspotY_ = hotspotY;
      mCursorContext.enlargement_ = enlargement;
      ID3DTextureSheet::TextureHandle cursorPixels{};
      mCursorContext.texture_ = cursorTexture->GetTexture(cursorPixels);
      device->SetCursor(&mCursorContext);
      isSet = true;
    } catch (const scfa::gal::Error&) {}

    return isSet;
  }

  /**
   * bool
   *
   * Shows or hides cursor through backend dispatch and updates local cursor state.
   */
  int CD3DDevice::ShowCursor(
    const bool show
  )
  {
    int result = scfa::gal::Device::IsReady() ? 1 : 0;
    if (result != 0) {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      result = device->ShowCursor(show);
      mShowingCursor = show ? 1u : 0u;
    }
    return result;
  }

  [[nodiscard]] bool CD3DDevice::IsCursorPixelSourceReady() const
  {
    return mCursorContext.texture_.get() != nullptr;
  }

  [[nodiscard]] bool CD3DDevice::IsCursorShowing() const
  {
    return mShowingCursor != 0;
  }

  [[nodiscard]] bool CD3DDevice::ShouldDrawViewportBackground() const
  {
    return mDrawViewportBackground != 0;
  }

  /**
   * boost::shared_ptr<moho::ID3DRenderTarget> &,int
   *
   * Copies one retained render-target writer lock from indexed device storage.
   */
  std::shared_ptr<ID3DRenderTarget>& CD3DDevice::GetWriterLock1(
    std::shared_ptr<ID3DRenderTarget>& outLock,
    const int index
  )
  {
    if (sHeadInWindow.image != nullptr && index == 0) {
      outLock.reset(new CD3DRenderTarget(this, sHeadInWindow.image));
      return outLock;
    }
    const auto& source = mRenderTargetLocks[static_cast<std::size_t>(index)];
    return CopyRetainedHandle(source, outLock);
  }

  /**
   * boost::shared_ptr<moho::ID3DDepthStencil> &,int
   *
   * Copies one retained depth-stencil writer lock from indexed device storage.
   */
  std::shared_ptr<ID3DDepthStencil>& CD3DDevice::GetWriterLock2(
    std::shared_ptr<ID3DDepthStencil>& outLock,
    const int index
  )
  {
    const auto& source = mDepthStencilLocks[static_cast<std::size_t>(index)];
    return CopyRetainedHandle(source, outLock);
  }

  /**
   * boost::shared_ptr<void> &
   *
   * Copies one retained generic shared handle from runtime state lane #1.
   */
  std::shared_ptr<void>& CD3DDevice::Func16(
    std::shared_ptr<void>& outHandle
  )
  {
    return CopyRetainedHandle(mWriterLockContext1, outHandle);
  }

  /**
   * boost::shared_ptr<void> &
   *
   * Copies one retained generic shared handle from runtime state lane #2.
   */
  std::shared_ptr<void>& CD3DDevice::Func17(
    std::shared_ptr<void>& outHandle
  )
  {
    return CopyRetainedHandle(mWriterLockContext2, outHandle);
  }

  /**
   * Copies the device's own render-target wrapper handle from runtime state.
   */
  std::shared_ptr<CD3DRenderTarget>& CD3DDevice::GetRenderTarget(
    std::shared_ptr<CD3DRenderTarget>& outTarget
  )
  {
    return CopyRetainedHandle(mRenderTarget, outTarget);
  }

  /**
   * boost::shared_ptr<moho::CD3DDepthStencil> &
   *
   * Copies one active depth-stencil handle from runtime state.
   */
  std::shared_ptr<CD3DDepthStencil>& CD3DDevice::GetDepthStencil(
    std::shared_ptr<CD3DDepthStencil>& outDepthStencil
  )
  {
    return CopyRetainedHandle(mDepthStencil, outDepthStencil);
  }

  /**
   * int,bool,int,float,int
   *
   * Acquires indexed writer locks and dispatches `BeginScene1`.
   */
  void CD3DDevice::BeginScene2(
    const int index,
    const bool clear,
    const int color,
    const float zValue,
    const int stencil
  )
  {
    std::shared_ptr<ID3DDepthStencil> writerLock2{};
    (void)GetWriterLock2(writerLock2, index);

    std::shared_ptr<ID3DRenderTarget> writerLock1{};
    (void)GetWriterLock1(writerLock1, index);

    BeginScene1(writerLock1.get(), writerLock2.get(), clear, color, zValue, stencil);
  }

  /**
   * Builds output/depth context bindings, clears target lanes, begins a scene,
   * then applies one clear payload and marks scene state as active.
   */
  void CD3DDevice::BeginScene1(
    ID3DRenderTarget* const renderTarget,
    ID3DDepthStencil* const depthStencil,
    const bool clear,
    const int color,
    const float zValue,
    const int stencil
  )
  {
    if (mSceneStarted != 0) {
      return;
    }

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    ID3DRenderTarget::SurfaceHandle renderSurface{};
    renderTarget->GetSurface(renderSurface);
    ID3DDepthStencil::SurfaceHandle depthSurface{};
    depthStencil->GetSurface(depthSurface);

    const scfa::gal::OutputContext outputContext(renderSurface, depthSurface);
    device->ClearTarget(&outputContext);
    (void)device->BeginScene();
    device->Clear(clear, clear, clear, static_cast<std::uint32_t>(color), zValue, stencil);
    mSceneStarted = 1;
  }

  /**
   * Begins one backend scene only when scene state is not active.
   */
  void CD3DDevice::BeginScene()
  {
    if (mSceneStarted != 0) {
      return;
    }

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    (void)device->BeginScene();
    mSceneStarted = 1;
  }

  /**
   * Ends active backend scene and clears local scene-active state.
   */
  void CD3DDevice::EndScene()
  {
    if (mSceneStarted == 0) {
      return;
    }

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    device->EndScene();
    mSceneStarted = 0;
  }

  /**
   * int,bool,int,float,int
   *
   * Acquires indexed writer locks and dispatches `SetRenderTarget1`.
   */
  void CD3DDevice::SetRenderTarget2(
    const int index,
    const bool clear,
    const int color,
    const float zValue,
    const int stencil
  )
  {
    // Added in our engine implementation (issue #1113): the window's image has no depth target of its size.
    if (sHeadInWindow.image != nullptr && index == 0) {
      MSDF_FlushPendingText();
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      const scfa::gal::OutputContext window(sHeadInWindow.image, nullptr);
      device->ClearTarget(&window);
      device->Clear(clear, false, false, static_cast<std::uint32_t>(color), zValue, stencil);
      return;
    }
    std::shared_ptr<ID3DDepthStencil> writerLock2{};
    (void)GetWriterLock2(writerLock2, index);

    std::shared_ptr<ID3DRenderTarget> writerLock1{};
    (void)GetWriterLock1(writerLock1, index);

    SetRenderTarget1(writerLock1.get(), writerLock2.get(), clear, color, zValue, stencil);
  }

  /**
   * Applies output/depth context bindings and issues one backend clear payload.
   */
  void CD3DDevice::SetRenderTarget1(
    ID3DRenderTarget* const renderTarget,
    ID3DDepthStencil* const depthStencil,
    const bool clear,
    const int color,
    const float zValue,
    const int stencil
  )
  {
    MSDF_FlushPendingText();
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    ID3DRenderTarget::SurfaceHandle renderSurface{};
    renderTarget->GetSurface(renderSurface);
    ID3DDepthStencil::SurfaceHandle depthSurface{};
    depthStencil->GetSurface(depthSurface);

    const scfa::gal::OutputContext outputContext(renderSurface, depthSurface);
    device->ClearTarget(&outputContext);
    device->Clear(clear, clear, clear, static_cast<std::uint32_t>(color), zValue, stencil);
  }

  /**
   * Lazily binds render stat lanes and resets all tracked render counters.
   */
  int CD3DDevice::InitRenderEngineStats()
  {
    int result = 0;
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderPresentCount, "Render_PresentCount"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderPrimitiveCount, "Render_PrimitiveCount"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderVertexCount, "Render_VertexCount"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderDrawPrimCalls, "Render_DrawPrimCalls"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderUnitPrimitiveCount, "Render_UnitPrimitiveCount"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderUnitVertexCount, "Render_UnitVertexCount"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderQuadBatchCount, "Render_QuadBatchCount"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderTextBatchCount, "Render_TextBatchCount"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderFlatDecals, "Render_FlatDecals"));
    result = ResetStatCounter(EnsureEngineIntStat(sEngineStatRenderDecals, "Render_Decals"));
    return result;
  }

  /**
   * FAF instrumentation - not a function. See the header. The primitive and vertex figures go through those adders, so
   * they land in the same named stats the engine resets.
   */
  void CD3DDevice::PublishDrawStatistics()
  {
    const scfa::gal::DrawStatistics submitted = scfa::gal::TakeDrawStatistics();
    (void)AddToStatCounter(
      EnsureEngineIntStat(sEngineStatRenderDrawPrimCalls, "Render_DrawPrimCalls"), submitted.drawCalls
    );
    (void)AddPrimStats(submitted.primitives, false);
    (void)AddVertexStats(submitted.vertices, false);
    sDrawStatisticsLog.AddFrame(submitted);
    scfa::gal::RenderProfiler::Get().EndFrame(submitted);
    REN_LogRuntimeInfoOnce(); // FAF: the `ren_Info` block, once the first frame is out
  }

  /**
   * unsigned int,bool
   *
   * Adds primitive-count stats, with optional unit-primitive lane update.
   */
  int CD3DDevice::AddPrimStats(
    const unsigned int amount,
    const bool unitPrimitive
  )
  {
    int result =
      AddToStatCounter(EnsureEngineIntStat(sEngineStatRenderPrimitiveCount, "Render_PrimitiveCount"), amount);
    if (unitPrimitive) {
      (void)AddToStatCounter(
        EnsureEngineIntStat(sEngineStatRenderUnitPrimitiveCount, "Render_UnitPrimitiveCount"), amount
      );
    }
    return result;
  }

  /**
   * unsigned int,bool
   *
   * Adds vertex-count stats, with optional unit-vertex lane update.
   */
  int CD3DDevice::AddVertexStats(
    const unsigned int amount,
    const bool unitVertex
  )
  {
    int result = AddToStatCounter(EnsureEngineIntStat(sEngineStatRenderVertexCount, "Render_VertexCount"), amount);
    if (unitVertex) {
      (void)AddToStatCounter(EnsureEngineIntStat(sEngineStatRenderUnitVertexCount, "Render_UnitVertexCount"), amount);
    }
    return result;
  }

  /**
   * unsigned int
   *
   * Adds one quad-batch count delta to render stats.
   */
  int CD3DDevice::AddQuadBatchCount(
    const unsigned int amount
  )
  {
    return AddToStatCounter(EnsureEngineIntStat(sEngineStatRenderQuadBatchCount, "Render_QuadBatchCount"), amount);
  }

  /**
   * unsigned int
   *
   * Adds one text-batch count delta to render stats.
   */
  int CD3DDevice::AddTextBatchStats(
    const unsigned int amount
  )
  {
    return AddToStatCounter(EnsureEngineIntStat(sEngineStatRenderTextBatchCount, "Render_TextBatchCount"), amount);
  }

  /**
   * int Applies one packed anti-aliasing sample option to all heads, then rebuilds device context through
   * `InitContext`.
   */
  void CD3DDevice::SetAntiAliasingSamples(
    const int sampleCount
  )
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return;
    }

    scfa::gal::DeviceContext* const activeContext = device->GetDeviceContext();
    if (activeContext == nullptr) {
      return;
    }

    scfa::gal::DeviceContext context = *activeContext;
    const int headCount = context.GetHeadCount();
    for (int headIndex = 0; headIndex < headCount; ++headIndex) {
      scfa::gal::Head& head = context.GetHead(static_cast<std::uint32_t>(headIndex));
      head.antialiasingHigh = static_cast<std::uint32_t>(sampleCount >> 5);
      head.antialiasingLow = static_cast<std::uint32_t>(sampleCount & 0x1F);
    }

    (void)InitContext(&context);
  }

  /**
   * Binds one vertex/index sheet pair, iterates active effect passes, and submits one indexed draw context with zero
   * start/base offsets.
   */
  bool CD3DDevice::DrawIndexedSheetPrimitive(
    ID3DVertexSheet* const vertexSheet,
    ID3DIndexSheet* const indexSheet,
    std::int32_t* const primitiveType
  )
  {
    MSDF_FlushPendingText();
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    try {
      vertexSheet->Func9();
      indexSheet->SetBufferIndices();

      scfa::gal::EffectTechnique* const technique = GetCurEffect()->mCurrentTechnique.get();
      const unsigned int passCount = static_cast<unsigned int>(technique->BeginTechnique());
      for (unsigned int passIndex = 0; passIndex < passCount; ++passIndex) {
        technique->BeginPass(static_cast<int>(passIndex));

        try {
          // The five-argument constructor, so the sheet's vertex count is the
          // vertex count and the index sheet's size the index count.
          scfa::gal::DrawIndexedContext drawContext(
            static_cast<scfa::gal::DrawContext::TOPOLOGY>(*primitiveType),
            static_cast<std::uint32_t>(vertexSheet->Func5()),
            indexSheet->GetSize(),
            0U,
            0U
          );
          (void)device->DrawIndexedPrimitive(&drawContext);
        } catch (const scfa::gal::Error& error) {
          scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
        }

        technique->EndPass();
      }
      technique->EndTechnique();
    } catch (const scfa::gal::Error& error) {
      scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
    }
    return true;
  }

  /**
   * Binds one vertex-sheet view, iterates active effect passes, and submits one non-indexed primitive draw per pass.
   * Two nested `catch (const scfa::gal::Error&)` blocks.
   */
  bool CD3DDevice::DrawPrimitiveList(
    const SD3DVertexRange* const vertexSheetView,
    std::int32_t* const primitiveType
  )
  {
    MSDF_FlushPendingText();
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    try {
      vertexSheetView->sheet->Func9();

      scfa::gal::EffectTechnique* const technique = GetCurEffect()->mCurrentTechnique.get();
      const unsigned int passCount = static_cast<unsigned int>(technique->BeginTechnique());
      for (unsigned int passIndex = 0; passIndex < passCount; ++passIndex) {
        technique->BeginPass(static_cast<int>(passIndex));

        try {
          // The first vertex is the view's base vertex, not its start.
          scfa::gal::DrawContext drawContext(
            static_cast<scfa::gal::DrawContext::TOPOLOGY>(*primitiveType),
            static_cast<std::uint32_t>((vertexSheetView->endVertex - vertexSheetView->startVertex) + 1),
            static_cast<std::uint32_t>(vertexSheetView->baseVertex)
          );
          (void)device->DrawPrimitive(&drawContext);
        } catch (const scfa::gal::Error& error) {
          scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
        }

        technique->EndPass();
      }
      technique->EndTechnique();
    } catch (const scfa::gal::Error& error) {
      scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
    }
    return true;
  }

  /**
   * Binds vertex/index views, iterates active effect passes, and submits one indexed primitive draw per pass. Two
   * nested `catch (const scfa::gal::Error&)` blocks.
   */
  bool CD3DDevice::DrawTriangleList(
    const SD3DVertexRange* const vertexSheetView,
    const SD3DIndexRange* const indexSheetView,
    std::int32_t* const primitiveType
  )
  {
    MSDF_FlushPendingText();
    const int vertexCount = (vertexSheetView->endVertex - vertexSheetView->startVertex) + 1;
    if (vertexCount == 0) {
      return true;
    }

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    try {
      vertexSheetView->sheet->Func9();
      indexSheetView->sheet->SetBufferIndices();

      scfa::gal::EffectTechnique* const technique = GetCurEffect()->mCurrentTechnique.get();
      const unsigned int passCount = static_cast<unsigned int>(technique->BeginTechnique());
      for (unsigned int passIndex = 0; passIndex < passCount; ++passIndex) {
        technique->BeginPass(static_cast<int>(passIndex));

        try {
          scfa::gal::DrawIndexedContext drawContext(
            static_cast<scfa::gal::DrawContext::TOPOLOGY>(*primitiveType),
            static_cast<std::uint32_t>(vertexSheetView->startVertex),
            static_cast<std::uint32_t>(vertexCount),
            static_cast<std::uint32_t>(indexSheetView->indexCount),
            static_cast<std::uint32_t>(indexSheetView->startIndex),
            vertexSheetView->baseVertex
          );
          (void)device->DrawIndexedPrimitive(&drawContext);
        } catch (const scfa::gal::Error& error) {
          scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
        }

        technique->EndPass();
      }
      technique->EndTechnique();
    } catch (const scfa::gal::Error& error) {
      scfa::Die("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
    }
    return true;
  }

  /**
   * bool,bool
   *
   * Forwards color-write toggles to the active GAL backend when ready.
   */
  void CD3DDevice::SetColorWriteState(
    const bool colorWrite0,
    const bool colorWrite1
  )
  {
    if (!scfa::gal::Device::IsReady()) {
      return;
    }

    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    (void)device->SetColorWriteState(colorWrite0, colorWrite1);
  }

  /**
   * Stores one active effect pointer for subsequent technique selection/draw.
   */
  bool CD3DDevice::SetCurEffect(
    CD3DEffect* const effect
  )
  {
    MSDF_FlushPendingText();
    mCurEffect = effect;
    return effect != nullptr;
  }

  /**
   * Resolves one effect by name from device resources and sets it as current.
   */
  bool CD3DDevice::SelectFxFile(
    const char* const fxFileName
  )
  {
    ID3DDeviceResources* const resources = GetResources();
    CD3DEffect* const effect = resources != nullptr ? resources->FindEffect(fxFileName) : nullptr;
    return SetCurEffect(effect);
  }

  /**
   * Selects one technique on the currently active effect.
   */
  bool CD3DDevice::SelectTechnique(
    const char* const techniqueName
  )
  {
    MSDF_FlushPendingText();
    CD3DEffect* const effect = GetCurEffect();
    if (effect == nullptr) {
      return false;
    }

    effect->SetTechnique(techniqueName);
    return true;
  }

  /**
   * Returns the currently selected effect pointer from runtime state.
   */
  CD3DEffect* CD3DDevice::GetCurEffect()
  {
    return mCurEffect;
  }

  /**
   * Returns the active backend render-thread identifier.
   */
  int CD3DDevice::GetCurThreadId()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    return device->GetCurThreadId();
  }

  /**
   * Copies one source texture sheet surface region into destination texture sheet.
   */
  void CD3DDevice::UpdateSurface(
    ID3DTextureSheet* const sourceSheet,
    ID3DTextureSheet* const destinationSheet,
    const RECT* const sourceRect,
    const RECT* const destinationRect
  )
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    ID3DTextureSheet::TextureHandle destinationTexture{};
    destinationSheet->GetTexture(destinationTexture);
    ID3DTextureSheet::TextureHandle sourceTexture{};
    sourceSheet->GetTexture(sourceTexture);

    device->UpdateSurface(sourceTexture, destinationTexture, sourceRect, destinationRect);
  }

  /**
   * Forwards sheet handles to `UpdateSurface` with default whole-surface rectangles.
   */
  void CD3DDevice::UpdateSurface2(
    CD3DDynamicTextureSheet** const sourceSheet,
    CD3DDynamicTextureSheet** const destinationSheet
  )
  {
    UpdateSurface(*sourceSheet, *destinationSheet, nullptr, nullptr);
  }

  /**
   * Resolves source/destination render-target surfaces and forwards one
   * rectangle blit to backend `StretchRect`.
   */
  void CD3DDevice::SetViewRect(
    ID3DRenderTarget* const sourceRenderTarget,
    ID3DRenderTarget* const destinationRenderTarget,
    const RECT* const sourceRect,
    const RECT* const destinationRect
  )
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    ID3DRenderTarget::SurfaceHandle destinationSurface{};
    destinationRenderTarget->GetSurface(destinationSurface);
    ID3DRenderTarget::SurfaceHandle sourceSurface{};
    sourceRenderTarget->GetSurface(sourceSurface);

    // Slot 18 on the base device, with the two surface handles passed by
    // reference.
    device->StretchRect(sourceSurface, destinationSurface, sourceRect, destinationRect);
  }

  /**
   * Dereferences render-target lanes and forwards to `SetViewRect`.
   */
  void CD3DDevice::SetViewRect2(
    ID3DRenderTarget** const sourceRenderTarget,
    ID3DRenderTarget** const destinationRenderTarget
  )
  {
    SetViewRect(*sourceRenderTarget, *destinationRenderTarget, nullptr, nullptr);
  }

  /**
   * Resolves source render-target and destination texture lanes, then forwards
   * one backend `CreateRenderTarget` copy.
   */
  void CD3DDevice::SetViewRenderTarget(
    ID3DRenderTarget* const sourceRenderTarget,
    ID3DTextureSheet* const destinationTextureSheet
  )
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();

    ID3DTextureSheet::TextureHandle destinationTexture{};
    destinationTextureSheet->GetTexture(destinationTexture);
    ID3DRenderTarget::SurfaceHandle sourceSurface{};
    sourceRenderTarget->GetSurface(sourceSurface);

    device->GetRenderTargetData(sourceSurface, destinationTexture);
  }

  /**
   * Dereferences source/destination lanes and forwards to
   * `SetViewRenderTarget`.
   */
  void CD3DDevice::SetViewRenderTarget2(
    ID3DRenderTarget** const sourceRenderTarget,
    ID3DTextureSheet** const destinationTextureSheet
  )
  {
    SetViewRenderTarget(*sourceRenderTarget, *destinationTextureSheet);
  }

  /**
   * Clears active render targets/depth/stencil with opaque black, and swallows a gal::Error if the device refuses. The
   * catch is not defensive padding.
   */
  void CD3DDevice::Clear()
  {
    if (!scfa::gal::Device::IsReady()) {
      return;
    }

    try {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      (void)device->BeginScene();
      device->Clear(true, true, true, 0xFF000000u, 1.0f, 0);
      device->EndScene();
    } catch (const scfa::gal::Error&) {}
  }

  /**
   * bool
   *
   * Stores one clear-enable state byte on the device object.
   */
  bool CD3DDevice::Clear2(
    const bool clear
  )
  {
    mClearEnabled = clear ? 1u : 0u;
    return clear;
  }

  namespace
  {
    enum class Picture : std::uint8_t
    {
      Waits,      // the next frame shows it at its start
      ShownAhead, // shown and counted by EndFrame; the next Present takes the outcome
      Shown,
    };
    Picture sPicture = Picture::Shown; // the last one drawn

    /**
     * Added in our engine implementation: the interface's streamed rings count frames by presents.
     */
    void CountPresent()
    {
      MSDF_FramePresented();
      (void)AddToStatCounter(EnsureEngineIntStat(sEngineStatRenderPresentCount, "Render_PresentCount"), 1);
    }

    void PresentPicture(
      scfa::gal::Device& device
    )
    {
      SCFA_PROFILE_ZONE_NAMED("Present");
      const auto start = std::chrono::steady_clock::now();
      device.Present();
      sPresentSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    /**
     * Added in our engine implementation: an error drops its frame and the next one draws again. The same error in
     * frame after frame is logged once and then every 1000 frames; one that comes back after drawn frames is logged for
     * its first five runs and then for every 1000th.
     */
    class FrameErrors
    {
    public:
      void Dropped(
        const scfa::gal::Error& error
      )
      {
        const bool same = mError == error.what();
        const bool repeated = mFramesDropped != 0U && same;
        mFramesDropped = repeated ? mFramesDropped + 1U : 1U;
        if (!repeated) {
          mRuns = same ? mRuns + 1U : 1U;
          mError = error.what();
          mDrawingAgain = false;
          if (mRuns <= 5U) {
            scfa::Warnf("%s(%d) %s", error.GetFile(), error.GetLine(), error.what());
          } else if (mRuns % 1000U == 0U) {
            scfa::Warnf("%s(%d) %s (%u times)", error.GetFile(), error.GetLine(), error.what(), mRuns);
          }
        } else if (mFramesDropped % 1000U == 0U) {
          scfa::Warnf("%s(%d) %s (%u frames)", error.GetFile(), error.GetLine(), error.what(), mFramesDropped);
        }
      }

      void Drawn()
      {
        if (mDrawingAgain) {
          return;
        }
        mDrawingAgain = true;
        if (mRuns <= 5U || mRuns % 1000U == 0U) {
          scfa::Logf("Render: %u frames dropped by that error, the picture is drawn again", mFramesDropped);
        }
        mFramesDropped = 0U;
      }

    private:
      std::string mError{};
      unsigned int mFramesDropped = 0U; // in a row, by mError
      unsigned int mRuns = 0U;          // runs of dropped frames mError has caused
      bool mDrawingAgain = true;        // the line about it is written
    };
    FrameErrors sFrameErrors;
  } // namespace

  void CD3DDevice::LosePicture()
  {
    // One that was shown ahead is not lost: its outcome is still to be taken.
    if (sPicture == Picture::Waits) {
      sPicture = Picture::Shown;
      MSDF_FramePresented(); // what it streamed is not written over by the next one
    }
  }

  void CD3DDevice::BeginFrame(
    const bool draws
  )
  {
    if (!scfa::gal::FollowsDisplay(scfa::gal::gFramesAhead)) {
      return; // Paint shows the last picture, behind the messages
    }
    // A device whose rebind failed is left to Paint, for one try a frame.
    const bool shows = draws && !RebindFailed();
    mFrameFailed = !BeginPicture(shows) && shows;
  }

  bool CD3DDevice::BeginPicture(
    const bool showKept
  )
  {
    if (mReadiness == Readiness::None || !scfa::gal::Device::IsReady() || mViewport == nullptr) {
      return false;
    }
    if (!showKept && mReadiness != Readiness::Ready) {
      return false; // no picture to wait for: the frame that draws makes the device good first
    }
    scfa::gal::Device& device = *scfa::gal::Device::GetInstance();
    try {
      if (showKept) {
        const int coop = device.TestCooperativeLevel();
        mLost = coop == 2;
        if (mLost) {
          return false;
        }
        // Changed in our engine implementation: a rebind that fails ends the frame here, as any other error of a frame
        // does. It let go of what the frame would be shown and drawn with; the next frame tries again.
        if (coop == 1 || mReadiness != Readiness::Ready) {
          RebindContext(*device.GetDeviceContext());
        }
        if (sPicture != Picture::Shown) {
          PresentPicture(device);
          if (std::exchange(sPicture, Picture::Shown) == Picture::Waits) {
            CountPresent();
          }
        }
      }
      const auto start = std::chrono::steady_clock::now();
      device.WaitForDisplay();
      sPresentSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    } catch (const scfa::gal::Error& error) {
      sFrameErrors.Dropped(error);
      mSceneStarted = 0;
      return false;
    }
    return true;
  }

  /**
   * Draws a picture. Changed in our engine implementation (issue #1413): a menu's is shown at once, a match's when the
   * next frame starts (ShowsWhenDrawn).
   */
  void CD3DDevice::Paint()
  {
    if (std::exchange(mFrameFailed, false)) {
      return; // this frame has had its try
    }
    if (!BeginPicture(true)) { // shows nothing twice, and waits only for a picture shown since the last wait
      return;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    try {
      sPicture = Picture::Waits;

      if (mClearEnabled != 0) {
        Clear();
      } else {
        mViewport->D3DWindowOnDeviceRender();
      }
      sFrameErrors.Drawn();

      // Added in our engine implementation (`d3d_ShowAhead`): the device may show the frame now, beside the rest of
      // the loop, instead of at the next one's start.
      const auto endStart = std::chrono::steady_clock::now();
      if (device->EndFrame(FrameLimitFps() > 0.0F)) {
        sPicture = Picture::ShownAhead;
        sPresentSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - endStart).count();
        CountPresent();
      } else if (
        scfa::gal::ShowsWhenDrawn(scfa::gal::gShownScene, device->GetDeviceContext()->mVSync, scfa::gal::gFramesAhead)
      ) {
        PresentPicture(*device);
        sPicture = Picture::Shown;
        CountPresent();
      }
      sPainted = true;
    } catch (const scfa::gal::Error& error) {
      sFrameErrors.Dropped(error);
      mSceneStarted = 0;
    }
  }

  /**
   * Returns the global D3D-device singleton used by render/bootstrap paths.
   */
  CD3DDevice* D3D_GetDevice()
  {
    static CD3DDevice sDevice;
    return &sDevice;
  }

  namespace
  {
    /**
     * Added in our engine implementation (dedicated-server plan WPL.4): sDeviceTextureLookup (ID3DDeviceResources.h),
     * the call cfunc_UnitWeaponDoInstaHitL made before the move.
     */
    void LookupDeviceTexture(
      ID3DDeviceResources::TextureResourceHandle& outTexture,
      const char* const name
    )
    {
      D3D_GetDevice()->GetResources()->GetTexture(outTexture, name, 0, true);
    }

    [[maybe_unused]] const bool gDeviceTextureLookupSet = (sDeviceTextureLookup = &LookupDeviceTexture, true);
  } // namespace

  /**
   * Enumerates `/fonts/ *.ttf`, loads each font file into memory, and registers
   * successful payloads with `AddFontMemResourceEx`. Added in our engine implementation: also
   * `/scfa/fonts`, the interface's own faces from scfa-ui.nx2.
   */
  void REN_Init()
  {
    FILE_EnsureWaitHandleSet();
    FWaitHandleSet* waitHandleSet = FILE_GetWaitHandleSet();
    if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr) {
      return;
    }

    fa::vector<fa::string> fontFiles{};
    waitHandleSet->mHandle->EnumerateFiles("/fonts", "*.ttf", true, &fontFiles);
    waitHandleSet->mHandle->EnumerateFiles("/scfa/fonts", "*.ttf", true, &fontFiles);

    for (const fa::string& fontFile : fontFiles) {
      scfa::Logf("loading font file %s", fontFile.c_str());

      FILE_EnsureWaitHandleSet();
      waitHandleSet = FILE_GetWaitHandleSet();
      if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr) {
        continue;
      }

      fa::string mountedPath{};
      (void)waitHandleSet->mHandle->FindFile(&mountedPath, fontFile.c_str(), nullptr);
      if (mountedPath.empty()) {
        continue;
      }

      scfa::MemBuffer<char> fontBytes = DISK_ReadFile(mountedPath.c_str());
      if (fontBytes.mBegin == nullptr) {
        const fa::string diskError = DISK_GetLastError();
        scfa::Warnf("D3D_InitFonts: %s", diskError.c_str());
        continue;
      }

      DWORD loadedFontCount = 0;
      const DWORD byteSize = static_cast<DWORD>(fontBytes.mEnd - fontBytes.mBegin);
      if (::AddFontMemResourceEx(fontBytes.mBegin, byteSize, nullptr, &loadedFontCount) == 0) {
        scfa::Warnf("D3D_InitFonts: Failed to load font %s", mountedPath.c_str());
      }
      // Added in our engine implementation: the same file can also draw through an
      // MSDF atlas (issue #306).
      MSDF_RegisterFontFile(fontFile.c_str(), fontBytes.mBegin, byteSize);
    }
  }

  /**
   * Tears down D3D singleton lanes (index sheets + world particles) and calls
   * device destroy on the global D3D device.
   */
  void D3D_Exit()
  {
    UI_ClearMapPreviewCache();
    RES_DropKept(); // Added in our engine implementation (res_KeepSeconds): kept textures go before the device
    sIndexSheet.reset();
    DestroyWorldParticlesSingleton();
    DestroySharedTrailQuadIndexSheet();

    if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
      device->Destroy();
    }
  }

  /**
   * int gameTick, float simDeltaSeconds, float frameSeconds Updates render timing globals and publishes `Frame_Time` /
   * `Frame_FPS` stat counters.
   */
  void REN_Frame(
    const int gameTick,
    const float simDeltaSeconds,
    const float frameSeconds
  )
  {
    sDeltaFrame = simDeltaSeconds;

    const float weightedFrameSeconds = (sWeightedFrameRate * 0.9f) + (frameSeconds * 0.1f);
    const float frameTimeMs = weightedFrameSeconds * 1000.0f;
    const float frameFps = 1.0f / weightedFrameSeconds;

    sCurGameTick = gameTick;
    sWeightedFrameRate = weightedFrameSeconds;

    if (sEngineStatFrameTime == nullptr) {
      if (EngineStats* const engineStats = GetEngineStats(); engineStats != nullptr) {
        sEngineStatFrameTime = engineStats->GetItem3("Frame_Time");
        if (sEngineStatFrameTime != nullptr) {
          (void)sEngineStatFrameTime->Release(0);
        }
      }
    }
    PublishFloatStat(sEngineStatFrameTime, frameTimeMs);

    if (sEngineStatFrameFps == nullptr) {
      if (EngineStats* const engineStats = GetEngineStats(); engineStats != nullptr) {
        sEngineStatFrameFps = engineStats->GetItem3("Frame_FPS");
        if (sEngineStatFrameFps != nullptr) {
          (void)sEngineStatFrameFps->Release(0);
        }
      }
    }
    PublishFloatStat(sEngineStatFrameFps, frameFps);
  }

  float REN_GetSimDeltaSeconds()
  {
    return sDeltaFrame;
  }

  float REN_GetWeightedFrameSeconds()
  {
    return sWeightedFrameRate;
  }

  int REN_GetGameTick()
  {
    return sCurGameTick;
  }
} // namespace moho
