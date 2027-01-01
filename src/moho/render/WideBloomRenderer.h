// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuProgram;
} // namespace scfa::gal

namespace moho
{
  class ID3DRenderTarget;

  extern float ren_BloomWide;

  /**
   * Added in our engine implementation (`ren_BloomWide`): a wide, soft glow added after the
   * original bloom on Direct3D 12 and Vulkan. It reads the original bloom's blurred glow (half
   * the head's size), halves it four times, adds the levels back up through tent filters and
   * adds the sum onto the head, so glowing things get a halo that falls off over a large part of
   * the screen. The original bloom is untouched; Direct3D 9 and 11 keep the original look.
   */
  class WideBloomRenderer
  {
  public:
    static constexpr int kLevels = 4;

    /**
     * The renderer for `head` (0 or 1).
     */
    [[nodiscard]] static WideBloomRenderer& Get(int head);

    /**
     * On for this frame: `ren_BloomWide`, the renderer and the programs allow it.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Added in our engine implementation (`ren_BloomLean` 2): whether `Render` can add the original bloom (`glow`) in
     * its last pass, so that one doesn't draw onto the head itself. Asked before the bloom is made.
     */
    [[nodiscard]] bool Joins(int glowWidth, int glowHeight, float room);

    /**
     * Adds the wide glow made from `glow` (the original bloom's result, `glowWidth` by `glowHeight`) onto `head`'s back
     * buffer, and leaves that back buffer bound with the viewport it found. `room` above 0: the glow fills at most that
     * share of the room left up to white. `joined`: `glow` itself is added as well (`Joins`).
     */
    void Render(
      int head,
      const std::shared_ptr<ID3DRenderTarget>& glow,
      int glowWidth,
      int glowHeight,
      float room,
      bool joined
    );

  private:
    struct Level
    {
      std::shared_ptr<ID3DRenderTarget> target;
      int width = 0;
      int height = 0;
    };

    bool EnsureLevels(int glowWidth, int glowHeight);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mDown;
    std::shared_ptr<scfa::gal::GpuProgram> mUp;
    std::shared_ptr<scfa::gal::GpuProgram> mRoom;
    /**
     * ren_BloomLean 2: the last pass with the original bloom in it, plain and into the room. Made when first asked for.
     */
    std::shared_ptr<scfa::gal::GpuProgram> mJoinedUp;
    std::shared_ptr<scfa::gal::GpuProgram> mJoinedRoom;
    bool mJoinedTried = false;
    Level mLevels[kLevels];
    int mGlowWidth = 0;
    int mGlowHeight = 0;
  };
} // namespace moho
