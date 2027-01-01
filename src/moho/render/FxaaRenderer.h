// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  extern int ren_Fxaa;
  extern int ren_FxaaQuads;

  /**
   * Added in our engine implementation (`ren_Fxaa`): anti-aliasing of the finished world views on Direct3D 11, 12 and
   * Vulkan, which have no multisampled back buffer and so ignored the Anti-Aliasing option until now. 0 off, 1 FXAA
   * (this class, on by default), 2 SMAA 1x (SmaaRenderer); Options > Video > Anti-aliasing sets it.
   */
  class FxaaRenderer
  {
  public:
    [[nodiscard]] static FxaaRenderer& Get();

    /**
     * On for this frame: `ren_Fxaa`, the renderer and the program allow it.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Whether RenderWhole can be used.
     */
    [[nodiscard]] bool RendersWhole() const
    {
      return mSupported && mWholeProgram != nullptr;
    }

    /**
     * Draws the anti-aliased image of `copy` (a copy of the bound colour target, `width` by `height`)
     * into the bound colour target over the current viewport, colour only.
     */
    void Render(scfa::gal::RenderTarget& copy, int width, int height);

    /**
     * The same into a target that holds no picture yet: the glow in the alpha of `picture` goes along.
     */
    void RenderWhole(scfa::gal::RenderTarget& picture, int width, int height);

  private:
    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mWholeProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mQuadPrograms[2]; // ren_FxaaQuads, for Render and RenderWhole, on first use
    bool mQuadsTried[2] = {};

    /**
     * ren_FxaaQuads: the program that shares a block's reads, or null where the view or the switch rules it out.
     */
    [[nodiscard]] scfa::gal::GpuProgram* QuadProgram(bool whole);

    void Draw(bool whole, scfa::gal::RenderTarget& picture, int width, int height);
  };
} // namespace moho
