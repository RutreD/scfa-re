// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the Vulkan side of the GPU-driven gal
// interfaces (scfa/gal/GpuDriven.h) and of the render profiler's GPU timestamps.
// The work itself is done by DeviceVulkan's GPU-driven members
// (GpuDrivenVulkan.cpp); these are the objects they hand out.
//
// Binding model (GpuDriven.h) as Vulkan sees it: one descriptor set, compiled
// by DXC with -fvk-b-shift 0, -fvk-t-shift 1, -fvk-u-shift 7, -fvk-s-shift 9:
//   0      b0, a uniform buffer in the upload ring
//   1..4   t0..t3, storage buffers
//   5..6   t4..t5, sampled images
//   7..8   u0..u1, storage buffers
//   9      s0, the program's sampler
// Compute programs that write targets (GpuProgramDesc::writesTargets) have a second set, set 1, in a pipeline layout
// of their own: storage images 0 and 1 for u2 and u3.
// Programs with many textures (GpuProgramDesc::manyTextures) have one set and layout of their own, compiled with
// shifts 0, 2, 14 and 23 for b, t, u and s, and with storage images whose format the code need not name:
//   0..1    b0..b1     2..13   t0..t11, sampled images     14..22  u0..u8, storage images     23..24  s0..s1

#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "VulkanCore.h"
#include "scfa/gal/GpuDriven.h"

namespace scfa::gal
{
  class DeviceVulkan;

  class GpuBufferVulkan final : public GpuBuffer
  {
  public:
    GpuBufferVulkan(DeviceVulkan& device, const GpuBufferDesc& desc);
    ~GpuBufferVulkan() override;

    [[nodiscard]] vulkan::TrackedBuffer& Buffer() noexcept
    {
      return mBuffer;
    }

  private:
    vulkan::TrackedBuffer mBuffer;
  };

  class GpuProgramVulkan final : public GpuProgram
  {
  public:
    GpuProgramVulkan() = default;
    ~GpuProgramVulkan() override;

    GpuProgramDesc mDesc{}; // the render state (source pointers are not kept)
    std::string mName;
    std::string mVertexEntry;
    std::string mPixelEntry;
    std::string mComputeEntry;
    VkShaderModule mVertex = VK_NULL_HANDLE;
    VkShaderModule mPixel = VK_NULL_HANDLE;
    VkShaderModule mCompute = VK_NULL_HANDLE;
    VkPipeline mComputePipeline = VK_NULL_HANDLE;
    /**
     * Draw pipelines by colour format, depth format and - for inheritDepthStencil programs - the engine's depth-stencil
     * state and stencil reference at the draw (else 0).
     */
    std::map<std::tuple<VkFormat, VkFormat, std::uint64_t>, VkPipeline> mPipelines;
  };
} // namespace scfa::gal
