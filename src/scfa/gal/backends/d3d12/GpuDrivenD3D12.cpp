// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see GpuDrivenD3D12.h): DeviceD3D12's
// GPU-driven members - buffers shaders read and compute shaders write,
// engine-owned programs that pull their vertices from them, compute dispatches,
// indirect draws, and the render profiler's GPU timestamps.

#include "GpuDrivenD3D12.h"

#include "scfa/core/utils/Unreachable.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "DeviceD3D12.h"
#include "platform/EnvNames.h"
#include "ResourcesD3D12.h"

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/backends/common/BackendErrors.h"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/DrawStatistics.h"
#include "scfa/gal/effects/EffectRuntime.h"
#include "scfa/gal/effects/ShaderCompiler.h"
#include "scfa/gal/RenderProfiler.h"

namespace scfa::gal
{
  using Microsoft::WRL::ComPtr;
  using backend::CheckHresult;
  using backend::ThrowError;

  namespace
  {
    constexpr D3D12_RESOURCE_STATES kBufferRead =
      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    constexpr D3D12_RESOURCE_STATES kTextureRead =
      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    constexpr std::uint32_t kDepthSlot = kGpuMaxReadBuffers + kGpuMaxTextures; // t6, the bound depth
    constexpr std::uint32_t kExtraSlot = kDepthSlot + 1U;                      // t7, GpuBindings::extraTarget
    constexpr std::uint32_t kExtraTextureSlot = kExtraSlot + 1U;               // t8, GpuBindings::extraTexture
    constexpr std::uint32_t kReadSlots = kExtraTextureSlot + 1U;               // t0..t8
    constexpr DXGI_FORMAT kWritableFormats[] = {
      DXGI_FORMAT_R8G8B8A8_UNORM,
      DXGI_FORMAT_R8_UNORM,
      DXGI_FORMAT_R16_FLOAT,
      DXGI_FORMAT_R16G16_FLOAT,
      DXGI_FORMAT_R16G16B16A16_FLOAT,
      DXGI_FORMAT_R32_FLOAT,
      DXGI_FORMAT_R32_UINT,
      DXGI_FORMAT_R32G32B32A32_FLOAT,
    }; // by GpuTargetFormat
    static_assert(std::size(kWritableFormats) == kGpuTargetFormats);

    /**
     * Whether compute programs can write textures of `format`, and read them there with `loads`, and shaders read them.
     */
    [[nodiscard]] bool TakesTextureWrites(
      ID3D12Device& device,
      const DXGI_FORMAT format,
      const bool loads = false
    ) noexcept
    {
      D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format, D3D12_FORMAT_SUPPORT1_NONE, D3D12_FORMAT_SUPPORT2_NONE};
      const UINT first = D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW |
        (format == DXGI_FORMAT_R32_UINT ? D3D12_FORMAT_SUPPORT1_SHADER_LOAD : D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE);
      const UINT second =
        D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE | (loads ? D3D12_FORMAT_SUPPORT2_UAV_TYPED_LOAD : UINT{0U});
      return SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
        (support.Support1 & first) == first && (support.Support2 & second) == second;
    }

    [[nodiscard]] D3D12_STATIC_SAMPLER_DESC ClampedSampler(
      const D3D12_FILTER filter,
      const UINT slot
    ) noexcept
    {
      D3D12_STATIC_SAMPLER_DESC sampler{};
      sampler.Filter = filter;
      sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      sampler.MaxAnisotropy = 1U;
      sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
      sampler.MaxLOD = D3D12_FLOAT32_MAX;
      sampler.ShaderRegister = slot;
      sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
      return sampler;
    }

    /**
     * The Direct3D 12 device, while it exists (buffers can outlive it at exit).
     */
    [[nodiscard]] DeviceD3D12* ActiveDevice() noexcept
    {
      Device* const device = Device::GetInstance();
      if (device == nullptr) {
        return nullptr;
      }
      const DeviceContext* const context = device->GetDeviceContext();
      return (context != nullptr && context->mDeviceType == DeviceApi::Direct3D12) ? static_cast<DeviceD3D12*>(device)
                                                                                   : nullptr;
    }

    [[nodiscard]] D3D12_COMPARISON_FUNC ToD3D12(
      const GpuCompare compare
    ) noexcept
    {
      // GpuCompare follows D3D12_COMPARISON_FUNC's order, one below it.
      return static_cast<D3D12_COMPARISON_FUNC>(static_cast<int>(compare) + 1);
    }

    [[nodiscard]] D3D12_STENCIL_OP ToD3D12(
      const GpuStencilOp op
    ) noexcept
    {
      switch (op) {
      case GpuStencilOp::Zero:
        return D3D12_STENCIL_OP_ZERO;
      case GpuStencilOp::Replace:
        return D3D12_STENCIL_OP_REPLACE;
      case GpuStencilOp::IncrementSaturate:
        return D3D12_STENCIL_OP_INCR_SAT;
      case GpuStencilOp::DecrementSaturate:
        return D3D12_STENCIL_OP_DECR_SAT;
      case GpuStencilOp::Invert:
        return D3D12_STENCIL_OP_INVERT;
      case GpuStencilOp::Increment:
        return D3D12_STENCIL_OP_INCR;
      case GpuStencilOp::Decrement:
        return D3D12_STENCIL_OP_DECR;
      case GpuStencilOp::Keep:
        return D3D12_STENCIL_OP_KEEP;
      }
      SCFA_UNREACHABLE();
    }

    [[nodiscard]] D3D12_DEPTH_STENCILOP_DESC ToD3D12(
      const GpuStencilFace& face
    ) noexcept
    {
      return D3D12_DEPTH_STENCILOP_DESC{
        ToD3D12(face.fail), ToD3D12(face.depthFail), ToD3D12(face.pass), ToD3D12(face.func)
      };
    }

    /**
     * Added in our engine implementation. Diagnostics: with SCFA_GAL_SHADER_DIR set, `<program name>.hlsl` in that
     * folder replaces the program's built-in source, so a shader is tuned without a rebuild.
     */
    [[nodiscard]] std::string ReplacementSource(
      const GpuProgramDesc& desc
    )
    {
      static const char* const directory = std::getenv(SCFA_ENV("GAL_SHADER_DIR"));
      if (directory == nullptr || directory[0] == 0 || desc.name == nullptr) {
        return {};
      }
      std::ifstream file(std::filesystem::path(directory) / (std::string(desc.name) + ".hlsl"), std::ios::binary);
      if (!file) {
        return {};
      }
      scfa::Logf("D3D12: GPU program %s takes its source from %s", desc.name, directory);
      return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    [[nodiscard]] std::vector<std::uint8_t> CompileSource(
      const std::string_view source,
      const char* const name,
      const char* const entry,
      const wchar_t* const profile
    )
    {
      // HLSL 2018 and no row-major default: the sources are written for FXC (the D3D11 backend compiles them with
      // d3dcompiler).
      std::wstring rayProfile = profile;
      if (source.contains("RayQuery<")) {
        rayProfile.back() = L'5';
      }
      const effects::CompiledShader compiled =
        effects::CompileRawCached(source, entry, rayProfile.c_str(), {L"-HV", L"2018"}, effects::ShaderTarget::Dxil);
      if (!compiled.succeeded) {
        scfa::Warnf(
          "D3D12: GPU program %s, %ls %s does not compile: %s", name, profile, entry, compiled.messages.c_str()
        );
        return {};
      }
      return compiled.code;
    }

    [[nodiscard]] std::vector<std::uint8_t> CompileStage(
      const GpuProgramDesc& desc,
      const char* const entry,
      const wchar_t* const profile
    )
    {
      const std::string replaced = ReplacementSource(desc);
      return CompileSource(
        replaced.empty() ? std::string_view(desc.source, desc.sourceBytes) : std::string_view(replaced),
        desc.name,
        entry,
        profile
      );
    }
  } // namespace

  // ---------------------------------------------------------------------------
  // GpuBufferD3D12

  GpuBufferD3D12::GpuBufferD3D12(
    DeviceD3D12& device,
    const GpuBufferDesc& desc
  )
    : GpuBuffer(desc)
  {
    const bool indirect = desc.kind == GpuBufferKind::IndirectArgs;
    const std::uint32_t stride = indirect ? 16U : std::max(desc.stride, 4U);
    const std::uint32_t capacity = std::max(desc.capacity, 1U);
    mDesc.stride = stride;
    mDesc.capacity = capacity;
    mByteWidth = static_cast<std::uint64_t>(stride) * capacity;

    // a streamed buffer lives in the upload heap, always readable, written through its mapping
    const bool streamed = desc.cpuStreamed && !desc.shaderWrite && !indirect;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = streamed ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC resourceDesc{};
    resourceDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    resourceDesc.Width = mByteWidth;
    resourceDesc.Height = 1U;
    resourceDesc.DepthOrArraySize = 1U;
    resourceDesc.MipLevels = 1U;
    resourceDesc.SampleDesc.Count = 1U;
    resourceDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    resourceDesc.Flags = desc.shaderWrite ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
    CheckHresult(
      "GpuDrivenD3D12.cpp",
      __LINE__,
      device.Native()->CreateCommittedResource(
        &heap,
        D3D12_HEAP_FLAG_NONE,
        &resourceDesc,
        streamed ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON,
        nullptr,
        IID_PPV_ARGS(&mResource.resource)
      )
    );
    mResource.state = streamed ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON;
    if (streamed) {
      const D3D12_RANGE noRead{0U, 0U};
      void* mapped = nullptr;
      CheckHresult("GpuDrivenD3D12.cpp", __LINE__, mResource.resource->Map(0U, &noRead, &mapped));
      mMapped = static_cast<std::uint8_t*>(mapped);
    }

    // Indirect arguments are a ByteAddressBuffer to the shaders, the rest structured.
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (indirect) {
      view.Format = DXGI_FORMAT_R32_TYPELESS;
      view.Buffer.NumElements = static_cast<UINT>(mByteWidth / 4U);
      view.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
    } else {
      view.Format = DXGI_FORMAT_UNKNOWN;
      view.Buffer.NumElements = capacity;
      view.Buffer.StructureByteStride = stride;
    }
    mShaderView = device.AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    device.Native()->CreateShaderResourceView(mResource.resource.Get(), &view, mShaderView);

    if (desc.shaderWrite) {
      D3D12_UNORDERED_ACCESS_VIEW_DESC write{};
      write.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
      if (indirect) {
        write.Format = DXGI_FORMAT_R32_TYPELESS;
        write.Buffer.NumElements = static_cast<UINT>(mByteWidth / 4U);
        write.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
      } else {
        write.Format = DXGI_FORMAT_UNKNOWN;
        write.Buffer.NumElements = capacity;
        write.Buffer.StructureByteStride = stride;
      }
      mWriteView = device.AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
      device.Native()->CreateUnorderedAccessView(mResource.resource.Get(), nullptr, &write, mWriteView);
    }
  }

  GpuBufferD3D12::~GpuBufferD3D12()
  {
    if (DeviceD3D12* const device = ActiveDevice()) {
      if (mResource.resource != nullptr) {
        device->Retire(std::move(mResource.resource));
      }
      if (mShaderView.ptr != 0U) {
        device->RetireDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, mShaderView);
      }
      if (mWriteView.ptr != 0U) {
        device->RetireDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, mWriteView);
      }
    }
  }

  /**
   * A program can go while the command list being recorded still draws with it (the map editor drops its UI program
   * before the device shuts down, with the last frame recorded and not yet submitted).
   */
  GpuProgramD3D12::~GpuProgramD3D12()
  {
    if (DeviceD3D12* const device = ActiveDevice()) {
      if (mCompute != nullptr) {
        device->RetireSharedRange(Microsoft::WRL::ComPtr<IUnknown>(mCompute));
      }
      for (const std::shared_ptr<SettledVersion>& settled : mSettledVersions) {
        // One a worker still makes has never been used, and goes with the worker's job.
        if (settled->done.load(std::memory_order_acquire) && settled->pipeline != nullptr) {
          device->RetireSharedRange(Microsoft::WRL::ComPtr<IUnknown>(settled->pipeline));
        }
      }
      for (const auto& [key, settled] : mSettledDraws) {
        if (settled->done.load(std::memory_order_acquire) && settled->pipeline != nullptr) {
          device->RetireSharedRange(Microsoft::WRL::ComPtr<IUnknown>(settled->pipeline));
        }
      }
      for (auto& [key, pipeline] : mPipelines) {
        (void)key;
        if (pipeline != nullptr) {
          device->RetireSharedRange(Microsoft::WRL::ComPtr<IUnknown>(pipeline));
        }
      }
    }
  }

  // ---------------------------------------------------------------------------
  // Device set-up

  void DeviceD3D12::CreateGpuDrivenObjects()
  {
    // One root signature per sampler kind: b0 root CBV, t0..t8 table, u0..u1 table, s0 static. And one more each for
    // programs that write targets, whose second table goes on to u3.
    D3D12_DESCRIPTOR_RANGE reads{};
    reads.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    reads.NumDescriptors = kReadSlots;
    D3D12_DESCRIPTOR_RANGE writes{};
    writes.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    writes.NumDescriptors = kGpuMaxWriteBuffers;
    D3D12_ROOT_PARAMETER parameters[7]{};
    // Added in our engine implementation (ren_RayTracing): the ray-traced scene at t0, space1,
    // as for the effects.
    parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    parameters[3].Descriptor.ShaderRegister = 0U;
    parameters[3].Descriptor.RegisterSpace = 1U;
    parameters[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[0].Descriptor.ShaderRegister = 0U;
    parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable.NumDescriptorRanges = 1U;
    parameters[1].DescriptorTable.pDescriptorRanges = &reads;
    parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[2].DescriptorTable.NumDescriptorRanges = 1U;
    parameters[2].DescriptorTable.pDescriptorRanges = &writes;
    parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    for (std::uint32_t kind = 0U; kind < 3U; ++kind) {
      D3D12_STATIC_SAMPLER_DESC sampler{};
      sampler.Filter = (static_cast<GpuSampler>(kind) == GpuSampler::PointClamp) ? D3D12_FILTER_MIN_MAG_MIP_POINT
                                                                                 : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
      const D3D12_TEXTURE_ADDRESS_MODE address = (static_cast<GpuSampler>(kind) == GpuSampler::LinearWrap)
        ? D3D12_TEXTURE_ADDRESS_MODE_WRAP
        : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      sampler.AddressU = address;
      sampler.AddressV = address;
      sampler.AddressW = address;
      sampler.MaxAnisotropy = 1U;
      sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
      sampler.MaxLOD = D3D12_FLOAT32_MAX;
      sampler.ShaderRegister = 0U;
      sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

      D3D12_DESCRIPTOR_RANGE rayTextures{};
      D3D12_STATIC_SAMPLER_DESC samplers[2]{sampler, {}};
      const std::uint32_t rayParameters = AppendRayRootParameters(parameters, 4U, rayTextures, samplers[1]);
      D3D12_ROOT_SIGNATURE_DESC desc{};
      desc.NumParameters = mRayQuery ? 4U + rayParameters : 3U;
      desc.pParameters = parameters;
      desc.NumStaticSamplers = mRayQuery ? 2U : 1U;
      desc.pStaticSamplers = samplers;
      for (const bool targets : {false, true}) {
        writes.NumDescriptors = targets ? kGpuMaxWriteBuffers + kGpuMaxWriteTargets : kGpuMaxWriteBuffers;
        ComPtr<ID3DBlob> serialized;
        ComPtr<ID3DBlob> errors;
        ComPtr<ID3D12RootSignature>& made = (targets ? mGpuTargetRootSignatures : mGpuRootSignatures)[kind];
        if (FAILED(mLibrary.serializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors))) {
          scfa::Warnf("D3D12: no root signature for GPU-driven programs; they stay off");
          return;
        }
        CheckHresult(
          "GpuDrivenD3D12.cpp",
          __LINE__,
          mDevice->CreateRootSignature(
            0U, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&made)
          )
        );
      }
    }

    CreateManyTexturesRoot();

    D3D12_INDIRECT_ARGUMENT_DESC draw{};
    draw.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
    D3D12_COMMAND_SIGNATURE_DESC signature{};
    signature.ByteStride = sizeof(D3D12_DRAW_ARGUMENTS);
    signature.NumArgumentDescs = 1U;
    signature.pArgumentDescs = &draw;
    CheckHresult(
      "GpuDrivenD3D12.cpp",
      __LINE__,
      mDevice->CreateCommandSignature(&signature, nullptr, IID_PPV_ARGS(&mDrawIndirectSignature))
    );
    draw.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
    signature.ByteStride = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
    CheckHresult(
      "GpuDrivenD3D12.cpp",
      __LINE__,
      mDevice->CreateCommandSignature(&signature, nullptr, IID_PPV_ARGS(&mDrawIndexedIndirectSignature))
    );

    // Null views for unbound buffer slots (a texture-typed null view is not a buffer).
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.NumDescriptors = 3U;
    CheckHresult("GpuDrivenD3D12.cpp", __LINE__, mDevice->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&mGpuNullHeap)));
    mNullBufferView = mGpuNullHeap->GetCPUDescriptorHandleForHeapStart();
    mNullWriteView = mNullBufferView;
    mNullWriteView.ptr += mDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    mNullTargetView = mNullWriteView;
    mNullTargetView.ptr += mDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_SHADER_RESOURCE_VIEW_DESC nullView{};
    nullView.Format = DXGI_FORMAT_R32_UINT;
    nullView.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
    nullView.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    nullView.Buffer.NumElements = 1U;
    mDevice->CreateShaderResourceView(nullptr, &nullView, mNullBufferView);
    D3D12_UNORDERED_ACCESS_VIEW_DESC nullWrite{};
    nullWrite.Format = DXGI_FORMAT_R32_UINT;
    nullWrite.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    nullWrite.Buffer.NumElements = 1U;
    mDevice->CreateUnorderedAccessView(nullptr, nullptr, &nullWrite, mNullWriteView);
    D3D12_UNORDERED_ACCESS_VIEW_DESC nullTarget{};
    nullTarget.Format = kWritableFormats[0];
    nullTarget.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    mDevice->CreateUnorderedAccessView(nullptr, nullptr, &nullTarget, mNullTargetView);

    // CopyVertexBufferRegion is CopyBufferRegion on the direct list.
    mGpuFeatures = kGpuFeatureVertexPulling | kGpuFeatureCompute | kGpuFeatureIndirectDraw | kGpuFeatureBufferCopy;
    // Hull and domain shaders are part of every feature level this device is created at (11_0 and up).
    mGpuFeatures |= kGpuFeatureTessellation;
    if (TakesTextureWrites(*mDevice.Get(), kWritableFormats[static_cast<int>(GpuTargetFormat::Rgba8)])) {
      mGpuFeatures |= kGpuFeatureTextureWrites;
    }
    // Every format is written; what the programs also read where they write it is in these.
    const bool many = std::ranges::all_of(kWritableFormats, [this](const DXGI_FORMAT format) {
      return TakesTextureWrites(
        *mDevice.Get(),
        format,
        format == DXGI_FORMAT_R8_UNORM || format == DXGI_FORMAT_R16G16_FLOAT || format == DXGI_FORMAT_R32G32B32A32_FLOAT
      );
    });
    if (many && mGpuManyRootSignature != nullptr) {
      mGpuFeatures |= kGpuFeatureManyTextures;
    }
    D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
    mIntegratedGpu =
      SUCCEEDED(mDevice->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture))) &&
      architecture.UMA != FALSE;

    // Timestamps: two per region (and two for the frame) in each of kProfileFrames frames.
    UINT64 frequency = 0U;
    D3D12_QUERY_HEAP_DESC queries{};
    queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    queries.Count = kProfileFrames * 2U * (kMaxTimedRegionsPerFrame + 1U);
    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = static_cast<UINT64>(queries.Count) * sizeof(UINT64);
    readbackDesc.Height = 1U;
    readbackDesc.DepthOrArraySize = 1U;
    readbackDesc.MipLevels = 1U;
    readbackDesc.SampleDesc.Count = 1U;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (
      SUCCEEDED(mQueue->GetTimestampFrequency(&frequency)) && frequency != 0U &&
      SUCCEEDED(mDevice->CreateQueryHeap(&queries, IID_PPV_ARGS(&mTimestampHeap))) &&
      SUCCEEDED(mDevice->CreateCommittedResource(
        &readbackHeap,
        D3D12_HEAP_FLAG_NONE,
        &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&mTimestampReadback)
      ))
    ) {
      mTimestampToMilliseconds = 1000.0 / static_cast<double>(frequency);
      mGpuFeatures |= kGpuFeatureTimestamps;
    }
  }

  void DeviceD3D12::CreateManyTexturesRoot()
  {
    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = kGpuManyReads;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = kGpuManyWrites;
    D3D12_ROOT_PARAMETER parameters[kGpuManyConstants + 2U]{};
    for (std::uint32_t slot = 0U; slot < kGpuManyConstants; ++slot) {
      parameters[slot].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      parameters[slot].Descriptor.ShaderRegister = slot;
    }
    for (std::uint32_t table = 0U; table < 2U; ++table) {
      parameters[kGpuManyConstants + table].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[kGpuManyConstants + table].DescriptorTable = {1U, &ranges[table]};
    }
    const D3D12_STATIC_SAMPLER_DESC samplers[2]{
      ClampedSampler(D3D12_FILTER_MIN_MAG_MIP_POINT, 0U), ClampedSampler(D3D12_FILTER_MIN_MAG_MIP_LINEAR, 1U)
    };
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = static_cast<UINT>(std::size(parameters));
    desc.pParameters = parameters;
    desc.NumStaticSamplers = 2U;
    desc.pStaticSamplers = samplers;
    ComPtr<ID3DBlob> serialized;
    ComPtr<ID3DBlob> errors;
    if (
      FAILED(mLibrary.serializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors)) ||
      FAILED(mDevice->CreateRootSignature(
        0U, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&mGpuManyRootSignature)
      ))
    ) {
      mGpuManyRootSignature.Reset();
    }
  }

  void DeviceD3D12::ReleaseGpuDrivenObjects() noexcept
  {
    mGpuFeatures = 0U;
    mGpuManyRootSignature.Reset();
    for (ComPtr<ID3D12RootSignature>& signature : mGpuRootSignatures) {
      signature.Reset();
    }
    for (ComPtr<ID3D12RootSignature>& signature : mGpuTargetRootSignatures) {
      signature.Reset();
    }
    mDrawIndirectSignature.Reset();
    mDrawIndexedIndirectSignature.Reset();
    mGpuNullHeap.Reset();
    mTimestampHeap.Reset();
    mTimestampReadback.Reset();
    for (ProfileFrame& frame : mProfileFrames) {
      frame = ProfileFrame{};
    }
    mOpenRegions.clear();
  }

  // ---------------------------------------------------------------------------
  // Buffers and programs

  std::uint32_t DeviceD3D12::GetGpuDrivenFeatures() const
  {
    // GetTexture2D only uses the image codec
    return mGpuFeatures | kGpuFeatureThreadedImageDecode | kGpuFeatureEffectTextureList;
  }

  std::uint32_t DeviceD3D12::GetGpuDrivenVerified() const
  {
    // Each passed its parity checks on Direct3D 12 (docs/graphics/RENDERER_BACKENDS.md, GPU-driven paths):
    // SCFA_ICON_GPU_CHECK readback with selection changes (30k overview and view, 0 differ), a paused
    // same-process A/B against the path off (world, brackets, icons and minimap pixel-identical) and
    // the hovered-unit states against Direct3D 11; projectile icons by a paused A/B of the 2k air
    // fight at zooms 160 and 400 (only the pause button and chat line differ).
    // Gathered particle buckets (ren_ParticleBatch): a paused same-process A/B of a 160 against 160 battle at two
    // heights (tests/featab/steps_pbpause.lua), no pixel differing outside two lines of interface text. On discrete
    // cards only: where the card limits the frame they cost about 1 % of its time (GTX 1060), and an integrated
    // GPU's frames are of that kind.
    // World shapes (ren_GpuShapes): a paused same-process A/B of FAF's shapes plus a 2,000-segment
    // UI_DrawLine stroke against the path off, pixel-identical outside two animated unit glows.
    const std::uint32_t particleBatch = mIntegratedGpu ? 0U : kGpuPathParticleBatch;
    return kGpuPathStrategicIcons | kGpuPathIconClassify | kGpuPathFogOfWar | kGpuPathSelectBrackets |
      kGpuPathProjectileIcons | particleBatch |
      // MSDF text and the interface's quads: 0 pixels differ in a same-process A/B of a panel of text.
      kGpuPathWorldShapes | kGpuPathMsdfText | MsdfCookVerified();
  }

  std::uint32_t DeviceD3D12::MsdfCookVerified() const
  {
    // The GPU font cook (ren_GpuFontCook): GPU and CPU atlases compared per font, and a device reset during
    // a cook, on NVIDIA only; other vendors keep the CPU cook until it has run there (issue #309).
    const bool nvidia = mAdapterIndex < mFactory.Adapters().size() &&
      mFactory.Adapters()[mAdapterIndex].desc.VendorId == kPciVendorNvidia;
    return nvidia ? kGpuPathMsdfCook : 0U;
  }

  std::shared_ptr<GpuBuffer> DeviceD3D12::CreateGpuBuffer(
    const GpuBufferDesc& desc
  )
  {
    if ((mGpuFeatures & kGpuFeatureVertexPulling) == 0U) {
      return {};
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    return std::shared_ptr<GpuBuffer>(new GpuBufferD3D12(*this, desc));
  }

  void DeviceD3D12::UpdateGpuBuffer(
    GpuBuffer& buffer,
    const std::uint32_t firstElement,
    const std::uint32_t count,
    const void* const data
  )
  {
    const GpuBufferDesc& desc = buffer.Desc();
    if (count == 0U || data == nullptr || firstElement >= desc.capacity) {
      return;
    }
    const std::uint32_t elements = std::min(count, desc.capacity - firstElement);
    const std::uint64_t bytes = static_cast<std::uint64_t>(elements) * desc.stride;
    if (std::uint8_t* const mapped = static_cast<GpuBufferD3D12&>(buffer).Mapped(); mapped != nullptr) {
      // streamed: the caller writes where the GPU no longer reads, so no copy, no barrier
      std::memcpy(
        mapped + static_cast<std::uint64_t>(firstElement) * desc.stride, data, static_cast<std::size_t>(bytes)
      );
      RecordUpload(bytes);
      return;
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    UploadBuffer(
      static_cast<GpuBufferD3D12&>(buffer).Resource(),
      static_cast<std::uint64_t>(firstElement) * desc.stride,
      data,
      bytes
    );
    RecordUpload(bytes);
  }

  bool DeviceD3D12::ReadGpuBuffer(
    GpuBuffer& buffer,
    const std::uint32_t firstElement,
    const std::uint32_t count,
    void* const out
  )
  {
    const GpuBufferDesc& desc = buffer.Desc();
    if (count == 0U || out == nullptr || firstElement >= desc.capacity || count > desc.capacity - firstElement) {
      return false;
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    const std::uint64_t bytes = static_cast<std::uint64_t>(count) * desc.stride;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = bytes;
    readbackDesc.Height = 1U;
    readbackDesc.DepthOrArraySize = 1U;
    readbackDesc.MipLevels = 1U;
    readbackDesc.SampleDesc.Count = 1U;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    if (
      FAILED(mDevice->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &readbackDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)
      ))
    ) {
      return false;
    }
    d3d12::TrackedResource& source = static_cast<GpuBufferD3D12&>(buffer).Resource();
    Transition(source, D3D12_RESOURCE_STATE_COPY_SOURCE);
    FlushBarriers();
    mList->CopyBufferRegion(
      readback.Get(), 0U, source.resource.Get(), static_cast<UINT64>(firstElement) * desc.stride, bytes
    );
    Submit(true);
    void* mapped = nullptr;
    const D3D12_RANGE readRange{0U, static_cast<SIZE_T>(bytes)};
    if (FAILED(readback->Map(0U, &readRange, &mapped))) {
      return false;
    }
    std::memcpy(out, mapped, static_cast<std::size_t>(bytes));
    const D3D12_RANGE noWrite{0U, 0U};
    readback->Unmap(0U, &noWrite);
    return true;
  }

  void GpuProgramD3D12::PrepareSettling(
    const GpuProgramDesc& desc,
    const std::vector<std::uint8_t>& code
  )
  {
    if (effects::gSettledShaders == 0) {
      return;
    }
    std::string source = ReplacementSource(desc);
    if (source.empty()) {
      source.assign(desc.source, desc.sourceBytes);
    }
    mSource = std::make_shared<const std::string>(std::move(source));
    mSettled.SetVectors(effects::ShaderCompiler::Instance().ReflectConstants(code, mConstantBuffer));
  }

  std::shared_ptr<GpuProgram> DeviceD3D12::CreateGpuProgram(
    const GpuProgramDesc& desc
  )
  {
    if ((mGpuFeatures & kGpuFeatureVertexPulling) == 0U || desc.source == nullptr) {
      return {};
    }
    std::shared_ptr<GpuProgramD3D12> program(new GpuProgramD3D12());
    program->mDesc = desc;
    program->mName = (desc.name != nullptr) ? desc.name : "";
    program->mDesc.name = nullptr;
    program->mDesc.source = nullptr;
    program->mDesc.sourceBytes = 0U;

    if (desc.computeEntry != nullptr) {
      if (
        (desc.writesTargets && (mGpuFeatures & kGpuFeatureTextureWrites) == 0U) ||
        (desc.manyTextures && (mGpuFeatures & kGpuFeatureManyTextures) == 0U)
      ) {
        return {};
      }
      program->mComputeCode = CompileStage(desc, desc.computeEntry, L"cs_6_0");
      if (program->mComputeCode.empty()) {
        return {};
      }
      D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
      pipeline.pRootSignature = desc.manyTextures
        ? mGpuManyRootSignature.Get()
        : (desc.writesTargets ? mGpuTargetRootSignatures : mGpuRootSignatures)[static_cast<int>(desc.sampler)].Get();
      pipeline.CS = {program->mComputeCode.data(), program->mComputeCode.size()};
      // Without the device's lock, as the driver may take longer than a frame (RunInBackground).
      if (FAILED(mDevice->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&program->mCompute)))) {
        scfa::Warnf("D3D12: GPU program %s: no compute pipeline", program->mName.c_str());
        return {};
      }
      if (desc.manyTextures) {
        return program;
      }
      program->PrepareSettling(desc, program->mComputeCode);
      return program;
    }

    if (desc.vertexEntry == nullptr || desc.pixelEntry == nullptr) {
      return {};
    }
    program->mVertexCode = CompileStage(desc, desc.vertexEntry, L"vs_6_0");
    program->mPixelCode = CompileStage(desc, desc.pixelEntry, L"ps_6_0");
    if (program->mVertexCode.empty() || program->mPixelCode.empty()) {
      return {};
    }
    program->PrepareSettling(desc, program->mPixelCode);
    if (desc.prepareForBoundTargets) {
      const std::lock_guard<std::recursive_mutex> lock(mMutex);
      if (outputContext_.surface != nullptr && outputContext_.depthStencil != nullptr) {
        // A draw with other formats still builds its own pipeline on demand.
        static_cast<void>(GpuPipelineFor(*program));
      }
    }
    return program;
  }

  std::shared_ptr<RenderTarget> DeviceD3D12::CreateWritableTarget(
    const std::uint32_t width,
    const std::uint32_t height,
    const GpuTargetFormat format,
    const std::uint32_t levels
  )
  {
    const bool plain = format == GpuTargetFormat::Rgba8 && levels == 1U;
    if (
      (mGpuFeatures & (plain ? kGpuFeatureTextureWrites : kGpuFeatureManyTextures)) == 0U || width == 0U ||
      height == 0U || levels == 0U
    ) {
      return {};
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1U;
    desc.MipLevels = static_cast<UINT16>(levels);
    desc.Format = kWritableFormats[static_cast<int>(format)];
    desc.SampleDesc.Count = 1U;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    std::vector<RenderTargetD3D12::Buffer> buffers(1U);
    RenderTargetD3D12::Buffer& buffer = buffers.front();
    const HRESULT made = mDevice->CreateCommittedResource(
      &heap, D3D12_HEAP_FLAG_NONE, &desc, kTextureRead, nullptr, IID_PPV_ARGS(&buffer.resource.resource)
    );
    if (made == E_OUTOFMEMORY) {
      return {};
    }
    CheckHresult("GpuDrivenD3D12.cpp", __LINE__, made);
    static_cast<void>(buffer.resource.resource->SetName(
      (L"writable target " + std::to_wstring(width) + L"x" + std::to_wstring(height)).c_str()
    ));
    buffer.resource.state = kTextureRead;
    buffer.shaderResourceView = AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    mDevice->CreateShaderResourceView(buffer.resource.resource.Get(), nullptr, buffer.shaderResourceView);
    buffer.writeView = AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    mDevice->CreateUnorderedAccessView(buffer.resource.resource.Get(), nullptr, nullptr, buffer.writeView);
    for (std::uint32_t level = 1U; level < levels; ++level) {
      D3D12_UNORDERED_ACCESS_VIEW_DESC write{};
      write.Format = desc.Format;
      write.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
      write.Texture2D.MipSlice = level;
      buffer.levelWriteViews.push_back(AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV));
      mDevice->CreateUnorderedAccessView(
        buffer.resource.resource.Get(), nullptr, &write, buffer.levelWriteViews.back()
      );
    }
    return std::shared_ptr<RenderTarget>(new RenderTargetD3D12(std::move(buffers), nullptr));
  }

  std::tuple<DXGI_FORMAT, DXGI_FORMAT, std::uint64_t> DeviceD3D12::GpuDrawKey(
    const GpuProgramD3D12& program
  ) const
  {
    DXGI_FORMAT renderFormat = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT depthFormat = DXGI_FORMAT_UNKNOWN;
    if (outputContext_.surface != nullptr) {
      renderFormat = static_cast<RenderTargetD3D12*>(outputContext_.surface.get())->Format();
    }
    if (outputContext_.depthStencil != nullptr) {
      depthFormat = static_cast<DepthStencilTargetD3D12*>(outputContext_.depthStencil.get())->DepthFormat();
    }
    // inheritDepthStencil: the depth-stencil state the engine's passes left
    // bound (they persist, as D3D9 render states do), baked in at the draw.
    const bool inherit = program.mDesc.inheritDepthStencil && depthFormat != DXGI_FORMAT_UNKNOWN;
    return {renderFormat, depthFormat, inherit ? mCurrent.depthStencil.PackedKey() : 0U};
  }

  D3D12_GRAPHICS_PIPELINE_STATE_DESC DeviceD3D12::GpuDrawDesc(
    const GpuProgramD3D12& program
  ) const
  {
    const auto [renderFormat, depthFormat, depthKey] = GpuDrawKey(program);
    const GpuProgramDesc& state = program.mDesc;
    const bool inherit = state.inheritDepthStencil && depthFormat != DXGI_FORMAT_UNKNOWN;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = mGpuRootSignatures[static_cast<int>(state.sampler)].Get();
    desc.VS = {program.mVertexCode.data(), program.mVertexCode.size()};
    desc.PS = {program.mPixelCode.data(), program.mPixelCode.size()};
    D3D12_RENDER_TARGET_BLEND_DESC& target = desc.BlendState.RenderTarget[0];
    target.BlendEnable = (state.blend != GpuBlend::Opaque) ? TRUE : FALSE;
    const bool premultiplied = state.blend == GpuBlend::PremultipliedOver;
    target.SrcBlend = (state.blend == GpuBlend::Opaque || state.blend == GpuBlend::Sum || premultiplied)
      ? D3D12_BLEND_ONE
      : (state.blend == GpuBlend::Multiply)                                            ? D3D12_BLEND_ZERO
      : (state.blend == GpuBlend::Screen)                                              ? D3D12_BLEND_INV_DEST_COLOR
      : (state.blend == GpuBlend::Brighten || state.blend == GpuBlend::MultiplyDouble) ? D3D12_BLEND_DEST_COLOR
                                                                                       : D3D12_BLEND_SRC_ALPHA;
    target.DestBlend = (state.blend == GpuBlend::AlphaBlend || premultiplied)          ? D3D12_BLEND_INV_SRC_ALPHA
      : (state.blend == GpuBlend::Additive || state.blend == GpuBlend::Brighten)       ? D3D12_BLEND_ONE
      : (state.blend == GpuBlend::Screen || state.blend == GpuBlend::Sum)              ? D3D12_BLEND_ONE
      : (state.blend == GpuBlend::Multiply || state.blend == GpuBlend::MultiplyDouble) ? D3D12_BLEND_SRC_COLOR
                                                                                       : D3D12_BLEND_ZERO;
    target.BlendOp = state.blend == GpuBlend::Darken ? D3D12_BLEND_OP_MIN : D3D12_BLEND_OP_ADD;
    target.SrcBlendAlpha = D3D12_BLEND_ONE;
    target.DestBlendAlpha = premultiplied ? D3D12_BLEND_INV_SRC_ALPHA
      : state.blend == GpuBlend::Sum      ? D3D12_BLEND_ONE
                                          : D3D12_BLEND_ZERO;
    target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    target.LogicOp = D3D12_LOGIC_OP_NOOP;
    target.RenderTargetWriteMask = state.colorWriteMask;
    desc.SampleMask = 0xFFFFFFFFU;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = state.cullBackFaces ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
    desc.RasterizerState.FrontCounterClockwise = FALSE;
    desc.RasterizerState.DepthClipEnable = state.depthClip ? TRUE : FALSE;
    desc.RasterizerState.MultisampleEnable = TRUE;
    if (inherit) {
      const effects::DepthStencilDesc& depth = mCurrent.depthStencil;
      desc.DepthStencilState.DepthEnable = depth.depthEnable ? TRUE : FALSE;
      desc.DepthStencilState.DepthWriteMask =
        depth.depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
      desc.DepthStencilState.DepthFunc = static_cast<D3D12_COMPARISON_FUNC>(depth.depthFunc);
      desc.DepthStencilState.StencilEnable = depth.stencilEnable ? TRUE : FALSE;
      desc.DepthStencilState.StencilReadMask = depth.stencilReadMask;
      desc.DepthStencilState.StencilWriteMask = depth.stencilWriteMask;
      const auto face = [](const effects::StencilFaceDesc& source) {
        return D3D12_DEPTH_STENCILOP_DESC{
          static_cast<D3D12_STENCIL_OP>(source.failOp),
          static_cast<D3D12_STENCIL_OP>(source.depthFailOp),
          static_cast<D3D12_STENCIL_OP>(source.passOp),
          static_cast<D3D12_COMPARISON_FUNC>(source.func),
        };
      };
      desc.DepthStencilState.FrontFace = face(depth.front);
      desc.DepthStencilState.BackFace = face(depth.back);
      desc.DSVFormat = depthFormat;
    } else if (depthFormat != DXGI_FORMAT_UNKNOWN) {
      desc.DepthStencilState.DepthEnable = state.depthTest ? TRUE : FALSE;
      desc.DepthStencilState.DepthWriteMask =
        state.depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
      desc.DepthStencilState.DepthFunc = ToD3D12(state.depthFunc);
      desc.DepthStencilState.StencilEnable = state.stencil.enable ? TRUE : FALSE;
      desc.DepthStencilState.StencilReadMask = state.stencil.readMask;
      desc.DepthStencilState.StencilWriteMask = state.stencil.writeMask;
      desc.DepthStencilState.FrontFace = ToD3D12(state.stencil.front);
      desc.DepthStencilState.BackFace = ToD3D12(state.stencil.back);
      desc.DSVFormat = depthFormat;
    }
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = (renderFormat != DXGI_FORMAT_UNKNOWN) ? 1U : 0U;
    desc.RTVFormats[0] = renderFormat;
    desc.SampleDesc.Count = 1U;
    return desc;
  }

  ID3D12PipelineState* DeviceD3D12::GpuPipelineFor(
    GpuProgramD3D12& program
  )
  {
    const GpuProgramD3D12::DrawKey key = GpuDrawKey(program);
    ComPtr<ID3D12PipelineState>& pipeline = program.mPipelines[key];
    if (pipeline != nullptr) {
      return pipeline.Get();
    }
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = GpuDrawDesc(program);
    if (FAILED(mDevice->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)))) {
      scfa::Warnf(
        "D3D12: GPU program %s: no pipeline for render format %d, depth format %d",
        program.mName.c_str(),
        static_cast<int>(std::get<0>(key)),
        static_cast<int>(std::get<1>(key))
      );
      return nullptr;
    }
    return pipeline.Get();
  }

  void DeviceD3D12::PrepareGpuBindings(
    const GpuBindings& bindings,
    const bool compute,
    const bool targets,
    D3D12_GPU_VIRTUAL_ADDRESS& constants,
    D3D12_GPU_DESCRIPTOR_HANDLE& readTable,
    D3D12_GPU_DESCRIPTOR_HANDLE& writeTable
  )
  {
    // Both tables first, in one allocation: a full view heap hands the recorded
    // commands to the GPU, waits, and starts the heap over, which would free
    // constants already uploaded and a read table already allocated.
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    for (int attempt = 0; attempt < 3; ++attempt) {
      readTable = AllocateTable(kReadSlots + kGpuMaxWriteBuffers + (targets ? kGpuMaxWriteTargets : 0U), cpu);
      const std::uint64_t epoch = mArenaEpoch;
      EnsureRayTables();
      if (epoch == mArenaEpoch) {
        break; // the ray table didn't start the view heap over: the read table still stands
      }
    }
    const UINT increment = mFrames[mFrameIndex].views.Increment();
    D3D12_CPU_DESCRIPTOR_HANDLE writeCpu = cpu;
    writeCpu.ptr += static_cast<SIZE_T>(kReadSlots) * increment;
    writeTable = readTable;
    writeTable.ptr += static_cast<UINT64>(kReadSlots) * increment;

    // Then the upload, before any barrier: it may hand the recorded commands
    // to the GPU too, but leaves the view heap alone.
    constants = 0U;
    if (bindings.constants != nullptr && bindings.constantBytes != 0U) {
      const std::uint32_t bytes = std::min(bindings.constantBytes, kGpuMaxConstantBytes);
      const d3d12::UploadAllocation upload =
        AllocateUpload((bytes + 255U) & ~255U, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
      std::memcpy(upload.cpu, bindings.constants, bytes);
      constants = upload.gpu;
      RecordUpload(bytes);
    } else {
      const d3d12::UploadAllocation upload = AllocateUpload(256U, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
      std::memset(upload.cpu, 0, 256U);
      constants = upload.gpu;
    }

    const D3D12_RESOURCE_STATES bufferRead = compute ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : kBufferRead;
    for (std::uint32_t slot = 0U; slot < kReadSlots; ++slot) {
      D3D12_CPU_DESCRIPTOR_HANDLE view = (slot < kGpuMaxReadBuffers) ? mNullBufferView : mNullViews[0];
      if (slot < kGpuMaxReadBuffers) {
        if (auto* const buffer = static_cast<GpuBufferD3D12*>(bindings.readBuffers[slot])) {
          view = buffer->ShaderView();
          Transition(buffer->Resource(), bufferRead);
        }
      } else if (slot < kGpuMaxReadBuffers + kGpuMaxTextures) {
        if (auto* const texture = static_cast<TextureD3D12*>(bindings.textures[slot - kGpuMaxReadBuffers])) {
          view = texture->View();
          Transition(texture->Resource(), kTextureRead);
        } else if (auto* const target = static_cast<RenderTargetD3D12*>(bindings.targets[slot - kGpuMaxReadBuffers])) {
          // The next bind of it as a target moves it back to RENDER_TARGET (BindTargets).
          RenderTargetD3D12::Buffer& buffer = target->Current();
          if (buffer.shaderResourceView.ptr != 0U) {
            view = buffer.shaderResourceView;
            Transition(buffer.resource, kTextureRead);
          }
        }
      } else if (slot == kExtraSlot) {
        if (auto* const target = static_cast<RenderTargetD3D12*>(bindings.extraTarget)) {
          RenderTargetD3D12::Buffer& buffer = target->Current();
          if (buffer.shaderResourceView.ptr != 0U) {
            view = buffer.shaderResourceView;
            Transition(buffer.resource, kTextureRead);
          }
        }
      } else if (slot == kExtraTextureSlot) {
        if (auto* const texture = static_cast<TextureD3D12*>(bindings.extraTexture)) {
          view = texture->View();
          Transition(texture->Resource(), kTextureRead);
        }
      } else if (
        bindings.depthTarget != nullptr || (bindings.readBoundDepth && outputContext_.depthStencil != nullptr)
      ) {
        // The next target bind moves it back to DEPTH_WRITE (BindTargets).
        auto* const depth = static_cast<DepthStencilTargetD3D12*>(
          bindings.depthTarget != nullptr ? bindings.depthTarget : outputContext_.depthStencil.get()
        );
        if (depth->ShaderView().ptr != 0U) {
          view = depth->ShaderView();
          Transition(depth->Resource(), DepthReadState(*depth));
        }
      }
      D3D12_CPU_DESCRIPTOR_HANDLE destination = cpu;
      destination.ptr += static_cast<SIZE_T>(slot) * increment;
      mDevice->CopyDescriptorsSimple(1U, destination, view, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }

    cpu = writeCpu;
    for (std::uint32_t slot = 0U; slot < kGpuMaxWriteBuffers; ++slot) {
      D3D12_CPU_DESCRIPTOR_HANDLE view = mNullWriteView;
      if (
        auto* const buffer = static_cast<GpuBufferD3D12*>(bindings.writeBuffers[slot]); buffer != nullptr && compute
      ) {
        if (buffer->WriteView().ptr != 0U) {
          view = buffer->WriteView();
          Transition(buffer->Resource(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
      }
      D3D12_CPU_DESCRIPTOR_HANDLE destination = cpu;
      destination.ptr += static_cast<SIZE_T>(slot) * increment;
      mDevice->CopyDescriptorsSimple(1U, destination, view, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    for (std::uint32_t slot = 0U; targets && slot < kGpuMaxWriteTargets; ++slot) {
      D3D12_CPU_DESCRIPTOR_HANDLE view = mNullTargetView;
      if (auto* const target = static_cast<RenderTargetD3D12*>(bindings.writeTargets[slot])) {
        RenderTargetD3D12::Buffer& buffer = target->Current();
        if (buffer.writeView.ptr != 0U) {
          view = buffer.writeView;
          BeginTargetWrite(buffer.resource);
        }
      }
      D3D12_CPU_DESCRIPTOR_HANDLE destination = writeCpu;
      destination.ptr += static_cast<SIZE_T>(kGpuMaxWriteBuffers + slot) * increment;
      mDevice->CopyDescriptorsSimple(1U, destination, view, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
  }

  void DeviceD3D12::BeginTargetWrite(
    d3d12::TrackedResource& resource
  )
  {
    if (resource.state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
      // Written before and not read since, so no transition puts the two writes in order.
      D3D12_RESOURCE_BARRIER barrier{};
      barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
      barrier.UAV.pResource = resource.resource.Get();
      mPendingBarriers.push_back(barrier);
    }
    Transition(resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  }

  void DeviceD3D12::DrawGpuProgram(
    const GpuDrawCall& call
  )
  {
    auto* const program = static_cast<GpuProgramD3D12*>(call.program);
    if (program == nullptr || program->mVertexCode.empty()) {
      return;
    }
    if (call.indirectArgs == nullptr && (call.vertexCountPerInstance == 0U || call.instanceCount == 0U)) {
      return;
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);

    D3D12_GPU_VIRTUAL_ADDRESS constants = 0U;
    D3D12_GPU_DESCRIPTOR_HANDLE readTable{};
    D3D12_GPU_DESCRIPTOR_HANDLE writeTable{};
    PrepareGpuBindings(call.bindings, false, false, constants, readTable, writeTable);

    // No upload may hand the commands to the GPU while the draw is half bound.
    struct Preparing
    {
      bool& flag;
      explicit Preparing(
        bool& value
      ) noexcept
        : flag(value)
      {
        flag = true;
      }
      ~Preparing()
      {
        flag = false;
      }
    } preparing{mPreparingDraw};
    D3D12_GPU_VIRTUAL_ADDRESS indexAddress = 0U;
    auto* const indices = static_cast<IndexBufferD3D12*>(call.indexBuffer);
    if (indices != nullptr) {
      indexAddress = indices->Storage().PrepareForDraw(*this);
    }
    if (call.indirectArgs != nullptr) {
      Transition(static_cast<GpuBufferD3D12*>(call.indirectArgs)->Resource(), D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
    }
    const GpuProgramDesc& state = program->mDesc;
    BindTargets(
      state.inheritDepthStencil ? WritesDepth(mCurrent.depthStencil)
                                : (state.depthTest && state.depthWrite) || state.stencil.enable
    );
    ID3D12PipelineState* pipeline = SettledDrawFor(*program, call.bindings);
    if (pipeline == nullptr) {
      pipeline = GpuPipelineFor(*program);
    }
    if (pipeline == nullptr) {
      return;
    }
    FlushBarriers();

    mList->SetGraphicsRootSignature(mGpuRootSignatures[static_cast<int>(program->mDesc.sampler)].Get());
    mList->SetPipelineState(pipeline);
    mList->SetGraphicsRootConstantBufferView(0U, constants);
    mList->SetGraphicsRootDescriptorTable(1U, readTable);
    mList->SetGraphicsRootDescriptorTable(2U, writeTable);
    BindRayRoot(false);
    mList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    mList->OMSetStencilRef(program->mDesc.inheritDepthStencil ? mCurrent.stencilRef : program->mDesc.stencil.reference);
    RecordStateChange();
    MarkDraw(program->mName.c_str());

    if (indices != nullptr) {
      const D3D12_INDEX_BUFFER_VIEW indexView{indexAddress, indices->Storage().ViewBytes(), indices->IndexFormat()};
      mList->IASetIndexBuffer(&indexView);
    }
    if (call.indirectArgs != nullptr) {
      mList->ExecuteIndirect(
        indices != nullptr ? mDrawIndexedIndirectSignature.Get() : mDrawIndirectSignature.Get(),
        1U,
        static_cast<GpuBufferD3D12*>(call.indirectArgs)->Resource().resource.Get(),
        call.indirectArgsOffset,
        nullptr,
        0U
      );
      RecordDraw(0U, 0U);
    } else if (indices != nullptr) {
      mList->DrawIndexedInstanced(call.vertexCountPerInstance, call.instanceCount, 0U, 0, call.firstInstance);
      RecordDraw(
        (call.vertexCountPerInstance / 3U) * call.instanceCount, call.vertexCountPerInstance * call.instanceCount
      );
    } else {
      mList->DrawInstanced(call.vertexCountPerInstance, call.instanceCount, 0U, call.firstInstance);
      RecordDraw(
        (call.vertexCountPerInstance / 3U) * call.instanceCount, call.vertexCountPerInstance * call.instanceCount
      );
    }
    FinishDraw();

    // The effect draws that follow set their pipeline, tables, stencil
    // reference and index buffer each time, but not the root signature.
    mList->SetGraphicsRootSignature(mRootSignature.Get());
  }

  int DeviceD3D12::SettledVersionFor(
    GpuProgramD3D12& program,
    const GpuBindings& bindings
  )
  {
    if (effects::gSettledShaders == 0 || program.mSource == nullptr || bindings.constants == nullptr) {
      return -1;
    }
    using Made = GpuProgramD3D12::SettledVersion;
    for (std::size_t index = 0U; index < program.mSettledVersions.size(); ++index) {
      Made& made = *program.mSettledVersions[index];
      if (!made.counted && made.done.load(std::memory_order_acquire)) {
        made.counted = true;
        if (made.pipeline != nullptr || !made.pixel.empty()) {
          program.mSettled.SetFinished(index);
        }
      }
    }
    const std::span<const std::uint8_t> constants(
      static_cast<const std::uint8_t*>(bindings.constants), bindings.constantBytes
    );
    const int version = program.mSettled.Look(constants, mFrameCount);
    if (const int due = program.mSettled.TakeDue(); due >= 0) {
      const std::shared_ptr<Made> made = std::make_shared<Made>();
      program.mSettledVersions.push_back(made);
      const std::span<const effects::ConstantVector> vectors = program.mSettled.Vectors();
      const std::span<const effects::SettledScalar> scalars = program.mSettled.Scalars(static_cast<std::size_t>(due));
      const bool draws = program.mCompute == nullptr;
      ID3D12RootSignature* const root =
        (program.mDesc.writesTargets ? mGpuTargetRootSignatures
                                     : mGpuRootSignatures)[static_cast<int>(program.mDesc.sampler)]
          .Get();
      effects::RunOnShaderWorker([made,
                                  draws,
                                  source = program.mSource,
                                  buffer = program.mConstantBuffer,
                                  name = program.mName,
                                  entry = std::string(draws ? program.mDesc.pixelEntry : program.mDesc.computeEntry),
                                  vectors = std::vector<effects::ConstantVector>(vectors.begin(), vectors.end()),
                                  settled = std::vector<effects::SettledScalar>(scalars.begin(), scalars.end()),
                                  general = draws ? program.mPixelCode.size() : program.mComputeCode.size(),
                                  device = ComPtr<ID3D12Device>(mDevice),
                                  signature = ComPtr<ID3D12RootSignature>(root)] {
        const std::string written = effects::WriteSettled(*source, buffer, vectors, settled);
        std::vector<std::uint8_t> code = written.empty()
          ? std::vector<std::uint8_t>()
          : CompileSource(written, name.c_str(), entry.c_str(), draws ? L"ps_6_0" : L"cs_6_0");
        const std::size_t bytes = code.size();
        if (!code.empty() && draws) {
          made->pixel = std::move(code);
        } else if (!code.empty()) {
          D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
          pipeline.pRootSignature = signature.Get();
          pipeline.CS = {code.data(), code.size()};
          if (FAILED(device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&made->pipeline)))) {
            made->pipeline.Reset();
          }
        }
        scfa::Logf(
          "D3D12: GPU program %s with %zu settled constants: %s, %zu bytes instead of %zu",
          name.c_str(),
          settled.size(),
          (made->pipeline != nullptr || !made->pixel.empty()) ? "ready" : "failed",
          bytes,
          general
        );
        made->done.store(true, std::memory_order_release);
      });
    }
    return version;
  }

  ID3D12PipelineState* DeviceD3D12::SettledComputeFor(
    GpuProgramD3D12& program,
    const GpuBindings& bindings
  )
  {
    const int version = SettledVersionFor(program, bindings);
    return (version >= 0) ? program.mSettledVersions[static_cast<std::size_t>(version)]->pipeline.Get() : nullptr;
  }

  ID3D12PipelineState* DeviceD3D12::SettledDrawFor(
    GpuProgramD3D12& program,
    const GpuBindings& bindings
  )
  {
    const int version = SettledVersionFor(program, bindings);
    if (version < 0) {
      return nullptr;
    }
    using Draw = GpuProgramD3D12::SettledDraw;
    const std::size_t index = static_cast<std::size_t>(version);
    std::shared_ptr<Draw>& draw = program.mSettledDraws[{index, GpuDrawKey(program)}];
    if (draw != nullptr) {
      return draw->done.load(std::memory_order_acquire) ? draw->pipeline.Get() : nullptr;
    }
    draw = std::make_shared<Draw>();
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = GpuDrawDesc(program);
    effects::RunOnShaderWorker([draw,
                                desc,
                                version = program.mSettledVersions[index],
                                vertex = program.mVertexCode,
                                device = ComPtr<ID3D12Device>(mDevice),
                                signature = ComPtr<ID3D12RootSignature>(desc.pRootSignature)] {
      D3D12_GRAPHICS_PIPELINE_STATE_DESC settled = desc;
      settled.VS = {vertex.data(), vertex.size()};
      settled.PS = {version->pixel.data(), version->pixel.size()};
      if (FAILED(device->CreateGraphicsPipelineState(&settled, IID_PPV_ARGS(&draw->pipeline)))) {
        draw->pipeline.Reset();
      }
      draw->done.store(true, std::memory_order_release);
    });
    return nullptr;
  }

  void DeviceD3D12::DispatchGpuProgram(
    const GpuDispatch& dispatch
  )
  {
    auto* const program = static_cast<GpuProgramD3D12*>(dispatch.program);
    if (program == nullptr || program->mCompute == nullptr) {
      return;
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    D3D12_GPU_VIRTUAL_ADDRESS constants = 0U;
    D3D12_GPU_DESCRIPTOR_HANDLE readTable{};
    D3D12_GPU_DESCRIPTOR_HANDLE writeTable{};
    const bool targets = program->mDesc.writesTargets;
    PrepareGpuBindings(dispatch.bindings, true, targets, constants, readTable, writeTable);
    FlushBarriers();

    mList->SetComputeRootSignature(
      (targets ? mGpuTargetRootSignatures : mGpuRootSignatures)[static_cast<int>(program->mDesc.sampler)].Get()
    );
    ID3D12PipelineState* pipeline = program->mCompute.Get();
    if (ID3D12PipelineState* const settled = SettledComputeFor(*program, dispatch.bindings)) {
      pipeline = settled;
    }
    mList->SetPipelineState(pipeline);
    mList->SetComputeRootConstantBufferView(0U, constants);
    mList->SetComputeRootDescriptorTable(1U, readTable);
    mList->SetComputeRootDescriptorTable(2U, writeTable);
    BindRayRoot(true);
    MarkDraw(program->mName.c_str());
    mList->Dispatch(dispatch.groupsX, dispatch.groupsY, dispatch.groupsZ);
    FinishDraw();
    RecordStateChange();

    // What the dispatch wrote is complete before anything reads or writes it again.
    for (GpuBuffer* const written : dispatch.bindings.writeBuffers) {
      if (
        auto* const buffer = static_cast<GpuBufferD3D12*>(written); buffer != nullptr && buffer->WriteView().ptr != 0U
      ) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barrier.UAV.pResource = buffer->Resource().resource.Get();
        mPendingBarriers.push_back(barrier);
      }
    }
    FlushBarriers();
  }

  void DeviceD3D12::DispatchManyTextures(
    const GpuTextureDispatch& dispatch
  )
  {
    auto* const program = static_cast<GpuProgramD3D12*>(dispatch.program);
    if (program == nullptr || program->mCompute == nullptr || !program->mDesc.manyTextures) {
      return;
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    // The tables before the constants, and both before any barrier, as in PrepareGpuBindings.
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    const D3D12_GPU_DESCRIPTOR_HANDLE reads = AllocateTable(kGpuManyReads + kGpuManyWrites, cpu);
    const UINT increment = mFrames[mFrameIndex].views.Increment();
    D3D12_GPU_DESCRIPTOR_HANDLE writes = reads;
    writes.ptr += static_cast<UINT64>(kGpuManyReads) * increment;
    // One allocation for all blocks: a second one might hand the commands, and the first, to the GPU.
    std::uint32_t starts[kGpuManyConstants + 1U]{};
    for (std::uint32_t slot = 0U; slot < kGpuManyConstants; ++slot) {
      const std::uint32_t bytes = std::clamp(dispatch.constants[slot].bytes, 1U, kGpuMaxConstantBytes);
      starts[slot + 1U] = starts[slot] + ((bytes + 255U) & ~255U);
    }
    const d3d12::UploadAllocation constants =
      AllocateUpload(starts[kGpuManyConstants], D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    for (std::uint32_t slot = 0U; slot < kGpuManyConstants; ++slot) {
      if (const GpuTextureDispatch::Constants& block = dispatch.constants[slot]; block.data != nullptr) {
        const std::uint32_t bytes = std::min(block.bytes, kGpuMaxConstantBytes);
        std::memcpy(static_cast<std::uint8_t*>(constants.cpu) + starts[slot], block.data, bytes);
        RecordUpload(bytes);
      }
    }

    const auto place = [&](const D3D12_CPU_DESCRIPTOR_HANDLE view) {
      mDevice->CopyDescriptorsSimple(1U, cpu, view, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
      cpu.ptr += increment;
    };
    for (const GpuTextureDispatch::Read& read : dispatch.reads) {
      D3D12_CPU_DESCRIPTOR_HANDLE view = mNullViews[0];
      if (read.target != nullptr) {
        RenderTargetD3D12::Buffer& buffer = static_cast<RenderTargetD3D12*>(read.target)->Current();
        if (buffer.shaderResourceView.ptr != 0U) {
          view = buffer.shaderResourceView;
          Transition(buffer.resource, kTextureRead);
        }
      } else if (DepthStencilTarget* const source = read.boundDepth ? outputContext_.depthStencil.get() : read.depth) {
        auto* const depth = static_cast<DepthStencilTargetD3D12*>(source);
        if (depth->ShaderView().ptr != 0U) {
          view = depth->ShaderView();
          Transition(depth->Resource(), DepthReadState(*depth));
        }
      }
      place(view);
    }
    // Two levels of one target are one resource: its barrier goes before the dispatch once.
    std::array<d3d12::TrackedResource*, kGpuManyWrites> begun{};
    for (std::uint32_t slot = 0U; slot < kGpuManyWrites; ++slot) {
      const GpuTextureDispatch::Write& write = dispatch.writes[slot];
      D3D12_CPU_DESCRIPTOR_HANDLE view = mNullTargetView;
      if (write.target != nullptr) {
        RenderTargetD3D12::Buffer& buffer = static_cast<RenderTargetD3D12*>(write.target)->Current();
        if (write.level <= buffer.levelWriteViews.size() && buffer.writeView.ptr != 0U) {
          view = write.level == 0U ? buffer.writeView : buffer.levelWriteViews[write.level - 1U];
          if (!std::ranges::contains(begun, &buffer.resource)) {
            BeginTargetWrite(buffer.resource);
          }
          begun[slot] = &buffer.resource;
        }
      }
      place(view);
    }
    FlushBarriers();

    mList->SetComputeRootSignature(mGpuManyRootSignature.Get());
    mList->SetPipelineState(program->mCompute.Get());
    for (std::uint32_t slot = 0U; slot < kGpuManyConstants; ++slot) {
      mList->SetComputeRootConstantBufferView(slot, constants.gpu + starts[slot]);
    }
    mList->SetComputeRootDescriptorTable(kGpuManyConstants, reads);
    mList->SetComputeRootDescriptorTable(kGpuManyConstants + 1U, writes);
    MarkDraw(program->mName.c_str());
    mList->Dispatch(dispatch.groupsX, dispatch.groupsY, 1U);
    FinishDraw();
    RecordStateChange();
  }

  // ---------------------------------------------------------------------------
  // Coarser shading

  void DeviceD3D12::CreateShadingRates()
  {
    mRateTile = 0U;
    D3D12_FEATURE_DATA_D3D12_OPTIONS6 options{};
    if (
      FAILED(mDevice->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options, sizeof(options))) ||
      options.VariableShadingRateTier < D3D12_VARIABLE_SHADING_RATE_TIER_2 || options.ShadingRateImageTileSize == 0U ||
      FAILED(mRealList.As(&mRealList5))
    ) {
      return;
    }
    mRecorder.SetList5(mRealList5.Get());
    mRateTile = options.ShadingRateImageTileSize;
    mLargeRates = options.AdditionalShadingRatesSupported != FALSE;
    scfa::Logf(
      "D3D12: coarser shading by tiles of %u pixels available, blocks of %s", mRateTile, mLargeRates ? "4x4" : "2x2"
    );
  }

  void DeviceD3D12::ReleaseShadingRates() noexcept
  {
    mRecorder.Drain();
    mRecorder.SetList5(nullptr);
    mRealList5.Reset();
    mRateImage = d3d12::TrackedResource{};
    mRateImageX = 0U;
    mRateImageY = 0U;
    mRateTile = 0U;
    mLargeRates = false;
    mRatesReady = false;
    mCoarseShading = CoarseShading::Off;
  }

  std::uint32_t DeviceD3D12::GetShadingRateTile() const
  {
    return mRateTile;
  }

  void DeviceD3D12::SetShadingRates(
    GpuBuffer* const rates,
    const std::uint32_t tilesX,
    const std::uint32_t tilesY,
    const std::uint32_t rowBytes
  )
  {
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    SetCoarseShading(CoarseShading::Off);
    mRatesReady = false;
    if (
      mRateTile == 0U || rates == nullptr || tilesX == 0U || tilesY == 0U || rowBytes < tilesX ||
      rowBytes % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT != 0U
    ) {
      return;
    }
    if (mRateImage.resource == nullptr || mRateImageX < tilesX || mRateImageY < tilesY) {
      // It only grows: ren_RenderScaleFps changes the size drawn while playing.
      mRateImageX = std::max(mRateImageX, tilesX);
      mRateImageY = std::max(mRateImageY, tilesY);
      if (mRateImage.resource != nullptr) {
        Retire(std::move(mRateImage.resource));
      }
      mRateImage = d3d12::TrackedResource{};
      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = D3D12_HEAP_TYPE_DEFAULT;
      D3D12_RESOURCE_DESC desc{};
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Width = mRateImageX;
      desc.Height = mRateImageY;
      desc.DepthOrArraySize = 1U;
      desc.MipLevels = 1U;
      desc.Format = DXGI_FORMAT_R8_UINT;
      desc.SampleDesc.Count = 1U;
      if (
        FAILED(mDevice->CreateCommittedResource(
          &heap,
          D3D12_HEAP_FLAG_NONE,
          &desc,
          D3D12_RESOURCE_STATE_COPY_DEST,
          nullptr,
          IID_PPV_ARGS(&mRateImage.resource)
        ))
      ) {
        return; // every pixel is shaded, as without the image
      }
      mRateImage.state = D3D12_RESOURCE_STATE_COPY_DEST;
    }
    d3d12::TrackedResource& source = static_cast<GpuBufferD3D12*>(rates)->Resource();
    Transition(source, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(mRateImage, D3D12_RESOURCE_STATE_COPY_DEST);
    FlushBarriers();
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = source.resource.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    from.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8_UINT;
    from.PlacedFootprint.Footprint.Width = tilesX;
    from.PlacedFootprint.Footprint.Height = tilesY;
    from.PlacedFootprint.Footprint.Depth = 1U;
    from.PlacedFootprint.Footprint.RowPitch = rowBytes;
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = mRateImage.resource.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    mList->CopyTextureRegion(&to, 0U, 0U, 0U, &from, nullptr);
    Transition(mRateImage, D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE);
    FlushBarriers();
    mRatesReady = true;
  }

  void DeviceD3D12::SetCoarseShading(
    const CoarseShading how
  )
  {
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    const bool ready = how == CoarseShading::Drawn ? mRateTile != 0U : mRatesReady;
    const CoarseShading coarse = ready ? how : CoarseShading::Off;
    if (coarse == mCoarseShading) {
      return;
    }
    mCoarseShading = coarse;
    ApplyCoarseShading();
  }

  void DeviceD3D12::ApplyCoarseShading()
  {
    const bool image = mCoarseShading == CoarseShading::Pairs || mCoarseShading == CoarseShading::Tiles;
    mList->RSSetShadingRateImage(image ? mRateImage.resource.Get() : nullptr, mCoarseShading);
  }

  // ---------------------------------------------------------------------------
  // Timestamps

  void DeviceD3D12::BeginProfileRegion(
    const std::uint32_t region
  )
  {
    if ((mGpuFeatures & kGpuFeatureTimestamps) == 0U) {
      return;
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    ProfileFrame& frame = mProfileFrames[mProfileFrame];
    if (frame.pending) {
      // The GPU is kProfileFrames frames behind: this frame goes unmeasured.
      return;
    }
    const UINT base = mProfileFrame * 2U * (kMaxTimedRegionsPerFrame + 1U);
    if (!frame.open) {
      frame.open = true;
      frame.usedPairs = 1U;
      frame.regions.clear();
      mOpenRegions.clear();
      mList->EndQuery(mTimestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base);
    }
    if (frame.usedPairs > kMaxTimedRegionsPerFrame) {
      mOpenRegions.push_back(0xFFFFFFFFU);
      return;
    }
    const std::uint32_t pair = frame.usedPairs++;
    mList->EndQuery(mTimestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base + 2U * pair);
    mOpenRegions.push_back(static_cast<std::uint32_t>(frame.regions.size()));
    frame.regions.push_back(TimedRegion{region, pair});
  }

  void DeviceD3D12::EndProfileRegion(
    const std::uint32_t region
  )
  {
    static_cast<void>(region);
    if ((mGpuFeatures & kGpuFeatureTimestamps) == 0U) {
      return;
    }
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    ProfileFrame& frame = mProfileFrames[mProfileFrame];
    if (!frame.open || mOpenRegions.empty()) {
      return;
    }
    const std::uint32_t timed = mOpenRegions.back();
    mOpenRegions.pop_back();
    if (timed != 0xFFFFFFFFU) {
      const UINT base = mProfileFrame * 2U * (kMaxTimedRegionsPerFrame + 1U);
      mList->EndQuery(mTimestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base + 2U * frame.regions[timed].pair + 1U);
    }
  }

  void DeviceD3D12::EndProfileFrame()
  {
    if ((mGpuFeatures & kGpuFeatureTimestamps) == 0U) {
      return;
    }
    ProfileFrame& frame = mProfileFrames[mProfileFrame];
    if (frame.open) {
      const UINT base = mProfileFrame * 2U * (kMaxTimedRegionsPerFrame + 1U);
      mList->EndQuery(mTimestampHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base + 1U);
      mList->ResolveQueryData(
        mTimestampHeap.Get(),
        D3D12_QUERY_TYPE_TIMESTAMP,
        base,
        2U * frame.usedPairs,
        mTimestampReadback.Get(),
        static_cast<UINT64>(base) * sizeof(UINT64)
      );
      frame.open = false;
      frame.pending = true;
      frame.serial = RecordingSerial();
      mOpenRegions.clear();
      mProfileFrame = (mProfileFrame + 1U) % kProfileFrames;
    }
    CollectProfileFrames();
  }

  void DeviceD3D12::CollectProfileFrames()
  {
    const std::uint64_t completed = mFence->GetCompletedValue();
    RenderProfiler& profiler = RenderProfiler::Get();
    for (std::uint32_t index = 0U; index < kProfileFrames; ++index) {
      ProfileFrame& frame = mProfileFrames[index];
      if (!frame.pending || frame.serial > completed) {
        continue;
      }
      frame.pending = false;
      const UINT base = index * 2U * (kMaxTimedRegionsPerFrame + 1U);
      const D3D12_RANGE range{
        static_cast<SIZE_T>(base) * sizeof(UINT64), static_cast<SIZE_T>(base + 2U * frame.usedPairs) * sizeof(UINT64)
      };
      void* mapped = nullptr;
      if (FAILED(mTimestampReadback->Map(0U, &range, &mapped))) {
        continue;
      }
      const auto* const stamps = static_cast<const UINT64*>(mapped) + base;
      if (stamps[1] >= stamps[0]) {
        profiler.AddGpuFrameTime(static_cast<double>(stamps[1] - stamps[0]) * mTimestampToMilliseconds);
      }
      for (const TimedRegion& timed : frame.regions) {
        const UINT64 begin = stamps[2U * timed.pair];
        const UINT64 end = stamps[2U * timed.pair + 1U];
        if (end >= begin) {
          profiler.AddGpuTime(timed.region, static_cast<double>(end - begin) * mTimestampToMilliseconds);
        }
      }
      const D3D12_RANGE noWrite{0U, 0U};
      mTimestampReadback->Unmap(0U, &noWrite);
    }
  }
} // namespace scfa::gal
