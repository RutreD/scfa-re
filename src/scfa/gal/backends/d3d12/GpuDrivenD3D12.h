// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the Direct3D 12 side of the GPU-driven
// gal interfaces (scfa/gal/GpuDriven.h) and of the render profiler's GPU
// timestamps. The work itself is done by DeviceD3D12's GPU-driven members
// (GpuDrivenD3D12.cpp); these are the objects they hand out.
//
// Binding model (GpuDriven.h) as Direct3D 12 sees it: one root signature per
// GpuSampler - a root CBV at b0, a table of six SRVs (t0..t3 buffers, t4..t5
// textures), a table of two UAVs (u0..u1) and the sampler as a static sampler
// at s0 - shared by draw and compute programs. Compute programs that write
// targets (GpuProgramDesc::writesTargets) have another one per GpuSampler, whose
// UAV table has four: u0..u1 and the targets at u2..u3. Programs with many textures
// (GpuProgramDesc::manyTextures) have one for all of them: root CBVs at b0..b1, a
// table of twelve SRVs, one of nine UAVs, and both samplers of GpuTextureDispatch.

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

#include "D3D12Core.h"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/effects/SettledConstants.h"

namespace scfa::gal
{
  class DeviceD3D12;

  class GpuBufferD3D12 final : public GpuBuffer
  {
  public:
    GpuBufferD3D12(DeviceD3D12& device, const GpuBufferDesc& desc);
    ~GpuBufferD3D12() override;

    [[nodiscard]] d3d12::TrackedResource& Resource() noexcept
    {
      return mResource;
    }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE ShaderView() const noexcept
    {
      return mShaderView;
    }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE WriteView() const noexcept
    {
      return mWriteView;
    }
    [[nodiscard]] std::uint64_t ByteWidth() const noexcept
    {
      return mByteWidth;
    }
    /**
     * A streamed buffer's mapping (GpuBufferDesc::cpuStreamed), null for the rest.
     */
    [[nodiscard]] std::uint8_t* Mapped() const noexcept
    {
      return mMapped;
    }

  private:
    d3d12::TrackedResource mResource;
    std::uint8_t* mMapped = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE mShaderView{};
    D3D12_CPU_DESCRIPTOR_HANDLE mWriteView{};
    std::uint64_t mByteWidth = 0U;
  };

  class GpuProgramD3D12 final : public GpuProgram
  {
  public:
    GpuProgramD3D12() = default;
    ~GpuProgramD3D12() override;

    /**
     * Added in our engine implementation (ren_SettledShaders): keeps the source, and which constants the code reads.
     */
    void PrepareSettling(const GpuProgramDesc& desc, const std::vector<std::uint8_t>& code);

    GpuProgramDesc mDesc{}; // the render state (source pointers are not kept)
    std::string mName;
    std::vector<std::uint8_t> mVertexCode;
    std::vector<std::uint8_t> mPixelCode;
    std::vector<std::uint8_t> mComputeCode;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> mCompute;
    /**
     * Added in our engine implementation (ren_SettledShaders): what makes a program's versions with settled constants,
     * and those versions. A worker fills one in, then says so.
     */
    struct SettledVersion
    {
      std::atomic<bool> done{false};
      bool counted = false;                                 // mSettled knows
      std::vector<std::uint8_t> pixel;                      // a draw program's
      Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline; // a compute program's
    };
    struct SettledDraw
    {
      std::atomic<bool> done{false};
      Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
    };
    using DrawKey = std::tuple<DXGI_FORMAT, DXGI_FORMAT, std::uint64_t>;
    std::shared_ptr<const std::string> mSource;
    std::string mConstantBuffer;
    effects::SettledChoice mSettled;
    std::vector<std::shared_ptr<SettledVersion>> mSettledVersions;
    std::map<std::pair<std::size_t, DrawKey>, std::shared_ptr<SettledDraw>> mSettledDraws;
    /**
     * Draw pipelines by render-target format, depth format and - for inheritDepthStencil programs - the engine's
     * depth-stencil state at the draw (DepthStencilDesc::PackedKey, else 0).
     */
    std::map<DrawKey, Microsoft::WRL::ComPtr<ID3D12PipelineState>> mPipelines;
  };
} // namespace scfa::gal
