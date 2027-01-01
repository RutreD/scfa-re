// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>

#include "scfa/gal/backends/common/ColourGrade.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  extern float ren_Sharpen;
  extern int ren_Grade;
  extern float ren_GradeVibrance;
  extern float ren_GradeContrast;
  extern float ren_GradeColour;
  extern int ren_OutputDirect;

  /**
   * The grade the console asks for (`ren_Grade` and its values), as the shaders take it.
   */
  [[nodiscard]] scfa::gal::ColourGradeValues REN_ColourGrade() noexcept;

  /**
   * Added in our engine implementation (`ren_Sharpen`, `ren_Grade`): contrast-adaptive sharpening and a
   * mild colour grade over the finished world views on Direct3D 11, 12 and Vulkan, after the
   * anti-aliasing and before the interface, in one pass. On by default; Options > Video > Sharpening and
   * Colour grading set them.
   */
  class PostRenderer
  {
  public:
    [[nodiscard]] static PostRenderer& Get();

    /**
     * On for this frame: a switch asks for it, and the renderer and the program allow it.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Draws the sharpened and graded image of `copy` (a copy of the bound colour target, `width`
     * by `height`) into the bound colour target over the current viewport, colour only.
     */
    void Render(scfa::gal::RenderTarget& copy, int width, int height);

    /**
     * ren_OutputDirect: whether `RenderDirect` draws this frame.
     */
    [[nodiscard]] bool TakesDirect();

    /**
     * `Render` for a view (origin, size) whose picture is only in `copy` and not in the bound target: writes the glow
     * amount too and reads nothing beside the view.
     */
    void RenderDirect(scfa::gal::RenderTarget& copy, const int view[4], int width, int height);

  private:
    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mDirectProgram;
  };
} // namespace moho
