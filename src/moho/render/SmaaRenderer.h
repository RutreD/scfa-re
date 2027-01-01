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
  /**
   * Added in our engine implementation (`ren_Fxaa 2`): SMAA 1x over the finished world views on Direct3D 11, 12 and
   * Vulkan, as the second algorithm behind the Anti-aliasing option. It hosts like FxaaRenderer (the view's head copy
   * in, the view's rectangle of the head out) and adds the two working targets of the edge and blend-weight passes,
   * made at the size of the copy.
   */
  class SmaaRenderer
  {
  public:
    [[nodiscard]] static SmaaRenderer& Get();

    /**
     * On for this frame: `ren_Fxaa` is 2, and the renderer and the programs allow it.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Draws the anti-aliased image of `copy` (a copy of the bound colour target) into the bound colour target over the
     * current viewport, colour only. The bound targets and the viewport are the same on return.
     */
    void Render(scfa::gal::RenderTarget& copy, int width, int height);

    /**
     * Frees the working targets and programs (a device reset or exit).
     */
    void Release();

  private:
    bool EnsureTargets(int width, int height);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    bool mFailed = false;
    int mWidth = 0;
    int mHeight = 0;
    std::shared_ptr<scfa::gal::GpuProgram> mEdges;
    std::shared_ptr<scfa::gal::GpuProgram> mWeights;
    std::shared_ptr<scfa::gal::GpuProgram> mBlend;
    std::shared_ptr<scfa::gal::RenderTarget> mEdgeTarget;
    std::shared_ptr<scfa::gal::RenderTarget> mWeightTarget;
  };
} // namespace moho
