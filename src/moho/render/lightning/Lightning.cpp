// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lightning/Lightning.h"

#include <algorithm>
#include <cmath>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/lightning/LightningShader.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  int ren_Lightning = 1;

  namespace
  {
    TConVar<int> gTConVar_ren_Lightning(
      "ren_Lightning",
      "ren_Weather storms: 1 (the default) bolts strike the map and light the land, at the same places for every "
      "player and replay; 0 a storm is heavy rain alone, with no flash.",
      &ren_Lightning
    );

    struct LightningConstants
    {
      VMatrix4 viewProjection;
      float view[4];
      float eye[4];
      float bolt[4];
    };
    static_assert(sizeof(LightningConstants) == 112U, "LightningConstants matches the shader's cbuffer");

    /**
     * How much of the storm shows at this camera height: gone from the strategic view, as the rain is.
     */
    [[nodiscard]] float ShownAt(
      const float zoom
    ) noexcept
    {
      return std::clamp((800.0f - zoom) / 350.0f, 0.0f, 1.0f);
    }

    /**
     * The land's height at a place, or the water's over it.
     */
    [[nodiscard]] float SurfaceAt(
      const IWldTerrainRes& terrain,
      const float x,
      const float z
    )
    {
      float height = 0.0f;
      if (terrain.mMap != nullptr && terrain.mMap->mHeightField != nullptr) {
        height = terrain.mMap->mHeightField->GetElevation(x, z);
      }
      return terrain.IsWaterEnabled() ? std::max(height, terrain.GetWaterElevation()) : height;
    }

    [[nodiscard]] moho::math::Vector3f PointOf(
      const lightning::Point& point
    )
    {
      return {point.position[0], point.position[1], point.position[2]};
    }
  } // namespace

  // Defined in moho/app/WxRuntimeTypes.cpp.
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();

  void Lightning::Reset() noexcept
  {
    mStorm.Reset();
    for (Bolt& bolt : mBolts) {
      bolt.seed = 0U;
    }
    mSkyLight = 0.0f;
  }

  void Lightning::Prepare(
    scfa::gal::Device& device
  )
  {
    mDevice = &device;
    mProgram.reset();
    mPoints.reset();
    for (Bolt& bolt : mBolts) {
      bolt.uploaded = false;
    }
    if ((device.GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) == 0U) {
      return;
    }
    scfa::gal::GpuProgramDesc desc{};
    desc.name = "WeatherLightning";
    desc.source = kLightningShaderSource;
    desc.sourceBytes = sizeof(kLightningShaderSource) - 1U;
    desc.vertexEntry = "BoltVS";
    desc.pixelEntry = "BoltPS";
    desc.blend = scfa::gal::GpuBlend::Additive;
    desc.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
    desc.depthTest = true;
    desc.depthWrite = false;
    desc.cullBackFaces = false;
    desc.prepareForBoundTargets = true; // or the first strike of a game stops the picture for a moment
    mProgram = device.CreateGpuProgram(desc);
    scfa::gal::GpuBufferDesc points{};
    points.name = "WeatherLightning";
    points.stride = sizeof(lightning::Point);
    points.capacity = static_cast<std::uint32_t>(lightning::kMaxPoints * lightning::kMaxStrikes);
    mPoints = device.CreateGpuBuffer(points);
  }

  void Lightning::Advance(
    const float wall,
    const double gameSeconds
  )
  {
    mStorm.Advance(wall, gameSeconds);
  }

  void Lightning::Watch(
    const GeomCamera3& camera,
    const float zoom,
    const float storm,
    const std::uint32_t seed
  )
  {
    mSkyLight = 0.0f;
    const IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (ren_Lightning == 0) {
      mStorm.Reset();
      return;
    }
    if (terrain == nullptr || terrain->mMap == nullptr || terrain->mMap->mHeightField == nullptr) {
      return;
    }
    // The place the camera looks at: `zoom` along the middle of the view.
    const scfa::gal::Matrix inverse = EyeRelativeInverseViewProjection(camera);
    const float w = 0.5f * inverse.r[2].w + inverse.r[3].w;
    const float ahead[3] = {
      (0.5f * inverse.r[2].x + inverse.r[3].x) / w,
      (0.5f * inverse.r[2].y + inverse.r[3].y) / w,
      (0.5f * inverse.r[2].z + inverse.r[3].z) / w,
    };
    const float length = std::sqrt(ahead[0] * ahead[0] + ahead[1] * ahead[1] + ahead[2] * ahead[2]);
    const float along = length > 1.0e-6f ? zoom / length : 0.0f;
    mView.x = camera.inverseView.r[3].x + ahead[0] * along;
    mView.z = camera.inverseView.r[3].z + ahead[2] * along;
    mView.zoom = zoom;
    mView.mapWidth = static_cast<float>(terrain->mMap->mHeightField->Width() - 1);
    mView.mapDepth = static_cast<float>(terrain->mMap->mHeightField->Height() - 1);
    if (storm > 0.5f) { // the storm is well on
      mStorm.Watch(seed, mView);
    }
    if (mStorm.AnyAlight()) {
      BuildPaths();
      mSkyLight = mStorm.SkyLight(mView) * ShownAt(zoom);
    }
  }

  void Lightning::BuildPaths()
  {
    const IWldTerrainRes* const terrain = REN_GetTerrainRes();
    for (std::size_t k = 0U; k < lightning::kMaxStrikes; ++k) {
      const lightning::Strike& strike = mStorm.Strikes()[k];
      Bolt& bolt = mBolts[k];
      if (!mStorm.Alight(k) || !strike.toGround) {
        continue;
      }
      if (bolt.seed != strike.seed) {
        bolt.seed = strike.seed;
        bolt.groundY = SurfaceAt(*terrain, strike.x, strike.z);
        lightning::BuildBolt(strike.seed, strike.x, bolt.groundY, strike.z, bolt.points);
        bolt.uploaded = false;
      }
      if (!bolt.uploaded && mPoints != nullptr && !bolt.points.empty()) {
        mDevice->UpdateGpuBuffer(
          *mPoints,
          static_cast<std::uint32_t>(k * lightning::kMaxPoints),
          static_cast<std::uint32_t>(bolt.points.size()),
          bolt.points.data()
        );
        bolt.uploaded = true;
      }
    }
  }

  std::array<Lightning::GroundLight, Lightning::kGroundLights> Lightning::LandLight() const noexcept
  {
    std::array<GroundLight, kGroundLights> lights{};
    const float shown = ShownAt(mView.zoom);
    for (std::size_t k = 0U; k < lightning::kMaxStrikes; ++k) {
      const lightning::Strike& strike = mStorm.Strikes()[k];
      if (!mStorm.Alight(k) || !strike.toGround || mBolts[k].seed != strike.seed) {
        continue;
      }
      GroundLight light{{strike.x, mBolts[k].groundY, strike.z, lightning::GlowAt(strike).ground * shown}};
      // the strongest ones, in order
      for (GroundLight& kept : lights) {
        if (light.place[3] > kept.place[3]) {
          std::swap(light, kept);
        }
      }
    }
    return lights;
  }

  void Lightning::Render(
    const GeomCamera3& camera,
    const float zoom,
    const int width,
    const int height,
    CD3DPrimBatcher* const batcher
  )
  {
    const float shown = ShownAt(zoom);
    if (!mStorm.AnyAlight() || shown <= 0.0f || width < 1 || height < 1) {
      return;
    }
    const scfa::gal::RenderProfileScope profile("WeatherLightning");
    if (mProgram == nullptr || mPoints == nullptr) {
      if (batcher != nullptr) {
        RenderQuads(camera, shown, height, *batcher);
      }
      return;
    }
    LightningConstants constants{};
    constants.viewProjection = camera.viewProjection;
    constants.view[0] = 0.5f * static_cast<float>(width);
    constants.view[1] = 0.5f * static_cast<float>(height);
    constants.view[2] = std::fabs(camera.projection.r[1].y);
    constants.view[3] = shown;
    constants.eye[0] = camera.inverseView.r[3].x;
    constants.eye[1] = camera.inverseView.r[3].y;
    constants.eye[2] = camera.inverseView.r[3].z;
    // The float frame of the HDR pass keeps light above white, which its curve and bloom then use.
    constants.bolt[3] = HdrRenderer::Get().InView() ? 4.0f : 1.0f;
    for (std::size_t k = 0U; k < lightning::kMaxStrikes; ++k) {
      const lightning::Strike& strike = mStorm.Strikes()[k];
      const Bolt& bolt = mBolts[k];
      if (!mStorm.Alight(k) || !strike.toGround || bolt.seed != strike.seed || !bolt.uploaded) {
        continue;
      }
      const lightning::Glow glow = lightning::GlowAt(strike);
      if (glow.bolt <= 0.004f) {
        continue;
      }
      constants.eye[3] = glow.reach;
      constants.bolt[0] = static_cast<float>(k * lightning::kMaxPoints);
      constants.bolt[1] = static_cast<float>(bolt.points.size());
      constants.bolt[2] = glow.bolt;
      scfa::gal::GpuDrawCall draw{};
      draw.program = mProgram.get();
      draw.bindings.constants = &constants;
      draw.bindings.constantBytes = sizeof(constants);
      draw.bindings.readBuffers[0] = mPoints.get();
      draw.vertexCountPerInstance = 6U;
      draw.instanceCount = static_cast<std::uint32_t>(bolt.points.size());
      mDevice->DrawGpuProgram(draw);
    }
  }

  void Lightning::RenderQuads(
    const GeomCamera3& camera,
    const float show,
    const int height,
    CD3DPrimBatcher& batcher
  )
  {
    // The shader's ribbons (LightningShader.h) worked out here: TWeatherBolt reads which kind a quad is from v.
    using Vertex = CD3DPrimBatcher::Vertex;
    using moho::math::Vector3f;
    constexpr float kChannelV = 0.25f;
    constexpr float kGlowV = 0.75f;
    const Vector3f eye{camera.inverseView.r[3].x, camera.inverseView.r[3].y, camera.inverseView.r[3].z};
    const Vector3f right{camera.inverseView.r[0].x, camera.inverseView.r[0].y, camera.inverseView.r[0].z};
    const Vector3f up{camera.inverseView.r[1].x, camera.inverseView.r[1].y, camera.inverseView.r[1].z};
    const float pixel = 2.0f / (static_cast<float>(height) * std::max(std::fabs(camera.projection.r[1].y), 1.0e-3f));
    const auto colour = [](const float bright) {
      return static_cast<std::uint32_t>(std::clamp(bright, 0.0f, 1.0f) * 255.0f + 0.5f) << 24U | 0x00ffffffU;
    };
    const auto vertex = [](const Vector3f& at, const std::uint32_t rgba, const float u, const float v) {
      return Vertex{at.x, at.y, at.z, rgba, u, v};
    };
    mQuads.clear();
    for (std::size_t k = 0U; k < lightning::kMaxStrikes; ++k) {
      const lightning::Strike& strike = mStorm.Strikes()[k];
      const Bolt& bolt = mBolts[k];
      if (!mStorm.Alight(k) || !strike.toGround || bolt.seed != strike.seed) {
        continue;
      }
      const lightning::Glow glow = lightning::GlowAt(strike);
      const float strength = glow.bolt * show;
      const std::vector<lightning::Point>& points = bolt.points;
      // The edge of the ribbon at a corner, and how bright it is there.
      const auto edge = [&](const std::size_t i, float& bright) {
        const Vector3f here = PointOf(points[i]);
        const bool first = i == 0U || points[i - 1U].last > 0.5f;
        const Vector3f before = first ? here : PointOf(points[i - 1U]);
        const Vector3f after = points[i].last > 0.5f ? here : PointOf(points[i + 1U]);
        const Vector3f sight = eye - here;
        const float away = std::sqrt(Vector3f::Dot(sight, sight));
        Vector3f across = Vector3f::Cross(after - before, sight);
        const float size = std::sqrt(Vector3f::Dot(across, across));
        const bool channel = points[i].kind < 0.5f;
        const float least = 0.75f * pixel * away;
        const float most = points[i].halfWidth * static_cast<float>(height) / 80.0f * pixel * away;
        const float half = channel ? std::max(std::min(points[i].halfWidth, most), least) * 3.0f : points[i].halfWidth;
        bright = points[i].bright * std::clamp((away - 25.0f) / 70.0f, 0.0f, 1.0f) *
          (channel ? std::clamp(points[i].halfWidth / least * 0.6f + 0.4f, 0.0f, 1.0f) : 1.0f);
        return size > 1.0e-6f ? across * (half / size) : Vector3f{0.0f, 0.0f, 0.0f};
      };
      for (std::size_t i = 0U; i < points.size(); ++i) {
        const lightning::Point& point = points[i];
        if (point.reach > glow.reach) {
          continue;
        }
        const Vector3f a = PointOf(point);
        if (point.kind > 1.5f) {
          const Vector3f sight = eye - a;
          const float away = std::sqrt(Vector3f::Dot(sight, sight));
          const float close = std::clamp((away - point.halfWidth) / (2.0f * point.halfWidth + 20.0f), 0.0f, 1.0f);
          const std::uint32_t rgba = colour(point.bright * close * strength);
          const Vector3f side = right * point.halfWidth;
          const Vector3f high = up * point.halfWidth;
          mQuads.push_back(vertex(a - side + high, rgba, 0.0f, 1.0f));
          mQuads.push_back(vertex(a + side + high, rgba, 1.0f, 1.0f));
          mQuads.push_back(vertex(a + side - high, rgba, 1.0f, 2.0f));
          mQuads.push_back(vertex(a - side - high, rgba, 0.0f, 2.0f));
          continue;
        }
        if (point.last > 0.5f || i + 1U >= points.size()) {
          continue;
        }
        const Vector3f b = PointOf(points[i + 1U]);
        float brightA = 0.0f;
        float brightB = 0.0f;
        const Vector3f sideA = edge(i, brightA);
        const Vector3f sideB = edge(i + 1U, brightB);
        const float v = point.kind < 0.5f ? kChannelV : kGlowV;
        const std::uint32_t rgbaA = colour(brightA * strength);
        const std::uint32_t rgbaB = colour(brightB * strength);
        mQuads.push_back(vertex(a - sideA, rgbaA, 0.0f, v));
        mQuads.push_back(vertex(a + sideA, rgbaA, 1.0f, v));
        mQuads.push_back(vertex(b + sideB, rgbaB, 1.0f, v));
        mQuads.push_back(vertex(b - sideB, rgbaB, 0.0f, v));
      }
    }
    if (mQuads.empty()) {
      return;
    }
    batcher.Flush();
    // Other world overlays can leave an atlas transform in the batcher, and the technique reads its own coordinates.
    const auto binding = batcher.GetTextureBinding();
    batcher.SetTextureBinding({{}, {}, 1.0f, 1.0f, 0.0f, 0.0f});
    batcher.Setup("TWeatherBolt");
    batcher.SetViewProjMatrix(camera);
    batcher.DrawQuads(mQuads.data(), static_cast<std::uint32_t>(mQuads.size() / 4U));
    batcher.Flush();
    batcher.SetTextureBinding(binding);
  }
} // namespace moho
