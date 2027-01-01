// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_ShadingRate).
//
// Ground that lies whole under snow shows through it by a seventh at most, yet its layers, shadows and decals cost as
// much as on a summer's day. A card that shades by a picture of rates can work out one colour there for a block of
// pixels. Each frame a compute pass says for each tile of the target whether it shows such ground alone, and the passes
// of the ground's colour and its decals shade by that. Edges, depth and everything that stands on the ground stay fine.
// The snow and the ground's normals, which give it its relief, work out one pixel of a block of 2x2 there, another one
// each frame (ren_WeatherSnowRate, ren_WeatherSnowRateNormals, SnowBlocks.h), and so do the marks of weapon hits on it
// (ren_HitMarksRate).

#include <cstdint>
#include <memory>

#include "moho/render/SnowBlocks.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  extern int ren_ShadingRate;

  /**
   * What the last frame showed and this frame's camera, as TemporalAA holds them.
   */
  struct ShadingRateFrame
  {
    scfa::gal::GpuBuffer* historyDistance = nullptr;
    const void* inverseViewProjection = nullptr; ///< this frame's, without the camera's position (16 floats)
    float viewW[4]{};                            ///< this frame's view-projection w column
    float eye[3]{};
    int viewWidth = 0; ///< the history's size
    int viewHeight = 0;
    int drawnX = 0; ///< where in the target the world is drawn this frame, and how large
    int drawnY = 0;
    int drawnWidth = 0;
    int drawnHeight = 0;
    std::uint32_t number = 0U; ///< counts the frames, as the sub-pixel offsets do
    float historyShare = 0.0f; ///< how much of the last frames the anti-aliasing keeps
  };

  class ShadingRate
  {
  public:
    [[nodiscard]] static ShadingRate& Get();

    /**
     * Works out this frame's tiles; every pixel is shaded when no ground lies whole under snow.
     */
    void Update(scfa::gal::Device& device, const ShadingRateFrame& frame);
    /**
     * No tiles until the next `Update`: every pixel is shaded.
     */
    void Drop();
    [[nodiscard]] bool Ready() const noexcept
    {
      return mReady;
    }

    /**
     * The lying snow may work out one pixel of each 2x2 in the tiles (ren_WeatherSnowRate): SnowPlace's.
     */
    [[nodiscard]] bool SnowBlocks() const noexcept
    {
      return mReady && mSnowBlocks;
    }
    [[nodiscard]] snowblocks::Place SnowPlace() const noexcept
    {
      return mSnowPlace;
    }
    /**
     * The snow of this frame was drawn so, which the anti-aliasing has to know.
     */
    void NoteSnowBlocks() noexcept
    {
      mSnowDrawn = SnowBlocks();
    }
    [[nodiscard]] bool SnowBlocksDrawn() const noexcept
    {
      return mReady && mSnowDrawn;
    }

    /**
     * Logs how many of the last tiles shade how coarsely; waits for the graphics card.
     */
    void Report();

  private:
    [[nodiscard]] bool Prepare(scfa::gal::Device& device, std::uint32_t words);

    scfa::gal::Device* mDevice = nullptr;
    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mRates;
    std::uint32_t mTilesX = 0U;
    std::uint32_t mTilesY = 0U;
    std::uint32_t mRowWords = 0U;
    bool mReady = false;
    bool mSnowBlocks = false;
    bool mSnowDrawn = false;
    snowblocks::Place mSnowPlace{};
  };

  /**
   * The draws inside shade as coarsely as the tiles say; with `pairs` in blocks of 2x2 at most.
   */
  class ShadingRateScope
  {
  public:
    explicit ShadingRateScope(bool pairs = false);
    ~ShadingRateScope();
    ShadingRateScope(const ShadingRateScope&) = delete;
    ShadingRateScope& operator=(const ShadingRateScope&) = delete;

  private:
    scfa::gal::Device* mDevice = nullptr;
  };
} // namespace moho
