// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include <memory>
#include "scfa/gal/DepthStencilTarget.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/backends/common/RenderScale.h"

namespace scfa::gal
{
  class Device;

  /**
   * Added in our engine implementation: the render-scale pass on any backend that has the GPU-driven programs
   * (`kGpuFeatureVertexPulling`: Direct3D 11, 12 and Vulkan; docs/graphics/RENDERER_BACKENDS.md, "Render scale").
   *
   * Written against the public `Device` calls only (`CreateRenderTarget`, `ClearTarget`, `SetViewport`,
   * `CreateGpuProgram`, `DrawGpuProgram`), so one implementation serves all three. It owns the colour and depth target
   * the world is drawn into (the colour target is sampled by the upscale, the depth target is created sampled so the
   * passes that read the bound depth (ren_Ao, the lights) can still read it) and the upscale programs; `Resolve` draws
   * one view's rectangle of the scaled colour target into the head's back buffer.
   */
  class RenderScalePass
  {
  public:
    [[nodiscard]] static RenderScalePass& Instance();

    /**
     * ren_RenderScaleFast's program, made once for the device: false when it can't be made (the usual passes stay).
     */
    bool PrepareFastScale(Device& device);

    /**
     * Makes head `head`'s scaled targets for a window of `windowWidth` x `windowHeight` pixels at `factor` (recreated
     * when the size changes). Color, Depth, Width and Height are that head's from then on.
     */
    bool
    Prepare(Device& device, std::uint32_t head, std::uint32_t windowWidth, std::uint32_t windowHeight, float factor);

    [[nodiscard]] const std::shared_ptr<RenderTarget>& Color() const noexcept
    {
      return mHeads[mHead].color;
    }
    [[nodiscard]] const std::shared_ptr<DepthStencilTarget>& Depth() const noexcept
    {
      return mHeads[mHead].depth;
    }
    [[nodiscard]] std::uint32_t Width() const noexcept
    {
      return mHeads[mHead].width;
    }
    [[nodiscard]] std::uint32_t Height() const noexcept
    {
      return mHeads[mHead].height;
    }

    /**
     * Upscales `source` (texels of the scaled colour target) into `dest` (pixels of head `head`'s back buffer), then
     * sharpens when `sharpness` > 0. A `source` larger than `dest` is averaged into it instead, without sharpening. The
     * engine's bound targets and viewport are put back.
     * @param fast In PrepareFastScale's one pass, which grades the picture by `grade` too; the usual passes don't.
     */
    bool Resolve(
      Device& device,
      std::uint32_t head,
      const RenderScaleRect& source,
      const RenderScaleRect& dest,
      float sharpness,
      bool fast = false,
      const ColourGradeValues& grade = {}
    );

    /**
     * The same for a picture that lies in another texture, of head `head`'s size: a world that another upscaler was to
     * enlarge and did not.
     */
    bool Enlarge(
      Device& device,
      std::uint32_t head,
      RenderTarget& colour,
      const RenderScaleRect& source,
      const RenderScaleRect& dest,
      float sharpness
    );

    /**
     * Frees the targets and programs (a device reset or exit, or the scale turned off).
     */
    void Release();

    /**
     * Frees only the targets of head `head` (its scale turned off; the programs stay compiled).
     */
    void ReleaseTargets(std::uint32_t head);

    [[nodiscard]] std::uint32_t ResolvesDrawn() const noexcept
    {
      return mResolves;
    }

  private:
    /**
     * One head's targets; the two are drawn in turn.
     */
    struct HeadTargets
    {
      std::shared_ptr<RenderTarget> color;
      std::shared_ptr<DepthStencilTarget> depth;
      std::shared_ptr<RenderTarget> middle; ///< the upscaled image before sharpening, back buffer sized
      std::uint32_t width = 0U;
      std::uint32_t height = 0U;
      std::uint32_t windowWidth = 0U;
      std::uint32_t windowHeight = 0U;
      std::uint32_t middleWidth = 0U;
      std::uint32_t middleHeight = 0U;
      std::uint32_t failedWidth = 0U; ///< the size the device had no targets for, 0 for none
      std::uint32_t failedHeight = 0U;
    };

    [[nodiscard]] static std::shared_ptr<GpuProgram>
    MakeProgram(Device& device, const char* name, const char* pixelEntry);
    bool EnsureProgram(Device& device);
    /**
     * Draws `source` of `colour` into `dest` of head `head`'s back buffer.
     */
    bool DrawView(
      Device& device,
      std::uint32_t head,
      RenderTarget& colour,
      const RenderScaleRect& source,
      const RenderScaleRect& dest,
      float sharpness,
      bool fast,
      const ColourGradeValues& grade
    );
    /**
     * The program for a world larger than its view, made for the first one: a smaller world never needs it.
     */
    bool EnsureShrink(Device& device);

    Device* mDevice = nullptr;
    std::shared_ptr<GpuProgram> mUpscale;
    std::shared_ptr<GpuProgram> mShrink; ///< for a world drawn larger than its view
    std::shared_ptr<GpuProgram> mSharpen;
    std::shared_ptr<GpuProgram> mFast; ///< ren_RenderScaleFast's one pass
    bool mFastTried = false;
    bool mShrinkTried = false;
    HeadTargets mHeads[2];    ///< each display's own: two of different sizes would make them anew every frame
    std::uint32_t mHead = 0U; ///< the one prepared last
    std::uint32_t mResolves = 0U;
    bool mFailed = false;
    bool mLoggedRefusal = false;
  };
} // namespace scfa::gal
