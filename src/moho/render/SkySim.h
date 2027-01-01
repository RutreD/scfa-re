// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// `ren_SkySim`: a computed sky in place of the sky dome's colour gradient (SkySimShader.h). Air, haze and ozone
// scatter the map's sun; the zenith is brought to the map's own sky colour and the result is tinted towards the
// map's sky and horizon colours (`ren_SkySimTint`), so each map keeps its look. The map's cloud cards still draw
// over it. `ren_Clouds` adds a ray-marched cloud layer to it, drawn only above the horizon (so never over the ground
// or units), moving with game time. Direct3D 12 and Vulkan with compute; off by default. The two fixed tables are built
// once per device, the sky-view table when the sun moves; each frame costs one full-screen pass of two table reads per
// pixel.

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "moho/math/VMatrix4.h"
#include "moho/render/LightLayerPlan.h"
#include "moho/render/SkyRows.h"

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  struct GpuDrawCall;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;
  class Shadow;
  class SkyDome;

  extern int ren_SkySim;
  extern int ren_Clouds;
  extern int ren_CloudsHalf;
  extern int ren_CloudsQuads;
  extern int ren_CloudsSkipEmpty;
  extern float ren_CloudShadows;
  extern int ren_SkySimDecals;
  extern int ren_SkySimHidden;

  class SkySim
  {
  public:
    [[nodiscard]] static SkySim& Get();

    /**
     * Draws the computed sky over the bound colour target's view at (`x`, `y`), `width` by `height` (the viewport must
     * be set to it). `seconds` is game time, which moves the clouds. Where the ground hides the whole sky only the
     * tables and the horizon are kept up to date and nothing is drawn (`IsHidden`).
     */
    bool Render(const GeomCamera3& camera, const SkyDome& dome, float seconds, int x, int y, int width, int height);

    /**
     * Whether the last `Render` found the map's ground in every pixel of its view, so no sky needs drawing.
     */
    [[nodiscard]] bool IsHidden() const noexcept
    {
      return mHidden;
    }

    /**
     * `ren_Clouds`: the cloud layer over what the bound target holds, with the constants of the last `Render` (call
     * it after the map's sky decals, so the clouds cover them and the sun's disc). Returns whether it drew.
     */
    bool RenderClouds();

    /**
     * How much light comes through the clouds the last `Render` was for, from `direction` to the camera, 0 to 1. Worked
     * out here from the clouds' large shapes, for the glow round the sun (SunDisc).
     */
    [[nodiscard]] float LightThroughClouds(const std::array<float, 3>& direction) const;

    /**
     * `ren_CloudShadows`: the clouds' shadows over the bound colour target from the bound depth, with this frame's sky
     * constants. Call it after the opaque meshes, before effects and water, with the view's viewport set.
     */
    void RenderCloudShadows(const GeomCamera3& camera, const Shadow* shadow, bool keepSun);
    /**
     * `ren_LightFuse`: works the shadows of the next `RenderCloudShadows` out ahead of it, with the same arguments, so
     * a draw between the two can take them along.
     */
    void PrepareCloudShadows(const GeomCamera3& camera, const Shadow* shadow, bool keepSun);
    /**
     * The shadows prepared for the view at (`x`, `y`), one sample every second pixel, for the caller to multiply the
     * frame with in place of `RenderCloudShadows`; null when there are none for it.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* TakeCloudShadows(int x, int y, int width, int height) noexcept;
    /**
     * After it (with `keepSun`, or with clouds' shadows): per 2x2 pixels how much they darken the ground and whether
     * the sun's shadow map leaves it lit; null when it didn't run.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* SunOnGround() const noexcept
    {
      return mSunOnGround ? mShadowTerms.get() : nullptr;
    }
    /**
     * How much fainter the clouds make the shadows of units, trees and hills (0..1) at 4 by 4 points over the shadow
     * map `shadowViewProjection` draws, from its first corner along u, then v; all 0 without clouds' shadows.
     */
    [[nodiscard]] std::array<float, 16> CloudsOverShadowMap(const VMatrix4& shadowViewProjection) const;
    /**
     * Whether `RenderCloudShadows` draws anything this frame.
     */
    [[nodiscard]] bool HasCloudShadows() const noexcept;

    /**
     * The sky just over the horizon in 32 directions round the map as the last `Render` drew it (display values, one
     * float4 each, the first along +x turning towards +z), for the atmosphere's distance haze. Taking it clears it, so
     * a view whose sky was not drawn since (sky dome off, no terrain, another map) gets null.
     */
    [[nodiscard]] scfa::gal::GpuBuffer* TakeHorizonLight() noexcept;

  private:
    [[nodiscard]] bool IsSupported();
    /**
     * Draws `call` over the rows from `first` to `end` of the view the last `Render` was for, then sets it whole
     * again.
     */
    void DrawRows(const scfa::gal::GpuDrawCall& call, int first, int end);
    /**
     * Writes mShadowTerms for this frame's camera. True when they hold clouds' shadows, not the sun's alone.
     */
    [[nodiscard]] bool WriteShadowTerms(const GeomCamera3& camera, const Shadow* shadow, bool keepSun);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    bool mTablesBuilt = false;
    bool mHidden = false;
    SkyRows mRows;                          // ren_SkySimRows: the last `Render`'s
    int mView[4]{};                         // its place and size
    float mSkyViewSun[3]{2.0f, 2.0f, 2.0f}; // the sun the sky-view table was made for; 2: none yet
    std::shared_ptr<scfa::gal::GpuProgram> mTransmittanceProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mMultiScatterProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mSkyViewProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mSkyProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mSkyDarkProgram; // ren_SkySimRows: the rows without sky
    std::shared_ptr<scfa::gal::GpuProgram> mNoiseProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mNoiseCellsProgram; // ren_CloudsSkipEmpty
    std::shared_ptr<scfa::gal::GpuProgram> mHorizonProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mCloudsProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mCloudsHalfProgram; // ren_CloudsHalf: the march
    std::shared_ptr<scfa::gal::GpuProgram> mCloudsUpProgram;   // and the blend up
    std::shared_ptr<scfa::gal::GpuProgram> mCloudsUpInQuads;   // ren_CloudsQuads
    std::shared_ptr<scfa::gal::GpuBuffer> mCloudTerms;
    std::shared_ptr<scfa::gal::GpuProgram> mShadowProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mShadowBlendProgram;
    std::shared_ptr<scfa::gal::GpuBuffer> mShadowTerms;
    std::uint32_t mShadowTermsCapacity = 0U;
    bool mSunOnGround = false;
    CloudShadowPass mShadowPass; // whether mShadowTerms holds clouds' shadows that are not on the frame
    std::uint32_t mCloudTermsCapacity = 0U;
    std::vector<std::uint8_t> mLastConstants; // the last Render's constants, for RenderClouds
    std::shared_ptr<scfa::gal::GpuBuffer> mTransmittance;
    std::shared_ptr<scfa::gal::GpuBuffer> mMultiScatter;
    std::shared_ptr<scfa::gal::GpuBuffer> mSkyView;
    std::shared_ptr<scfa::gal::GpuBuffer> mNoise;
    std::shared_ptr<scfa::gal::GpuBuffer> mHorizon;
    std::vector<std::uint8_t> mHorizonFor; // the constants it was worked out with, without the camera and the time
    float mHorizonPlace[2]{};              // where the camera stood on the map then, km
    float mHorizonSeconds = 0.0f;          // and the clouds' time
    bool mHorizonValid = false;            // mHorizon holds the sky of a frame the computed sky was drawn in
  };
} // namespace moho
