// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Device.hpp"
#include "DeviceContext.hpp"
#include "Error.hpp"
// d3d11.h pulls in d3d10_1.h, which refuses to follow d3d10.h: D3D11 first.
// The Linux client renders with Vulkan only (issue #255).
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d11/DeviceD3D11.h"
#include "scfa/gal/backends/d3d12/DeviceD3D12.h"
#endif
#include "scfa/gal/backends/vulkan/DeviceVulkan.h"
#if SCFA_PLATFORM_WINDOWS
#include "scfa/gal/backends/d3d10/DeviceD3D10.hpp"
#include "scfa/gal/backends/d3d9/DeviceD3D9.hpp"
#endif
#include "scfa/gal/effects/EffectRuntime.h"
#include "legacy/containers/AutoPtr.h"

#include <Windows.h>
#include <condition_variable>
#include <mutex>
#include <new>
#include <utility>

namespace scfa::gal
{
  namespace
  {
    /**
     * The active device. An `auto_ptr`: `Create` and
     * `DestroyInstance` replace it with its delete-then-assign `reset`, and its
     * exit-time destructor deletes whatever device is still live.
     */
    fa::auto_ptr<Device> sDeviceD3D;

    [[noreturn]] void ThrowDeviceContextError(
      const int line,
      const char* const message
    )
    {
      throw Error(fa::string(__FILE__), line, fa::string(message));
    }

    /**
     * Returns the number of `Head` elements currently stored in one vector lane.
     */
    [[nodiscard]] int CountHeadVectorEntries(
      const fa::vector<Head>& heads
    ) noexcept
    {
      const Head* const start = heads.begin();
      if (start == nullptr) {
        return 0;
      }

      return static_cast<int>(heads.end() - start);
    }

  } // namespace

  /**
   * Copy-constructs one head-sample option lane including its owned label
   * string payload.
   */
  HeadSampleOption::HeadSampleOption(
    const HeadSampleOption& other
  )
    : sampleType(other.sampleType)
    , sampleQuality(other.sampleQuality)
    , label(other.label)
  {}

  /**
   * Initializes one device-context record and records requested backend type.
   */
  DeviceContext::DeviceContext(
    const DeviceApi deviceType
  )
    : mDeviceType(deviceType)
  {}

  /**
   * Copies one device-context payload, including all configured heads.
   */
  DeviceContext::DeviceContext(
    const DeviceContext& other
  )
    : mDeviceType(other.mDeviceType)
    , mValidate(other.mValidate)
    , mAdapter(other.mAdapter)
    , mVSync(other.mVSync)
    , mHWBasedInstancing(other.mHWBasedInstancing)
    , mSupportsFloat16(other.mSupportsFloat16)
    , mVertexShaderProfile(other.mVertexShaderProfile)
    , mPixelShaderProfile(other.mPixelShaderProfile)
    , mMaxPrimitiveCount(other.mMaxPrimitiveCount)
    , mMaxVertexCount(other.mMaxVertexCount)
    , mHeads(other.mHeads)
  {}

  /**
   * Copies one device-context payload and returns the destination context.
   */
  DeviceContext& DeviceContext::operator=(
    const DeviceContext& other
  )
  {
    mDeviceType = other.mDeviceType;
    mValidate = other.mValidate;
    mAdapter = other.mAdapter;
    mVSync = other.mVSync;
    mHWBasedInstancing = other.mHWBasedInstancing;
    mSupportsFloat16 = other.mSupportsFloat16;
    mVertexShaderProfile = other.mVertexShaderProfile;
    mPixelShaderProfile = other.mPixelShaderProfile;
    mMaxPrimitiveCount = other.mMaxPrimitiveCount;
    mMaxVertexCount = other.mMaxVertexCount;
    mHeads = other.mHeads;
    return *this;
  }

  /**
   * Returns the active device singleton pointer.
   */
  Device* Device::GetInstance()
  {
    return sDeviceD3D.get();
  }

  /**
   * Returns true when the global active device singleton is available.
   */
  bool Device::IsReady()
  {
    return sDeviceD3D.get() != nullptr;
  }

  /**
   * Deletes the active device (through its virtual destructor, slot 0) and
   * clears the singleton.
   */
  void Device::DestroyInstance()
  {
    sDeviceD3D.reset();
  }

  /**
   * Deletes the active device, then builds the backend `context` asks for (`new DeviceD3D9`, or
   * `new DeviceD3D10`, 0x128), installs it as the active device before bringing it up, and returns it.
   */
  Device* Device::Create(
    DeviceContext* const context
  )
  {
    DestroyInstance();

    switch (context->mDeviceType) {
#if SCFA_PLATFORM_WINDOWS
    case DeviceApi::Direct3D9: {
      DeviceD3D9* const device = new DeviceD3D9();
      sDeviceD3D.reset(device);
      device->Setup(context);
      break;
    }
    case DeviceApi::Direct3D10: {
      DeviceD3D10* const device = new DeviceD3D10();
      sDeviceD3D.reset(device);
      device->Setup(context);
      break;
    }
    case DeviceApi::Direct3D11: {
      // Added in our engine implementation. A Setup that throws leaves no
      // half-built device installed: the caller falls back to Direct3D 9
      // (CScApp::CreateDevice), and nothing may reach this one through
      // GetInstance in between.
      DeviceD3D11* const device = new DeviceD3D11();
      sDeviceD3D.reset(device);
      try {
        device->Setup(context);
      } catch (...) {
        DestroyInstance();
        throw;
      }
      break;
    }
#endif
    case DeviceApi::Vulkan: {
      // Added in our engine implementation: as Direct3D 11 above.
      DeviceVulkan* const device = new DeviceVulkan();
      sDeviceD3D.reset(device);
      try {
        device->Setup(context);
      } catch (...) {
        DestroyInstance();
        throw;
      }
      break;
    }
#if SCFA_PLATFORM_WINDOWS
    case DeviceApi::Direct3D12: {
      // Added in our engine implementation: as Direct3D 11 above.
      DeviceD3D12* const device = new DeviceD3D12();
      sDeviceD3D.reset(device);
      try {
        device->Setup(context);
      } catch (...) {
        DestroyInstance();
        throw;
      }
      break;
    }
#endif
    default:
      ThrowDeviceContextError(135, "graphics API requested is not known");
    }

    return sDeviceD3D.get();
  }

  void Device::Install(
    Device* const device
  )
  {
    sDeviceD3D.reset(device);
  }

  /**
   * Added in our engine implementation.
   *
   * Dispatches on the active device's API to its backend's own query.
   */
  bool SupportsVertexTextureFormat(
    const std::uint32_t textureFormat
  )
  {
    Device* const device = Device::GetInstance();
    if (device == nullptr) {
      return false;
    }

    switch (device->GetDeviceContext()->mDeviceType) {
#if SCFA_PLATFORM_WINDOWS
    case DeviceApi::Direct3D9:
      return static_cast<DeviceD3D9*>(device)->SupportsVertexTextureFormat(textureFormat);
    case DeviceApi::Direct3D10:
      return static_cast<DeviceD3D10*>(device)->SupportsVertexTextureFormat(textureFormat);
    case DeviceApi::Direct3D11:
      return static_cast<DeviceD3D11*>(device)->SupportsVertexTextureFormat(textureFormat);
    case DeviceApi::Direct3D12:
      return static_cast<DeviceD3D12*>(device)->SupportsVertexTextureFormat(textureFormat);
#endif
    case DeviceApi::Vulkan:
      return static_cast<DeviceVulkan*>(device)->SupportsVertexTextureFormat(textureFormat);
    default:
      return false;
    }
  }

  /**
   * Installs the base vtable and builds the empty output context.
   */
  Device::Device() = default;

  /**
   * Reinstalls the base vtable and destroys the output context (a tail jump to
   * `~OutputContext`).
   */
  Device::~Device() = default;

  /**
   * Returns true when the foreground HWND matches any configured head window
   * handle in the active device context.
   */
  bool WindowIsForeground()
  {
    const HWND foregroundWindow = ::GetForegroundWindow();
    Device* const instance = Device::GetInstance();
    if (instance == nullptr) {
      return false;
    }

    DeviceContext* const context = instance->GetDeviceContext();
    const int headCount = context->GetHeadCount();
    if (headCount <= 0) {
      return false;
    }

    for (int headIndex = 0; headIndex < headCount; ++headIndex) {
      const Head& head = context->GetHead(static_cast<std::uint32_t>(headIndex));
      if (foregroundWindow == head.mWindow || foregroundWindow == head.mHandle) {
        return true;
      }
    }

    return false;
  }

  /**
   * Returns the number of configured head descriptors in `mHeads`.
   */
  int DeviceContext::GetHeadCount() const
  {
    return CountHeadVectorEntries(mHeads);
  }

  /**
   * Validates one head index and returns the matching head descriptor.
   */
  const Head& DeviceContext::GetHead(
    const std::uint32_t index
  ) const
  {
    const Head* const start = mHeads.begin();
    const Head* const finish = mHeads.end();
    const std::uint32_t count = (start == nullptr) ? 0U : static_cast<std::uint32_t>(finish - start);
    if ((start == nullptr) || (index >= count)) {
      ThrowDeviceContextError(91, "head index out of range");
    }

    return start[index];
  }

  /**
   * Validates one mutable head index and returns the matching head descriptor.
   */
  Head& DeviceContext::GetHead(
    const std::uint32_t index
  )
  {
    Head* const start = mHeads.begin();
    const Head* const finish = mHeads.end();
    const std::uint32_t count = (start == nullptr) ? 0U : static_cast<std::uint32_t>(finish - start);
    if ((start == nullptr) || (index >= count)) {
      ThrowDeviceContextError(97, "head index out of range");
    }

    return start[index];
  }

  /**
   * Appends one head descriptor to the retained head vector — a single `mHeads.insert(end, 1, head)`.
   */
  void DeviceContext::AddHead(
    const Head& head
  )
  {
    mHeads.insert(mHeads.end(), 1U, head);
  }

  /**
   * Copies caller output-target context state into the device's active output context.
   */
  void Device::ClearTarget(
    const OutputContext* const context
  )
  {
    outputContext_ = *context;
  }

  /**
   * Copies the device's active output-target context into the caller-provided context object.
   */
  void Device::GetContext(
    OutputContext* const outContext
  )
  {
    *outContext = outputContext_;
  }

  // Additions made in our engine implementation: the "not supported" bodies of
  // the GPU-driven slots appended after slot 49 (Device.hpp, GpuDriven.h).

  std::uint32_t Device::GetGpuDrivenVerified() const
  {
    return 0U;
  }

  std::uint32_t Device::GetGpuDrivenFeatures() const
  {
    return 0U;
  }

  std::shared_ptr<GpuBuffer> Device::CreateGpuBuffer(
    const GpuBufferDesc&
  )
  {
    return {};
  }

  void Device::UpdateGpuBuffer(
    GpuBuffer&,
    std::uint32_t,
    std::uint32_t,
    const void*
  )
  {}

  std::shared_ptr<GpuProgram> Device::CreateGpuProgram(
    const GpuProgramDesc&
  )
  {
    return {};
  }

  std::shared_ptr<RenderTarget> Device::CreateWritableTarget(
    std::uint32_t,
    std::uint32_t,
    GpuTargetFormat,
    std::uint32_t
  )
  {
    return {};
  }

  void Device::DrawGpuProgram(
    const GpuDrawCall&
  )
  {}

  void Device::DispatchGpuProgram(
    const GpuDispatch&
  )
  {}

  void Device::DispatchManyTextures(
    const GpuTextureDispatch&
  )
  {}

  struct Device::BackgroundWork
  {
    std::mutex mutex; // not held while a job runs
    std::condition_variable ended;
    Device* device = nullptr; // none once it ends
    int running = 0;
  };

  void Device::RunInBackground(
    std::function<void(Device&)> job
  )
  {
    if (mBackgroundWork == nullptr) {
      mBackgroundWork = std::make_shared<BackgroundWork>();
      mBackgroundWork->device = this;
    }
    effects::RunOnShaderWorker([work = mBackgroundWork, job = std::move(job)] {
      Device* device = nullptr;
      {
        const std::lock_guard<std::mutex> lock(work->mutex);
        device = work->device;
        if (device == nullptr) {
          return;
        }
        ++work->running;
      }
      const auto end = [&work] {
        {
          const std::lock_guard<std::mutex> lock(work->mutex);
          --work->running;
        }
        work->ended.notify_all();
      };
      try {
        job(*device);
      } catch (...) {
        end();
        throw;
      }
      end();
    });
  }

  void Device::EndBackgroundWork() noexcept
  {
    if (mBackgroundWork == nullptr) {
      return;
    }
    std::unique_lock<std::mutex> lock(mBackgroundWork->mutex);
    mBackgroundWork->device = nullptr;
    mBackgroundWork->ended.wait(lock, [this] {
      return mBackgroundWork->running == 0;
    });
  }

  std::uint32_t Device::GetShadingRateTile() const
  {
    return 0U;
  }

  void Device::SetShadingRates(
    GpuBuffer*,
    std::uint32_t,
    std::uint32_t,
    std::uint32_t
  )
  {}

  void Device::SetCoarseShading(
    CoarseShading
  )
  {}

  void Device::BeginProfileRegion(
    std::uint32_t
  )
  {}

  void Device::EndProfileRegion(
    std::uint32_t
  )
  {}
  bool Device::GetRuntimeInfo(
    DeviceRuntimeInfo&
  )
  {
    return false;
  }
  bool Device::ReadGpuBuffer(
    GpuBuffer&,
    std::uint32_t,
    std::uint32_t,
    void*
  )
  {
    return false;
  }
  void Device::ReleaseBufferCopy(
    VertexBuffer&
  )
  {}
  void Device::ReleaseBufferCopy(
    IndexBuffer&
  )
  {}
  void Device::CopyLockedRangeOnly(
    VertexBuffer&
  )
  {}
  void Device::CopyLockedRangeOnly(
    IndexBuffer&
  )
  {}
  void Device::CopyWrittenOnly(
    VertexBuffer&,
    bool
  )
  {}
  void Device::SetEffectTextureList(
    const std::shared_ptr<Texture>*,
    std::uint32_t
  )
  {}
  void Device::PrepareToRead(
    RenderTarget&
  )
  {}
  bool Device::CopyVertexBufferRegion(
    VertexBuffer&,
    std::uint32_t,
    VertexBuffer&,
    std::uint32_t,
    std::uint32_t
  )
  {
    return false;
  }
  bool Device::SamplesDepth(
    const std::shared_ptr<DepthStencilTarget>& depth
  ) const
  {
    return SamplesBoundDepth() && depth != nullptr && depth->GetContext()->field0x10_;
  }
  bool Device::CopyDepthStencil(
    DepthStencilTarget&,
    DepthStencilTarget&
  )
  {
    return false;
  }
  RayGeometryId Device::CreateRayGeometry(
    const RayGeometryDesc&
  )
  {
    return 0U;
  }
  void Device::DestroyRayGeometry(
    RayGeometryId
  )
  {}
  bool Device::SetRayInstances(
    const RayInstance*,
    std::uint32_t,
    const std::shared_ptr<Texture>*,
    std::uint32_t
  )
  {
    return false;
  }
  void Device::GetAdapterNames(
    std::vector<std::string>& outNames
  ) const
  {
    outNames.clear();
  }

  namespace
  {
    AdapterChoice sAdapterChoice;
  } // namespace

  void SetAdapterChoice(
    const AdapterChoice& choice
  )
  {
    sAdapterChoice = choice;
  }

  const AdapterChoice& GetAdapterChoice()
  {
    return sAdapterChoice;
  }
} // namespace scfa::gal
