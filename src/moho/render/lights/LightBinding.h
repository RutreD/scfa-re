// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/gal/Matrix.h"
#include "moho/render/lights/LightField.h"
#include "moho/render/lights/LightGrid.h"

/**
 * Owns the two dynamic light textures, fills them from a LightGridImage and binds them, with their parameters, to the
 * effects that declare them (docs/graphics/DYNAMIC_LIGHTS.md). Stage 2: the variables below do not exist in any shader
 * yet (the translator step of stage 3 adds them to the lit techniques), so every bind is a no-op until then; the upload
 * still runs, which exercises the Float4 dynamic texture on each backend.
 *
 * Effect parameters (declared by the injected HLSL, both in the "mesh" and the "terrain" effect):
 *   Texture dynLightData      RGBA32F, see LightGrid.h
 *   Texture dynLightGrid      RGBA32F
 *   float4  dynLightParams    (gridOriginX, gridOriginZ, 1 / cellSize, lightCount)
 *   float4  dynLightGridSize  (cellsX, cellsZ, 1 / (4 cellsX), 1 / cellsZ)         texel size of the grid texture, x
 *   per cell of 4 texels float4  dynLightDataSize  (1 / kDataWidth, 1 / rows, kDataWidth, rows)
 *
 * Render thread only.
 */
namespace moho::lights
{
  /**
   * Uploads `image` (skipped while it is empty and was empty) and binds the textures and parameters. With `uploadGrid`
   * false the cell table and lists (`image.grid`) are not uploaded: the irradiance field does not read them. With
   * `uploadData` false the lights and casters aren't either, once the texture has been filled: the shaders read them in
   * the lists' loops alone, and the field has buffers of its own.
   */
  void UpdateBinding(const LightGridImage& image, bool uploadGrid = true, bool uploadData = true);

  /**
   * Binds (or, when `frame` is not valid, switches off) the irradiance field the shaders sample:
   * docs/graphics/LIGHTING_V2.md.
   */
  void BindField(const FieldFrame& frame);

  /**
   * How much brighter than its lit colour a light may make the ground (ren_DynLightsRelative), 0.1 to 4.
   */
  [[nodiscard]] float RelativeLimit() noexcept;

  /**
   * How fast that share falls with the square of the lit ground's brightness (ren_DynLightsBright): the share is
   * divided by 1 + this * brightness^2. 0 on a frame without the HDR curve.
   */
  [[nodiscard]] float BrightFalloff(bool hdrCurve) noexcept;

  /**
   * How much more light open level ground has at noon than now, per colour, by ren_DynLightsNight: 0 by day.
   */
  void NightGain(float* gain) noexcept;

  /**
   * How the lights sit on the ground of the view about to draw (ren_DynLightsGround, ren_DynLightsRoom); `hdrCurve`:
   * the HDR pass maps this view's frame with its own curve, so bright ground may go past 1 before it turns white.
   * By night a light may take the ground up to its daylight look (Environment::NightGround, ren_DynLightsNight).
   */
  void BindGround(bool hdrCurve);

  /**
   * The inverse of the sun's shadow matrix (the shadow camera's inverse view projection): the shaders rebuild the world
   * position of a pixel from its shadow coordinates with it, to ask the field how much sun reaches that position.
   */
  void SetSunShadowCamera(const scfa::gal::Matrix& inverseViewProjection, bool valid);

  /**
   * World position of the camera of the view that is about to draw; the mesh pixel shaders rebuild their world position
   * from it.
   */
  void SetCameraPosition(float x, float y, float z);

  /**
   * Drops the textures (default-pool resources) ahead of a device reset or shutdown; the next UpdateBinding recreates
   * them.
   */
  void ReleaseBinding();

  /**
   * For the log line and the debug view.
   */
  struct BindingStats
  {
    std::uint32_t uploads = 0;        // texture uploads since start
    std::uint32_t creates = 0;        // textures (re)created
    std::uint32_t failures = 0;       // uploads that threw or found no texture
    std::uint32_t boundVariables = 0; // effect variables that exist right now (0 until a shader declares them)
  };
  const BindingStats& GetBindingStats();
} // namespace moho::lights
