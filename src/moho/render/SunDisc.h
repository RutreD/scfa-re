// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <memory>

#include "moho/math/VMatrix4.h"
#include "moho/render/SunDiscMath.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  class IWldTerrainRes;
  struct GeomCamera3;

  extern int ren_SunDisc;

  /**
   * Added in our engine implementation (`ren_SunDisc`): a sun with a corona and a halo in the sky, by night the moon,
   * where the camera can see it (SunDiscMath.h). The land, the units and the clouds in front hide it, and weather takes
   * it away. The computed sky draws the disc itself, the classic dome gets it from here, and the glow is the same for
   * both. Direct3D 12 and Vulkan.
   */
  class SunDisc
  {
  public:
    /**
     * The disc of this view, for the sky that draws it.
     */
    struct Placed
    {
      sundisc::Triple direction{};
      float radius = 0.0f; // radians
      float slope = 0.0f;  // what to add to a direction's height (its sine) for the air its light came through
      float shown = 0.0f;  // how much of it the hour and the weather leave, 0 to 1
      bool moon = false;
    };

    [[nodiscard]] static SunDisc& Get();

    /**
     * How far the clouds open round the disc, 0 to 1 (ren_SunDiscGap).
     */
    [[nodiscard]] static float CloudGap() noexcept;

    /**
     * Places the disc for the view that is about to draw its sky into the bound targets, at (`x`, `y`).
     */
    void BeginView(const GeomCamera3& camera, const IWldTerrainRes& terrain, int x, int y, int width, int height);

    /**
     * The view draws no sky, so nothing of the sun either.
     */
    void Leave() noexcept
    {
      mOn = false;
    }

    /**
     * Where the disc is, or null while this has nothing to do with the sky.
     */
    [[nodiscard]] const Placed* Now() const noexcept
    {
      return mOn ? &mPlaced : nullptr;
    }

    /**
     * The disc on the classic dome. Call it after the dome's colours, before the sky's decals and cloud layers.
     */
    void RenderDisc();

    /**
     * The corona and the halo over the sky that is left open. Call it once per view after everything that writes
     * depth, and after the fog.
     */
    void RenderGlow();

  private:
    /**
     * The shader's cbuffer (SunDiscShader.h).
     */
    struct Constants
    {
      VMatrix4 viewProjection;
      std::array<float, 4> viewRect;
      std::array<float, 4> disc;
      std::array<float, 4> discLook;
      std::array<float, 4> discLight;
      std::array<float, 4> corona;
      std::array<float, 4> halo;
      std::array<float, 4> reach;
    };

    [[nodiscard]] bool IsActive();

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    bool mOn = false;
    bool mOnDome = false; // the classic dome drew this view's disc
    Placed mPlaced;
    Constants mConstants{};
    std::shared_ptr<scfa::gal::GpuProgram> mSunProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mMoonProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mShareProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mGlowProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mShare; // one element: how much of the disc is open to the sky
  };
} // namespace moho
