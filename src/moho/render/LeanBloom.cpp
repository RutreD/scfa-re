// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/LeanBloom.h"

#include <algorithm>
#include <string>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/console/CConCommand.h"
#include "moho/render/GlassBlur.h"
#include "moho/render/LeanBloomShader.h"
#include "moho/render/QuadShare.h"

namespace moho
{
  extern float ren_BloomBlurKernelScale;
  extern float ren_BloomGlowCopyScale;

  int ren_BloomLean = 2;

  TConVar<int> gTConVar_ren_BloomLean(
    "ren_BloomLean",
    "The bloom on Direct3D 11, 12 and Vulkan with less work: 1 takes the glowing parts from the window's picture "
    "without "
    "a copy and blurs with 4 reads a pixel in place of 7, 2 (the default) also adds it and ren_BloomWide to the "
    "picture in one "
    "pass, 0 draws every pass of frame.fx.",
    &ren_BloomLean
  );

  LeanBloom& LeanBloom::Get()
  {
    static LeanBloom sBloom;
    return sBloom;
  }

  bool LeanBloom::IsActive()
  {
    if (ren_BloomLean <= 0 || !mFrameKnown) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      mDevice = device;
      mExtract.reset();
      mBlur.reset();
      scfa::gal::DeviceContext* const context = device->GetDeviceContext();
      const bool modern = context != nullptr &&
        (context->mDeviceType == scfa::gal::DeviceApi::Direct3D11 ||
         context->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
         context->mDeviceType == scfa::gal::DeviceApi::Vulkan);
      if (modern && (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U) {
        scfa::gal::GpuProgramDesc desc{};
        const std::string source = std::string(kQuadShareShaderHelpers) + leanbloom::kShaderSource;
        desc.source = source.c_str();
        desc.sourceBytes = source.size();
        desc.vertexEntry = "LeanVS";
        desc.blend = scfa::gal::GpuBlend::Opaque;
        desc.colorWriteMask = 0x0FU;
        desc.depthTest = false;
        desc.depthWrite = false;
        desc.cullBackFaces = false;
        desc.sampler = scfa::gal::GpuSampler::LinearClamp;
        desc.name = "BloomLeanExtract";
        desc.pixelEntry = "LeanExtractPS";
        mExtract = device->CreateGpuProgram(desc);
        desc.name = "BloomLeanBlur";
        desc.pixelEntry = "LeanBlurPS";
        mBlur = device->CreateGpuProgram(desc);
      }
    }
    return mExtract != nullptr && mBlur != nullptr;
  }

  bool LeanBloom::JoinsWide()
  {
    return ren_BloomLean >= 2 && IsActive();
  }

  void LeanBloom::Draw(
    scfa::gal::GpuProgram* const program,
    scfa::gal::RenderTarget& source,
    const float (&constants)[12]
  )
  {
    scfa::gal::GpuDrawCall draw{};
    draw.program = program;
    draw.bindings.constants = constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.targets[0] = &source;
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }

  void LeanBloom::Extract(
    scfa::gal::RenderTarget& head,
    const int width,
    const int height,
    const float amount
  )
  {
    const float constants[12] = {
      1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height), 0.0f, 0.0f, ren_BloomGlowCopyScale, amount
    };
    Draw(mExtract.get(), head, constants);
  }

  void LeanBloom::Blur(
    scfa::gal::RenderTarget& glow,
    const int width,
    const int height,
    const bool down
  )
  {
    float constants[12] = {
      1.0f / static_cast<float>(width),
      1.0f / static_cast<float>(height),
      down ? 1.0f : 0.0f,
      0.0f,
      0.0f,
      0.0f,
      ren_BloomBlurKernelScale
    };
    std::ranges::transform(glass::kFrameBlurWeights, constants + 8, [](const double weight) {
      return static_cast<float>(weight);
    });
    Draw(mBlur.get(), glow, constants);
  }
} // namespace moho
