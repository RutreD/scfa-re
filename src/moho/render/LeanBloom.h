// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  /**
   * Added in our engine implementation (`ren_BloomLean`): the bloom's extract and blurs with fewer reads on Direct3D
   * 11, 12 and Vulkan (LeanBloomShader.h). CBloomRenderer draws with them in place of frame.fx's passes.
   */
  class LeanBloom
  {
  public:
    [[nodiscard]] static LeanBloom& Get();

    /**
     * On for this frame: the switch, the renderer, the programs and the frame.fx in use allow it.
     */
    [[nodiscard]] bool IsActive();

    /**
     * ren_BloomLean 2: the wide glow's last pass adds this bloom too (WideBloomRenderer::Joins).
     */
    [[nodiscard]] bool JoinsWide();

    /**
     * Whether the frame.fx just loaded is the one the programs stand in for.
     */
    void SetFrameKnown(
      const bool known
    ) noexcept
    {
      mFrameKnown = known;
    }

    /**
     * The glowing parts of `head` into the bound target of `width` by `height`; `amount` is the map's glow bias.
     */
    void Extract(scfa::gal::RenderTarget& head, int width, int height, float amount);

    /**
     * One blur of `glow` into the bound target of the same size, along its rows or down its columns.
     */
    void Blur(scfa::gal::RenderTarget& glow, int width, int height, bool down);

  private:
    void Draw(scfa::gal::GpuProgram* program, scfa::gal::RenderTarget& source, const float (&constants)[12]);

    scfa::gal::Device* mDevice = nullptr;
    bool mFrameKnown = false;
    std::shared_ptr<scfa::gal::GpuProgram> mExtract;
    std::shared_ptr<scfa::gal::GpuProgram> mBlur;
  };
} // namespace moho
