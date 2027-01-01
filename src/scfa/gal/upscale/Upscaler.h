// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113, docs/graphics/ARCHITECTURE.md, "3D resolution and its upscalers"):
// what makes a view's full picture from the one that was drawn, whoever's work it is. Called once a view and frame.

#include "scfa/gal/Matrix.h"
#include "scfa/view/ScreenSpaces.h"

namespace scfa::gal
{
  class DepthStencilTarget;
  class Device;
  class GpuBuffer;
  class RenderTarget;

  /**
   * @brief Where the units that moved are now and were a frame ago: a list for each square of the view
   * (moho/render/UnitMotionGrid.h).
   */
  struct UpscaleMovers
  {
    GpuBuffer* units = nullptr;
    GpuBuffer* tiles = nullptr;
    int columns = 0; // squares in a row; 0 when nothing moved
    int square = 0;  // pixels a side
  };

  /**
   * @brief One view of one frame. Lengths are pixels; the camera is the view's own, without this frame's offset.
   */
  struct UpscaleInput
  {
    RenderTarget& colour;                // the world, drawn into `drawn`
    view::Area drawn{};                  // as large as `view` where nothing is enlarged
    view::Area view{};                   // the part of the picture to make
    DepthStencilTarget* depth = nullptr; // none: the one that is bound
    view::Area depthDrawn{};             // the view's part of `depth`
    UpscaleMovers movers{};
    float jitter[2]{}; // this frame's offset in drawn pixels, x right and y down
    Matrix viewProjection{};
    Matrix inverseViewProjection{}; // relative to the eye
    float eye[3]{};
    float shadedBlocks = 0.0f; // marks a ground whose pixels were shaded in blocks (moho/render/SnowBlocks.h)
    bool draws = true;         // the picture is drawn into the bound target; else `Picture` or `Draw` give it
  };

  /**
   * @brief One view's upscaler, which owns what it keeps of the view's last frames.
   */
  class Upscaler
  {
  public:
    Upscaler() = default;
    Upscaler(const Upscaler&) = delete;
    Upscaler& operator=(const Upscaler&) = delete;
    virtual ~Upscaler() = default;

    /**
     * @brief Makes the view's picture. False: it was not made, and the input is as it was.
     */
    [[nodiscard]] virtual bool Upscale(const UpscaleInput& input) = 0;

    /**
     * @brief The texture that holds the last picture, at its place in the window; none where only `Draw` has it.
     */
    [[nodiscard]] virtual RenderTarget* Picture() const noexcept = 0;

    /**
     * @brief Draws the last picture into the bound target.
     */
    virtual void Draw(const view::Area& view) = 0;

    /**
     * @brief The camera jumped, or a frame was not shown: the last frames are another picture.
     */
    virtual void Forget() noexcept = 0;
  };
} // namespace scfa::gal
