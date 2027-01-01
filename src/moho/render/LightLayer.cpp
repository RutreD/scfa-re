// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/LightLayer.h"

#include <algorithm>
#include <iterator>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/BounceLight.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/DynamicLights.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/LightLayerShader.h"
#include "moho/render/QuadShare.h"
#include "moho/render/RayPointsShader.h"
#include "moho/render/SkySim.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"

namespace moho
{
  /**
   * Added in our engine implementation (ren_LightLayer): see LightLayer.h.
   */
  int ren_LightLayer = 1;
  int ren_LightCopySkip = 2;
  int ren_LightLayerQuads = 1;
  int ren_LightFuse = 2;
  int ren_LightOpenShared = 1;

  extern bool ren_Terrain;

  namespace
  {
    TConVar<int> gTConVar_ren_LightLayer(
      "ren_LightLayer",
      "ren_RayAo, ren_DynamicLights and ren_RayBounce: 1 (the default) the light of those that are on is gathered in "
      "one layer of points (ren_RayPoints) and put on the frame by one pass; 0 each has its own full-size pass, as "
      "before. An effect that is on alone is drawn as before with both.",
      &ren_LightLayer
    );

    TConVar<int> gTConVar_ren_LightCopySkip(
      "ren_LightCopySkip",
      "Copies of the frame made for ren_DynamicLights and ren_RayBounce: 2 (the default) only when a lamp lights "
      "something in view and its light is put over the frame; 1 also for lamps out of view; 0 in every frame, for "
      "bounce light too, which else reads the frame itself.",
      &ren_LightCopySkip
    );

    TConVar<int> gTConVar_ren_LightLayerQuads(
      "ren_LightLayerQuads",
      "ren_LightLayer: 1 (the default) the four pixels of a 2x2 block share the points around them, each reading a "
      "quarter; 0 every pixel reads all sixteen, as before. The picture is the same. Only for a view and points at "
      "even pixels; others are drawn as with 0.",
      &ren_LightLayerQuads
    );

    TConVar<int> gTConVar_ren_LightFuse(
      "ren_LightFuse",
      "Less work for full-size passes at the same picture: 1 the pass of ren_LightLayer puts the clouds' shadows on "
      "the frame too, and the fog of ren_Atmosphere is blurred with fewer steps; 2 (the default) also leaves out "
      "ground no light reaches, found by a small pass before it; 0 as before.",
      &ren_LightFuse
    );

    TConVar<int> gTConVar_ren_LightOpenShared(
      "ren_LightOpenShared",
      "The small pass of ren_LightFuse 2 that finds ground no light reaches: 1 (the default) neighbouring cells share "
      "the points they read, 0 each reads all of its own, as before. The cells found are the same.",
      &ren_LightOpenShared
    );

    /**
     * Must match the cbuffer in LightLayerShader.h.
     */
    struct LayerConstants
    {
      VMatrix4 inverseViewProjection;
      float viewRect[4];
      float bufferSize[4];
      float params[4];
      float rayGrid[4];
      float lamps[8];
    };
    static_assert(sizeof(LayerConstants) == 160, "LayerConstants matches the shader's cbuffer");

    [[nodiscard]] LayerConstants ConstantsFor(
      const GeomCamera3& camera,
      const RayPointGrid& grid,
      const int x,
      const int y,
      const int width,
      const int height
    )
    {
      LayerConstants constants{};
      constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
      constants.viewRect[0] = static_cast<float>(x);
      constants.viewRect[1] = static_cast<float>(y);
      constants.viewRect[2] = static_cast<float>(width);
      constants.viewRect[3] = static_cast<float>(height);
      constants.bufferSize[0] = static_cast<float>(grid.across);
      constants.bufferSize[1] = static_cast<float>(grid.down);
      constants.bufferSize[2] = 1.0f / static_cast<float>(grid.across);
      constants.bufferSize[3] = 1.0f / static_cast<float>(grid.down);
      constants.params[0] = HdrRenderer::Get().InView() ? 0.0f : 1.0f;
      std::copy(std::begin(grid.shader), std::end(grid.shader), constants.rayGrid);
      DynamicLights::OverLimits(constants.lamps);
      return constants;
    }
  } // namespace

  LightLayer& LightLayer::Get()
  {
    static LightLayer sLayer;
    return sLayer;
  }

  bool LightLayer::Wanted()
  {
    if (ren_LightLayer <= 0) {
      mPass.Finish();
      mBuffer.Rest();
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = LightLayer();
      mDevice = device;
      // Without ray queries no two of the three effects share a grid: only the lamps would be left.
      constexpr std::uint32_t kNeeded =
        scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute | scfa::gal::kGpuFeatureRayQuery;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        const std::string source = std::string(kRayPointsShaderHelpers) + kLightLayerShaderHelpers +
          kQuadShareShaderHelpers + kLightLayerShaderSource;
        scfa::gal::GpuProgramDesc surface{};
        surface.name = "LightLayerSurface";
        surface.source = source.c_str();
        surface.sourceBytes = source.size();
        surface.computeEntry = "LayerSurfaceCS";
        mSurface = device->CreateGpuProgram(surface);

        scfa::gal::GpuProgramDesc draw{};
        draw.name = "LightLayerFactor";
        draw.source = source.c_str();
        draw.sourceBytes = source.size();
        draw.vertexEntry = "LayerVS";
        draw.pixelEntry = "LayerFactorPS";
        draw.blend = scfa::gal::GpuBlend::MultiplyDouble; // twice the output times the frame's colour
        draw.colorWriteMask = 0x07U;                      // alpha is the glow amount and the water mask
        draw.depthTest = false;
        draw.depthWrite = false;
        draw.cullBackFaces = false;
        mFactor = device->CreateGpuProgram(draw);
        draw.name = "LightLayerFactorInQuads";
        draw.pixelEntry = "LayerFactorInQuadsPS";
        mFactorInQuads = device->CreateGpuProgram(draw);

        draw.name = "LightLayerOver";
        draw.pixelEntry = "LayerOverPS";
        draw.blend = scfa::gal::GpuBlend::Opaque; // the copy's colour with the light on it
        mOver = device->CreateGpuProgram(draw);
        draw.name = "LightLayerOverInQuads";
        draw.pixelEntry = "LayerOverInQuadsPS";
        mOverInQuads = device->CreateGpuProgram(draw);

        const std::string fused = source + kLightLayerFusedShaderSource;
        surface.name = "LightLayerOpen";
        surface.source = fused.c_str();
        surface.sourceBytes = fused.size();
        surface.computeEntry = "LayerOpenCS";
        mOpen = device->CreateGpuProgram(surface);
        const std::string shared = fused + kLightLayerOpenSharedShaderSource;
        surface.name = "LightLayerOpenShared";
        surface.source = shared.c_str();
        surface.sourceBytes = shared.size();
        surface.computeEntry = "LayerOpenSharedCS";
        mOpenShared = device->CreateGpuProgram(surface);
        draw.source = fused.c_str();
        draw.sourceBytes = fused.size();
        draw.name = "LightLayerOverFused";
        draw.pixelEntry = "LayerOverFusedPS";
        mOverFused = device->CreateGpuProgram(draw);
        draw.name = "LightLayerOverFusedInQuads";
        draw.pixelEntry = "LayerOverFusedInQuadsPS";
        mOverFusedInQuads = device->CreateGpuProgram(draw);
        draw.blend = scfa::gal::GpuBlend::MultiplyDouble;
        draw.name = "LightLayerFactorFused";
        draw.pixelEntry = "LayerFactorFusedPS";
        mFactorFused = device->CreateGpuProgram(draw);
        draw.name = "LightLayerFactorFusedInQuads";
        draw.pixelEntry = "LayerFactorFusedInQuadsPS";
        mFactorFusedInQuads = device->CreateGpuProgram(draw);
      }
      mSupported = mSurface != nullptr && mFactor != nullptr && mOver != nullptr;
      if (mSupported) {
        scfa::Logf("Light layer: on this renderer (ren_LightLayer)");
      }
    }
    // The lamps' check pictures compare their own pass's pixels.
    return mSupported && ren_DynamicLightTiles < 2;
  }

  bool LightLayer::BounceFollows()
  {
    return ren_Terrain && graphics_Fidelity >= 2 && BounceLight::Get().JoinsLayer();
  }

  bool LightLayer::Start(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    mGrid = REN_RayPointGrid(camera, x, y, width, height, mFrame++);
    mPoints = mBuffer.Use(
      *mDevice, "LightLayer", 4U * sizeof(std::uint32_t), RayPointElements(mGrid.across * mGrid.down, mGrid.step)
    );
    if (mPoints == nullptr) {
      scfa::Logf("Light layer: no memory for its points, each effect draws its own pass (ren_LightLayer)");
      mSupported = false;
      return false;
    }
    mLog.Note("the light layer", mGrid, width, height);
    return true;
  }

  scfa::gal::GpuBuffer* LightLayer::TakeAmbient(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    mPass.Finish();
    const LightLayerOwner owner = LightLayerOwnerOf({true, DynamicLights::Get().JoinsLayer(), BounceFollows()});
    if (owner == LightLayerOwner::None) {
      mBuffer.Rest();
      return nullptr;
    }
    if (!Start(camera, x, y, width, height)) {
      return nullptr;
    }
    mPass.HoldAmbient(owner);
    return mPoints;
  }

  bool LightLayer::LampsWait()
  {
    if (!Wanted() || !DynamicLights::Get().JoinsLayer()) {
      return false;
    }
    if (mPass.HoldsAmbient()) {
      return mPass.Owner() == LightLayerOwner::Bounce;
    }
    if (!BounceFollows()) {
      mBuffer.Rest(); // the lamps draw themselves
      return false;
    }
    mPass.HoldLamps();
    return true;
  }

  bool LightLayer::WillDraw()
  {
    return mPass.HoldsAmbient() || (BounceFollows() && Wanted() && DynamicLights::Get().JoinsLayer());
  }

  bool LightLayer::NeedsFrameCopy(
    const GeomCamera3& camera,
    const int width,
    const int height
  )
  {
    return ren_LightCopySkip <= 0 ||
      (Wanted() && mPass.BounceNeedsFrameCopy(DynamicLights::Get().InView(camera, width, height)));
  }

  bool LightLayer::BounceCame()
  {
    if (!Wanted()) {
      return false;
    }
    const bool lightWaits = mPass.Owner() == LightLayerOwner::Bounce;
    if (!lightWaits) {
      mBuffer.Rest(); // bounce light draws itself
    }
    return lightWaits;
  }

  void LightLayer::EndView(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    const bool lampsFollow = mPass.Owner() == LightLayerOwner::Bounce && DynamicLights::Get().JoinsLayer();
    if (mPass.HoldsAmbient()) {
      Draw(camera, x, y, width, height, nullptr, lampsFollow);
    }
    mPass.Finish();
    if (lampsFollow) {
      DynamicLights::Get().Render(camera, x, y, width, height); // no copy of the frame here: blended onto it
    }
  }

  scfa::gal::GpuBuffer* LightLayer::TakeLamps(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    if (mPass.HoldsAmbient()) {
      return mPoints;
    }
    if (!Start(camera, x, y, width, height)) {
      return nullptr;
    }
    const LayerConstants constants = ConstantsFor(camera, mGrid, x, y, width, height);
    scfa::gal::GpuDispatch dispatch{};
    dispatch.program = mSurface.get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.writeBuffers[0] = mPoints;
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = (mGrid.across + 7U) / 8U;
    dispatch.groupsY = (mGrid.down + 7U) / 8U;
    const scfa::gal::RenderProfileScope scope("LayerSurface"); // render profile: the points' surfaces
    mDevice->DispatchGpuProgram(dispatch);
    return mPoints;
  }

  void LightLayer::Draw(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height,
    scfa::gal::RenderTarget* const frame,
    const bool lampsFollow
  )
  {
    mPass.Finish();
    LayerConstants constants = ConstantsFor(camera, mGrid, x, y, width, height);
    scfa::gal::GpuDrawCall draw{};
    const bool inQuads =
      ren_LightLayerQuads > 0 && mOverInQuads != nullptr && mFactorInQuads != nullptr &&
      QuadsShareSamples(
        x, y, static_cast<int>(mGrid.step), static_cast<int>(mGrid.shader[1]), static_cast<int>(mGrid.shader[2])
      );
    draw.program =
      (frame != nullptr) ? (inQuads ? mOverInQuads : mOver).get() : (inQuads ? mFactorInQuads : mFactor).get();
    const scfa::gal::RenderProfileScope scope("LightLayer"); // render profile: the layer put on the frame
    // Added in our engine implementation (ren_LightFuse): the same light, the clouds' shadows in the same draw.
    scfa::gal::GpuProgram* const fused =
      (frame != nullptr ? (inQuads ? mOverFusedInQuads : mOverFused) : (inQuads ? mFactorFusedInQuads : mFactorFused))
        .get();
    if (ren_LightFuse > 0 && fused != nullptr) {
      // An 8-bit target rounds each pixel the light multiplies, so skipped ground would come out a little brighter; and
      // it cuts the light at white before the clouds' shadows, which a blend can't do in one draw.
      const bool floats = frame != nullptr || HdrRenderer::Get().InView();
      scfa::gal::GpuBuffer* const open = FindOpenCells(&constants, sizeof(constants), floats);
      scfa::gal::GpuBuffer* const clouds =
        (!lampsFollow && floats) ? SkySim::Get().TakeCloudShadows(x, y, width, height) : nullptr;
      if (open != nullptr || clouds != nullptr) {
        draw.program = fused;
        draw.bindings.readBuffers[1] = open;
        draw.bindings.readBuffers[2] = clouds;
        constants.params[1] = clouds != nullptr ? 1.0f : 0.0f;
        constants.params[2] = open != nullptr ? 1.0f : 0.0f;
      }
    }
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mPoints;
    draw.bindings.targets[0] = frame;
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }

  scfa::gal::GpuBuffer* LightLayer::FindOpenCells(
    const void* const constants,
    const std::uint32_t constantBytes,
    const bool floats
  )
  {
    if (ren_LightFuse <= 1 || mOpen == nullptr || !floats) {
      mOpenCells.Rest();
      return nullptr;
    }
    const std::uint32_t across = LayerOpenBlocks(mGrid.across, kLayerOpenAcross);
    const std::uint32_t down = LayerOpenBlocks(mGrid.down, kLayerOpenDown);
    scfa::gal::GpuBuffer* const cells =
      mOpenCells.Use(*mDevice, "LightLayerOpen", sizeof(std::uint32_t), across * down);
    if (cells == nullptr) {
      return nullptr;
    }
    scfa::gal::GpuDispatch dispatch{};
    const bool shared = ren_LightOpenShared > 0 && mOpenShared != nullptr;
    const std::uint32_t each = shared ? kLayerOpenShared : 8U; // elements a thread group makes, each way
    dispatch.program = (shared ? mOpenShared : mOpen).get();
    dispatch.bindings.constants = constants;
    dispatch.bindings.constantBytes = constantBytes;
    dispatch.bindings.readBuffers[0] = mPoints;
    dispatch.bindings.writeBuffers[1] = cells;
    dispatch.groupsX = (across + each - 1U) / each;
    dispatch.groupsY = (down + each - 1U) / each;
    const scfa::gal::RenderProfileScope scope("LayerOpen"); // render profile: the cells without light
    mDevice->DispatchGpuProgram(dispatch);
    return cells;
  }
} // namespace moho
