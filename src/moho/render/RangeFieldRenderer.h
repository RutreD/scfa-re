// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_RangeOnePass`): a world view's range rings drawn together. RangeRenderer
// hands over each batch of rings instead of drawing its volumes and full-screen stencil passes; at the end one compute
// pass reads the ground's depth and finds the pixels every batch colours (RangeFieldShader.h, RangeField.h), and one
// draw colours them.

#include <cstdint>
#include <memory>

#include "moho/render/GpuArrayStream.h"
#include "moho/render/RangeField.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;

  extern int ren_RangeOnePass;

  /**
   * A world view as it lies in the target its depth was drawn into.
   */
  struct RangeFieldView
  {
    const GeomCamera3* camera = nullptr; ///< the one the depth was drawn with
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
  };

  class RangeFieldRenderer
  {
  public:
    [[nodiscard]] static RangeFieldRenderer& Get();

    /**
     * `ren_RangeOnePass` allows it here and the backend reads the bound depth (built on first use). Automatic (-1) is
     * Direct3D 12 alone: on Vulkan the pass costs more than the volumes.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Until Draw, RenderRingBatch adds its rings to Field().
     */
    void Begin()
    {
      mField.Begin();
      mCollecting = true;
    }
    /**
     * What was added stays for a later Draw, and RenderRingBatch draws its volumes again.
     */
    void Keep() noexcept
    {
      mCollecting = false;
    }
    /**
     * Whether what was added is worth the pass over `bounds`; if not, forgets it, and the volumes are to be drawn.
     */
    [[nodiscard]] bool Worthwhile(const RangeFieldBounds& bounds);

    [[nodiscard]] bool Collecting() const noexcept
    {
      return mCollecting;
    }
    [[nodiscard]] RangeField& Field() noexcept
    {
      return mField;
    }

    /**
     * Draws what was added: over `bounds` of the ground, whose rings reach from `lowest` to `highest`.
     */
    void Draw(const RangeFieldView& view, const RangeFieldBounds& bounds, float lowest, float highest);

  private:
    [[nodiscard]] bool PrepareTargets(std::uint32_t pixels, std::uint32_t tiles);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    bool mFasterHere = false; // measured faster than the volumes on this backend
    bool mCollecting = false;
    RangeField mField;
    std::vector<float> mColors;
    std::shared_ptr<scfa::gal::GpuProgram> mClear;
    std::shared_ptr<scfa::gal::GpuProgram> mFind;
    std::shared_ptr<scfa::gal::GpuProgram> mTiles;
    std::shared_ptr<scfa::gal::GpuBuffer> mPixels;
    std::shared_ptr<scfa::gal::GpuBuffer> mArgs;
    std::uint32_t mPixelCapacity = 0u;
    GpuArrayStream mCellStream{"RangeFieldCells", sizeof(std::uint32_t)};
    GpuArrayStream mRingStream{"RangeFieldRings", sizeof(RangeFieldRing)};
    GpuArrayStream mColorStream{"RangeFieldColors", 4u * sizeof(float)};
  };
} // namespace moho
