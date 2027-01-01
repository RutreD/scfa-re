// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the builds of a tracing kernel (AmbientOcclusionShader.h's AoCS,
// BounceLightShader.h's BounceCS): one for each set of points it can trace and each choice of the switches that leave
// work out of it without a change to the picture. Made when a view first needs one.

#include <cstdint>
#include <map>
#include <memory>
#include <string>

namespace scfa::gal
{
  class Device;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  /**
   * The points a kernel traces: every second pixel, ren_RayPoints' grid, or that grid into ren_LightLayer's layer.
   */
  enum class RayKernelPoints : std::uint32_t
  {
    EverySecond,
    Grid,
    Layer,
  };

  /**
   * Work a kernel leaves out, as bits.
   */
  enum RayKernelCut : std::uint32_t
  {
    kRayCutRoofs = 1U << 0U,    // ren_RayRoofs: rays that can meet nothing
    kRayCutReadOnce = 1U << 1U, // ren_AoReadOnce: a second read of the depths around a point
    kRayCutCloser = 1U << 2U,   // ren_RayRoofsCloser, with kRayCutRoofs: more of those rays, by a second look
  };

  class RayKernels
  {
  public:
    /**
     * The build of `source`'s entry `entry` for `points` with the `cuts` of RayKernelCut, or without them where that
     * one can't be made; null when neither can. `name` names it in logs.
     */
    [[nodiscard]] scfa::gal::GpuProgram* For(
      scfa::gal::Device& device,
      const char* name,
      const char* source,
      const char* entry,
      RayKernelPoints points,
      std::uint32_t cuts
    );

  private:
    std::map<std::uint32_t, std::shared_ptr<scfa::gal::GpuProgram>> mBuilds; // null: tried, can't be made
  };

  /**
   * A kernel's text for `points` and `cuts`: the defines and helpers `source` needs in front of it.
   */
  [[nodiscard]] std::string RayKernelSource(const char* source, RayKernelPoints points, std::uint32_t cuts);
} // namespace moho
