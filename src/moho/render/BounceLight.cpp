// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/BounceLight.h"
#include "moho/render/camera/EyeRelative.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/effects/RayTracedShadows.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/BounceLightShader.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/DynamicLights.h"
#include "moho/render/LightLayer.h"
#include "moho/render/RayScene.h"
#include "moho/render/camera/GeomCamera3.h"

namespace moho
{
  /**
   * Added in our engine implementation (ren_RayBounce): see BounceLight.h.
   */
  int ren_RayBounce = 0;
  int ren_RayBounceRays = 4;
  float ren_RayBounceRadius = 10.0f;
  float ren_RayBounceStrength = 1.0f;
  float ren_RayBounceReach = 500.0f;
  extern float ren_RayAoLift; // AmbientOcclusionRenderer.cpp: the rays' lift per unit of camera distance

  namespace
  {
    TConVar<int> gTConVar_ren_RayBounce(
      "ren_RayBounce",
      "Direct3D 12 and Vulkan with ray tracing: one bounce of diffuse light by ray - grass, sunlit cliffs and "
      "buildings light what "
      "stands next to them in their own colour. 1 on, 0 off (default).",
      &ren_RayBounce
    );
    TConVar<int> gTConVar_ren_RayBounceRays(
      "ren_RayBounceRays",
      "ren_RayBounce: rays per point (1-16, 4 the default).",
      &ren_RayBounceRays
    );
    TConVar<float> gTConVar_ren_RayBounceRadius(
      "ren_RayBounceRadius",
      "ren_RayBounce: how far, in world units, a point gathers bounced light (10 the default).",
      &ren_RayBounceRadius
    );
    TConVar<float> gTConVar_ren_RayBounceStrength(
      "ren_RayBounceStrength",
      "ren_RayBounce: how strong the bounced light is (1 the default).",
      &ren_RayBounceStrength
    );
    TConVar<float> gTConVar_ren_RayBounceReach(
      "ren_RayBounceReach",
      "ren_RayBounce: points further than this from the camera get none (500 the default).",
      &ren_RayBounceReach
    );

    struct BounceConstants
    {
      VMatrix4 inverseViewProjection;
      VMatrix4 viewProjection;
      float viewRect[4];
      float bufferSize[4];
      float eye[4];
      float params[4];
      float params2[4];
      float rayGrid[4];         // ren_RayPoints: only the programs of the coarser grid declare it
      float lamps[8];           // ren_LightLayer: only the layer's program declares it, and ren_RayRoofs'
      RayRoofGrids roofs;       // ren_RayRoofs: only its programs declare them
      RayRoofGrids closerRoofs; // ren_RayRoofsCloser: only its programs declare them
    };
    static_assert(sizeof(BounceConstants) == 384, "BounceConstants matches the shader's cbuffer");

    [[nodiscard]] BounceConstants ConstantsFor(
      const GeomCamera3& camera,
      const RayPointGrid& grid,
      const float waterLevel,
      const int x,
      const int y,
      const int width,
      const int height
    )
    {
      BounceConstants constants{};
      constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
      constants.viewProjection = camera.viewProjection;
      constants.viewRect[0] = static_cast<float>(x);
      constants.viewRect[1] = static_cast<float>(y);
      constants.viewRect[2] = static_cast<float>(width);
      constants.viewRect[3] = static_cast<float>(height);
      constants.bufferSize[0] = static_cast<float>(grid.across);
      constants.bufferSize[1] = static_cast<float>(grid.down);
      constants.bufferSize[2] = 1.0f / static_cast<float>(grid.across);
      constants.bufferSize[3] = 1.0f / static_cast<float>(grid.down);
      constants.eye[0] = camera.inverseView.r[3].x;
      constants.eye[1] = camera.inverseView.r[3].y;
      constants.eye[2] = camera.inverseView.r[3].z;
      constants.eye[3] = std::max(ren_RayBounceReach, 1.0f);
      constants.params[0] = ren_RayBounceRadius;
      constants.params[1] = ren_RayBounceStrength;
      constants.params[2] = static_cast<float>(std::clamp(ren_RayBounceRays, 1, 16));
      constants.params[3] = std::max(ren_RayAoLift, 0.0f);
      constants.params2[0] = scfa::gal::effects::gRayShadows.vectors[7][1];
      constants.params2[1] = waterLevel;
      std::copy(std::begin(grid.shader), std::end(grid.shader), constants.rayGrid);
      if (RayScene::Instance().RoofBuffer() != nullptr) {
        constants.roofs = RayScene::Instance().Roofs().For(ren_RayBounceRadius);
        constants.closerRoofs = RayScene::Instance().Roofs().Closer(ren_RayBounceRadius);
      }
      return constants;
    }

  } // namespace

  BounceLight& BounceLight::Get()
  {
    static BounceLight sBounceLight;
    return sBounceLight;
  }

  bool BounceLight::IsActive()
  {
    if (ren_RayBounce <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = BounceLight();
      mDevice = device;
      constexpr std::uint32_t kNeeded =
        scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute | scfa::gal::kGpuFeatureRayQuery;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc composite{};
        composite.name = "BounceLightComposite";
        composite.source = kBounceLightShaderSource;
        composite.sourceBytes = sizeof(kBounceLightShaderSource) - 1U;
        composite.vertexEntry = "BounceCompositeVS";
        composite.pixelEntry = "BounceCompositePS";
        composite.blend = scfa::gal::GpuBlend::Brighten; // colour * (1 + light): lit ground keeps its hue
        composite.colorWriteMask = 0x07U;                // alpha is the glow amount and the water mask
        composite.depthTest = false;
        composite.depthWrite = false;
        composite.cullBackFaces = false;
        mComposite = device->CreateGpuProgram(composite);
      }
      mSupported = mComposite != nullptr;
      if (mSupported) {
        scfa::Logf("Bounce light: on this renderer (ren_RayBounce)");
      }
    }
    // The ray-traced scene must be this frame's (RayScene published it).
    return mSupported && scfa::gal::effects::gRayShadows.vectors[4][0] > 0.0f;
  }

  scfa::gal::GpuProgram* BounceLight::KernelFor(
    const RayKernelPoints points
  )
  {
    const std::uint32_t cuts = RayScene::Instance().RoofBuffer() != nullptr ? RayScene::RoofCuts() : 0U;
    return mKernels.For(*mDevice, "BounceLight", kBounceLightShaderSource, "BounceCS", points, cuts);
  }

  bool BounceLight::PreparePointComposite()
  {
    if (!mPointCompositeTried) {
      mPointCompositeTried = true;
      const std::string source = RayKernelSource(kBounceLightShaderSource, RayKernelPoints::Grid, 0U);
      scfa::gal::GpuProgramDesc composite{};
      composite.name = "BounceLightPointsComposite";
      composite.source = source.c_str();
      composite.sourceBytes = source.size();
      composite.vertexEntry = "BounceCompositeVS";
      composite.pixelEntry = "BounceCompositePS";
      composite.blend = scfa::gal::GpuBlend::Brighten; // colour * (1 + light): lit ground keeps its hue
      composite.colorWriteMask = 0x07U;                // alpha is the glow amount and the water mask
      composite.depthTest = false;
      composite.depthWrite = false;
      composite.cullBackFaces = false;
      mPointComposite = mDevice->CreateGpuProgram(composite);
    }
    return mPointComposite != nullptr;
  }

  bool BounceLight::JoinsLayer()
  {
    if (!IsActive() || ren_RayBounceRadius <= 0.0f || ren_RayBounceStrength <= 0.0f) {
      return false;
    }
    return KernelFor(RayKernelPoints::Layer) != nullptr;
  }

  bool BounceLight::RenderInLayer(
    const GeomCamera3& camera,
    scfa::gal::RenderTarget& frame,
    const bool frameIsCopy,
    const float waterLevel,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    LightLayer& layer = LightLayer::Get();
    if (!layer.BounceCame()) {
      return false;
    }
    const bool lampsLit = frameIsCopy && DynamicLights::Get().RenderInLayer(camera, x, y, width, height);
    if (!lampsLit && !layer.HoldsAmbient()) {
      layer.Release();
      return false;
    }
    mTerms.Rest();
    mPointTerms.Rest();
    BounceConstants constants = ConstantsFor(camera, layer.Grid(), waterLevel, x, y, width, height);
    DynamicLights::OverLimits(constants.lamps);
    scfa::gal::GpuDispatch dispatch{};
    dispatch.program = KernelFor(RayKernelPoints::Layer);
    dispatch.bindings.readBuffers[3] = RayScene::Instance().RoofBuffer();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.writeBuffers[0] = layer.Points();
    dispatch.bindings.targets[0] = &frame;
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = (layer.Grid().across + 7U) / 8U;
    dispatch.groupsY = (layer.Grid().down + 7U) / 8U;
    {
      const scfa::gal::RenderProfileScope scope("BounceKernel");
      mDevice->DispatchGpuProgram(dispatch);
    }
    layer.Draw(camera, x, y, width, height, lampsLit ? &frame : nullptr);
    return true;
  }

  void BounceLight::Render(
    const GeomCamera3& camera,
    scfa::gal::RenderTarget& frame,
    const bool frameIsCopy,
    const float waterLevel,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    // Added in our engine implementation (ren_LightLayer): with the light of the calls before it, one pass draws all.
    if (mSupported && RenderInLayer(camera, frame, frameIsCopy, waterLevel, x, y, width, height)) {
      return;
    }
    if (!mSupported || width < 8 || height < 8 || ren_RayBounceRadius <= 0.0f || ren_RayBounceStrength <= 0.0f) {
      return;
    }
    // Added in our engine implementation (ren_RayPoints): over a large view the points take a coarser grid.
    RayPointGrid grid = REN_RayPointGrid(camera, x, y, width, height, mPointFrame++);
    scfa::gal::GpuProgram* kernel = nullptr;
    if (grid.Coarse() && PreparePointComposite()) {
      kernel = KernelFor(RayKernelPoints::Grid);
    }
    if (kernel == nullptr) {
      grid = RayPointGrid::EverySecond(width, height);
      kernel = KernelFor(RayKernelPoints::EverySecond);
    }
    if (kernel == nullptr) {
      return;
    }
    mPointLog.Note("bounce light", grid, width, height);
    const bool coarse = grid.Coarse();
    const std::uint32_t samplesAcross = grid.across;
    const std::uint32_t samplesDown = grid.down;
    const std::uint32_t needed = samplesAcross * samplesDown;
    scfa::gal::GpuBuffer* terms = nullptr;
    if (coarse) {
      terms =
        mPointTerms.Use(*mDevice, "BounceLightPoints", 4U * sizeof(std::uint32_t), RayPointElements(needed, grid.step));
      mTerms.Rest();
    } else {
      terms = mTerms.Use(*mDevice, "BounceLightTerms", 4U * sizeof(float), needed);
      mPointTerms.Rest();
    }
    if (terms == nullptr) {
      return;
    }

    const BounceConstants constants = ConstantsFor(camera, grid, waterLevel, x, y, width, height);

    scfa::gal::GpuDispatch dispatch{};
    dispatch.program = kernel;
    dispatch.bindings.readBuffers[3] = RayScene::Instance().RoofBuffer();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.writeBuffers[0] = terms;
    dispatch.bindings.targets[0] = &frame;
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = (samplesAcross + 7U) / 8U;
    dispatch.groupsY = (samplesDown + 7U) / 8U;
    {
      const scfa::gal::RenderProfileScope scope("BounceKernel");
      mDevice->DispatchGpuProgram(dispatch);
    }

    scfa::gal::GpuDrawCall draw{};
    draw.program = coarse ? mPointComposite.get() : mComposite.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = terms;
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    const scfa::gal::RenderProfileScope scope("BounceComposite");
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
