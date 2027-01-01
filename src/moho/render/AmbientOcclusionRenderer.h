// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include <memory>

#include "moho/render/AoEveryOther.h"
#include "moho/render/AoOpenTiles.h"
#include "moho/render/RayKernels.h"
#include "moho/render/RayPoints.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;
  class Shadow;

  extern int ren_Ao;
  extern int ren_RayAo;
  extern int ren_AoEveryOther;
  extern int ren_AoOpenTiles;

  /**
   * Added in our engine implementation (`ren_AmbientOcclusion`, `ren_Ao`): ambient occlusion, the darkening in
   * creases, under units and where terrain meets them, from the depth of terrain and the opaque meshes, in one frame
   * slot (after the opaque meshes, before effects and water). At most one occlusion kernel runs at a time:
   *  - Standard: this renderer's compute kernel, with contact shadows and terrain shadows (Direct3D 12 and Vulkan; it
   * reads the bound depth target, `GpuBindings::readBoundDepth`);
   *  - Low, Medium, High: GTAO (AmbientOcclusion.h, scfa::gal::AmbientOcclusionPass; Direct3D 11 too), after which the
   * compute pass only adds the contact and terrain shadows;
   *  - with a ray-traced scene this frame, the traced occlusion (`ren_RayAo`) in the compute pass.
   * Direct3D 9 keeps the original look.
   */
  class AmbientOcclusionRenderer
  {
  public:
    [[nodiscard]] static AmbientOcclusionRenderer& Get();

    /**
     * The option is not Off and the device has an occlusion kernel (the compute one, or GTAO's GPU programs).
     */
    [[nodiscard]] bool IsActive();

    /**
     * The first and the last thing of a drawn frame: a view's points last until the frame after (ren_AoEveryOther).
     */
    void BeginFrame();
    void EndFrame() noexcept
    {
      mFrames.End();
    }

    /**
     * What the views' last frames left is gone, as the device is.
     */
    void ForgetFrames() noexcept;

    /**
     * Darkens the bound colour target over the view at (`x`, `y`), `width` by `height` pixels, by the occlusion the
     * bound depth shows.
     */
    void
    Render(const GeomCamera3& camera, int x, int y, int width, int height, float shadowReach, const Shadow* shadow);

  private:
    /**
     * Re-bakes terrain shadows when the map's heightfield or the sun changed; false when there are none.
     */
    [[nodiscard]] bool PrepareTerrainShadows(const float sun[3]);

    /**
     * `ren_AoProbe`: the standard kernel as the measurement wants it, made when first asked for; null: as ever.
     */
    [[nodiscard]] scfa::gal::GpuProgram* Probe();

    /**
     * A view's last frame (ren_AoEveryOther) and the two buffers its points take turns in.
     */
    struct View
    {
      AoHistory history;
      RayPointBuffer points[2];
    };

    /**
     * The place `camera`'s view has, or one no view used last; null when others hold them all.
     */
    [[nodiscard]] View* ViewOf(const void* camera) noexcept;

    /**
     * The kernel that works out every other point, made when first asked for; null when it can't be.
     */
    [[nodiscard]] scfa::gal::GpuProgram* EveryOther();

    /**
     * ren_AoOpenTiles: that kernel, or the one for all points, with the marks; null when it can't be made.
     */
    [[nodiscard]] scfa::gal::GpuProgram* Marking(bool everyOther);

    /**
     * ren_AoOpenTiles: the blur over the marked parts of a view alone; null when it can't be made.
     */
    [[nodiscard]] scfa::gal::GpuProgram* TileComposite(bool inQuads);

    /**
     * The pass that brings a coarser grid's points (ren_RayPoints) to the frame, made when a view first needs it.
     */
    [[nodiscard]] bool PreparePointComposite();

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    bool mGtaoPossible = false; // the GPU programs GTAO draws with exist (Direct3D 11, 12, Vulkan)
    std::shared_ptr<scfa::gal::GpuProgram> mCompute;
    std::shared_ptr<scfa::gal::GpuProgram> mProbes[2];
    bool mProbeTried[2] = {};
    std::string mRaySource; // the compute source, with SCFA_RAY_QUERY defined where the device traces rays (ren_RayAo)
    std::shared_ptr<scfa::gal::GpuProgram> mBake;
    std::shared_ptr<scfa::gal::GpuBuffer> mHeights;
    std::shared_ptr<scfa::gal::GpuBuffer> mTerrainShadow;
    const void* mBakedField = nullptr;
    std::uint64_t mBakedRevision = 0U;
    std::chrono::steady_clock::time_point mBakedAt{};
    float mBakedSun[3]{};
    std::int32_t mFieldWidth = 0;
    std::int32_t mFieldHeight = 0;
    std::uint32_t mShadowCellSize = 1U;
    std::uint32_t mShadowAcross = 0U;
    std::uint32_t mShadowDown = 0U;
    std::shared_ptr<scfa::gal::GpuProgram> mComposite;
    std::shared_ptr<scfa::gal::GpuProgram> mQuadComposite; // the same with a quarter of the reads (ren_AoQuads)
    RayPointBuffer mTerms;
    std::shared_ptr<scfa::gal::GpuProgram> mEveryOther;
    bool mEveryOtherTried = false;
    std::shared_ptr<scfa::gal::GpuProgram> mMarking[2];        // for all points, and for every other one
    std::shared_ptr<scfa::gal::GpuProgram> mTileComposites[2]; // each pixel by itself, and as mQuadComposite
    bool mMarkingTried[2] = {};
    bool mTileCompositesTried[2] = {};
    AoMarkCount mMarks;
    AoFrameCount mFrames;
    View mViews[2];      // a screen split in two; a third view works out all its points
    RayKernels mKernels; // the traced occlusion's
    std::shared_ptr<scfa::gal::GpuProgram> mPointComposite;
    bool mPointCompositeTried = false;
    RayPointBuffer mPointTerms;
    RayPointLog mPointLog;
    std::uint32_t mPointFrame = 0U;
  };
} // namespace moho
