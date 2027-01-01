// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the constants of the frame's ray-traced scene (moho/render/RayScene.h) on
// Direct3D 12 and Vulkan devices with inline ray queries (gal/RayTracing.h holds the scene). The water's traced
// reflections read them in the shader; ray-traced ambient occlusion and bounce light read them on the processor
// before their own passes. Sun shadows always come from the shadow map.

#include <cstdint>
#include <string_view>

namespace scfa::gal::effects
{
  /**
   * float4s in `scfa_RayShadows`:
   * [0..3] unused (zero);
   * [4] (1 when the frame has a ray-traced scene, else 0; unused; unused; unused);
   * [5], [6] unused (zero);
   * [7] (unused; how far straight down the traced ground's spacing and terrain tessellation's sinking can put a
   *     drawn point under it, which ren_RayAo and the bounce light read; unused; unused);
   * [8] ren_RayWaterReflections - 1 when the water traces its reflections, their reach in world units.
   */
  inline constexpr std::uint32_t kRayShadowVectors = 9U;
  inline constexpr std::string_view kRayShadowParameter = "scfa_RayShadows";

  struct RayShadowConstants
  {
    float vectors[kRayShadowVectors][4]{};
    std::uint64_t version = 0U;
  };

  /**
   * Written by the shadow renderer once per frame before the lit passes; read by the backends' BindPass.
   */
  extern RayShadowConstants gRayShadows;

  /**
   * Set by a Direct3D 12 or Vulkan device that has inline ray queries, when it is created (false for every
   * other device): the effect layer then gives the water effect its ray code.
   */
  extern bool gRayQueryShaders;

  /**
   * ren_RayTracing: -1 the device doesn't set ray tracing up (read when it is created; a phone or tablet starts
   * with it, moho::render::DecideRayTracing), 0 decide from the device's class, 1 set it up where the device can.
   */
  extern int gRayTracing;

  [[nodiscard]] inline bool RayTracingWanted() noexcept
  {
    return gRayTracing >= 0;
  }

  /**
   * The declaration the effect layer adds to the water effect when the device traces rays.
   */
  [[nodiscard]] std::string_view RayShadowDeclaration() noexcept;
} // namespace scfa::gal::effects
