// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <span>

#include "scfa/gal/DeviceContext.hpp"

namespace scfa::gal
{
  class Device;
}

namespace moho
{
  class CHeightField;
  struct GeomCamera3;
  class MeshInstance;
  class MeshRenderer;
  class Shadow;
} // namespace moho

// What the water shows of the scene around it (docs/graphics/WATER_REFLECTIONS.md): screen-space reflections, the
// water's thickness from the real scene depth, caustics on the sea bed, a physical sheen and the sun shadow of units,
// buildings and trees. The shader side is the source patch of water2.fx (WaterReflectionPatch.cpp); this file owns the
// console variables, the copy of the scene depth the shader reads and the per-frame binding of the parameters. Render
// only; Direct3D 11, 12 and Vulkan (the other backends keep the shipped water).
namespace moho::water
{
  /**
   * Whether the water effect gets the patch on this API: the Direct3D 10 effect dialect backends. The switches below
   * are shader constants set every frame, so all of them change at once in a running game.
   */
  [[nodiscard]] bool ReflectionPatchWanted(scfa::gal::DeviceApi api);

  /**
   * The size of the wind's waves, 0.1 to 1 of the full swell (ren_WaterWaveSize).
   */
  [[nodiscard]] float WaterWaveSize();

  /**
   * How much of what stands on the water it mirrors when seen from above, 0 to 0.7 (ren_WaterMirror).
   */
  [[nodiscard]] float WaterMirrorShare();

  /**
   * Once a view, when its meshes are batched and before its water is drawn: whether any of them reaches under water. If
   * none does, the water doesn't look for units under it (ren_WaterUnitShapes). `border`: the frame round the map,
   * which is in every view and stands beside its water, never in it.
   */
  void NoteMeshesUnderWater(const MeshRenderer& renderer, std::span<MeshInstance* const> border);

  /**
   * Once per frame right before the water is drawn, with the world's colour and depth targets bound: binds the scene
   * depth (a copy where a draw can't read the depth it tests against) and the parameters to the water effect. `ground`:
   * the map's heights, for the units under deep water.
   */
  void BindWaterReflections(
    scfa::gal::Device* device,
    const moho::GeomCamera3& camera,
    const moho::Shadow* shadow,
    moho::CHeightField* ground
  );

  /**
   * After the water is drawn: lets go of the scene depth where the water read the depth target itself.
   */
  void UnbindSceneDepth();

  /**
   * Frees the GPU resources (a device reset, shutdown).
   */
  void ReleaseWaterReflections();
} // namespace moho::water
