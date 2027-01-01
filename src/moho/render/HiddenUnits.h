// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>
#include <vector>

#include "moho/render/HiddenUnitsCover.h"

namespace scfa::gal
{
  class Device;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  class CD3DDepthStencil;
  class CD3DRenderTarget;
  class CHeightField;
  struct GeomCamera3;

  /**
   * `ren_HiddenUnits`: 0 off, 1 an outline, 2 an outline over a darkened shape (the default).
   */
  extern int ren_HiddenUnits;

  /**
   * Added in our engine implementation (`ren_HiddenUnits`): units standing behind a hill or a cliff show through the
   * ground as an outline (level 1) or an outlined dark shape (level 2, the default), on Direct3D 11, 12 and Vulkan.
   * Options > Video > Units Behind Terrain sets it.
   *
   * The shapes are painted on the ground right after the terrain is drawn, so everything drawn later (units and trees
   * in front of the hill, water, effects, the fog of war) covers them as it covers the ground.
   */
  class HiddenUnits
  {
  public:
    [[nodiscard]] static HiddenUnits& Get();

    /**
     * On for this frame: the switch asks for it, and the renderer and the program allow it.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Paints the hidden units of the view at (`x`, `y`), `width` by `height`, into `head`. Called with the terrain
     * drawn and of the meshes only the depth written ahead of it (ren_MeshDepthAhead), and with the mesh renderer's
     * batch made for `camera`; the head and the view's viewport are bound again when it returns. `field` is the map's
     * ground, which tells a buried part from a hidden unit.
     */
    void Render(const GeomCamera3& camera, CHeightField& field, int head, int x, int y, int width, int height);

    /**
     * The device's targets go (a reset, a new size): made again when next wanted.
     */
    void ReleaseTargets();

  private:
    /**
     * Which units of a view are asked next whether the ground hides them.
     */
    struct ViewRound
    {
      int head;
      int x;
      int y;
      HiddenUnitsRound round;
    };

    [[nodiscard]] bool EnsureTargets(int width, int height);
    [[nodiscard]] HiddenUnitsRound& RoundOf(int head, int x, int y);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<CD3DRenderTarget> mUnitDepth; // clip-space z of the nearest unit, 0 where there is none
    std::shared_ptr<CD3DDepthStencil> mDepth;     // the depth that pass tests against
    int mWidth = 0;
    int mHeight = 0;
    std::vector<ViewRound> mRounds;
  };
} // namespace moho
