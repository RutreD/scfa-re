// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/RayKernels.h"

#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/render/LightLayerShader.h"
#include "moho/render/RayPointsShader.h"
#include "moho/render/RayRoofsShader.h"

namespace moho
{
  std::string RayKernelSource(
    const char* const source,
    const RayKernelPoints points,
    const std::uint32_t cuts
  )
  {
    std::string text = "#define SCFA_RAY_QUERY 1\n";
    if (points != RayKernelPoints::EverySecond) {
      text += "#define SCFA_RAY_POINTS 1\n";
    }
    if (points == RayKernelPoints::Layer) {
      text += "#define SCFA_LIGHT_LAYER 1\n";
    }
    if ((cuts & kRayCutRoofs) != 0U) {
      text += "#define SCFA_RAY_ROOFS 1\n";
      if ((cuts & kRayCutCloser) != 0U) {
        text += "#define SCFA_RAY_ROOFS_CLOSER 1\n";
      }
    }
    if ((cuts & kRayCutReadOnce) != 0U) {
      text += "#define SCFA_AO_READ_ONCE 1\n";
    }
    if (points != RayKernelPoints::EverySecond) {
      text += kRayPointsShaderHelpers;
    }
    if (points == RayKernelPoints::Layer) {
      text += kLightLayerShaderHelpers;
    }
    if ((cuts & kRayCutRoofs) != 0U) {
      text += kRayRoofsShaderHelpers;
    }
    return text + source;
  }

  scfa::gal::GpuProgram* RayKernels::For(
    scfa::gal::Device& device,
    const char* const name,
    const char* const source,
    const char* const entry,
    const RayKernelPoints points,
    const std::uint32_t cuts
  )
  {
    const auto [build, isNew] = mBuilds.try_emplace(static_cast<std::uint32_t>(points) << 8U | cuts);
    if (isNew) {
      constexpr const char* kPoints[] = {"", "Points", "Layer"};
      const std::string text = RayKernelSource(source, points, cuts);
      const std::string fullName = std::string(name) + kPoints[static_cast<std::uint32_t>(points)] +
        (cuts != 0U ? "Cut" + std::to_string(cuts) : std::string());
      scfa::gal::GpuProgramDesc compute{};
      compute.name = fullName.c_str();
      compute.source = text.c_str();
      compute.sourceBytes = text.size();
      compute.computeEntry = entry;
      build->second = device.CreateGpuProgram(compute);
    }
    if (build->second == nullptr && cuts != 0U) {
      return For(device, name, source, entry, points, 0U);
    }
    return build->second.get();
  }
} // namespace moho
