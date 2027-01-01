// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuProgram;
  class RenderTarget;

  /**
   * Added in our engine implementation (issue #879): the last pass of a frame whose head draws a picture of another
   * size than its window (Head::mFitted). It draws the finished picture on its area of the window's image
   * (scfa::view::ScreenSpaces), and black beside it.
   *
   * A picture that is enlarged goes through a Catmull-Rom filter, held within the four pixels around each place, so
   * that text stays sharp and gets no halo. One that is made smaller is the mean of the pixels under each of the
   * window's, so that no thin line comes and goes.
   *
   * Written against the public `Device` calls, as RenderScalePass is: one source for every backend with GPU programs.
   * The device owns it, and with it the programs.
   */
  class FitPass
  {
  public:
    /**
     * Whether the device can draw it: Direct3D 12 and Vulkan always, Direct3D 11 from feature level 11.0 on.
     */
    [[nodiscard]] static bool Supported(const Device& device);

    /**
     * Makes the programs, once. Throws a scfa::gal::Error when they can't be made: the window would stay black.
     */
    void Prepare(Device& device);

    /**
     * Draws `picture` into `window`. The engine's bound targets and viewport are put back.
     */
    void Draw(Device& device, RenderTarget& picture, const std::shared_ptr<RenderTarget>& window) const;

    /**
     * `Draw` for a head whose picture is finished before the frame is (Device::FitHead).
     */
    void
    DrawEarly(Device& device, std::size_t head, RenderTarget& picture, const std::shared_ptr<RenderTarget>& window);

    /**
     * `Draw` at Present, unless `DrawEarly` did it in this frame.
     */
    void DrawLast(Device& device, std::size_t head, RenderTarget& picture, const std::shared_ptr<RenderTarget>& window);

    void Release() noexcept;

  private:
    std::uint32_t mDrawnEarly = 0; // a bit for each head
    std::shared_ptr<GpuProgram> mLarger;
    std::shared_ptr<GpuProgram> mSmaller;
  };
} // namespace scfa::gal
