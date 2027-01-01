// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/RayPoints.h"

#include <algorithm>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/console/CConCommand.h"
#include "moho/render/RenderScale.h"
#include "moho/render/TemporalAA.h"
#include "moho/render/camera/GeomCamera3.h"

namespace moho
{
  /**
   * Added in our engine implementation (ren_RayPoints): see RayPoints.h.
   */
  int ren_RayPoints = 1;
  int ren_RayPointsMax = static_cast<int>(kRayPointsFullHd);

  namespace
  {
    TConVar<int> gTConVar_ren_RayPoints(
      "ren_RayPoints",
      "ren_RayAo and ren_RayBounce: 1 (the default) a view larger than 1920x1080 traces about as many points as that "
      "one does (every 4th pixel each way at 3840x2160), brought to every pixel by the surface each point lies on; 0 "
      "every 2nd pixel at any size, as before; 2 as 1, and with ren_Taa the points take four places in turn, which its "
      "blending averages.",
      &ren_RayPoints
    );
    TConVar<int> gTConVar_ren_RayPointsMax(
      "ren_RayPointsMax",
      "ren_RayPoints: about how many points each pass traces at most (518400, the default, is every 2nd pixel of "
      "1920x1080, and the least; 921600 is every 3rd pixel of 3840x2160).",
      &ren_RayPointsMax
    );

    /**
     * Frames a buffer is kept after its last use: a switch tried back and forth doesn't make it anew each time.
     */
    constexpr std::uint32_t kRestFrames = 240U;
    /**
     * View sizes RayPointLog remembers: more than the views of a screen, fewer than a dragged window goes through.
     */
    constexpr std::size_t kLoggedSizes = 16U;
  } // namespace

  RayPointGrid REN_RayPointGrid(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height,
    const std::uint32_t frame
  )
  {
    RayPointGrid grid{};
    const auto across = static_cast<std::uint32_t>(std::max(width, 1));
    const auto down = static_cast<std::uint32_t>(std::max(height, 1));
    if (ren_RayPoints > 0) {
      grid.step = RayPointStep(
        across, down, std::max(static_cast<std::uint32_t>(std::max(ren_RayPointsMax, 0)), kRayPointsFullHd)
      );
    }
    grid.across = RayPointsAlong(across, grid.step);
    grid.down = RayPointsAlong(down, grid.step);
    grid.shader[0] = static_cast<float>(grid.step);
    // Half the view's height spans one unit of the projection's y scale.
    grid.shader[3] =
      static_cast<float>(grid.step) * 2.0f / std::max(camera.projection.r[1].y * static_cast<float>(height), 1.0f);
    if (!grid.Coarse()) {
      return grid; // each block's first pixel
    }
    // The middle of the block. A moving grid takes its four quarters instead, corner to corner first: at every 4th
    // pixel they are the points every 2nd pixel has.
    const std::uint32_t half = grid.step / 2U;
    std::uint32_t place[2] = {half, half};
    if (const TemporalAA& taa = TemporalAA::Get(); ren_RayPoints > 1 && taa.Pending()) {
      const int* const full = taa.FullRect();
      // A world drawn into targets of another size has the view there (ren_RenderScale above 1).
      const float share = REN_GetWorldDrawScale();
      const auto along = [share](const int pixels) {
        return static_cast<int>(static_cast<float>(pixels) * share);
      };
      grid.moving =
        along(full[0]) == x && along(full[1]) == y && width <= along(full[2]) + 1 && height <= along(full[3]) + 1;
    }
    if (grid.moving) {
      const std::uint32_t turn = frame % 4U;
      place[0] = (turn == 1U || turn == 2U) ? half : 0U;
      place[1] = (turn == 1U || turn == 3U) ? half : 0U;
    }
    grid.shader[1] = static_cast<float>(place[0]);
    grid.shader[2] = static_cast<float>(place[1]);
    return grid;
  }

  void RayPointLog::Note(
    const char* const pass,
    const RayPointGrid& grid,
    const int width,
    const int height
  )
  {
    const auto seen = std::ranges::find_if(mSeen, [&](const Entry& entry) {
      return entry.width == width && entry.height == height;
    });
    // A size not met before is worth a line only when its grid is not the last one's (a window being dragged).
    const std::uint32_t step = (seen != mSeen.end()) ? seen->step : mLastStep;
    const bool moving = (seen != mSeen.end()) ? seen->moving : mLastMoving;
    if (seen != mSeen.end()) {
      seen->step = grid.step;
      seen->moving = grid.moving;
    } else {
      if (mSeen.size() >= kLoggedSizes) {
        mSeen.clear();
      }
      mSeen.push_back({width, height, grid.step, grid.moving});
    }
    mLastStep = grid.step;
    mLastMoving = grid.moving;
    if (step == grid.step && moving == grid.moving) {
      return;
    }
    scfa::Logf(
      "Ray points: %s traces one point every %u pixels each way, %ux%u points for a %dx%d view%s (ren_RayPoints)",
      pass,
      grid.step,
      grid.across,
      grid.down,
      width,
      height,
      grid.moving ? ", moving" : ""
    );
  }

  scfa::gal::GpuBuffer* RayPointBuffer::Use(
    scfa::gal::Device& device,
    const char* const name,
    const std::uint32_t stride,
    const std::uint32_t elements
  )
  {
    mRested = 0U;
    if (mBuffer == nullptr || elements > mCapacity) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = name;
      desc.stride = stride;
      desc.capacity = elements;
      desc.shaderWrite = true;
      mBuffer = device.CreateGpuBuffer(desc);
      mCapacity = (mBuffer != nullptr) ? elements : 0U;
    }
    return mBuffer.get();
  }

  void RayPointBuffer::Rest() noexcept
  {
    if (mBuffer != nullptr && ++mRested > kRestFrames) {
      mBuffer.reset();
      mCapacity = 0U;
    }
  }
} // namespace moho
