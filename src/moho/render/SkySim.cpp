// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/SkySim.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <span>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/effects/ShadowCascades.h"
#include "moho/console/CConCommand.h"
#include "moho/math/IVector2.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/GroundLight.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/QuadShare.h"
#include "moho/render/Shadow.h"
#include "moho/render/SkyDome.h"
#include "moho/render/SkySimShader.h"
#include "moho/render/SunDisc.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/environment/Environment.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  extern bool ren_Terrain;
  extern bool ren_TerrainSurface;

  int ren_SkySim = 0;
  float ren_SkySimTint = 0.7f;
  float ren_SkySimBrightness = 1.0f;
  float ren_SkySimSunSize = 1.0f;
  int ren_Clouds = 0;
  int ren_SkySimDecals = 1;
  int ren_SkySimHidden = 0;
  int ren_SkySimRows = 1;
  float ren_CloudsCoverage = 0.45f;
  float ren_CloudsDensity = 12.0f;
  int ren_CloudsSteps = 48;
  int ren_CloudsHalf = 1;
  int ren_CloudsQuads = 1;
  int ren_CloudsSkipEmpty = 1;
  float ren_CloudShadows = 0.0f;

  namespace
  {
    TConVar<int> gTConVar_ren_SkySim(
      "ren_SkySim",
      "Direct3D 12 and Vulkan: a computed sky (air, haze and ozone lit by the map's sun) in place of the sky dome's "
      "colour gradient; the map's clouds still draw over it. 1 on, 0 off (default).",
      &ren_SkySim
    );
    TConVar<float> gTConVar_ren_SkySimTint(
      "ren_SkySimTint",
      "ren_SkySim: how far the sky's colour is taken towards the map's own sky and horizon colours, 0 (the computed "
      "colour) to 1 (the map's colours with the computed brightness); 0.7 the default.",
      &ren_SkySimTint
    );
    TConVar<float> gTConVar_ren_SkySimBrightness(
      "ren_SkySimBrightness",
      "ren_SkySim: brightness of the sky, 1 (the default) puts it at the map's own colours 20 degrees over the "
      "horizon; "
      "0.1 to 4.",
      &ren_SkySimBrightness
    );
    TConVar<float> gTConVar_ren_SkySimSunSize(
      "ren_SkySimSunSize",
      "ren_SkySim: size of the sun's disc, 1 (the default) about two degrees across, 0 none; up to 4.",
      &ren_SkySimSunSize
    );

    TConVar<int> gTConVar_ren_Clouds(
      "ren_Clouds",
      "ren_SkySim: a ray-marched layer of clouds in the computed sky, above the horizon only, so it never covers the "
      "ground or units. 1 on, 0 off (default).",
      &ren_Clouds
    );
    TConVar<int> gTConVar_ren_SkySimDecals(
      "ren_SkySimDecals",
      "ren_SkySim: 1 (the default) still draws the map's sky decals over the computed sky, 0 leaves them out.",
      &ren_SkySimDecals
    );
    TConVar<int> gTConVar_ren_SkySimHidden(
      "ren_SkySimHidden",
      "ren_SkySim: 0 (the default) leaves out the sky and its clouds in a view the ground fills, 1 draws them anyway.",
      &ren_SkySimHidden
    );
    TConVar<int> gTConVar_ren_SkySimRows(
      "ren_SkySimRows",
      "ren_SkySim: 1 (the default) computes the sky and its clouds only in the rows of the view that can look at or "
      "over the horizon and leaves the rows below black, as the sky's shader makes them; 0 computes every pixel.",
      &ren_SkySimRows
    );
    TConVar<int> gTConVar_ren_CloudsHalf(
      "ren_CloudsHalf",
      "ren_Clouds: 1 (the default) marches the clouds at half resolution and blends them up (a quarter of the cost), "
      "0 marches every pixel.",
      &ren_CloudsHalf
    );
    int ren_SkySimHorizonEvery = 50;
    TConVar<int> gTConVar_ren_SkySimHorizonEvery(
      "ren_SkySimHorizonEvery",
      "ren_SkySim: the colours of the horizon for the distance haze are worked out again every this many milliseconds "
      "while clouds move over it (50 the default, 0 every frame), and at once when the light or the place changes.",
      &ren_SkySimHorizonEvery
    );
    TConVar<int> gTConVar_ren_CloudsQuads(
      "ren_CloudsQuads",
      "ren_CloudsHalf: 1 (the default) shares the samples of the blend up between the four pixels of a 2x2 block, "
      "0 reads all sixteen at every pixel.",
      &ren_CloudsQuads
    );
    TConVar<int> gTConVar_ren_CloudsSkipEmpty(
      "ren_CloudsSkipEmpty",
      "ren_Clouds, ren_CloudShadows: 1 (the default) leaves out the places where the noise can't make a cloud, "
      "0 works the cloud out at every place.",
      &ren_CloudsSkipEmpty
    );
    TConVar<float> gTConVar_ren_CloudShadows(
      "ren_CloudShadows",
      "ren_Clouds: how dark the clouds' shadows on the ground are, 0 (none, the default) to 1, where the thickest "
      "cloud "
      "takes 0.3 of the sun's light; Options > Video > Cloud shadows sets 0.25 (Light) or 0.45 (Full).",
      &ren_CloudShadows
    );
    TConVar<float> gTConVar_ren_CloudsCoverage(
      "ren_CloudsCoverage",
      "ren_Clouds: share of the sky the clouds cover, 0 to 1 (0.45 the default).",
      &ren_CloudsCoverage
    );
    TConVar<float> gTConVar_ren_CloudsDensity(
      "ren_CloudsDensity",
      "ren_Clouds: the clouds' density, light lost per kilometre inside them (12 the default), 1 to 100.",
      &ren_CloudsDensity
    );
    TConVar<int> gTConVar_ren_CloudsSteps(
      "ren_CloudsSteps",
      "ren_Clouds: samples per pixel through the cloud layer, 4 to 64 (48 the default).",
      &ren_CloudsSteps
    );

    struct SkySimConstants
    {
      VMatrix4 inverseViewProjection;
      float viewRect[4];
      float sun[4];
      float skyColor[4];
      float horizonColor[4];
      float output[4];
      float clouds[4];
      float world[4];
      float sunTint[4];
      VMatrix4 shadowMatrix;
      float shadowParams[4];
      float shadowCascades[scfa::gal::effects::kShadowCascadeVectors][4];
      float eye[4];
      float disc[4];
      float discLook[4];
    };
    static_assert(sizeof(SkySimConstants) == 464, "SkySimConstants matches the shader's cbuffer");

    /**
     * Table sizes, as in SkySimShader.h.
     */
    constexpr std::uint32_t kTransmittanceWidth = 256U;
    constexpr std::uint32_t kTransmittanceHeight = 64U;
    constexpr std::uint32_t kMultiScatterWidth = 32U;
    constexpr std::uint32_t kMultiScatterHeight = 32U;
    constexpr std::uint32_t kSkyViewWidth = 192U;
    constexpr std::uint32_t kSkyViewHeight = 108U;
    constexpr std::uint32_t kNoiseSize = 64U;
    constexpr std::uint32_t kHorizonBins = 32U;

    /**
     * The cloud layer, km over the ground.
     */
    constexpr float kCloudBottom = 1.5f;
    constexpr float kCloudTop = 3.2f;
    constexpr float kKilometresPerUnit = 0.02f;

    /**
     * The sun's angular radius at ren_SkySimSunSize 1, radians (about 1 degree, larger than the real 0.27).
     */
    constexpr float kSunRadius = 0.0175f;
  } // namespace

  // Defined in moho/app/WxRuntimeTypes.cpp.
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();

  namespace
  {
    /**
     * The most a cloud takes of the sun's light: it spreads the rest over the sky, so ground under it is never dark.
     */
    constexpr float kDarkestCloud = 0.3f;

    /**
     * The share of open level ground's light that the sun gives (the rest is the sky's): what a cloud in front of the
     * sun takes away.
     */
    float SunShareOnOpenGround()
    {
      const IWldTerrainRes* const terrain = REN_GetTerrainRes();
      if (terrain == nullptr) {
        return 1.0f;
      }
      const std::array<float, 3> left = GroundLightInShadow(*terrain);
      return 1.0f - (0.3f * left[0] + 0.59f * left[1] + 0.11f * left[2]);
    }

    /**
     * The clouds' noise as SkySimShader.h's LatticeHash, ValueNoise and Fbm make it.
     */
    float LatticeHash(
      const std::uint32_t x,
      const std::uint32_t y,
      const std::uint32_t z,
      const std::uint32_t period
    )
    {
      std::uint32_t h = ((x % period) * 73856093U) ^ ((y % period) * 19349663U) ^ ((z % period) * 83492791U);
      h ^= h >> 13U;
      h *= 0x5bd1e995U;
      h ^= h >> 15U;
      return static_cast<float>(h & 0xFFFFU) / 65535.0f;
    }

    float Fbm(
      std::array<float, 3> p,
      std::uint32_t period,
      const int octaves
    )
    {
      float sum = 0.0f;
      float amplitude = 0.5f;
      float total = 0.0f;
      for (int octave = 0; octave < octaves; ++octave) {
        std::array<std::uint32_t, 3> cell{};
        std::array<float, 3> weight{};
        for (std::size_t axis = 0U; axis < 3U; ++axis) {
          const float base = std::floor(p[axis]);
          const float f = p[axis] - base;
          cell[axis] = static_cast<std::uint32_t>(base);
          weight[axis] = f * f * (3.0f - 2.0f * f);
          p[axis] *= 2.0f;
        }
        float value = 0.0f;
        for (std::uint32_t corner = 0U; corner < 8U; ++corner) {
          const std::uint32_t dx = corner & 1U;
          const std::uint32_t dy = (corner >> 1U) & 1U;
          const std::uint32_t dz = corner >> 2U;
          value += (dx != 0U ? weight[0] : 1.0f - weight[0]) * (dy != 0U ? weight[1] : 1.0f - weight[1]) *
            (dz != 0U ? weight[2] : 1.0f - weight[2]) * LatticeHash(cell[0] + dx, cell[1] + dy, cell[2] + dz, period);
        }
        sum += value * amplitude;
        total += amplitude;
        amplitude *= 0.5f;
        period *= 2U;
      }
      return sum / total;
    }

    constexpr float kEye = 0.5f; // the shader's kCameraHeight

    /**
     * The cloud along `towards` from the ground at `x`, `z` (km), its optical depth over at most `longest` km: as
     * CloudShadowCS sums it towards the sun, in `steps` samples.
     */
    float CloudAlong(
      const float x,
      const float z,
      const float* const towards,
      const int steps,
      const float longest,
      const SkySimConstants& sky
    )
    {
      const float enter = (sky.clouds[2] - kEye) / towards[1];
      const float step = std::min((sky.clouds[3] - kEye) / towards[1] - enter, longest) / static_cast<float>(steps);
      const float coverage = std::clamp(sky.output[3], 0.0f, 1.0f);
      float optical = 0.0f;
      for (int i = 0; i < steps; ++i) {
        const float t = enter + (static_cast<float>(i) + 0.5f) * step;
        const float y = kEye + towards[1] * t;
        const float share =
          std::clamp((y - sky.clouds[2]) / std::max(sky.clouds[3] - sky.clouds[2], 0.01f), 0.0f, 1.0f);
        const float profile = std::clamp(share * 5.0f, 0.0f, 1.0f) * std::clamp((1.0f - share) * 2.5f, 0.0f, 1.0f);
        const float px = x + towards[0] * t + 0.012f * sky.output[2];
        const float py = y * 2.0f;
        const float pz = z + towards[2] * t + 0.006f * sky.output[2];
        const auto wrap = [](const float v) {
          return v - std::floor(v);
        };
        const std::array<float, 3> q{
          wrap((0.8660f * px + 0.3536f * py - 0.3536f * pz) / 14.0f),
          wrap((-0.2500f * px + 0.9186f * py + 0.3062f * pz) / 14.0f),
          wrap((0.4330f * px - 0.1768f * py + 0.8839f * pz) / 14.0f)
        };
        const float shape = Fbm({q[0] * 4.0f, q[1] * 4.0f, q[2] * 4.0f}, 4U, 4);
        const float billow = 1.0f - std::abs(2.0f * Fbm({q[0] * 8.0f, q[1] * 8.0f, q[2] * 8.0f}, 8U, 3) - 1.0f);
        const float n = shape + (billow - shape) * 0.35f;
        optical +=
          std::clamp((n * profile - (1.0f - coverage)) / std::max(coverage, 0.05f), 0.0f, 1.0f) * sky.clouds[1] * step;
      }
      return optical;
    }

    /**
     * The same between the sun and the ground.
     */
    float CloudAlongSun(
      const float x,
      const float z,
      const SkySimConstants& sky
    )
    {
      return CloudAlong(x, z, sky.sun, 4, std::numeric_limits<float>::infinity(), sky);
    }
  } // namespace

  SkySim& SkySim::Get()
  {
    static SkySim sSky;
    return sSky;
  }

  bool SkySim::IsSupported()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = SkySim();
      mDevice = device;
      scfa::gal::DeviceContext* const context = device->GetDeviceContext();
      const bool modern = context != nullptr &&
        (context->mDeviceType == scfa::gal::DeviceApi::Direct3D12 ||
         context->mDeviceType == scfa::gal::DeviceApi::Vulkan);
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (modern && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc compute{};
        compute.name = "SkySimTransmittance";
        compute.source = kSkySimShaderSource;
        compute.sourceBytes = sizeof(kSkySimShaderSource) - 1U;
        compute.computeEntry = "TransmittanceCS";
        mTransmittanceProgram = device->CreateGpuProgram(compute);
        compute.name = "SkySimMultiScatter";
        compute.computeEntry = "MultiScatterCS";
        mMultiScatterProgram = device->CreateGpuProgram(compute);
        compute.name = "SkySimSkyView";
        compute.computeEntry = "SkyViewCS";
        mSkyViewProgram = device->CreateGpuProgram(compute);
        compute.name = "SkySimNoise";
        compute.computeEntry = "NoiseCS";
        mNoiseProgram = device->CreateGpuProgram(compute);
        compute.name = "SkySimNoiseCells";
        compute.computeEntry = "NoiseCellsCS";
        mNoiseCellsProgram = device->CreateGpuProgram(compute);
        compute.name = "SkySimHorizon";
        compute.computeEntry = "HorizonCS";
        mHorizonProgram = device->CreateGpuProgram(compute);

        scfa::gal::GpuProgramDesc draw{};
        draw.name = "SkySim";
        draw.source = kSkySimShaderSource;
        draw.sourceBytes = sizeof(kSkySimShaderSource) - 1U;
        draw.vertexEntry = "SkyVS";
        draw.pixelEntry = "SkyPS";
        draw.blend = scfa::gal::GpuBlend::Opaque;
        draw.colorWriteMask = 0x0FU; // alpha is the glow amount: the sun's disc glows, the sky is 0 as the clear
        draw.depthTest = false;
        draw.depthWrite = false;
        draw.cullBackFaces = false;
        mSkyProgram = device->CreateGpuProgram(draw);
        draw.name = "SkySimDark";
        draw.pixelEntry = "SkyDarkPS";
        mSkyDarkProgram = device->CreateGpuProgram(draw);
        draw.name = "SkySimClouds";
        draw.pixelEntry = "CloudsPS";
        draw.blend = scfa::gal::GpuBlend::AlphaBlend;
        draw.colorWriteMask = 0x07U; // the glow under a cloud stays: the bloom of a sun behind thin cloud
        mCloudsProgram = device->CreateGpuProgram(draw);
        draw.name = "SkySimCloudsUp";
        draw.pixelEntry = "CloudsUpPS";
        mCloudsUpProgram = device->CreateGpuProgram(draw);
        const std::string quads = std::string(kQuadShareShaderHelpers) + kSkySimShaderSource + kSkySimQuadsShaderSource;
        scfa::gal::GpuProgramDesc shared = draw;
        shared.name = "SkySimCloudsUpInQuads";
        shared.source = quads.c_str();
        shared.sourceBytes = quads.size();
        shared.pixelEntry = "CloudsUpInQuadsPS";
        mCloudsUpInQuads = device->CreateGpuProgram(shared);
        compute.name = "SkySimCloudShadow";
        compute.computeEntry = "CloudShadowCS";
        mShadowProgram = device->CreateGpuProgram(compute);
        draw.name = "SkySimCloudShadowBlend";
        draw.pixelEntry = "CloudShadowPS";
        draw.blend = scfa::gal::GpuBlend::Multiply;
        draw.colorWriteMask = 0x07U;
        mShadowBlendProgram = device->CreateGpuProgram(draw);
        compute.name = "SkySimCloudsHalf";
        compute.computeEntry = "CloudsHalfCS";
        mCloudsHalfProgram = device->CreateGpuProgram(compute);

        const auto table = [&](const char* name, const std::uint32_t elements) {
          scfa::gal::GpuBufferDesc desc{};
          desc.name = name;
          desc.stride = 4U * sizeof(float);
          desc.capacity = elements;
          desc.shaderWrite = true;
          return device->CreateGpuBuffer(desc);
        };
        mTransmittance = table("SkySimTransmittance", kTransmittanceWidth * kTransmittanceHeight);
        mMultiScatter = table("SkySimMultiScatter", kMultiScatterWidth * kMultiScatterHeight);
        mSkyView = table("SkySimSkyView", kSkyViewWidth * kSkyViewHeight);
        mNoise = table("SkySimNoise", kNoiseSize * kNoiseSize * kNoiseSize);
        mHorizon = table("SkySimHorizon", kHorizonBins);
        mHorizonFor.clear();
      }
      mSupported = mTransmittanceProgram != nullptr && mMultiScatterProgram != nullptr && mSkyViewProgram != nullptr &&
        mSkyProgram != nullptr && mNoiseProgram != nullptr && mCloudsProgram != nullptr && mTransmittance != nullptr &&
        mMultiScatter != nullptr && mSkyView != nullptr && mNoise != nullptr;
      if (mSupported) {
        scfa::Logf("SkySim: computed sky available on this renderer (ren_SkySim %d)", ren_SkySim);
      }
    }
    return mSupported;
  }

  namespace
  {
    /**
     * Whether the ground covers every pixel: the camera is over the map, and so is each corner's ray until it is
     * below the lowest ground, so every ray between them meets the ground on its way.
     */
    [[nodiscard]] bool GroundFillsView(
      const GeomCamera3& camera,
      const VMatrix4& inverseViewProjection,
      const CHeightField& ground
    )
    {
      constexpr float kMargin = 1.0f;
      const auto& eye = camera.inverseView.r[3];
      const float farX = static_cast<float>(ground.Width() - 1) - kMargin;
      const float farZ = static_cast<float>(ground.Height() - 1) - kMargin;
      const auto over = [farX, farZ](const float x, const float z) {
        return x >= kMargin && x <= farX && z >= kMargin && z <= farZ;
      };
      if (!over(eye.x, eye.z) || eye.y <= ground.GetElevation(eye.x, eye.z)) {
        return false;
      }
      const auto& m = inverseViewProjection.r;
      for (const float cornerX : {-1.0f, 1.0f}) {
        for (const float cornerY : {-1.0f, 1.0f}) {
          const float w = cornerX * m[0].w + cornerY * m[1].w + 0.5f * m[2].w + m[3].w;
          const float x = (cornerX * m[0].x + cornerY * m[1].x + 0.5f * m[2].x + m[3].x) / w;
          const float y = (cornerX * m[0].y + cornerY * m[1].y + 0.5f * m[2].y + m[3].y) / w;
          const float z = (cornerX * m[0].z + cornerY * m[1].z + 0.5f * m[2].z + m[3].z) / w;
          if (!(y < 0.0f)) {
            return false; // not downwards
          }
          const float along = -eye.y / y; // to height 0, which no ground is below
          if (!over(eye.x + x * along, eye.z + z * along)) {
            return false;
          }
        }
      }
      return true;
    }
  } // namespace

  bool SkySim::Render(
    const GeomCamera3& camera,
    const SkyDome& dome,
    const float seconds,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    if (ren_SkySim == 0 || width < 1 || height < 1 || !IsSupported()) {
      mHorizonValid = false;
      return false;
    }
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (terrain == nullptr) {
      mHorizonValid = false;
      return false;
    }
    moho::math::Vector3f sunVector = terrain->GetSunDirection();
    sunVector.Normalize();
    const float sun[3] = {sunVector.X(), sunVector.Y(), sunVector.Z()};

    const scfa::gal::RenderProfileScope profile("SkySim"); // FAF instrumentation (scfa/gal/RenderProfiler.h)
    SkySimConstants constants{};
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.viewRect[0] = static_cast<float>(x);
    constants.viewRect[1] = static_cast<float>(y);
    constants.viewRect[2] = static_cast<float>(width);
    constants.viewRect[3] = static_cast<float>(height);
    constants.sun[0] = sun[0];
    constants.sun[1] = sun[1];
    constants.sun[2] = sun[2];
    constants.sun[3] = kSunRadius * std::clamp(ren_SkySimSunSize, 0.0f, 4.0f);
    constants.skyColor[0] = dome.mSkyColor.X();
    constants.skyColor[1] = dome.mSkyColor.Y();
    constants.skyColor[2] = dome.mSkyColor.Z();
    constants.skyColor[3] = std::clamp(ren_SkySimTint, 0.0f, 1.0f);
    constants.horizonColor[0] = dome.mHorizonColor.X();
    constants.horizonColor[1] = dome.mHorizonColor.Y();
    constants.horizonColor[2] = dome.mHorizonColor.Z();
    // Added in our engine implementation (docs/modding/MAP_ENVIRONMENT.md): the sky dims with the hour's light as
    // the ground under it does; without it the moon would light a day's sky.
    const float* const hour = Environment::Get().LightTint();
    const float hourLight = 0.2126f * hour[0] + 0.7152f * hour[1] + 0.0722f * hour[2];
    constants.horizonColor[3] = std::clamp(ren_SkySimBrightness, 0.1f, 4.0f) * hourLight;
    constants.output[0] = HdrRenderer::Get().InView() ? 1.0f : 0.0f;
    constants.output[1] = ren_Clouds != 0 ? 1.0f : 0.0f;
    constants.output[2] = std::fmod(std::max(seconds, 0.0f), 100000.0f);
    constants.output[3] = std::clamp(ren_CloudsCoverage, 0.0f, 1.0f);
    constants.clouds[0] = static_cast<float>(std::clamp(ren_CloudsSteps, 4, 64));
    constants.clouds[1] = std::clamp(ren_CloudsDensity, 1.0f, 100.0f);
    constants.clouds[2] = kCloudBottom;
    constants.clouds[3] = kCloudTop;
    std::copy(sun, sun + 3, constants.disc);
    constants.disc[3] = 1.0f;
    // ren_SunDisc: its own disc in this one's place, so the clouds drawn next cover it
    if (const SunDisc::Placed* const placed = SunDisc::Get().Now(); placed != nullptr) {
      std::ranges::copy(placed->direction, constants.disc);
      constants.disc[3] = placed->shown;
      constants.sun[3] = placed->radius;
      constants.discLook[0] = placed->slope;
      constants.discLook[1] = placed->moon ? 2.0f : 1.0f;
      constants.discLook[2] = SunDisc::CloudGap() * placed->shown;
    }
    // A world unit is about 20 m (a 5 km map is 256 units across).
    constants.world[0] = camera.inverseView.r[3].x * kKilometresPerUnit;
    constants.world[1] = camera.inverseView.r[3].z * kKilometresPerUnit;
    constants.world[2] = camera.inverseView.r[3].y;
    constants.world[3] = kDarkestCloud * (1.0f - std::exp(-3.0f * std::clamp(ren_CloudShadows, 0.0f, 1.0f)));
    const moho::math::Vector3f sunColor = terrain->GetSunColor();
    const float brightest = std::max({sunColor.X(), sunColor.Y(), sunColor.Z(), 1.0e-4f});
    constants.sunTint[0] = std::max(sunColor.X(), 0.0f) / brightest;
    constants.sunTint[1] = std::max(sunColor.Y(), 0.0f) / brightest;
    constants.sunTint[2] = std::max(sunColor.Z(), 0.0f) / brightest;
    constants.sunTint[3] = ren_CloudsSkipEmpty != 0 && mNoiseCellsProgram != nullptr ? 1.0f : 0.0f;

    if (!mTablesBuilt) {
      scfa::gal::GpuDispatch transmittance{};
      transmittance.program = mTransmittanceProgram.get();
      transmittance.bindings.constants = &constants;
      transmittance.bindings.constantBytes = sizeof(constants);
      transmittance.bindings.writeBuffers[0] = mTransmittance.get();
      transmittance.groupsX = (kTransmittanceWidth + 7U) / 8U;
      transmittance.groupsY = (kTransmittanceHeight + 7U) / 8U;
      mDevice->DispatchGpuProgram(transmittance);

      scfa::gal::GpuDispatch multiScatter{};
      multiScatter.program = mMultiScatterProgram.get();
      multiScatter.bindings.constants = &constants;
      multiScatter.bindings.constantBytes = sizeof(constants);
      multiScatter.bindings.readBuffers[0] = mTransmittance.get();
      multiScatter.bindings.writeBuffers[1] = mMultiScatter.get();
      multiScatter.groupsX = (kMultiScatterWidth + 7U) / 8U;
      multiScatter.groupsY = (kMultiScatterHeight + 7U) / 8U;
      mDevice->DispatchGpuProgram(multiScatter);

      scfa::gal::GpuDispatch noise{};
      noise.program = mNoiseProgram.get();
      noise.bindings.constants = &constants;
      noise.bindings.constantBytes = sizeof(constants);
      noise.bindings.writeBuffers[1] = mNoise.get();
      noise.groupsX = kNoiseSize / 4U;
      noise.groupsY = kNoiseSize / 4U;
      noise.groupsZ = kNoiseSize / 4U;
      mDevice->DispatchGpuProgram(noise);
      if (mNoiseCellsProgram != nullptr) {
        noise.program = mNoiseCellsProgram.get();
        mDevice->DispatchGpuProgram(noise);
      }
      mTablesBuilt = true;
      scfa::Logf("SkySim: transmittance, multiple-scattering and cloud noise tables built (ren_SkySim)");
    }
    if (sun[0] != mSkyViewSun[0] || sun[1] != mSkyViewSun[1] || sun[2] != mSkyViewSun[2]) {
      scfa::gal::GpuDispatch skyView{};
      skyView.program = mSkyViewProgram.get();
      skyView.bindings.constants = &constants;
      skyView.bindings.constantBytes = sizeof(constants);
      skyView.bindings.readBuffers[0] = mTransmittance.get();
      skyView.bindings.readBuffers[1] = mMultiScatter.get();
      skyView.bindings.writeBuffers[0] = mSkyView.get();
      skyView.groupsX = (kSkyViewWidth + 7U) / 8U;
      skyView.groupsY = (kSkyViewHeight + 7U) / 8U;
      mDevice->DispatchGpuProgram(skyView);
      std::copy(sun, sun + 3, mSkyViewSun);
      scfa::Logf(
        "SkySim: sky-view table built for the sun at (%.3f, %.3f, %.3f); map sky (%.3f, %.3f, %.3f), horizon (%.3f, "
        "%.3f, %.3f) (ren_SkySim)",
        sun[0],
        sun[1],
        sun[2],
        dome.mSkyColor.X(),
        dome.mSkyColor.Y(),
        dome.mSkyColor.Z(),
        dome.mHorizonColor.X(),
        dome.mHorizonColor.Y(),
        dome.mHorizonColor.Z()
      );
    }

    const auto* const bytes = reinterpret_cast<const std::uint8_t*>(&constants);
    mLastConstants.assign(bytes, bytes + sizeof(constants));

    // The horizon all round, for the atmosphere's distance haze: one small dispatch with the same constants. Without
    // clouds it stays as it is until the light changes; clouds drift slowly over it, and look different from elsewhere.
    mHorizonValid = mHorizonProgram != nullptr && mHorizon != nullptr;
    SkySimConstants look = constants;
    look.inverseViewProjection = {};
    std::fill(std::begin(look.viewRect), std::end(look.viewRect), 0.0f);
    look.output[2] = 0.0f;
    look.sun[3] = 0.0f; // the horizon is the sky's without the disc
    std::fill(std::begin(look.disc), std::end(look.disc), 0.0f);
    std::fill(std::begin(look.discLook), std::end(look.discLook), 0.0f);
    std::fill_n(look.world, 3, 0.0f);
    const auto* const lookBytes = reinterpret_cast<const std::uint8_t*>(&look);
    const bool sameLook = std::ranges::equal(mHorizonFor, std::span(lookBytes, sizeof(look)));
    const float moved = std::hypot(constants.world[0] - mHorizonPlace[0], constants.world[1] - mHorizonPlace[1]);
    const float since = std::fabs(constants.output[2] - mHorizonSeconds) * 1000.0f;
    const bool sameClouds = moved < kKilometresPerUnit && since < static_cast<float>(ren_SkySimHorizonEvery);
    const bool kept = sameLook && (ren_Clouds == 0 || (ren_SkySimHorizonEvery > 0 && sameClouds));
    if (mHorizonValid && !kept) {
      mHorizonFor.assign(lookBytes, lookBytes + sizeof(look));
      std::copy_n(constants.world, 2, mHorizonPlace);
      mHorizonSeconds = constants.output[2];
      scfa::gal::GpuDispatch horizon{};
      horizon.program = mHorizonProgram.get();
      horizon.bindings.constants = &constants;
      horizon.bindings.constantBytes = sizeof(constants);
      horizon.bindings.readBuffers[0] = mTransmittance.get();
      horizon.bindings.readBuffers[2] = mSkyView.get();
      horizon.bindings.readBuffers[3] = mNoise.get();
      horizon.bindings.writeBuffers[0] = mHorizon.get();
      horizon.groupsX = 1U;
      horizon.groupsY = 1U;
      mDevice->DispatchGpuProgram(horizon);
    }

    mHidden = ren_SkySimHidden == 0 && ren_Terrain && ren_TerrainSurface && terrain->mMap != nullptr &&
      terrain->mMap->mHeightField != nullptr &&
      GroundFillsView(camera, constants.inverseViewProjection, *terrain->mMap->mHeightField);
    if (mHidden) {
      return true;
    }
    mView[0] = x;
    mView[1] = y;
    mView[2] = width;
    mView[3] = height;
    mRows = ren_SkySimRows != 0 && mSkyDarkProgram != nullptr
      ? SkyRows::Of(&constants.inverseViewProjection.r[0].x, height)
      : SkyRows::All(height);
    scfa::gal::GpuDrawCall draw{};
    draw.program = mSkyProgram.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mTransmittance.get();
    draw.bindings.readBuffers[2] = mSkyView.get();
    draw.bindings.readBuffers[3] = mNoise.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    DrawRows(draw, 0, mRows.sky);
    if (mRows.sky < height) {
      scfa::gal::GpuDrawCall dark{};
      dark.program = mSkyDarkProgram.get();
      dark.bindings.constants = &constants;
      dark.bindings.constantBytes = sizeof(constants);
      dark.vertexCountPerInstance = 3U;
      dark.instanceCount = 1U;
      DrawRows(dark, mRows.sky, height);
    }
    return true;
  }

  void SkySim::DrawRows(
    const scfa::gal::GpuDrawCall& call,
    const int first,
    const int end
  )
  {
    if (first >= end) {
      return;
    }
    if (first == 0 && end == mView[3]) {
      mDevice->DrawGpuProgram(call);
      return;
    }
    // The shaders place a pixel by its position in the target, so a smaller viewport only cuts what is drawn.
    CD3DDevice* const device = D3D_GetDevice();
    moho::math::Vector2i position{mView[0], mView[1] + first};
    moho::math::Vector2i size{mView[2], end - first};
    device->SetViewport(&position, &size, 0.0f, 1.0f);
    mDevice->DrawGpuProgram(call);
    position = moho::math::Vector2i{mView[0], mView[1]};
    size = moho::math::Vector2i{mView[2], mView[3]};
    device->SetViewport(&position, &size, 0.0f, 1.0f);
  }

  scfa::gal::GpuBuffer* SkySim::TakeHorizonLight() noexcept
  {
    const bool valid = mHorizonValid;
    mHorizonValid = false;
    return valid ? mHorizon.get() : nullptr;
  }

  bool SkySim::HasCloudShadows() const noexcept
  {
    return ren_Clouds != 0 && ren_SkySim != 0 && ren_CloudShadows > 0.0f && mSupported && mShadowProgram != nullptr &&
      mShadowBlendProgram != nullptr && mLastConstants.size() == sizeof(SkySimConstants);
  }

  std::array<float, 16> SkySim::CloudsOverShadowMap(
    const VMatrix4& shadowViewProjection
  ) const
  {
    std::array<float, 16> cover{};
    const IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (
      !HasCloudShadows() || terrain == nullptr || terrain->mMap == nullptr || terrain->mMap->mHeightField == nullptr
    ) {
      return cover;
    }
    SkySimConstants last{};
    std::memcpy(static_cast<void*>(&last), mLastConstants.data(), sizeof(last));
    const VMatrix4& m = shadowViewProjection;
    const float det = m.r[0].x * m.r[2].y - m.r[2].x * m.r[0].y;
    if (last.sun[1] <= 0.05f || std::abs(det) < 1.0e-12f) {
      return cover;
    }
    for (std::size_t i = 0U; i < cover.size(); ++i) {
      const float clipX = static_cast<float>(i % 4U) * (2.0f / 3.0f) - 1.0f;
      const float clipY = 1.0f - static_cast<float>(i / 4U) * (2.0f / 3.0f);
      // where the light's ray at this point meets the ground, in two steps
      float x = 0.0f;
      float z = 0.0f;
      float height = 20.0f;
      for (int step = 0; step < 2; ++step) {
        const float a = clipX - m.r[3].x - height * m.r[1].x;
        const float b = clipY - m.r[3].y - height * m.r[1].y;
        x = (a * m.r[2].y - b * m.r[2].x) / det;
        z = (b * m.r[0].x - a * m.r[0].y) / det;
        height = terrain->mMap->mHeightField->GetElevation(x, z);
      }
      const float taken = 1.0f - std::exp(-CloudAlongSun(x * kKilometresPerUnit, z * kKilometresPerUnit, last));
      cover[i] = 0.7f * std::clamp(taken * last.world[3] / 0.22f, 0.0f, 1.0f);
    }
    return cover;
  }

  float SkySim::LightThroughClouds(
    const std::array<float, 3>& direction
  ) const
  {
    // as the clouds are marched (MarchClouds): none under this slope or past this distance, and no more than 15 km
    constexpr float kFarthest = 60.0f;
    if (ren_Clouds == 0 || !mSupported || mLastConstants.size() != sizeof(SkySimConstants) || direction[1] < 0.02f) {
      return 1.0f;
    }
    SkySimConstants last{};
    std::memcpy(static_cast<void*>(&last), mLastConstants.data(), sizeof(last));
    const float enter = (last.clouds[2] - kEye) / direction[1];
    if (enter > kFarthest) {
      return 1.0f;
    }
    const float longest = std::min(15.0f, kFarthest - enter);
    const float through = std::exp(-CloudAlong(last.world[0], last.world[1], direction.data(), 8, longest, last));
    // the disc is what this is asked for, and the clouds open round it (ren_SunDiscGap)
    return 1.0f + (through - 1.0f) * std::exp(-enter / 35.0f) * (1.0f - std::min(1.3f * last.discLook[2], 1.0f));
  }

  void SkySim::PrepareCloudShadows(
    const GeomCamera3& camera,
    const Shadow* const shadow,
    const bool keepSun
  )
  {
    const bool any = WriteShadowTerms(camera, shadow, keepSun);
    mShadowPass.Write(any, true);
  }

  scfa::gal::GpuBuffer* SkySim::TakeCloudShadows(
    const int x,
    const int y,
    const int width,
    const int height
  ) noexcept
  {
    if (!mShadowPass.CanTake()) {
      return nullptr;
    }
    // the terms lie over the view the sky was drawn for
    SkySimConstants last{};
    std::memcpy(static_cast<void*>(&last), mLastConstants.data(), sizeof(last));
    const float view[4] = {
      static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height)
    };
    if (!std::ranges::equal(view, last.viewRect)) {
      return nullptr;
    }
    mShadowPass.Take();
    return mShadowTerms.get();
  }

  void SkySim::RenderCloudShadows(
    const GeomCamera3& camera,
    const Shadow* const shadow,
    const bool keepSun
  )
  {
    if (!mShadowPass.WrittenAhead()) {
      const bool any = WriteShadowTerms(camera, shadow, keepSun);
      mShadowPass.Write(any, false);
    }
    if (!mShadowPass.Finish()) {
      return;
    }
    const scfa::gal::RenderProfileScope profile("SkySimCloudShadows"); // FAF instrumentation
    scfa::gal::GpuDrawCall draw{};
    draw.program = mShadowBlendProgram.get();
    draw.bindings.constants = mLastConstants.data(); // it reads the view's place alone
    draw.bindings.constantBytes = static_cast<std::uint32_t>(mLastConstants.size());
    draw.bindings.readBuffers[1] = mShadowTerms.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }

  bool SkySim::WriteShadowTerms(
    const GeomCamera3& camera,
    const Shadow* const shadow,
    const bool keepSun
  )
  {
    mSunOnGround = false;
    const bool shadows = HasCloudShadows();
    if (
      !shadows &&
      (!keepSun || ren_SkySim == 0 || !mSupported || mShadowProgram == nullptr ||
       mLastConstants.size() != sizeof(SkySimConstants))
    ) {
      return false;
    }
    SkySimConstants constants{};
    std::memcpy(static_cast<void*>(&constants), mLastConstants.data(), sizeof(constants));
    // This frame's camera (the sky pass ran with the same one).
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.eye[0] = camera.inverseView.r[3].x;
    constants.eye[1] = camera.inverseView.r[3].y;
    constants.eye[2] = camera.inverseView.r[3].z;
    constants.shadowParams[1] = SunShareOnOpenGround();
    constants.world[3] = shadows ? constants.world[3] : 0.0f;
    // The raw shadow map (depth in red, 0 in green on meshes), so ground already in a unit's shadow is left alone.
    ID3DRenderTarget::SurfaceHandle shadowSurface{};
    if (shadow != nullptr && shadow->mShadowCameraValid) {
      std::shared_ptr<CD3DRenderTarget> shadowTexture;
      if (shadow->GetShadowMap(shadowTexture); shadowTexture) {
        (void)shadowTexture->GetSurface(shadowSurface);
      }
      if (shadowSurface) {
        constants.shadowMatrix = shadow->mCamera.viewProjection;
        constants.shadowParams[0] = 1.0f;
        std::memcpy(
          constants.shadowCascades, scfa::gal::effects::gShadowCascades.vectors, sizeof(constants.shadowCascades)
        );
      }
    }
    const auto halfWidth = static_cast<std::uint32_t>(std::ceil(constants.viewRect[2] * 0.5f));
    const auto halfHeight = static_cast<std::uint32_t>(std::ceil(constants.viewRect[3] * 0.5f));
    if (halfWidth == 0U || halfHeight == 0U) {
      return false;
    }
    const std::uint32_t needed = halfWidth * halfHeight;
    if (mShadowTerms == nullptr || needed > mShadowTermsCapacity) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "SkySimCloudShadows";
      desc.stride = 4U * sizeof(float);
      desc.capacity = needed;
      desc.shaderWrite = true;
      mShadowTerms = mDevice->CreateGpuBuffer(desc);
      mShadowTermsCapacity = mShadowTerms != nullptr ? needed : 0U;
      if (mShadowTerms == nullptr) {
        return false;
      }
    }
    const scfa::gal::RenderProfileScope profile("SkySimCloudShadows"); // FAF instrumentation
    scfa::gal::GpuDispatch dispatch{};
    dispatch.program = mShadowProgram.get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.readBuffers[3] = mNoise.get();
    dispatch.bindings.writeBuffers[0] = mShadowTerms.get();
    if (shadowSurface) {
      dispatch.bindings.targets[0] = shadowSurface.get();
    }
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = (halfWidth + 7U) / 8U;
    dispatch.groupsY = (halfHeight + 7U) / 8U;
    mDevice->DispatchGpuProgram(dispatch);

    mSunOnGround = true;
    return shadows;
  }

  bool SkySim::RenderClouds()
  {
    if (ren_Clouds == 0 || !mSupported || mLastConstants.size() != sizeof(SkySimConstants)) {
      return false;
    }
    if (mRows.clouds == 0) {
      return true; // no direction of the view rises: the march gives nothing anywhere
    }
    const scfa::gal::RenderProfileScope profile("SkySimClouds"); // FAF instrumentation (scfa/gal/RenderProfiler.h)
    SkySimConstants constants{};
    std::memcpy(static_cast<void*>(&constants), mLastConstants.data(), sizeof(constants));
    const auto halfWidth = static_cast<std::uint32_t>(std::ceil(constants.viewRect[2] * 0.5f));
    const auto halfHeight = static_cast<std::uint32_t>(std::ceil(constants.viewRect[3] * 0.5f));
    if (
      ren_CloudsHalf != 0 && mCloudsHalfProgram != nullptr && mCloudsUpProgram != nullptr && halfWidth > 0U &&
      halfHeight > 0U
    ) {
      const std::uint32_t needed = halfWidth * halfHeight;
      if (mCloudTerms == nullptr || needed > mCloudTermsCapacity) {
        scfa::gal::GpuBufferDesc desc{};
        desc.name = "SkySimCloudTerms";
        desc.stride = 4U * sizeof(float);
        desc.capacity = needed;
        desc.shaderWrite = true;
        mCloudTerms = mDevice->CreateGpuBuffer(desc);
        mCloudTermsCapacity = mCloudTerms != nullptr ? needed : 0U;
      }
      if (mCloudTerms != nullptr) {
        scfa::gal::GpuDispatch march{};
        march.program = mCloudsHalfProgram.get();
        march.bindings.constants = mLastConstants.data();
        march.bindings.constantBytes = static_cast<std::uint32_t>(mLastConstants.size());
        march.bindings.readBuffers[0] = mTransmittance.get();
        march.bindings.readBuffers[2] = mSkyView.get();
        march.bindings.readBuffers[3] = mNoise.get();
        march.bindings.writeBuffers[0] = mCloudTerms.get();
        march.groupsX = (halfWidth + 7U) / 8U;
        march.groupsY = (std::min(halfHeight, static_cast<std::uint32_t>(mRows.cloudSamples)) + 7U) / 8U;
        mDevice->DispatchGpuProgram(march);

        scfa::gal::GpuDrawCall up{};
        const bool inQuads = ren_CloudsQuads != 0 && mCloudsUpInQuads != nullptr &&
          QuadsShareSamples(static_cast<int>(constants.viewRect[0]), static_cast<int>(constants.viewRect[1]), 2, 0, 0);
        up.program = (inQuads ? mCloudsUpInQuads : mCloudsUpProgram).get();
        up.bindings.constants = mLastConstants.data();
        up.bindings.constantBytes = static_cast<std::uint32_t>(mLastConstants.size());
        up.bindings.readBuffers[0] = mTransmittance.get();
        up.bindings.readBuffers[1] = mCloudTerms.get();
        up.bindings.readBuffers[2] = mSkyView.get();
        up.vertexCountPerInstance = 3U;
        up.instanceCount = 1U;
        DrawRows(up, 0, mRows.clouds);
        return true;
      }
    }
    scfa::gal::GpuDrawCall draw{};
    draw.program = mCloudsProgram.get();
    draw.bindings.constants = mLastConstants.data();
    draw.bindings.constantBytes = static_cast<std::uint32_t>(mLastConstants.size());
    draw.bindings.readBuffers[0] = mTransmittance.get();
    draw.bindings.readBuffers[2] = mSkyView.get();
    draw.bindings.readBuffers[3] = mNoise.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    DrawRows(draw, 0, mRows.clouds);
    return true;
  }
} // namespace moho
