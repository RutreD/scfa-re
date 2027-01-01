// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Added in our engine implementation (`ren_RayBounce`): one bounce of diffuse light by ray (BounceLightShader.h).
// Grass, sunlit cliffs and buildings light what stands next to them in their own colour. Needs the ray-traced scene
// (ren_RayTracing) on Direct3D 12 or Vulkan with ray queries; off by default.

#include <cstdint>

#include <memory>

#include "moho/render/RayKernels.h"
#include "moho/render/RayPoints.h"

namespace scfa::gal
{
  class Device;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;

  extern int ren_RayBounce;

  class BounceLight
  {
  public:
    [[nodiscard]] static BounceLight& Get();

    /**
     * `ren_RayBounce` is on, the device traces rays, the programs built, and the ray-traced scene was published this
     * frame (ren_RayTracing).
     */
    [[nodiscard]] bool IsActive();

    /**
     * Brightens the bound colour target over the view at (`x`, `y`), `width` by `height` by the light the scene around
     * each point bounces onto it. `frame` is the colour so far: a copy of it (`frameIsCopy`), or the bound target
     * itself, which only the compute pass reads; then no lamps are put over it (LightLayer::NeedsFrameCopy).
     */
    void Render(
      const GeomCamera3& camera,
      scfa::gal::RenderTarget& frame,
      bool frameIsCopy,
      float waterLevel,
      int x,
      int y,
      int width,
      int height
    );

    /**
     * This light goes into the light layer (ren_LightLayer) when its call comes with another effect's.
     */
    [[nodiscard]] bool JoinsLayer();

  private:
    /**
     * Traces into the light layer and draws it, the lamps included; false when no other effect's light is in it.
     */
    [[nodiscard]] bool RenderInLayer(
      const GeomCamera3& camera,
      scfa::gal::RenderTarget& frame,
      bool frameIsCopy,
      float waterLevel,
      int x,
      int y,
      int width,
      int height
    );

    /**
     * The pass that brings a coarser grid's points (ren_RayPoints) to the frame, made when a view first needs it.
     */
    [[nodiscard]] bool PreparePointComposite();

    /**
     * The kernel for `points`, without the rays and reads the switches leave out; null when it can't be made.
     */
    [[nodiscard]] scfa::gal::GpuProgram* KernelFor(RayKernelPoints points);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mComposite;
    RayPointBuffer mTerms;
    RayKernels mKernels;
    std::shared_ptr<scfa::gal::GpuProgram> mPointComposite;
    bool mPointCompositeTried = false;
    RayPointBuffer mPointTerms;
    RayPointLog mPointLog;
    std::uint32_t mPointFrame = 0U;
  };
} // namespace moho
