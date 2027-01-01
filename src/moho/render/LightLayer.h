// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_LightLayer`): the light that ray-traced ambient light (ren_RayAo), the lamps
// (ren_DynamicLights) and bounce light (ren_RayBounce) add to a view, kept in one buffer of points and put on the frame
// by one full-size pass instead of one each. The points are those of ren_RayPoints: about as many at 3840x2160 as at
// 1920x1080, each with the surface it lies on (LightLayerShader.h).
//
// The three effects are drawn by three calls of the view, in that order. The last one that runs draws the layer
// (LightLayerPlan.h); the earlier ones write their points and leave the frame alone. An effect without another beside
// it draws itself as it does with the switch off, and so does ambient light that isn't traced.

#include <cstdint>

#include <memory>

#include "moho/render/LightLayerPlan.h"
#include "moho/render/RayPoints.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;

  extern int ren_LightLayer;
  extern int ren_LightCopySkip;
  extern int ren_LightLayerQuads;
  extern int ren_LightFuse;
  extern int ren_LightOpenShared;

  class LightLayer
  {
  public:
    [[nodiscard]] static LightLayer& Get();

    /**
     * `ren_LightLayer` is on, the device traces rays and the layer's programs built.
     */
    [[nodiscard]] bool Wanted();

    /**
     * Traced ambient light of the view at (`x`, `y`): the points to write when a later call draws them, on Grid().
     * Null when nothing joins it: it draws itself.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* TakeAmbient(const GeomCamera3& camera, int x, int y, int width, int height);

    /**
     * Asked where the view decides on the lamps: they wait for the bounce call, which draws them.
     */
    [[nodiscard]] bool LampsWait();

    /**
     * Asked before the bounce call: it needs a copy of the frame. False when it can read the bound target itself, as
     * no lamp's light is put over the frame by it (ren_LightCopySkip).
     */
    [[nodiscard]] bool NeedsFrameCopy(const GeomCamera3& camera, int width, int height);

    /**
     * The bounce call came. True when it has light of the earlier calls to draw.
     */
    [[nodiscard]] bool BounceCame();

    /**
     * Asked after the ambient light's call: a later call of the view draws the layer, as far as it can know.
     */
    [[nodiscard]] bool WillDraw();

    /**
     * Ambient light is in the layer and not on the frame yet.
     */
    [[nodiscard]] bool HoldsAmbient() const noexcept
    {
      return mPass.HoldsAmbient();
    }

    /**
     * The view's points for the lamps, their surfaces written first when ambient light didn't; null without memory.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* TakeLamps(const GeomCamera3& camera, int x, int y, int width, int height);

    /**
     * The view's three calls are over: draws light that waited for a call that didn't come.
     */
    void EndView(const GeomCamera3& camera, int x, int y, int width, int height);

    /**
     * Nothing of the view is left to draw.
     */
    void Release() noexcept
    {
      mPass.Finish();
    }

    /**
     * The points of the view the layer holds.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* Points() const noexcept
    {
      return mPoints;
    }

    [[nodiscard]] const RayPointGrid& Grid() const noexcept
    {
      return mGrid;
    }

    /**
     * Puts the layer on the bound colour target. `frame`, a copy of it, is needed only with lamps in the layer; without
     * one their light is left out. `lampsFollow`: their own pass comes after it, so the clouds' shadows, which lie on
     * all light, wait for a draw after both.
     */
    void Draw(
      const GeomCamera3& camera,
      int x,
      int y,
      int width,
      int height,
      scfa::gal::RenderTarget* frame,
      bool lampsFollow = false
    );

  private:
    /**
     * The bounce call comes after this one, as far as the layer can know.
     */
    [[nodiscard]] bool BounceFollows();

    /**
     * The view's grid and a buffer for its points.
     */
    [[nodiscard]] bool Start(const GeomCamera3& camera, int x, int y, int width, int height);

    /**
     * ren_LightFuse: finds the cells without light, for a draw with these constants; null when it can't.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* FindOpenCells(const void* constants, std::uint32_t constantBytes, bool floats);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mSurface;
    std::shared_ptr<scfa::gal::GpuProgram> mFactor;
    std::shared_ptr<scfa::gal::GpuProgram> mOver;
    std::shared_ptr<scfa::gal::GpuProgram> mFactorInQuads; // ren_LightLayerQuads: the two with the points read once
    std::shared_ptr<scfa::gal::GpuProgram> mOverInQuads;
    /**
     * ren_LightFuse: which cells between the points no light reaches, and the four above that ask it and take the
     * clouds' shadows along
     */
    std::shared_ptr<scfa::gal::GpuProgram> mOpen;
    std::shared_ptr<scfa::gal::GpuProgram> mOpenShared; // ren_LightOpenShared: the same cells, shared reads
    std::shared_ptr<scfa::gal::GpuProgram> mFactorFused;
    std::shared_ptr<scfa::gal::GpuProgram> mOverFused;
    std::shared_ptr<scfa::gal::GpuProgram> mFactorFusedInQuads;
    std::shared_ptr<scfa::gal::GpuProgram> mOverFusedInQuads;
    RayPointBuffer mOpenCells;
    LightLayerPass mPass;
    RayPointGrid mGrid;
    RayPointBuffer mBuffer;
    scfa::gal::GpuBuffer* mPoints = nullptr;
    RayPointLog mLog;
    std::uint32_t mFrame = 0U;
  };
} // namespace moho
