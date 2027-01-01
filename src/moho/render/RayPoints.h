// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include <memory>
#include <vector>

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
} // namespace scfa::gal

// Added in our engine implementation (`ren_RayPoints`): how many points the ray-traced passes (ambient light, bounce
// light) trace. Every second pixel each way is four times the points at 3840x2160 that it is at 1920x1080, and the
// passes cost as much more. With the switch on, a view larger than 1920x1080 traces every third pixel or fewer, so the
// points stay about as many as there, and the composite brings them to the view's pixels (RayPointsShader.h).
namespace moho
{
  struct GeomCamera3;

  extern int ren_RayPoints;
  extern int ren_RayPointsMax;

  /**
   * What every second pixel of a 1920x1080 view is: the fewest points ren_RayPointsMax can ask for.
   */
  inline constexpr std::uint32_t kRayPointsFullHd = 960U * 540U;
  /**
   * The most pixels between two points, each way: every 8th is enough for 7680x4320.
   */
  inline constexpr std::uint32_t kRayPointsLargestStep = 16U;

  /**
   * The points a grid with one every `step` pixels has along `pixels` pixels.
   */
  [[nodiscard]] constexpr std::uint32_t RayPointsAlong(
    const std::uint32_t pixels,
    const std::uint32_t step
  ) noexcept
  {
    return (pixels + step - 1U) / step;
  }

  /**
   * The pixels between two points that keep a view to about `limit` points: 2, or the first step up whose points are
   * at most a quarter over it (the steps are whole pixels, so the next one can fall far below).
   */
  [[nodiscard]] constexpr std::uint32_t RayPointStep(
    const std::uint32_t width,
    const std::uint32_t height,
    const std::uint32_t limit
  ) noexcept
  {
    const std::uint64_t most = limit + static_cast<std::uint64_t>(limit) / 4U;
    std::uint32_t step = 2U;
    const auto points = [&](const std::uint32_t every) {
      return static_cast<std::uint64_t>(RayPointsAlong(width, every)) * RayPointsAlong(height, every);
    };
    while ((step < kRayPointsLargestStep) && (points(step) > most)) {
      ++step;
    }
    return step;
  }

  /**
   * Buffer elements of 16 bytes for `points` points and the depths of their blocks' pixels (RayDepthsEach).
   */
  [[nodiscard]] constexpr std::uint32_t RayPointElements(
    const std::uint32_t points,
    const std::uint32_t step
  ) noexcept
  {
    return points * (1U + (step * step + 3U) / 4U);
  }

  /**
   * The points one pass traces over one view this frame.
   */
  struct RayPointGrid
  {
    std::uint32_t step = 2U; // pixels between two points, each way
    std::uint32_t across = 0U;
    std::uint32_t down = 0U;
    bool moving = false; // ren_RayPoints 2: the points take turns in their blocks
    float shader[4]{};   // the passes' RayGrid

    /**
     * Every second pixel each way, whatever the view's size.
     */
    [[nodiscard]] static constexpr RayPointGrid EverySecond(
      const int width,
      const int height
    ) noexcept
    {
      RayPointGrid grid{};
      grid.across = RayPointsAlong(static_cast<std::uint32_t>(width), 2U);
      grid.down = RayPointsAlong(static_cast<std::uint32_t>(height), 2U);
      return grid;
    }

    /**
     * Coarser than every second pixel: the pass runs its SCFA_RAY_POINTS programs.
     */
    [[nodiscard]] bool Coarse() const noexcept
    {
      return step > 2U;
    }
  };

  /**
   * The grid ren_RayPoints asks for over the view at (`x`, `y`). `frame` counts the pass's frames, for a grid that
   * moves; it moves only where temporal anti-aliasing blends the frames of this view.
   */
  [[nodiscard]] RayPointGrid
  REN_RayPointGrid(const GeomCamera3& camera, int x, int y, int width, int height, std::uint32_t frame);

  /**
   * Logs a pass's grid when it changes, once per view size.
   */
  class RayPointLog
  {
  public:
    void Note(const char* pass, const RayPointGrid& grid, int width, int height);

  private:
    struct Entry
    {
      int width;
      int height;
      std::uint32_t step;
      bool moving;
    };
    std::vector<Entry> mSeen;
    std::uint32_t mLastStep = 2U;
    bool mLastMoving = false;
  };

  /**
   * A pass's buffer for one of its two grids: grown when a view needs more, freed after a while without use.
   */
  class RayPointBuffer
  {
  public:
    /**
     * The buffer with room for `elements` of `stride` bytes; null when it can't be made.
     */
    [[nodiscard]] scfa::gal::GpuBuffer*
    Use(scfa::gal::Device& device, const char* name, std::uint32_t stride, std::uint32_t elements);

    /**
     * The pass drew a view with its other grid.
     */
    void Rest() noexcept;

  private:
    std::shared_ptr<scfa::gal::GpuBuffer> mBuffer;
    std::uint32_t mCapacity = 0U;
    std::uint32_t mRested = 0U;
  };
} // namespace moho
