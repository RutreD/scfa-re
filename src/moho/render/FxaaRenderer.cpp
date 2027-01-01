// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/FxaaRenderer.h"

#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/Head.hpp"
#include "moho/console/CConCommand.h"
#include "moho/render/FxaaShader.h"
#include "moho/render/QuadShare.h"
#include "platform/PlatformDefines.h"

namespace moho
{
  int ren_Fxaa = 1;
  int ren_FxaaQuads = SCFA_PLATFORM_ANDROID != 0 ? 0 : 1; // not timed on a phone's card

  TConVar<int> gTConVar_ren_Fxaa(
    "ren_Fxaa",
    "Anti-aliasing of the world views (Direct3D 11, 12 and Vulkan, which have no multisampled back buffer): 0 off, 1 "
    "(the default) FXAA, 2 SMAA 1x (a lightweight form, three passes). -1, the old automatic setting a saved option "
    "may still hold, means FXAA.",
    &ren_Fxaa
  );
  TConVar<int> gTConVar_ren_FxaaQuads(
    "ren_FxaaQuads",
    "FXAA (ren_Fxaa 1): 1 (the default, but 0 on Android) the four pixels of a block share the reads that tell "
    "whether a pixel lies at an edge, 0 each does all five itself. The picture is the same.",
    &ren_FxaaQuads
  );

  namespace
  {
    [[nodiscard]] std::shared_ptr<scfa::gal::GpuProgram> MakeProgram(
      scfa::gal::Device& device,
      const char* const name,
      const std::string& source,
      const bool whole
    )
    {
      scfa::gal::GpuProgramDesc desc{};
      desc.name = name;
      desc.source = source.c_str();
      desc.sourceBytes = source.size();
      desc.vertexEntry = "FxaaVS";
      desc.pixelEntry = "FxaaPS";
      desc.blend = scfa::gal::GpuBlend::Opaque;
      desc.colorWriteMask = whole ? 0x0FU : 0x07U; // alpha is the glow amount the bloom pass reads
      desc.depthTest = false;
      desc.depthWrite = false;
      desc.cullBackFaces = false;
      desc.sampler = scfa::gal::GpuSampler::LinearClamp;
      return device.CreateGpuProgram(desc);
    }
  } // namespace

  FxaaRenderer& FxaaRenderer::Get()
  {
    static FxaaRenderer sRenderer;
    return sRenderer;
  }

  bool FxaaRenderer::IsActive()
  {
    if (ren_Fxaa == 0 || ren_Fxaa == 2) { // 2 is SMAA (SmaaRenderer)
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = FxaaRenderer();
      mDevice = device;
      scfa::gal::DeviceContext* const context = device->GetDeviceContext();
      const bool modern = context != nullptr &&
        (context->mDeviceType == scfa::gal::DeviceApi::Direct3D11 ||
         context->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
         context->mDeviceType == scfa::gal::DeviceApi::Vulkan);
      if (modern && (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U) {
        mProgram = MakeProgram(*device, "Fxaa", kFxaaShaderSource, false);
        mWholeProgram = MakeProgram(*device, "FxaaWhole", kFxaaShaderSource, true);
      }
      mSupported = mProgram != nullptr;
      if (mSupported) {
        scfa::Logf("FXAA: available on this renderer (ren_Fxaa %d)", ren_Fxaa);
      }
    }
    return mSupported;
  }

  void FxaaRenderer::Render(
    scfa::gal::RenderTarget& copy,
    const int width,
    const int height
  )
  {
    Draw(false, copy, width, height);
  }

  void FxaaRenderer::RenderWhole(
    scfa::gal::RenderTarget& picture,
    const int width,
    const int height
  )
  {
    Draw(true, picture, width, height);
  }

  scfa::gal::GpuProgram* FxaaRenderer::QuadProgram(
    const bool whole
  )
  {
    D3DVIEWPORT9 view{};
    mDevice->GetViewport(&view);
    if (ren_FxaaQuads == 0 || !QuadsShareSamples(static_cast<int>(view.X), static_cast<int>(view.Y), 2, 0, 0)) {
      return nullptr;
    }
    if (!mQuadsTried[whole]) {
      mQuadsTried[whole] = true;
      mQuadPrograms[whole] = MakeProgram(
        *mDevice,
        whole ? "FxaaWholeInQuads" : "FxaaInQuads",
        std::string("#define FXAA_QUADS 1\n") + kQuadShareShaderHelpers + kFxaaShaderSource,
        whole
      );
    }
    return mQuadPrograms[whole].get();
  }

  void FxaaRenderer::Draw(
    const bool whole,
    scfa::gal::RenderTarget& picture,
    const int width,
    const int height
  )
  {
    scfa::gal::GpuProgram* program = whole ? mWholeProgram.get() : mProgram.get();
    if (!mSupported || program == nullptr || width <= 0 || height <= 0) {
      return;
    }
    if (scfa::gal::GpuProgram* const quads = QuadProgram(whole); quads != nullptr) {
      program = quads;
    }
    const float constants[4] = {
      1.0f / static_cast<float>(width),
      1.0f / static_cast<float>(height),
      static_cast<float>(width),
      static_cast<float>(height),
    };
    scfa::gal::GpuDrawCall draw{};
    draw.program = program;
    draw.bindings.constants = constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.targets[0] = &picture;
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
