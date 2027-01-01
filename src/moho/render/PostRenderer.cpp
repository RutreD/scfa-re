// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/PostRenderer.h"

#include <algorithm>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/Head.hpp"
#include "moho/console/CConCommand.h"
#include "moho/render/PostShader.h"

namespace moho
{
  float ren_Sharpen = 0.5f;
  int ren_Grade = 1;
  float ren_GradeVibrance = 0.25f;
  float ren_GradeContrast = 0.15f;
  float ren_GradeColour = 0.85f;
  int ren_OutputDirect = 1;

  namespace
  {
    /**
     * PostShader.h's `Size` and `Params`.
     */
    void FillConstants(
      float (&constants)[12],
      const int width,
      const int height
    )
    {
      const scfa::gal::ColourGradeValues grade = REN_ColourGrade();
      constants[0] = 1.0f / static_cast<float>(width);
      constants[1] = 1.0f / static_cast<float>(height);
      constants[2] = static_cast<float>(width);
      constants[3] = static_cast<float>(height);
      constants[4] = ren_Sharpen > 0.0f ? std::min(ren_Sharpen, 1.0f) : -1.0f;
      constants[5] = grade.vibrance;
      constants[6] = grade.contrast;
      constants[7] = grade.film;
    }

    /**
     * The pass over the copy; `direct` (ren_OutputDirect): alpha too, as the head has none of the picture yet.
     */
    [[nodiscard]] std::shared_ptr<scfa::gal::GpuProgram> MakeProgram(
      scfa::gal::Device& device,
      const char* const name,
      const bool direct
    )
    {
      const std::string source = std::string(direct ? "#define POST_DIRECT 1\n" : "") + kPostShaderSource;
      scfa::gal::GpuProgramDesc desc{};
      desc.name = name;
      desc.source = source.c_str();
      desc.sourceBytes = source.size();
      desc.vertexEntry = "PostVS";
      desc.pixelEntry = "PostPS";
      desc.blend = scfa::gal::GpuBlend::Opaque;
      desc.colorWriteMask = direct ? 0x0FU : 0x07U; // alpha is the glow amount the bloom pass reads
      desc.depthTest = false;
      desc.depthWrite = false;
      desc.cullBackFaces = false;
      desc.sampler = scfa::gal::GpuSampler::LinearClamp;
      return device.CreateGpuProgram(desc);
    }
  } // namespace

  TConVar<int> gTConVar_ren_OutputDirect(
    "ren_OutputDirect",
    "1 (the default) hands the picture from the anti-aliasing (ren_Taa, or FXAA) to sharpening and grading, and with "
    "ren_Taa from the HDR tone curve to the anti-aliasing, without copying the window's picture; 0 copies it before "
    "each.",
    &ren_OutputDirect
  );

  TConVar<float> gTConVar_ren_Sharpen(
    "ren_Sharpen",
    "Contrast-adaptive sharpening of the world views on Direct3D 11, 12 and Vulkan, 0 to 1 (0.5 by default); 0 off.",
    &ren_Sharpen
  );

  TConVar<int> gTConVar_ren_Grade(
    "ren_Grade",
    "Colour grade of the world views on Direct3D 11, 12 and Vulkan (vibrance and a gentle contrast curve): 1 (the "
    "default) on, 2 film (calmer colours, see ren_GradeColour), 0 off.",
    &ren_Grade
  );

  TConVar<float> gTConVar_ren_GradeColour(
    "ren_GradeColour",
    "Colour kept by the film grade (ren_Grade 2), 0.01 to 1.5 (0.85 by default): below 1 calmer, like a photograph.",
    &ren_GradeColour
  );

  TConVar<float> gTConVar_ren_GradeVibrance(
    "ren_GradeVibrance",
    "Saturation added to dull colours by ren_Grade (0.25 by default); strong colours such as team colours change "
    "little.",
    &ren_GradeVibrance
  );

  TConVar<float> gTConVar_ren_GradeContrast(
    "ren_GradeContrast",
    "Share of an S-curve mixed in by ren_Grade, 0 to 1 (0.15 by default): darker shadows, brighter highlights.",
    &ren_GradeContrast
  );

  scfa::gal::ColourGradeValues REN_ColourGrade() noexcept
  {
    return scfa::gal::ColourGradeFor(ren_Grade, ren_GradeVibrance, ren_GradeContrast, ren_GradeColour);
  }

  PostRenderer& PostRenderer::Get()
  {
    static PostRenderer sRenderer;
    return sRenderer;
  }

  bool PostRenderer::IsActive()
  {
    if (ren_Sharpen <= 0.0f && ren_Grade == 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = PostRenderer();
      mDevice = device;
      scfa::gal::DeviceContext* const context = device->GetDeviceContext();
      const bool modern = context != nullptr &&
        (context->mDeviceType == scfa::gal::DeviceApi::Direct3D11 ||
         context->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
         context->mDeviceType == scfa::gal::DeviceApi::Vulkan);
      if (modern && (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U) {
        mProgram = MakeProgram(*device, "Post", false);
      }
      mSupported = mProgram != nullptr;
      mDirectProgram = mSupported ? MakeProgram(*device, "PostDirect", true) : nullptr;
      if (mSupported) {
        scfa::Logf(
          "Post: sharpening and grading available on this renderer (ren_Sharpen %.2f, ren_Grade %d)",
          ren_Sharpen,
          ren_Grade
        );
      }
    }
    return mSupported;
  }

  void PostRenderer::Render(
    scfa::gal::RenderTarget& copy,
    const int width,
    const int height
  )
  {
    if (!mSupported || width <= 0 || height <= 0) {
      return;
    }
    float constants[12] = {};
    FillConstants(constants, width, height);
    scfa::gal::GpuDrawCall draw{};
    draw.program = mProgram.get();
    draw.bindings.constants = constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.targets[0] = &copy;
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }

  bool PostRenderer::TakesDirect()
  {
    return ren_OutputDirect != 0 && IsActive() && mDirectProgram != nullptr;
  }

  void PostRenderer::RenderDirect(
    scfa::gal::RenderTarget& copy,
    const int view[4],
    const int width,
    const int height
  )
  {
    if (mDirectProgram == nullptr || width <= 0 || height <= 0) {
      return;
    }
    float constants[12] = {};
    FillConstants(constants, width, height);
    constants[8] = (static_cast<float>(view[0]) + 0.5f) * constants[0];
    constants[9] = (static_cast<float>(view[1]) + 0.5f) * constants[1];
    constants[10] = (static_cast<float>(view[0] + view[2]) - 0.5f) * constants[0];
    constants[11] = (static_cast<float>(view[1] + view[3]) - 0.5f) * constants[1];
    scfa::gal::GpuDrawCall draw{};
    draw.program = mDirectProgram.get();
    draw.bindings.constants = constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.targets[0] = &copy;
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
