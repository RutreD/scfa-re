// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_TaaMotion`): finds the units of the view that moved since the last frame
// (`MeshInstance::lastPosition`) and hands them to the temporal anti-aliasing's shader (UnitMotionGrid.h).

#include <cstdint>

#include "moho/render/GpuArrayStream.h"
#include "moho/render/UnitMotionGrid.h"
#include "scfa/gal/Matrix.h"

namespace scfa::gal
{
  class GpuBuffer;
} // namespace scfa::gal

namespace moho
{
  class MeshRenderer;

  class UnitMotion
  {
  public:
    struct Buffers
    {
      scfa::gal::GpuBuffer* units = nullptr;
      scfa::gal::GpuBuffer* tiles = nullptr;
      int columns = 0; ///< squares in a row; 0 when no unit moved
    };

    /**
     * Lists the moving units of the batch in `meshes`, for a view of `width` by `height` pixels.
     */
    void Collect(
      const MeshRenderer& meshes,
      const scfa::gal::Matrix& viewProjection,
      const float (&eye)[3],
      int width,
      int height
    );

    /**
     * Forgets this frame's units.
     */
    void Drop() noexcept
    {
      mAny = false;
    }

    /**
     * The lists on the graphics card; a single empty unit when none moved. Null when the device can't hold them.
     */
    [[nodiscard]] Buffers Upload();

    /**
     * The picture now shows every unit where it is in this frame.
     */
    void EndFrame() noexcept;

    /**
     * Forgets the buffers (a new device).
     */
    void Reset() noexcept;

  private:
    UnitMotionGrid mGrid;
    GpuArrayStream mUnits{"TemporalAAUnits", sizeof(MovingUnitRows)};
    GpuArrayStream mTiles{"TemporalAAUnitTiles", sizeof(std::uint32_t)};
    std::uint32_t mShownFrame = 0U; // the frame (MeshInstance::sFrameSerial) of the last picture
    bool mAny = false;
  };
} // namespace moho
