// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/SunDisc.h"

#include <algorithm>
#include <cmath>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/SkySim.h"
#include "moho/render/SunDiscShader.h"
#include "moho/render/Weather.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/environment/Environment.h"
#include "moho/sim/CWldMap.h"

namespace moho
{
  int ren_SunDisc = 0;

  namespace
  {
    TConVar<int> gTConVar_ren_SunDisc(
      "ren_SunDisc",
      "A sun with a corona and a halo in the sky, by night the moon (1), hidden by land, units, clouds and weather; "
      "0 off, the default. Direct3D 12 and Vulkan",
      &ren_SunDisc
    );
    float ren_SunDiscLow = 8.0f;
    TConVar<float> gTConVar_ren_SunDiscLow(
      "ren_SunDiscLow",
      "ren_SunDisc: the sun's disc is drawn no higher than this many degrees over the horizon, in its true compass "
      "direction, because the camera can't look up to where most maps have their sun; 0 to 45, 0 draws it where the "
      "light comes from (8 the default)",
      &ren_SunDiscLow
    );
    float ren_SunDiscSize = 1.5f;
    TConVar<float> gTConVar_ren_SunDiscSize(
      "ren_SunDiscSize",
      "ren_SunDisc: the sun's disc in degrees across, 0.3 to 6; the moon's is 0.7 of it (1.5 the default)",
      &ren_SunDiscSize
    );
    float ren_SunDiscGlow = 1.0f;
    TConVar<float> gTConVar_ren_SunDiscGlow(
      "ren_SunDiscGlow",
      "ren_SunDisc: how strong the corona and the halo round the disc are, 0 (none) to 2 (1 the default)",
      &ren_SunDiscGlow
    );
    float ren_SunDiscGap = 1.0f;
    TConVar<float> gTConVar_ren_SunDiscGap(
      "ren_SunDiscGap",
      "ren_SunDisc: how far the computed sky's clouds open round the disc, 0 (they may cover it) to 1 (1 the default)",
      &ren_SunDiscGap
    );

    /**
     * Less of the room to white than this can't be seen on an 8-bit screen.
     */
    constexpr float kLeastGlow = 0.002f;
  } // namespace

  SunDisc& SunDisc::Get()
  {
    static SunDisc sSun;
    return sSun;
  }

  float SunDisc::CloudGap() noexcept
  {
    return std::clamp(ren_SunDiscGap, 0.0f, 1.0f);
  }

  bool SunDisc::IsActive()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (ren_SunDisc <= 0 || device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      static_assert(sizeof(Constants) == 176, "Constants matches the shader's cbuffer");
      *this = SunDisc();
      mDevice = device;
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc share{};
        share.name = "SunDiscShare";
        share.source = kSunDiscShaderSource;
        share.sourceBytes = sizeof(kSunDiscShaderSource) - 1U;
        share.computeEntry = "SunShareCS";
        mShareProgram = device->CreateGpuProgram(share);

        scfa::gal::GpuProgramDesc draw{};
        draw.source = kSunDiscShaderSource;
        draw.sourceBytes = sizeof(kSunDiscShaderSource) - 1U;
        draw.prepareForBoundTargets = true;
        draw.name = "SunDiscSun";
        draw.vertexEntry = "DiscVS";
        draw.pixelEntry = "DiscPS";
        draw.blend = scfa::gal::GpuBlend::PremultipliedOver;
        draw.colorWriteMask = 0x0FU; // alpha is the glow amount that the bloom reads
        mSunProgram = device->CreateGpuProgram(draw);
        draw.name = "SunDiscMoon";
        draw.colorWriteMask = 0x07U; // the moon doesn't glow
        mMoonProgram = device->CreateGpuProgram(draw);
        draw.name = "SunDiscGlow";
        draw.vertexEntry = "HaloVS";
        draw.pixelEntry = "HaloPS";
        draw.blend = scfa::gal::GpuBlend::Screen;
        draw.depthTest = true;
        mGlowProgram = device->CreateGpuProgram(draw);

        scfa::gal::GpuBufferDesc desc{};
        desc.name = "SunDiscShare";
        desc.stride = 4U * sizeof(float);
        desc.capacity = 1U;
        desc.shaderWrite = true;
        mShare = device->CreateGpuBuffer(desc);
      }
      mSupported = mShareProgram != nullptr && mSunProgram != nullptr && mMoonProgram != nullptr &&
        mGlowProgram != nullptr && mShare != nullptr;
      scfa::Logf("Sun in the sky: %s on this renderer (ren_SunDisc)", mSupported ? "drawn" : "not");
    }
    return mSupported;
  }

  void SunDisc::BeginView(
    const GeomCamera3& camera,
    const IWldTerrainRes& terrain,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    mOn = false;
    mOnDome = false;
    if (!IsActive() || width < 1 || height < 1) {
      return;
    }
    math::Vector3f towards = terrain.GetSunDirection();
    towards.Normalize();
    const sundisc::Triple light{towards.x, towards.y, towards.z};
    if (!(std::hypot(light[0], light[2]) > 1.0e-4f)) {
      return; // no light, or straight overhead, which no camera of the game can see
    }
    const environment::Sky* const hour = Environment::SkyNow(&terrain);
    const math::Vector3f colour = terrain.GetSunColor();
    const float brightest = std::max({colour.x, colour.y, colour.z, 1.0e-4f});
    const Weather& weather = Weather::Get();
    const sundisc::Source source{
      .sine = light[1],
      .colour = {colour.x / brightest, colour.y / brightest, colour.z / brightest},
      .strength = hour != nullptr ? hour->strength : 1.0f,
      .moon = hour != nullptr && hour->moon > 0.5f
    };
    const sundisc::Look look =
      sundisc::LookOf(source, {.overcast = weather.Overcast(), .gloom = weather.Gloom(), .storm = weather.Storm()});

    mPlaced.direction = sundisc::Lowered(light, std::clamp(ren_SunDiscLow, 0.0f, 45.0f));
    mPlaced.radius =
      std::clamp(ren_SunDiscSize, 0.3f, 6.0f) * 0.5f * sundisc::kRadians * (source.moon ? sundisc::kMoonSize : 1.0f);
    mPlaced.slope = light[1] - mPlaced.direction[1];
    mPlaced.shown = look.disc;
    mPlaced.moon = source.moon;
    mOn = true;

    const float glow = std::clamp(ren_SunDiscGlow, 0.0f, 2.0f);
    const auto linear = [](const float v) {
      return std::pow(std::max(v, 0.0f), 2.2f);
    };
    mConstants.viewProjection = camera.viewProjection;
    mConstants.viewRect = {
      static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height)
    };
    mConstants.disc = {mPlaced.direction[0], mPlaced.direction[1], mPlaced.direction[2], mPlaced.radius};
    mConstants.discLook = {HdrRenderer::Get().InView() ? 1.0f : 0.0f, source.moon ? 1.0f : 0.0f, look.disc, 0.0f};
    mConstants.discLight = {linear(look.light[0]), linear(look.light[1]), linear(look.light[2]), 0.0f};
    mConstants.corona = {look.coronaTint[0], look.coronaTint[1], look.coronaTint[2], look.corona * glow};
    mConstants.halo = {look.haloTint[0], look.haloTint[1], look.haloTint[2], look.halo * glow};
    mConstants.reach = {look.fall, look.reach, 1.0f, 0.0f};
  }

  void SunDisc::RenderDisc()
  {
    mOnDome = true;
    if (
      !mOn || !(mPlaced.shown > 0.0f) ||
      !sundisc::InView(&mConstants.viewProjection.r[0].x, mPlaced.direction, 1.5f * mPlaced.radius)
    ) {
      return;
    }
    const scfa::gal::RenderProfileScope profile("SunDisc");
    Constants constants = mConstants;
    constants.discLook[3] = 1.05f * std::tan(mPlaced.radius);
    scfa::gal::GpuDrawCall draw{};
    draw.program = (mPlaced.moon ? mMoonProgram : mSunProgram).get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.vertexCountPerInstance = 6U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }

  void SunDisc::RenderGlow()
  {
    const bool on = mOn;
    mOn = false;
    if (
      !on || mConstants.corona[3] + mConstants.halo[3] < kLeastGlow ||
      !sundisc::InView(&mConstants.viewProjection.r[0].x, mPlaced.direction, mConstants.reach[1])
    ) {
      return;
    }
    const scfa::gal::RenderProfileScope profile("SunGlow");
    Constants constants = mConstants;
    constants.discLook[3] = std::tan(mConstants.reach[1]);
    constants.reach[2] = mOnDome ? 1.0f : SkySim::Get().LightThroughClouds(mPlaced.direction);

    scfa::gal::GpuDispatch share{};
    share.program = mShareProgram.get();
    share.bindings.constants = &constants;
    share.bindings.constantBytes = sizeof(constants);
    share.bindings.writeBuffers[0] = mShare.get();
    share.bindings.readBoundDepth = true;
    share.groupsX = 1U;
    share.groupsY = 1U;
    mDevice->DispatchGpuProgram(share);

    scfa::gal::GpuDrawCall draw{};
    draw.program = mGlowProgram.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mShare.get();
    draw.vertexCountPerInstance = 6U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
