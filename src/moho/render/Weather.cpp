// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/Weather.h"
#include "moho/render/HdrRenderer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/effects/ShadowCascades.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/Shadow.h"
#include "moho/render/shadow/GroundSunOnce.h"
#include "moho/render/ShadingRate.h"
#include "moho/render/SkyDome.h"
#include "moho/render/WeatherShader.h"
#include "moho/render/WeatherSnowTone.h"
#include "moho/render/environment/Environment.h"
#include "moho/render/lighting/ModernLighting.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/terrain/MediumFidelityTerrain.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  int ren_Weather = 0;
  float ren_WeatherRampSeconds = 60.0f;
  float ren_WeatherAmount = 1.0f;
  int ren_WeatherSnowDebug = 0;
  float ren_WeatherWetDark = 0.24f;
  float ren_WeatherWetColour = 0.2f;
  float ren_WeatherWetSheen = 1.0f;
  float ren_WeatherPuddles = 1.0f;
  float ren_WeatherSnowOnUnits = -1.0f;
  int ren_WeatherSurfaceTiles = 1;
  int ren_WeatherSnowQuads = 1;
  int ren_WeatherSurfaceInDraw = 1;

  namespace
  {
    TConVar<int> gTConVar_ren_Weather(
      "ren_Weather",
      "Direct3D 9, 12 and Vulkan: weather drawn by this client on any map: 1 rain, 2 snow, 3 storm (heavy rain with "
      "lightning), 4 the weather the map's environment file or its scripts give (docs/modding/MAP_ENVIRONMENT.md; none "
      "when they give none), 5 the map's, or weather that changes by itself on a map that gives none, 0 none "
      "(default). It comes and goes over ren_WeatherChangeSeconds; wet ground and snow fade over "
      "ren_WeatherRampSeconds "
      "after it stops.",
      &ren_Weather
    );
    TConVar<float> gTConVar_ren_WeatherRampSeconds(
      "ren_WeatherRampSeconds",
      "ren_Weather: seconds of real time, none of it in a pause, for full rain or snow to make the ground wet or "
      "snowed "
      "over (60 the default); it dries or thaws over twice that. 0 at once.",
      &ren_WeatherRampSeconds
    );
    TConVar<int> gTConVar_ren_WeatherSnowDebug(
      "ren_WeatherSnowDebug",
      "ren_Weather snow: 1 shows the ground's normal the snow reads, 2 green where it reads it and red where it uses "
      "the "
      "terrain mesh's own slope, 0 off (default).",
      &ren_WeatherSnowDebug
    );
    TConVar<float> gTConVar_ren_WeatherAmount(
      "ren_WeatherAmount",
      "ren_Weather: how many drops or flakes fall, 0.1 to 3 (1 the default).",
      &ren_WeatherAmount
    );
    TConVar<float> gTConVar_ren_WeatherWetDark(
      "ren_WeatherWetDark",
      "ren_Weather rain: how much darker fully wet ground is, 0 (as dry) to 0.8; 0.24 the default. The wettest "
      "stretches go half as far again, the driest half as far.",
      &ren_WeatherWetDark
    );
    TConVar<float> gTConVar_ren_WeatherWetColour(
      "ren_WeatherWetColour",
      "ren_Weather rain, not on Direct3D 9: how much deeper the colour of wet ground is, 0 (as dry) to 1; 0.2 the "
      "default.",
      &ren_WeatherWetColour
    );
    TConVar<float> gTConVar_ren_WeatherWetSheen(
      "ren_WeatherWetSheen",
      "ren_Weather rain: the soft sheen of wet ground between the puddles, 0 (matte) to 3; 1 the default.",
      &ren_WeatherWetSheen
    );
    TConVar<float> gTConVar_ren_WeatherPuddles(
      "ren_WeatherPuddles",
      "ren_Weather rain: how far puddles spread in hollows and on level ground, 0 (none) to 3; 1 the default. Only "
      "puddles mirror the sky.",
      &ren_WeatherPuddles
    );
    TConVar<float> gTConVar_ren_WeatherSnowOnUnits(
      "ren_WeatherSnowOnUnits",
      "ren_Weather snow, not on Direct3D 9: how much of it lies on units, buildings and rocks, 0 (none) to 1 (as much "
      "as on the ground). -1, the default: 0.2, which leaves their shape and colours readable, or 0.5 where trees and "
      "rocks draw no snow of their own (without ren_ModernLighting) and count as units.",
      &ren_WeatherSnowOnUnits
    );
    TConVar<int> gTConVar_ren_WeatherSurfaceTiles(
      "ren_WeatherSurfaceTiles",
      "ren_Weather snow, not on Direct3D 9: 1 works out the slope of units, trees and rocks once a pixel, and "
      "their snow only in the 16x16 tiles that have any (default); 0 works on every pixel of the view, with twelve "
      "slopes for each on a unit. The picture is the same.",
      &ren_WeatherSurfaceTiles
    );
    TConVar<int> gTConVar_ren_WeatherSnowQuads(
      "ren_WeatherSnowQuads",
      "ren_Weather snow on the ground, Direct3D 12 and Vulkan: 1 each pixel works out two of the snow's eight slow "
      "noises and 2x2 blocks of pixels share them, and what shows nowhere is left out (default); 0 every pixel works "
      "out everything. The picture is the same.",
      &ren_WeatherSnowQuads
    );
    TConVar<int> gTConVar_ren_WeatherSurfaceInDraw(
      "ren_WeatherSurfaceInDraw",
      "ren_WeatherSurfaceTiles 1, Direct3D 12 with d3d_DepthShared 2: 1 works out the snow on units, trees and rocks "
      "in the draw that puts it over the frame (default); 0 in a compute pass before it, whose numbers the draw reads. "
      "Not while the ground is wet or lightning strikes. The picture is the same.",
      &ren_WeatherSurfaceInDraw
    );

    struct WeatherConstants
    {
      VMatrix4 viewProjection;
      VMatrix4 inverseViewProjection;
      float viewRect[4];
      float eye[4];
      float box[4];
      float fall[4];
      float particle[4];
      float sun[4];
      float sunColor[4];
      float ambient[4];
      float skyTint[4];
      float grid[4];
      VMatrix4 shadowMatrix;
      float shadowParams[4];
      float shadowCascades[scfa::gal::effects::kShadowCascadeVectors][4];
      float mapSun[4];
      float mapAmbience[4];
      float dayTint[4];
      float wetLook[4];
      Lightning::GroundLight strikes[Lightning::kGroundLights];
    };
    static_assert(sizeof(WeatherConstants) == 608, "WeatherConstants matches the shader's cbuffer");

    /**
     * The strengths of wet ground's look, in the order the shaders read them; the colour's is -1 without the frame.
     */
    void ReadWetLook(
      float (&look)[4],
      const bool frameKnown
    )
    {
      look[0] = std::clamp(ren_WeatherWetDark, 0.0f, 0.8f);
      look[1] = frameKnown ? std::clamp(ren_WeatherWetColour, 0.0f, 1.0f) : -1.0f;
      look[2] = std::clamp(ren_WeatherWetSheen, 0.0f, 3.0f);
      look[3] = std::clamp(ren_WeatherPuddles, 0.0f, 3.0f);
    }

    constexpr float kPickedRamp = 0.8f; // after a pick the ground takes at most this part of ren_WeatherChangeSeconds

    /**
     * The kind to draw now: the player's own choice, or the map environment's for "from the map" and "changing".
     */
    [[nodiscard]] int ActiveKind()
    {
      return std::clamp(Environment::Get().WeatherKind(ren_Weather), WeatherClock::kNone, WeatherClock::kStorm);
    }

    /**
     * 16x16 tiles that cover `pixels` one way (WeatherShader.h SurfaceTiles).
     */
    [[nodiscard]] constexpr std::uint32_t TilesAcross(
      const int pixels
    )
    {
      return (static_cast<std::uint32_t>(pixels) + 15U) / 16U;
    }

    /**
     * Drops or flakes in the box at ren_WeatherAmount 1.
     */
    constexpr std::uint32_t kRainParticles = 30000U;
    constexpr std::uint32_t kSnowParticles = 16000U;

    /**
     * The scene's light from the map (as Atmosphere.cpp reads it), with the sky's colour for puddles.
     */
    struct MapLight
    {
      float sun[3]{0.0f, 1.0f, 0.0f};
      float sunColor[3]{1.0f, 1.0f, 1.0f};
      float ambient[3]{0.3f, 0.3f, 0.3f};
      float sky[3]{0.56f, 0.67f, 0.89f};
      /**
       * The map's light as the terrain effect gets it, for the snow on units.
       */
      float mapSun[3]{1.0f, 1.0f, 1.0f};
      float mapAmbience[3]{0.3f, 0.3f, 0.3f};
      float shadowFill[3]{0.0f, 0.0f, 0.0f};
      float multiplier = 1.0f;
    };
  } // namespace

  // Defined in moho/app/WxRuntimeTypes.cpp.
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();

  namespace
  {
    /**
     * Where the screen's four corners look, from the eye.
     */
    [[nodiscard]] std::array<std::array<float, 3>, 4> CornerRays(
      const VMatrix4& inverse
    )
    {
      constexpr float kCorners[4][2] = {{-1.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, -1.0f}, {-1.0f, -1.0f}};
      std::array<std::array<float, 3>, 4> rays{};
      for (std::size_t corner = 0; corner < rays.size(); ++corner) {
        const float x = kCorners[corner][0];
        const float y = kCorners[corner][1];
        const float w = x * inverse.r[0].w + y * inverse.r[1].w + 0.5f * inverse.r[2].w + inverse.r[3].w;
        rays[corner][0] = (x * inverse.r[0].x + y * inverse.r[1].x + 0.5f * inverse.r[2].x + inverse.r[3].x) / w;
        rays[corner][1] = (x * inverse.r[0].y + y * inverse.r[1].y + 0.5f * inverse.r[2].y + inverse.r[3].y) / w;
        rays[corner][2] = (x * inverse.r[0].z + y * inverse.r[1].z + 0.5f * inverse.r[2].z + inverse.r[3].z) / w;
      }
      return rays;
    }

    bool gSnowGroundBuilt = false;
    bool gSnowQuadsBuilt = false; // with TWeatherSnowLean
  } // namespace

  void SetSnowGroundBuilt(
    const bool built,
    const bool quads
  )
  {
    gSnowGroundBuilt = built;
    gSnowQuadsBuilt = quads;
  }

  bool SnowGroundBuilt()
  {
    return gSnowGroundBuilt;
  }

  namespace
  {
    /**
     * Direct3D 9 has no readable depth buffer or vertex pulling. Use the depth test on the
     * terrain mesh, a patch of the water plane and indexed quads from the existing batcher.
     */
    struct WeatherVariables
    {
      ShaderVar ground{}, snowParams{}, snowTint{}, snowPlace{}, wetLook{};
      ShaderVar box{}, fall{}, fallen{}, pixels{}, color{}, water{};

      WeatherVariables()
      {
        RegisterShaderVar("WeatherGround", &ground, "terrain");
        RegisterShaderVar("WeatherSnowParams", &snowParams, "terrain");
        RegisterShaderVar("WeatherSnowTint", &snowTint, "terrain");
        RegisterShaderVar("WeatherSnowPlace", &snowPlace, "terrain");
        RegisterShaderVar("WeatherWetLook", &wetLook, "terrain");
        RegisterShaderVar("WeatherBox", &box, "primbatcher");
        RegisterShaderVar("WeatherFall", &fall, "primbatcher");
        RegisterShaderVar("WeatherFallen", &fallen, "primbatcher");
        RegisterShaderVar("WeatherPixels", &pixels, "primbatcher");
        RegisterShaderVar("WeatherColor", &color, "primbatcher");
        RegisterShaderVar("WeatherWater", &water, "primbatcher");
      }
    };

    WeatherVariables& Variables()
    {
      static WeatherVariables vars;
      return vars;
    }

    using Vertex = CD3DPrimBatcher::Vertex;

    /**
     * Generate seeds once. Only the shader moves the drops. Limit the upload on the legacy path,
     * where each drop travels through the vertex sheet four times instead of being instanced. The newest drops fade in
     * by their colour's alpha.
     */
    const Vertex* DropSeeds(
      const FallingDrops& drops
    )
    {
      static std::vector<Vertex> vertices;
      static std::mt19937 generator{20261201U};
      static std::uint32_t fadedFrom = 0U; // the drops that the last call left see-through
      static std::uint32_t fadedTo = 0U;
      const std::uint32_t count = drops.count;
      std::uniform_real_distribution<float> value(0.0f, 1.0f);
      vertices.reserve(4U * count);
      while (vertices.size() < 4U * count) {
        const float x = value(generator);
        const float y = value(generator);
        const float z = value(generator);
        vertices.push_back({x, y, z, 0xffffffffU, 0.0f, 0.0f});
        vertices.push_back({x, y, z, 0xffffffffU, 1.0f, 0.0f});
        vertices.push_back({x, y, z, 0xffffffffU, 1.0f, 1.0f});
        vertices.push_back({x, y, z, 0xffffffffU, 0.0f, 1.0f});
      }
      const auto paint = [&](const std::uint32_t drop, const float shows) {
        const auto alpha = static_cast<std::uint32_t>(std::lround(shows * 255.0f));
        for (std::uint32_t corner = 0U; corner < 4U; ++corner) {
          vertices[4U * drop + corner].mColor = (alpha << 24U) | 0x00ffffffU;
        }
      };
      for (std::uint32_t drop = fadedFrom; drop < fadedTo; ++drop) {
        paint(drop, 1.0f);
      }
      fadedFrom = std::min(static_cast<std::uint32_t>(std::max(drops.shown - drops.band, 0.0f)), count);
      fadedTo = count;
      for (std::uint32_t drop = fadedFrom; drop < fadedTo; ++drop) {
        paint(drop, DropShows(drops, drop));
      }
      return vertices.data();
    }

    void DrawWeatherQuads(
      CD3DPrimBatcher& batcher,
      const GeomCamera3& camera,
      const WeatherConstants& c,
      const float wanted,
      const float rain
    )
    {
      auto& vars = Variables();
      const bool snow = c.particle[0] > 1.5f;
      if (
        !vars.box.Exists() || !vars.fall.Exists() || !vars.fallen.Exists() || !vars.pixels.Exists() ||
        !vars.color.Exists()
      ) {
        return;
      }
      batcher.Flush();
      // Other world overlays can leave an atlas transform in the batcher. Both techniques use raw UVs.
      const auto binding = batcher.GetTextureBinding();
      batcher.SetTextureBinding({{}, {}, 1.0f, 1.0f, 0.0f, 0.0f});
      IWldTerrainRes* const map = REN_GetTerrainRes();
      if (!snow && map != nullptr && map->IsWaterEnabled() && vars.water.Exists()) {
        const float y = map->GetWaterElevation();
        const float height = c.eye[1] - y;
        if (height > 0.0f && height < 65.0f) {
          const float x = c.eye[0];
          const float z = c.eye[2];
          const float rings[] = {x, z, c.fall[3], 1.5f * rain * c.particle[3] * (1.0f - height / 65.0f)};
          batcher.Setup("TWeatherWater");
          batcher.SetViewProjMatrix(camera);
          vars.water.mEffectVariable->SetFloatArray(4U, rings);
          const auto corner = [y](const float u, const float v) {
            return Vertex{u, y, v, 0xffffffffU, u, v};
          };
          batcher.DrawQuad(
            corner(x - 65.0f, z - 65.0f),
            corner(x + 65.0f, z - 65.0f),
            corner(x + 65.0f, z + 65.0f),
            corner(x - 65.0f, z + 65.0f)
          );
          batcher.Flush();
        }
      }
      const float pixels[] = {c.viewRect[2] * 0.5f, c.viewRect[3] * 0.5f, c.grid[3], snow ? 1.0f : 0.0f};
      float color[4]{};
      for (int i = 0; i < 3; ++i) {
        color[i] = c.ambient[i] + c.sunColor[i] * 0.6f;
      }
      if (!snow) {
        // Drops show the overcast sky's grey, as on the other renderers (WeatherShader.h PrecipitationVS).
        const auto grey = [](const float (&rgb)[4]) {
          return rgb[0] * 0.3f + rgb[1] * 0.59f + rgb[2] * 0.11f;
        };
        const float sky = std::clamp(grey(c.skyTint), 0.35f, 0.7f) * (0.4f + 0.6f * grey(c.dayTint));
        color[0] = sky * 0.95f;
        color[1] = sky * 0.99f;
        color[2] = sky * 1.05f;
      }
      if (snow) {
        // Flakes read white whatever the sun's tint, as on the other renderers (WeatherShader.h PrecipitationVS).
        const float grey = color[0] * 0.3f + color[1] * 0.59f + color[2] * 0.11f;
        for (int i = 0; i < 3; ++i) {
          color[i] += (grey - color[i]) * 0.7f;
        }
      }
      for (int i = 0; i < 3; ++i) {
        color[i] = std::min(1.0f, color[i] + c.sun[3]); // then the lightning's flash
      }
      color[3] = c.particle[3] * c.eye[3] * (snow ? 1.0f : 1.3f);
      if (!snow) {
        // Looking along their fall the drops would cover the ground with long lines: they are fainter there.
        float along = 0.0f;
        float ahead = 0.0f;
        float fall = 0.0f;
        for (int i = 0; i < 3; ++i) {
          const float forward = c.box[i] + 0.5f * c.box[3] - c.eye[i];
          along += forward * c.fall[i];
          ahead += forward * forward;
          fall += c.fall[i] * c.fall[i];
        }
        color[3] *= 1.0f - 0.65f * along * along / std::max(ahead * fall, 1.0e-6f);
      }
      batcher.Setup("TWeatherFall");
      batcher.SetViewProjMatrix(camera);
      vars.pixels.mEffectVariable->SetFloatArray(4U, pixels);
      vars.color.mEffectVariable->SetFloatArray(4U, color);
      vars.box.mEffectVariable->SetFloatArray(4U, c.box);
      vars.fall.mEffectVariable->SetFloatArray(4U, c.fall);
      vars.fallen.mEffectVariable->SetFloatArray(4U, c.wetLook);
      // One batch holds 5461 indexed quads. Thin out the far view as drops approach a pixel.
      const float density = std::clamp(110.0f / c.box[3], 0.25f, 1.0f);
      const FallingDrops drops = DropsFor(std::min(wanted * density / 6.0f, 15400.0f));
      batcher.DrawQuads(DropSeeds(drops), drops.count);
      batcher.Flush();
      batcher.SetTextureBinding(binding);
    }

    /**
     * With the HDR pass's film curve (1) or roll-off (2) after the world, the snow writes what comes out of it as its
     * colour: the curve, exposure and knee packed into one number for both snow passes (WeatherSnowTone.h); 0 without.
     */
    float PackedHdrCurve()
    {
      const int curve = std::clamp(ren_HdrCurve, 0, 2);
      if (!HdrRenderer::Get().InView() || curve <= 0) {
        return 0.0f;
      }
      return static_cast<float>(curve) * 1000.0f + std::round(std::clamp(ren_HdrExposure, 0.05f, 8.0f) * 100.0f) +
        std::clamp(ren_HdrKnee, 0.1f, 0.95f);
    }

    MapLight ReadMapLight()
    {
      MapLight light{};
      IWldTerrainRes* const terrain = REN_GetTerrainRes();
      if (terrain == nullptr) {
        return light;
      }
      moho::math::Vector3f sun = terrain->GetSunDirection();
      sun.Normalize();
      const float multiplier = std::max(terrain->GetLightingMultiplier(), 0.0f);
      const moho::math::Vector3f sunColor = terrain->GetSunColor();
      const moho::math::Vector3f ambience = terrain->GetSunAmbience();
      const SkyDome& dome = terrain->GetSkyDome();
      light.sun[0] = sun.X();
      light.sun[1] = sun.Y();
      light.sun[2] = sun.Z();
      // The map's light reaches display values of about this much on lit ground.
      light.sunColor[0] = std::clamp(sunColor.X() * multiplier * 0.5f, 0.0f, 1.0f);
      light.sunColor[1] = std::clamp(sunColor.Y() * multiplier * 0.5f, 0.0f, 1.0f);
      light.sunColor[2] = std::clamp(sunColor.Z() * multiplier * 0.5f, 0.0f, 1.0f);
      light.ambient[0] = std::clamp(ambience.X() + 0.2f, 0.0f, 1.0f);
      light.ambient[1] = std::clamp(ambience.Y() + 0.2f, 0.0f, 1.0f);
      light.ambient[2] = std::clamp(ambience.Z() + 0.2f, 0.0f, 1.0f);
      light.sky[0] = dome.mHorizonColor.X();
      light.sky[1] = dome.mHorizonColor.Y();
      light.sky[2] = dome.mHorizonColor.Z();
      const moho::math::Vector3f fill = terrain->GetShadowFillColor();
      const float raw[3][3] = {
        {sunColor.X(), sunColor.Y(), sunColor.Z()},
        {ambience.X(), ambience.Y(), ambience.Z()},
        {fill.X(), fill.Y(), fill.Z()}
      };
      std::copy(raw[0], raw[0] + 3, light.mapSun);
      std::copy(raw[1], raw[1] + 3, light.mapAmbience);
      std::copy(raw[2], raw[2] + 3, light.shadowFill);
      light.multiplier = multiplier;
      return light;
    }
  } // namespace

  Weather& Weather::Get()
  {
    static Weather sWeather;
    return sWeather;
  }

  Weather::HullLight Weather::LightOnHulls()
  {
    const MapLight light = ReadMapLight();
    HullLight result{};
    std::copy(light.sun, light.sun + 3, result.sun.begin());
    std::copy(light.sunColor, light.sunColor + 3, result.sunColor.begin());
    std::copy(light.sky, light.sky + 3, result.sky.begin());
    return result;
  }

  std::array<float, 3> Weather::SnowInShadow(
    const IWldTerrainRes& terrain
  )
  {
    moho::math::Vector3f sun = terrain.GetSunDirection();
    sun.Normalize();
    const auto rgb = [](const moho::math::Vector3f& colour) {
      return std::array<float, 3>{colour.X(), colour.Y(), colour.Z()};
    };
    const float* const day = Environment::Get().DisplayTint();
    SnowLight light{};
    light.sunUp = std::max(sun.Y(), 0.0f);
    light.multiplier = std::max(terrain.GetLightingMultiplier(), 0.0f);
    light.sun = rgb(terrain.GetSunColor());
    light.ambience = rgb(terrain.GetSunAmbience());
    light.fill = rgb(terrain.GetShadowFillColor());
    light.tint = {day[0], day[1], day[2]};
    light.packedCurve = PackedHdrCurve();
    return SnowShadowFactor(light);
  }

  bool Weather::IsSupported()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      const WeatherClock clock = mClock; // the weather goes on where it was
      const environment::Glide amount = mAmount;
      *this = Weather();
      mClock = clock;
      mAmount = amount;
      mDevice = device;
      mLightning.Prepare(*device);
      const auto* const context = device->GetDeviceContext();
      if (context != nullptr && context->mDeviceType == scfa::gal::DeviceApi::Direct3D9) {
        auto& vars = Variables();
        mUseQuads = true;
        mSupported = vars.ground.Exists() && vars.box.Exists() && vars.water.Exists();
        if (mSupported) {
          scfa::Logf(
            "Weather: Direct3D 9 terrain, precipitation and rain on water available (ren_Weather %d)", ren_Weather
          );
        }
        return mSupported;
      }
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc surface{};
        surface.name = "WeatherSurface";
        surface.source = kWeatherShaderSource;
        surface.sourceBytes = sizeof(kWeatherShaderSource) - 1U;
        surface.computeEntry = "SurfaceCS";
        mSurface = device->CreateGpuProgram(surface);
        // The same for rain alone, without the code for snow and lightning: cheaper on every pixel, and what most of a
        // storm's frames need. The device keeps no pointer to the text.
        const std::string rainSource = std::string("#define WEATHER_RAIN_ALONE 1\n") + kWeatherShaderSource;
        scfa::gal::GpuProgramDesc rain = surface;
        rain.name = "WeatherSurfaceRain";
        rain.source = rainSource.c_str();
        rain.sourceBytes = rainSource.size();
        mSurfaceRain = device->CreateGpuProgram(rain);
        surface.name = "WeatherFieldInfo";
        surface.computeEntry = "FieldInfoCS";
        mFieldInfoProgram = device->CreateGpuProgram(surface);
        surface.name = "WeatherWaterRain";
        surface.computeEntry = "WaterRainCS";
        mWaterRain = device->CreateGpuProgram(surface);
        rain.name = "WeatherWaterRainAlone";
        rain.computeEntry = "WaterRainCS";
        mWaterRainAlone = device->CreateGpuProgram(rain);

        scfa::gal::GpuProgramDesc composite{};
        composite.name = "WeatherComposite";
        composite.source = kWeatherShaderSource;
        composite.sourceBytes = sizeof(kWeatherShaderSource) - 1U;
        composite.vertexEntry = "SurfaceCompositeVS";
        composite.pixelEntry = "SurfaceCompositePS";
        composite.blend = scfa::gal::GpuBlend::PremultipliedOver;
        composite.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
        composite.depthTest = false;
        composite.depthWrite = false;
        composite.cullBackFaces = false;
        composite.prepareForBoundTargets = true;
        mComposite = device->CreateGpuProgram(composite);
        scfa::gal::GpuProgramDesc specular = composite;
        specular.name = "WeatherSpecular";
        specular.pixelEntry = "SurfaceSpecularPS";
        specular.blend = scfa::gal::GpuBlend::Additive;
        mSpecular = device->CreateGpuProgram(specular);

        surface.name = "WeatherMarkTiles";
        surface.computeEntry = "SurfaceMarksCS";
        mMarkTiles = device->CreateGpuProgram(surface);
        surface.name = "WeatherSurfaceMarked";
        surface.computeEntry = "SurfaceMarkedCS";
        mSurfaceMarked = device->CreateGpuProgram(surface);
        scfa::gal::GpuProgramDesc tiles = composite;
        tiles.name = "WeatherTiles";
        tiles.vertexEntry = "SurfaceTilesVS";
        mTiles = device->CreateGpuProgram(tiles);
        if (device->SamplesBoundDepth()) {
          const std::string snowSource = std::string("#define WEATHER_SNOW_ALONE 1\n") + kWeatherShaderSource;
          tiles.name = "WeatherTilesInDraw";
          tiles.source = snowSource.c_str();
          tiles.sourceBytes = snowSource.size();
          tiles.pixelEntry = "SurfaceDrawnPS";
          mTilesInDraw = device->CreateGpuProgram(tiles);
        }

        scfa::gal::GpuProgramDesc precipitation = composite;
        precipitation.name = "WeatherPrecipitation";
        precipitation.blend = scfa::gal::GpuBlend::AlphaBlend;
        precipitation.vertexEntry = "PrecipitationVS";
        precipitation.pixelEntry = "PrecipitationPS";
        precipitation.depthTest = true; // terrain and units hide what falls behind them
        precipitation.depthWrite = false;
        mPrecipitation = device->CreateGpuProgram(precipitation);

        scfa::gal::GpuBufferDesc heights{};
        heights.name = "WeatherHeights";
        heights.stride = sizeof(std::uint32_t);
        heights.capacity = 1U;
        mHeights = device->CreateGpuBuffer(heights);
        if (mHeights != nullptr) {
          const std::uint32_t zero = 0U;
          device->UpdateGpuBuffer(*mHeights, 0U, 1U, &zero);
        }
        scfa::gal::GpuBufferDesc info{};
        info.name = "WeatherFieldInfo";
        info.stride = 2U * sizeof(std::uint32_t);
        info.capacity = 1U;
        mFieldInfo = device->CreateGpuBuffer(info);
        if (mFieldInfo != nullptr) {
          const std::uint32_t flat[2] = {0U, 0U};
          device->UpdateGpuBuffer(*mFieldInfo, 0U, 1U, flat);
        }
      }
      mSupported = mSurface != nullptr && mWaterRain != nullptr && mFieldInfoProgram != nullptr &&
        mComposite != nullptr && mSpecular != nullptr && mPrecipitation != nullptr && mHeights != nullptr;
      if (mSupported) {
        scfa::Logf("Weather: rain, snow and storms available on this renderer (ren_Weather %d)", ren_Weather);
      }
    }
    return mSupported;
  }

  bool Weather::IsActive()
  {
    if (ActiveKind() <= 0 && mClock.Gone()) {
      mClock.Reset();
      mLightning.Reset();
      if (Environment::Get().WeatherMayCome(ren_Weather)) {
        (void)IsSupported(); // builds the programs while the game begins, not when the first rain does
      }
      return false;
    }
    if (!IsSupported()) {
      return false;
    }
    Advance();
    return true;
  }

  void Weather::Advance()
  {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const CWldSession* const session = WLD_GetActiveSession();
    const int kind = ActiveKind();
    if (ren_WeatherHold != mHold) {
      mHold = ren_WeatherHold;
      mPicked = true;
    } else if (kind != mKind) {
      mPicked = false;
    }
    mKind = kind;
    const Environment& environment = Environment::Get();
    const float slow = std::max(environment.WeatherRamp(ren_Weather, ren_WeatherRampSeconds), 0.0f);
    // A game that starts, or goes on at another moment, is in the middle of its weather.
    const float change = environment.AtOnce() ? 0.0f : std::max(ren_WeatherChangeSeconds, 0.0f);
    mClock.Advance(
      now,
      session != nullptr && session->IsStanding(),
      kind,
      change,
      mPicked ? std::min(slow, change * kPickedRamp) : slow // what a player picks leaves no snow lying for minutes
    );
    // How much falls changes as slowly. Weather that goes keeps its amount, and what comes out of clear air its own.
    if (kind != WeatherClock::kNone) {
      mAmount.To(environment.WeatherAmount(ren_Weather), mClock.Step(), mClock.Falling() > 0.0f ? change : 0.0f);
    }
    mLightning.Advance(mClock.Step(), environment.GameSeconds());
  }

  bool Weather::Raining() const
  {
    return mSupported && mClock.Rain() >= 0.25f;
  }

  void Weather::FollowStorm(
    const GeomCamera3& camera,
    const float zoom
  )
  {
    mLightning.Watch(camera, zoom, mClock.Storm(), Environment::Get().WeatherSeed());
  }

  void Weather::PrepareHeights()
  {
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (terrain == nullptr || terrain->mMap == nullptr) {
      return;
    }
    CHeightField* const field = terrain->mMap->mHeightField.get();
    if (field == nullptr || field->Width() < 2 || field->Height() < 2) {
      return;
    }
    // The revision moves on every terrain change and map load (as Atmosphere.cpp uses it); the whole field is
    // packed again, which a building's flattened ground does now and then.
    const std::uint64_t revision = HeightFieldRevision(field);
    if (field == mHeightsField && revision == mHeightsRevision) {
      return;
    }
    const std::size_t samples = static_cast<std::size_t>(field->Width()) * static_cast<std::size_t>(field->Height());
    const std::uint16_t* const heights = field->GetArrayAt(0, 0);
    std::vector<std::uint32_t> packed((samples + 1U) / 2U, 0U);
    static_assert(std::endian::native == std::endian::little); // two heights to a number, the first in its lower half
    std::memcpy(packed.data(), heights, samples * sizeof(std::uint16_t));
    mLowGround.Build(heights, field->Width(), field->Height());
    scfa::gal::GpuBufferDesc desc{};
    desc.name = "WeatherHeights";
    desc.stride = sizeof(std::uint32_t);
    desc.capacity = static_cast<std::uint32_t>(packed.size());
    std::shared_ptr<scfa::gal::GpuBuffer> buffer = mDevice->CreateGpuBuffer(desc);
    if (buffer == nullptr) {
      return;
    }
    mDevice->UpdateGpuBuffer(*buffer, 0U, desc.capacity, packed.data());
    mHeights = buffer;
    mHeightsField = field;
    mHeightsRevision = revision;
    mFieldWidth = field->Width();
    mFieldHeight = field->Height();

    // The slope and hollowness grid, from the new heights.
    const auto across = static_cast<std::uint32_t>((mFieldWidth + 1) / 2);
    const auto down = static_cast<std::uint32_t>((mFieldHeight + 1) / 2);
    scfa::gal::GpuBufferDesc infoDesc{};
    infoDesc.name = "WeatherFieldInfo";
    infoDesc.stride = 2U * sizeof(std::uint32_t);
    infoDesc.capacity = across * down;
    infoDesc.shaderWrite = true;
    mFieldInfo = mDevice->CreateGpuBuffer(infoDesc);
    if (mFieldInfo != nullptr) {
      WeatherConstants constants{};
      constants.grid[0] = static_cast<float>(mFieldWidth);
      constants.grid[1] = static_cast<float>(mFieldHeight);
      scfa::gal::GpuDispatch dispatch{};
      dispatch.program = mFieldInfoProgram.get();
      dispatch.bindings.constants = &constants;
      dispatch.bindings.constantBytes = sizeof(constants);
      dispatch.bindings.readBuffers[1] = mHeights.get();
      dispatch.bindings.writeBuffers[1] = mFieldInfo.get();
      dispatch.groupsX = (across + 7U) / 8U;
      dispatch.groupsY = (down + 7U) / 8U;
      mDevice->DispatchGpuProgram(dispatch);
    }
  }

  bool Weather::MarkTiles(
    const void* const constants,
    const std::uint32_t constantBytes,
    const int width,
    const int height
  )
  {
    // Rain alone wets every pixel: there is nothing to leave out.
    if (
      ren_WeatherSurfaceTiles <= 0 || mClock.Snow() <= 0.0f || mMarkTiles == nullptr || mSurfaceMarked == nullptr ||
      mTiles == nullptr
    ) {
      return false;
    }
    const std::uint32_t across = TilesAcross(width);
    const std::uint32_t down = TilesAcross(height);
    const std::uint32_t needed = across * down + static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height);
    if (mMarks == nullptr || needed > mMarksCapacity) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "WeatherMarks";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = needed;
      desc.shaderWrite = true;
      mMarks = mDevice->CreateGpuBuffer(desc);
      mMarksCapacity = mMarks != nullptr ? needed : 0U;
      if (mMarks == nullptr) {
        return false;
      }
    }
    scfa::gal::GpuDispatch dispatch{};
    dispatch.program = mMarkTiles.get();
    dispatch.bindings.constants = constants;
    dispatch.bindings.constantBytes = constantBytes;
    dispatch.bindings.writeBuffers[0] = mMarks.get();
    dispatch.bindings.readBuffers[1] = mHeights.get();
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = across;
    dispatch.groupsY = down;
    const scfa::gal::RenderProfileScope profile("WeatherSurfaceMarks"); // render profile: what there is to draw
    mDevice->DispatchGpuProgram(dispatch);
    return true;
  }

  Weather::SnowedGround Weather::GroundUnderSnow(
    const scfa::gal::Device& device
  ) const
  {
    SnowedGround under{};
    // Below this much snow there are gaps on level ground.
    if (!mGroundSnowed || mDevice != &device || mHeights == nullptr || mClock.Snow() < 0.95f) {
      return under;
    }
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    under.heights = mHeights.get();
    under.width = mFieldWidth;
    under.height = mFieldHeight;
    under.water = terrain != nullptr && terrain->IsWaterEnabled() ? terrain->GetWaterElevation() : -1.0e9f;
    under.amount = mClock.Snow();
    return under;
  }

  bool SnowInBlocks()
  {
    return gSnowGroundBuilt && gSnowQuadsBuilt && ren_WeatherSnowQuads > 0 && Variables().snowPlace.Exists() &&
      ShadingRate::Get().SnowBlocks();
  }

  void Weather::RenderGroundSnow(
    const GeomCamera3& camera,
    TerrainCommon& terrainMesh
  )
  {
    mGroundSnowDrawn = false;
    mGroundSnowed = false;
    if (!mSupported || mClock.Snow() <= 0.0f || !gSnowGroundBuilt) {
      return;
    }
    WeatherVariables& vars = Variables();
    if (!vars.ground.Exists()) {
      return;
    }
    const scfa::gal::RenderProfileScope profile("WeatherSnow"); // FAF instrumentation (scfa/gal/RenderProfiler.h)
    const float dim = mClock.Dimming();
    const float data[] = {mClock.Wetness(), mClock.Snow(), mLightning.SkyLight(), dim};
    vars.ground.mEffectVariable->SetFloatArray(4U, data);
    if (vars.snowParams.Exists()) {
      // The wind from the north-north-east, the way the flakes drift; the HDR pass's curve the snow's colour allows
      // for.
      const float params[] = {
        static_cast<float>(std::clamp(ren_WeatherSnowDebug, 0, 2)), 0.866f, 0.5f, PackedHdrCurve()
      };
      vars.snowParams.mEffectVariable->SetFloatArray(4U, params);
    }
    if (vars.snowTint.Exists()) {
      // the hour of the day on the snow, which is drawn as a display colour (Environment::DisplayTint)
      const float* const day = Environment::Get().DisplayTint();
      const float tint[] = {day[0], day[1], day[2], 0.0f};
      vars.snowTint.mEffectVariable->SetFloatArray(4U, tint);
    }
    const bool quads = gSnowQuadsBuilt && ren_WeatherSnowQuads > 0;
    // Added in our engine implementation (ren_GroundSunSnow): the snow lies on the ground's own pixels and is lit by
    // the ground's sun term, which the picture of the ground's normals still holds unless it was drawn again.
    groundsun::ReuseForSnow(true);
    // Added in our engine implementation (ren_WeatherSnowRate): blocks of 2x2 pixels with the colour of one of them.
    // Edges stay fine, as the ground's triangles give them.
    std::optional<ShadingRateScope> coarse;
    if (SnowInBlocks()) {
      ShadingRate& rates = ShadingRate::Get();
      const snowblocks::Place place = rates.SnowPlace();
      const float from[] = {snowblocks::FromMiddle(place.x), snowblocks::FromMiddle(place.y), 0.0f, 0.0f};
      vars.snowPlace.mEffectVariable->SetFloatArray(4U, from);
      rates.NoteSnowBlocks();
      coarse.emplace(true);
    }
    terrainMesh.CondDrawTerrainTechnique(
      {fa::string(quads ? "TWeatherSnowLean" : "TWeatherSnow"), camera.projection, camera.view}
    );
    coarse.reset();
    groundsun::Reuse(false);
    mGroundSnowDrawn = true;
    mGroundSnowed = true;
  }

  void Weather::RenderSurface(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height,
    TerrainCommon& terrainMesh,
    const Shadow* const shadow,
    scfa::gal::RenderTarget* const frame
  )
  {
    if (!mSupported || width < 1 || height < 1) {
      return;
    }
    const float dim = mClock.Dimming();
    const float flash = mLightning.SkyLight();
    if (mClock.Wetness() <= 0.0f && mClock.Snow() <= 0.0f && flash <= 0.0f && dim <= 0.0f) {
      return;
    }
    const scfa::gal::RenderProfileScope profile("WeatherSurface"); // FAF instrumentation (scfa/gal/RenderProfiler.h)
    ShaderVar& ground = Variables().ground;
    const bool groundSnow = mGroundSnowDrawn;
    mGroundSnowDrawn = false;
    if (ground.Exists()) {
      const float data[] = {mClock.Wetness(), mClock.Snow(), flash, dim};
      ground.mEffectVariable->SetFloatArray(4U, data);
    }
    if (mUseQuads) {
      if (ground.Exists() && (mClock.Wetness() > 0.0f || flash > 0.0f || dim > 0.0f)) {
        if (ShaderVar& wetLook = Variables().wetLook; wetLook.Exists()) {
          float look[4]{};
          ReadWetLook(look, false);
          wetLook.mEffectVariable->SetFloatArray(4U, look);
        }
        terrainMesh.CondDrawTerrainTechnique({fa::string("TWeatherGround"), camera.projection, camera.view});
      }
      return;
    }
    PrepareHeights();
    const std::uint32_t needed = static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height) * 2U;
    if (mSurfaceBuffer == nullptr || needed > mSurfaceCapacity) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "WeatherSurface";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = needed;
      desc.shaderWrite = true;
      mSurfaceBuffer = mDevice->CreateGpuBuffer(desc);
      mSurfaceCapacity = mSurfaceBuffer != nullptr ? needed : 0U;
      if (mSurfaceBuffer == nullptr) {
        return;
      }
    }
    const MapLight light = ReadMapLight();
    WeatherConstants constants{};
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.viewRect[0] = static_cast<float>(x);
    constants.viewRect[1] = static_cast<float>(y);
    constants.viewRect[2] = static_cast<float>(width);
    constants.viewRect[3] = static_cast<float>(height);
    constants.eye[0] = camera.inverseView.r[3].x;
    constants.eye[1] = camera.inverseView.r[3].y;
    constants.eye[2] = camera.inverseView.r[3].z;
    std::copy(light.sun, light.sun + 3, constants.sun);
    constants.sun[3] = flash;
    const auto strikes = mLightning.LandLight();
    std::copy(strikes.begin(), strikes.end(), constants.strikes);
    std::copy(light.sunColor, light.sunColor + 3, constants.sunColor);
    constants.sunColor[3] = mClock.Wetness();
    std::copy(light.ambient, light.ambient + 3, constants.ambient);
    constants.ambient[3] = mClock.Snow();
    std::copy(light.sky, light.sky + 3, constants.skyTint);
    constants.skyTint[3] = dim;
    constants.fall[3] = static_cast<float>(std::fmod(mClock.Seconds(), 3600.0)); // the clock of the rain's rings
    constants.grid[0] = static_cast<float>(mFieldWidth);
    constants.grid[1] = static_cast<float>(mFieldHeight);
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    constants.box[0] = (terrain != nullptr && terrain->IsWaterEnabled()) ? terrain->GetWaterElevation() : -1.0e9f;
    constants.box[1] = groundSnow ? 1.0f : 0.0f;
    constants.box[2] = PackedHdrCurve(); // the unit snow's colour allows for the HDR pass's curve as the ground's does
    std::copy(light.mapSun, light.mapSun + 3, constants.mapSun);
    constants.mapSun[3] = light.multiplier;
    std::copy(light.mapAmbience, light.mapAmbience + 3, constants.mapAmbience);
    std::copy(Environment::Get().DisplayTint(), Environment::Get().DisplayTint() + 3, constants.dayTint);
    // Trees that draw no snow of their own look like units to this pass and get what units get.
    const bool propsCarrySnow = lighting::PropsCarrySnow();
    constants.box[3] = propsCarrySnow ? 1.0f : 0.0f;
    constants.dayTint[3] =
      ren_WeatherSnowOnUnits < 0.0f ? (propsCarrySnow ? 0.2f : 0.5f) : std::min(ren_WeatherSnowOnUnits, 1.0f);
    // how hard rain falls now: the streams down units' sides and the drops bursting on the ground go by it
    constants.mapAmbience[3] = mClock.RainForce();
    std::copy(light.shadowFill, light.shadowFill + 3, constants.shadowParams + 1);
    ReadWetLook(constants.wetLook, frame != nullptr);
    // The sun's shadow texture, so a taller unit's shadow falls on the snow on units.
    ID3DRenderTarget::SurfaceHandle shadowSurface{};
    if (shadow != nullptr && shadow->mShadowCameraValid && mClock.Snow() > 0.0f) {
      // The raw map (depth in red, 0 in green on meshes), not the variance-blurred copy the shipped lookups read.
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

    static_assert(sizeof(constants) == sizeof(mLastSurface), "the kept constants fit");
    std::memcpy(mLastSurface, static_cast<const void*>(&constants), sizeof(constants));
    mLastSurfaceValid = true;

    // Lightning lights every pixel: there is nothing to leave out then.
    const bool lightning = flash > 0.0f || constants.strikes[0].place[3] > 0.0f;
    const bool inTiles = !lightning && MarkTiles(&constants, sizeof(constants), width, height);
    // Wet ground reads the frame, which no draw into it can.
    const bool inDraw = inTiles && ren_WeatherSurfaceInDraw > 0 && mTilesInDraw != nullptr &&
      mDevice->SamplesBoundDepth() && mClock.Wetness() <= 0.0f && frame == nullptr;
    scfa::gal::GpuDispatch dispatch{};
    const bool rainAlone = mClock.Snow() <= 0.0f && !lightning;
    dispatch.program = inTiles               ? mSurfaceMarked.get()
      : rainAlone && mSurfaceRain != nullptr ? mSurfaceRain.get()
                                             : mSurface.get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.writeBuffers[0] = mSurfaceBuffer.get();
    dispatch.bindings.readBuffers[1] = mHeights.get();
    dispatch.bindings.readBuffers[2] = mFieldInfo.get();
    if (inTiles) {
      dispatch.bindings.readBuffers[3] = mMarks.get();
    }
    if (shadowSurface) {
      dispatch.bindings.targets[0] = shadowSurface.get();
    }
    // The colour of the ground under the water, read from the frame itself: this only fills a buffer, and the draw
    // below binds the frame for drawing again. No copy of it is needed.
    dispatch.bindings.targets[1] = frame;
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = (static_cast<std::uint32_t>(width) + 7U) / 8U;
    dispatch.groupsY = (static_cast<std::uint32_t>(height) + 7U) / 8U;
    if (!inDraw) {
      const scfa::gal::RenderProfileScope profileLook("WeatherSurfaceLook"); // render profile: the layers of each pixel
      mDevice->DispatchGpuProgram(dispatch);
    }

    scfa::gal::GpuDrawCall draw{};
    draw.program = mComposite.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mSurfaceBuffer.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    if (inTiles) {
      // the marked tiles alone
      draw.program = mTiles.get();
      draw.bindings.readBuffers[3] = mMarks.get();
      draw.vertexCountPerInstance = 6U * TilesAcross(width) * TilesAcross(height);
    }
    if (inDraw) {
      draw.program = mTilesInDraw.get();
      draw.bindings = dispatch.bindings;
      draw.bindings.writeBuffers[0] = nullptr;
    }
    const scfa::gal::RenderProfileScope profileDraw("WeatherSurfaceDraw"); // render profile: them over the frame
    mDevice->DrawGpuProgram(draw);
  }

  void Weather::RenderWaterRain(
    const GeomCamera3& camera
  )
  {
    if (!mSupported || !mLastSurfaceValid || mSurfaceBuffer == nullptr || mClock.Rain() <= 0.0f) {
      return;
    }
    WeatherConstants constants{};
    std::memcpy(static_cast<void*>(&constants), mLastSurface, sizeof(constants));
    if (constants.box[0] <= -1.0e8f) {
      return; // no water on this map
    }
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    if (!mLowGround.MayShowBelow(
          constants.box[0],
          {constants.eye[0], constants.eye[1], constants.eye[2]},
          CornerRays(constants.inverseViewProjection)
        )) {
      return; // dry land only on the screen
    }
    constants.shadowParams[0] = 0.0f;                                // the water's rain binds no shadow texture
    constants.sunColor[3] = mClock.Rain();                           // water shows the rain that falls now
    const scfa::gal::RenderProfileScope profile("WeatherWaterRain"); // FAF instrumentation
    scfa::gal::GpuDispatch dispatch{};
    const bool strikes = constants.strikes[0].place[3] > 0.0f;
    dispatch.program = strikes || mWaterRainAlone == nullptr ? mWaterRain.get() : mWaterRainAlone.get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.writeBuffers[0] = mSurfaceBuffer.get();
    dispatch.bindings.readBuffers[1] = mHeights.get();
    dispatch.bindings.readBoundDepth = true;
    const auto width = static_cast<std::uint32_t>(constants.viewRect[2]);
    const auto height = static_cast<std::uint32_t>(constants.viewRect[3]);
    dispatch.groupsX = (width + 7U) / 8U;
    dispatch.groupsY = (height + 7U) / 8U;
    mDevice->DispatchGpuProgram(dispatch);

    scfa::gal::GpuDrawCall draw{};
    draw.program = mSpecular.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mSurfaceBuffer.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }

  void Weather::RenderPrecipitation(
    const GeomCamera3& camera,
    const float zoom,
    const int x,
    const int y,
    const int width,
    const int height,
    CD3DPrimBatcher* const batcher
  )
  {
    const float rain = mClock.Rain();
    const float snowing = mClock.Snowing();
    if (!mSupported || (rain <= 0.0f && snowing <= 0.0f) || width < 1 || height < 1) {
      return;
    }
    // Strategic zoom: the particles fade out between 450 and 800 units from the focus, so units stay readable.
    const float show = std::clamp((800.0f - zoom) / 350.0f, 0.0f, 1.0f);
    if (show <= 0.0f) {
      return;
    }
    const scfa::gal::RenderProfileScope profile("WeatherPrecipitation"); // FAF instrumentation
    const MapLight light = ReadMapLight();
    const float storm = mClock.Storm();

    // The box: sized by the camera's distance to its focus, centred along the view, so drops look the same size on
    // screen at every zoom and their count stays fixed.
    const float size = std::clamp(zoom * 0.9f, 25.0f, 420.0f);
    const scfa::gal::Matrix inverse = EyeRelativeInverseViewProjection(camera);
    const float centre[4] = {
      0.5f * inverse.r[2].x + inverse.r[3].x,
      0.5f * inverse.r[2].y + inverse.r[3].y,
      0.5f * inverse.r[2].z + inverse.r[3].z,
      0.5f * inverse.r[2].w + inverse.r[3].w,
    };
    float forward[3] = {centre[0] / centre[3], centre[1] / centre[3], centre[2] / centre[3]};
    const float length = std::sqrt(forward[0] * forward[0] + forward[1] * forward[1] + forward[2] * forward[2]);
    for (float& axis : forward) {
      axis = length > 1.0e-6f ? axis / length : 0.0f;
    }
    const float eye[3] = {camera.inverseView.r[3].x, camera.inverseView.r[3].y, camera.inverseView.r[3].z};

    WeatherConstants constants{};
    constants.viewProjection = camera.viewProjection;
    constants.viewRect[0] = static_cast<float>(x);
    constants.viewRect[1] = static_cast<float>(y);
    constants.viewRect[2] = static_cast<float>(width);
    constants.viewRect[3] = static_cast<float>(height);
    constants.eye[0] = eye[0];
    constants.eye[1] = eye[1];
    constants.eye[2] = eye[2];
    constants.eye[3] = show;
    for (int axis = 0; axis < 3; ++axis) {
      constants.box[axis] = eye[axis] + forward[axis] * size * 0.6f - size * 0.5f;
    }
    constants.box[3] = size;
    constants.fall[3] = static_cast<float>(std::fmod(mClock.Seconds(), 3600.0));
    constants.particle[2] = 0.035f;
    std::copy(light.sun, light.sun + 3, constants.sun);
    constants.sun[3] = mLightning.SkyLight();
    std::copy(light.sunColor, light.sunColor + 3, constants.sunColor);
    std::copy(light.ambient, light.ambient + 3, constants.ambient);
    std::copy(light.sky, light.sky + 3, constants.skyTint);
    std::copy(Environment::Get().DisplayTint(), Environment::Get().DisplayTint() + 3, constants.dayTint);
    constants.grid[0] = static_cast<float>(mFieldWidth);
    constants.grid[1] = static_cast<float>(mFieldHeight);
    constants.grid[3] = std::fabs(camera.projection.r[1].y);

    // Rain that turns to snow, or the other way round, is drawn beside it for a while.
    const float amount = std::clamp(ren_WeatherAmount * mAmount.Now(), 0.1f, 3.0f);
    const auto draw = [&](const bool snow, const float wanted) {
      // A map's rain falls at about 9 m/s; a world unit is about 20 m, but the streaks read better faster on screen.
      const std::array<float, 3> fall = snow ? WeatherClock::SnowFall() : mClock.RainFall();
      const std::array<float, 3> fallen = mClock.Fallen(snow, size);
      std::copy(fall.begin(), fall.end(), constants.fall);
      std::copy(fallen.begin(), fallen.end(), constants.wetLook);
      constants.particle[0] = snow ? 2.0f : 1.0f;
      constants.particle[1] = snow ? 1.2f : 1.0f;
      constants.particle[3] = snow ? 0.85f : 0.3f + 0.08f * storm;
      if (mUseQuads) {
        if (batcher != nullptr) {
          DrawWeatherQuads(*batcher, camera, constants, wanted, rain);
        }
        return;
      }
      const FallingDrops drops = DropsFor(wanted);
      constants.grid[2] = drops.shown;
      constants.wetLook[3] = drops.band;
      scfa::gal::GpuDrawCall call{};
      call.program = mPrecipitation.get();
      call.bindings.constants = &constants;
      call.bindings.constantBytes = sizeof(constants);
      call.vertexCountPerInstance = 6U;
      call.instanceCount = drops.count;
      mDevice->DrawGpuProgram(call);
    };
    if (rain > 0.0f) {
      draw(false, static_cast<float>(kRainParticles) * amount * (1.0f + 0.5f * storm) * rain);
    }
    if (snowing > 0.0f) {
      draw(true, static_cast<float>(kSnowParticles) * amount * snowing);
    }
  }

  void Weather::RenderLightning(
    const GeomCamera3& camera,
    const float zoom,
    const int width,
    const int height,
    CD3DPrimBatcher* const batcher
  )
  {
    if (mSupported) {
      mLightning.Render(camera, zoom, width, height, batcher);
    }
  }
} // namespace moho
