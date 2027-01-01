// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace scfa::gal
{
  class Device;
}

namespace moho
{
  struct GeomCamera3;
}

/**
 * Added in our engine implementation: the screen-space ambient occlusion kernel (GTAO) that AmbientOcclusionRenderer
 * runs in the frame slot of ren_Ao (docs/graphics/AMBIENT_OCCLUSION.md). The world view's colour is darkened where the
 * geometry closes in; the pass itself is scfa::gal::AmbientOcclusionPass. Render only; nothing here touches the
 * simulation.
 */
namespace moho
{
  /**
   * The one Ambient Occlusion option (render feature "ambient_occlusion", console variable ren_AmbientOcclusion):
   *   0 Off          no occlusion at all
   *   1 Standard     ren_Ao's own kernel (AmbientOcclusionRenderer) with its contact and terrain shadows, where the API
   *   has it
   *                  (Direct3D 12 and Vulkan; Direct3D 11 draws Low instead); the default there
   *   2 Low, 3 Medium, 4 High   the GTAO kernel (half resolution at Low and Medium), with the same contact and terrain
   *   shadows
   * The option's last level, Ray traced, is High with ren_RayAo on.
   * /ao off|standard|low|medium|high on the command line sets it at start. At most one occlusion kernel runs at a time:
   * GTAO, ren_Ao's, or the traced one while the frame has a ray-traced scene (ren_RayAo).
   */
  extern int ren_AmbientOcclusion;

  /**
   * The level after the command line was applied (once).
   */
  [[nodiscard]] int REN_GetAmbientOcclusionLevel();

  /**
   * The GTAO quality (scfa::gal::AmbientOcclusionLevel, 1..3) that `level` of ren_AmbientOcclusion asks for; 0 when it
   * asks for none.
   */
  [[nodiscard]] int REN_GtaoQualityFor(int level, bool legacyAvailable);

  /**
   * Darkens the colour target that is bound now, from the depth target bound with it, seen through `camera`, inside the
   * pixel rectangle (x, y, width, height), at GTAO quality `quality` (1..3). With `leaveResult` the colour is left
   * alone and the occlusion stays in scfa::gal::AmbientOcclusionPass::Result() for the caller to apply.
   */
  bool REN_ApplyAmbientOcclusion(
    scfa::gal::Device* device,
    const GeomCamera3& camera,
    int x,
    int y,
    int width,
    int height,
    int quality,
    bool leaveResult = false
  );
} // namespace moho
