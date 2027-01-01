// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/AmbientOcclusionRenderer.h"
#include "platform/EnvNames.h"
#include "moho/render/camera/EyeRelative.h"

#include <chrono>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <print>
#include <string>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/effects/RayTracedShadows.h"
#include "scfa/gal/effects/ShadowCascades.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "scfa/gal/AmbientOcclusionPass.h"
#include "moho/render/AmbientOcclusion.h"
#include "moho/render/AmbientOcclusionShader.h"
#include "moho/render/QuadShare.h"
#include "moho/render/lights/LightField.h"
#include "moho/render/shadow/ShadowFilter.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/LightLayer.h"
#include "moho/render/RayScene.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/render/Shadow.h"
#include "moho/render/TemporalAA.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/StratumMaterial.h"

namespace moho
{
  int ren_Ao = -1;
  float ren_AoRadius = 2.0f;
  float ren_AoIntensity = 1.0f;
  float ren_AoBias = 0.25f;
  float ren_AoFadeStart = 120.0f;
  float ren_AoFadeEnd = 260.0f;

  TConVar<int> gTConVar_ren_Ao(
    "ren_Ao",
    "The compute kernel of ambient occlusion with contact shadows and terrain shadows, Direct3D 12 and Vulkan: 1 on, 0 "
    "off, -1 (the "
    "default) on. It runs when the Ambient Occlusion option (ren_AmbientOcclusion) is Standard and, without its own "
    "occlusion kernel, for "
    "the contact and terrain shadows when the option is a GTAO level; 0 turns all of that off.",
    &ren_Ao
  );
  TConVar<float> gTConVar_ren_AoRadius("ren_AoRadius", "Ambient occlusion reach in world units.", &ren_AoRadius);
  TConVar<float> gTConVar_ren_AoIntensity("ren_AoIntensity", "Ambient occlusion strength.", &ren_AoIntensity);
  TConVar<float> gTConVar_ren_AoBias(
    "ren_AoBias",
    "How steeply (as a cosine, 0..1) a neighbour must rise above a surface before it occludes it; "
    "keeps the creases between terrain triangles clean.",
    &ren_AoBias
  );
  TConVar<float> gTConVar_ren_AoFadeStart(
    "ren_AoFadeStart",
    "Camera distance where ambient occlusion starts to fade out.",
    &ren_AoFadeStart
  );
  TConVar<float>
    gTConVar_ren_AoFadeEnd("ren_AoFadeEnd", "Camera distance where ambient occlusion is gone.", &ren_AoFadeEnd);

  /**
   * Added in our engine implementation: occlusion blocks the sky's light, not the sun's, so it is applied to what is
   * left of the light once the sun's share is taken out where the sun reaches (forests went black under GTAO and rays).
   */
  float ren_AoSunShare = 0.75f;
  TConVar<float> gTConVar_ren_AoSunShare(
    "ren_AoSunShare",
    "Ambient occlusion (ren_Ao, also GTAO on Direct3D 12 and Vulkan): the share of a sunlit surface's light that is "
    "the "
    "sun's and that occlusion leaves alone (0.75 the default; 0 darkens all of the light, as before).",
    &ren_AoSunShare
  );

  /**
   * Added in our engine implementation: depth that jumps between needles reads as deep creases (forests went black).
   */
  float ren_AoFoliage = 0.75f;
  TConVar<float> gTConVar_ren_AoFoliage(
    "ren_AoFoliage",
    "Ambient occlusion (ren_Ao, also GTAO and ray-traced on Direct3D 12 and Vulkan): how much less occlusion rough "
    "depth takes, as cut-out foliage gives (0.75 the default, 0 as before, 1 none there).",
    &ren_AoFoliage
  );

  float ren_AoContact = 0.35f;
  float ren_AoContactLength = 1.5f;
  TConVar<float> gTConVar_ren_AoContact(
    "ren_AoContact",
    "Contact shadow strength, 0 to 1: how much a short ray towards the sun that hits nearby depth darkens "
    "(part of ren_Ao; 0 turns contact shadows off).",
    &ren_AoContact
  );
  TConVar<float> gTConVar_ren_AoContactLength(
    "ren_AoContactLength",
    "Contact shadow ray length in world units.",
    &ren_AoContactLength
  );
  /**
   * How far behind the visible surface a ray step may lie and still count as blocked. It was the ray length (1.5)
   * until #484: a ray passing up to 1.5 units behind a thin leg, which isn't between the ground and the sun, then
   * counted as blocked and drew a dark half-disc or lump beside the unit. It stays above one ray step (length / 8)
   * so a solid wall can't be stepped over.
   */
  float ren_AoContactThickness = 0.25f;
  TConVar<float> gTConVar_ren_AoContactThickness(
    "ren_AoContactThickness",
    "Contact shadow blocker thickness in world units: how far behind the visible surface a ray step may lie and "
    "still count as blocked.",
    &ren_AoContactThickness
  );

  /**
   * Added in our engine implementation (ren_RayAo): ambient occlusion by rays against the ray-traced scene
   * (RayScene.h).
   */
  int ren_RayAo = 0;
  int ren_RayAoRays = 6;
  TConVar<int> gTConVar_ren_RayAo(
    "ren_RayAo",
    "Direct3D 12 and Vulkan with ray tracing: ambient occlusion by short rays over "
    "the half-sphere above each point (ren_RayAoRays of them, ren_AoRadius long) instead of from the screen's depth, "
    "so units, buildings and ground behind others shade too (and those off the screen, while the shadow map is "
    "drawn). 1 on, 0 off (default: everything "
    "that traces rays is off until the player turns it on).",
    &ren_RayAo
  );
  TConVar<int> gTConVar_ren_RayAoRays("ren_RayAoRays", "Rays per point for ren_RayAo (1-16).", &ren_RayAoRays);
  /**
   * The point a ray leaves from is rebuilt from the depth buffer, whose error grows with camera distance.
   */
  float ren_RayAoLift = 0.006f;
  TConVar<float> gTConVar_ren_RayAoLift(
    "ren_RayAoLift",
    "ren_RayAo: how far above the surface the rays start, per world unit of camera distance (plus 0.05), so they "
    "don't start under the ground the depth buffer rebuilds.",
    &ren_RayAoLift
  );

  int ren_AoQuads = 1;
  TConVar<int> gTConVar_ren_AoQuads(
    "ren_AoQuads",
    "Standard ambient occlusion on Direct3D 11, 12 and Vulkan: 1 (the default) the four pixels of a block share the "
    "reads of its blur, 0 each reads all of them. The picture is the same.",
    &ren_AoQuads
  );
  int ren_AoEveryOther = 1;
  TConVar<int> gTConVar_ren_AoEveryOther(
    "ren_AoEveryOther",
    "Standard ambient occlusion on Direct3D 12 and Vulkan: 1 (the default) works out every other point each frame and "
    "takes those between from the frame before where the same surface was, 0 works out all of them. With camera "
    "and scene at rest the picture is the same.",
    &ren_AoEveryOther
  );
  int ren_AoOpenTiles = 1;
  TConVar<int> gTConVar_ren_AoOpenTiles(
    "ren_AoOpenTiles",
    "Standard ambient occlusion on Direct3D 12 and Vulkan: 1 (the default) draws its blur only over the parts of the "
    "picture that it darkens, 0 over the whole view. The picture is the same.",
    &ren_AoOpenTiles
  );
  int ren_AoReadOnce = 1;
  TConVar<int> gTConVar_ren_AoReadOnce(
    "ren_AoReadOnce",
    "ren_RayAo: 1 (the default) the depths around a point are read once for its normal and its roughness, 0 once for "
    "each, as before. The picture is the same.",
    &ren_AoReadOnce
  );
  int ren_AoProbe = 0;
  TConVar<int> gTConVar_ren_AoProbe(
    "ren_AoProbe",
    "For measuring only, as the picture is wrong with it: what the standard ambient occlusion's kernel (AoKernel in "
    "the render profile) waits for. 1 its samples lie next to their point, as many as ever; 2 it reads one depth and "
    "ends; 0 (the default) off.",
    &ren_AoProbe
  );

  float ren_TerrainShadows = 0.0f;
  TConVar<float> gTConVar_ren_TerrainShadows(
    "ren_TerrainShadows",
    "Terrain shadows from the heightfield beyond the shadow map's reach (part of ren_Ao): how much of the sun's "
    "direct light they take, 0 to 1 (0 off, the default; 0.45 was the old default). Off on maps that bake their own "
    "(stratum 7 terrain info), when shadows are off, with ren_ShadowHills 0 and while the light field of Dynamic "
    "Lights shades the hills.",
    &ren_TerrainShadows
  );

  int ren_TerrainShadowBakeMs = 500;
  TConVar<int> gTConVar_ren_TerrainShadowBakeMs(
    "ren_TerrainShadowBakeMs",
    "Terrain shadows: the shortest time between two bakes for changed heights, in milliseconds (0 bakes at every "
    "change).",
    &ren_TerrainShadowBakeMs
  );

  /**
   * Defined in moho/app/WxRuntimeTypes.cpp.
   */
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();
  [[nodiscard]] int REN_GetGameTick();

  namespace
  {
    struct AoConstants
    {
      VMatrix4 inverseViewProjection;
      float viewRect[4];
      float bufferSize[4];
      float eye[4];
      float radius;
      float intensity;
      float projScale;
      float bias;
      float fadeStart;
      float fadeEnd;
      float kernelOff; // 1 when GTAO is the occlusion kernel: this pass only adds the contact and terrain shadows
      float sunShare;  // the sun's share of a sunlit surface's light, which occlusion leaves alone
      VMatrix4 viewProjection;
      float sun[4];
      float contact[4];
      float terrainGrid[4];
      float terrainShadowSize[4];
      VMatrix4 shadowMatrix;
      float shadowParams[4];
      float shadowCascades[scfa::gal::effects::kShadowCascadeVectors][4];
      float rayParams[4];
      float rayGrid[4];       // ren_RayPoints: only the programs of the coarser grid declare it, and ren_RayRoofs'
      RayRoofGrids roofs;     // ren_RayRoofs: only its programs declare them
      float lastFromHere[16]; // ren_AoEveryOther: only its program declares these three
      float lastStep[4];
      float turn[4];
      RayRoofGrids closerRoofs; // ren_RayRoofsCloser: only its programs declare them
    };
    static_assert(sizeof(AoConstants) == 752, "AoConstants matches the shader's cbuffer");

    /**
     * Terrain-shadow cells across the larger side of the map at most.
     */
    constexpr std::int32_t kTerrainShadowCells = 1024;

    /**
     * Frames a view's points are kept after its last one: a switch tried back and forth doesn't make them anew.
     */
    constexpr std::uint64_t kViewRestFrames = 240U;

    /**
     * What the points of the standard kernel are worked out with in this frame.
     */
    [[nodiscard]] AoView ViewWith(
      const AoConstants& constants,
      const GeomCamera3& camera,
      const std::array<int, 4>& rect
    )
    {
      AoView view{};
      view.camera = &camera;
      view.map = REN_GetTerrainRes();
      view.tick = REN_GetGameTick();
      view.rect = rect;
      view.settings = {
        constants.radius,
        constants.intensity,
        constants.bias,
        constants.fadeStart,
        constants.fadeEnd,
        constants.sunShare,
        constants.sun[3],
        constants.contact[0],
        constants.contact[1],
        constants.contact[2],
        constants.terrainGrid[3],
        constants.shadowParams[0]
      };
      std::copy(constants.sun, constants.sun + 3, view.sun.begin());
      std::copy(constants.eye, constants.eye + 3, view.eye.begin());
      const auto& forward = camera.inverseView.r[2];
      view.forward = {forward.x, forward.y, forward.z};
      static_assert(sizeof(camera.viewProjection) == sizeof(view.viewProjection));
      std::memcpy(view.viewProjection.data(), &camera.viewProjection, sizeof(view.viewProjection));
      return view;
    }

    /**
     * A pass that multiplies the frame with the occlusion; `source` has to outlive the description.
     */
    [[nodiscard]] scfa::gal::GpuProgramDesc CompositeDesc(
      const char* const name,
      const std::string& source,
      const char* const vertexEntry,
      const char* const pixelEntry
    )
    {
      scfa::gal::GpuProgramDesc composite{};
      composite.name = name;
      composite.source = source.c_str();
      composite.sourceBytes = source.size();
      composite.vertexEntry = vertexEntry;
      composite.pixelEntry = pixelEntry;
      composite.blend = scfa::gal::GpuBlend::Multiply;
      composite.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
      composite.depthTest = false;
      composite.depthWrite = false;
      composite.cullBackFaces = false;
      return composite;
    }

  } // namespace

  AmbientOcclusionRenderer& AmbientOcclusionRenderer::Get()
  {
    static AmbientOcclusionRenderer sRenderer;
    return sRenderer;
  }

  bool AmbientOcclusionRenderer::IsActive()
  {
    if (REN_GetAmbientOcclusionLevel() <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = AmbientOcclusionRenderer();
      mDevice = device;
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc compute{};
        compute.name = "AmbientOcclusion";
        // Added in our engine implementation (ren_RayAo): with ray queries the source also
        // traces (SCFA_RAY_QUERY).
        mRaySource =
          ((device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureRayQuery) != 0U) ? "#define SCFA_RAY_QUERY 1\n" : "";
        mRaySource += kAmbientOcclusionShaderSource;
        compute.source = mRaySource.c_str();
        compute.sourceBytes = mRaySource.size();
        compute.computeEntry = "AoCS";
        mCompute = device->CreateGpuProgram(compute);

        scfa::gal::GpuProgramDesc bake = compute;
        bake.name = "TerrainShadowBake";
        bake.computeEntry = "TerrainShadowCS";
        mBake = device->CreateGpuProgram(bake);

        const std::string plain = kAmbientOcclusionShaderSource;
        mComposite =
          device->CreateGpuProgram(CompositeDesc("AmbientOcclusionComposite", plain, "AoCompositeVS", "AoCompositePS"));
        const std::string inQuads = std::string("#define SCFA_AO_QUADS 1\n") + kQuadShareShaderHelpers + plain;
        mQuadComposite = device->CreateGpuProgram(
          CompositeDesc("AmbientOcclusionInQuads", inQuads, "AoCompositeVS", "AoCompositeInQuadsPS")
        );
      }
      mSupported = mCompute != nullptr && mComposite != nullptr;
      if (mSupported) {
        scfa::Logf("Ambient occlusion: the compute kernel is available on this renderer (ren_Ao)");
        if (REN_GetAmbientOcclusionLevel() == 1 && ren_RayAo <= 0) {
          // made here, not in the first frame that asks for them
          const bool everyOther = ren_AoEveryOther > 0;
          const bool marks = ren_AoOpenTiles > 0 && Marking(everyOther) != nullptr;
          if (marks) {
            (void)TileComposite(ren_AoQuads > 0);
          } else if (everyOther) {
            (void)EveryOther();
          }
        }
      }
      // GTAO draws with pixel shaders and needs only the GPU programs (Direct3D 11 too).
      mGtaoPossible = (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U;
    }
    return mSupported || mGtaoPossible;
  }

  scfa::gal::GpuProgram* AmbientOcclusionRenderer::Probe()
  {
    if (ren_AoProbe != 1 && ren_AoProbe != 2) {
      return nullptr;
    }
    const int probe = ren_AoProbe - 1;
    if (!mProbeTried[probe]) {
      mProbeTried[probe] = true;
      const std::string source = "#define SCFA_AO_PROBE " + std::to_string(probe + 1) + "\n" + mRaySource;
      scfa::gal::GpuProgramDesc compute{};
      compute.name = probe == 0 ? "AmbientOcclusionProbe1" : "AmbientOcclusionProbe2";
      compute.source = source.c_str();
      compute.sourceBytes = source.size();
      compute.computeEntry = "AoCS";
      mProbes[probe] = mDevice->CreateGpuProgram(compute);
    }
    return mProbes[probe].get();
  }

  scfa::gal::GpuProgram* AmbientOcclusionRenderer::EveryOther()
  {
    if (!mEveryOtherTried) {
      mEveryOtherTried = true;
      const std::string source = std::string("#define SCFA_AO_EVERY_OTHER 1\n") + kAmbientOcclusionShaderSource;
      scfa::gal::GpuProgramDesc compute{};
      compute.name = "AmbientOcclusionEveryOther";
      compute.source = source.c_str();
      compute.sourceBytes = source.size();
      compute.computeEntry = "AoEveryOtherCS";
      mEveryOther = mDevice->CreateGpuProgram(compute);
    }
    return mEveryOther.get();
  }

  scfa::gal::GpuProgram* AmbientOcclusionRenderer::Marking(
    const bool everyOther
  )
  {
    const std::size_t kind = everyOther ? 1U : 0U;
    if (!mMarkingTried[kind]) {
      mMarkingTried[kind] = true;
      const std::string source = std::string("#define SCFA_AO_OPEN_TILES 1\n") +
        (everyOther ? "#define SCFA_AO_EVERY_OTHER 1\n" : "") + kAmbientOcclusionShaderSource;
      scfa::gal::GpuProgramDesc compute{};
      compute.name = everyOther ? "AmbientOcclusionEveryOtherMarked" : "AmbientOcclusionMarked";
      compute.source = source.c_str();
      compute.sourceBytes = source.size();
      compute.computeEntry = everyOther ? "AoEveryOtherCS" : "AoCS";
      mMarking[kind] = mDevice->CreateGpuProgram(compute);
    }
    return mMarking[kind].get();
  }

  scfa::gal::GpuProgram* AmbientOcclusionRenderer::TileComposite(
    const bool inQuads
  )
  {
    const std::size_t kind = inQuads ? 1U : 0U;
    if (!mTileCompositesTried[kind]) {
      mTileCompositesTried[kind] = true;
      std::string source = "#define SCFA_AO_OPEN_TILES 1\n";
      if (inQuads) {
        source += "#define SCFA_AO_QUADS 1\n";
        source += kQuadShareShaderHelpers;
      }
      source += kAmbientOcclusionShaderSource;
      mTileComposites[kind] = mDevice->CreateGpuProgram(CompositeDesc(
        inQuads ? "AmbientOcclusionTilesInQuads" : "AmbientOcclusionTiles",
        source,
        "AoTilesVS",
        inQuads ? "AoCompositeInQuadsPS" : "AoCompositePS"
      ));
    }
    return mTileComposites[kind].get();
  }

  void AmbientOcclusionRenderer::BeginFrame()
  {
    mFrames.Begin();
    for (View& view : mViews) {
      if (view.history.Idle(mFrames.Now(), kViewRestFrames)) {
        view = View{};
      }
    }
  }

  void AmbientOcclusionRenderer::ForgetFrames() noexcept
  {
    for (View& view : mViews) {
      view = View{};
    }
  }

  AmbientOcclusionRenderer::View* AmbientOcclusionRenderer::ViewOf(
    const void* const camera
  ) noexcept
  {
    for (View& view : mViews) {
      if (view.history.Is(camera)) {
        return &view;
      }
    }
    for (View& view : mViews) {
      if (view.history.Idle(mFrames.Now(), 2U)) {
        return &view;
      }
    }
    return nullptr;
  }

  bool AmbientOcclusionRenderer::PrepareTerrainShadows(
    const float sun[3]
  )
  {
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (terrain == nullptr || mBake == nullptr || terrain->mMap == nullptr) {
      return false;
    }
    // A map with a terrain info texture (stratum 7 albedo tile under 1, terrain.fx
    // ShaderUsesTerrainInfoTexture) already darkens its terrain with baked shadows.
    if (terrain->GetStratumMaterial().mStratum7AlbedoTexture.mScaleX < 1.0f) {
      return false;
    }
    CHeightField* const field = terrain->mMap->mHeightField.get();
    if (field == nullptr || field->Width() < 2 || field->Height() < 2) {
      return false;
    }
    // The key holds the heights' revision: a map allocated at the address of the one before with the same size, and a
    // field that was terraformed, both rebake.
    const std::uint64_t revision = HeightFieldRevision(field);
    if (
      field == mBakedField && revision == mBakedRevision && field->Width() == mFieldWidth &&
      field->Height() == mFieldHeight && sun[0] == mBakedSun[0] && sun[1] == mBakedSun[1] && sun[2] == mBakedSun[2]
    ) {
      return mTerrainShadow != nullptr;
    }
    // Heights that moved (a foundation, a crater) rebake at most every ren_TerrainShadowBakeMs: the whole map is
    // packed, uploaded and marched again, and only the shadow of the moved ground is late meanwhile.
    const bool sameShape = field == mBakedField && field->Width() == mFieldWidth && field->Height() == mFieldHeight;
    const auto now = std::chrono::steady_clock::now();
    if (
      sameShape && mTerrainShadow != nullptr && sun[0] == mBakedSun[0] && sun[1] == mBakedSun[1] &&
      sun[2] == mBakedSun[2] && now - mBakedAt < std::chrono::milliseconds(ren_TerrainShadowBakeMs)
    ) {
      return true;
    }
    mBakedAt = now;
    if (!sameShape) {
      mTerrainShadow.reset();
      mHeights.reset();
    }

    mBakedField = field;
    mBakedRevision = revision;
    mFieldWidth = field->Width();
    mFieldHeight = field->Height();
    std::copy(sun, sun + 3, mBakedSun);

    const std::size_t samples = static_cast<std::size_t>(mFieldWidth) * static_cast<std::size_t>(mFieldHeight);
    std::vector<std::uint32_t> packed((samples + 1U) / 2U, 0U);
    const std::uint16_t* const heights = field->GetArrayAt(0, 0);
    for (std::size_t index = 0; index < samples; ++index) {
      packed[index >> 1U] |= static_cast<std::uint32_t>(heights[index]) << ((index & 1U) * 16U);
    }
    scfa::gal::GpuBufferDesc heightDesc{};
    heightDesc.name = "TerrainShadowHeights";
    heightDesc.stride = sizeof(std::uint32_t);
    heightDesc.capacity = static_cast<std::uint32_t>(packed.size());
    if (mHeights == nullptr) {
      mHeights = mDevice->CreateGpuBuffer(heightDesc);
    }
    if (mHeights == nullptr) {
      mTerrainShadow.reset();
      return false;
    }
    mDevice->UpdateGpuBuffer(*mHeights, 0U, static_cast<std::uint32_t>(packed.size()), packed.data());

    const std::int32_t larger = std::max(mFieldWidth, mFieldHeight);
    mShadowCellSize = static_cast<std::uint32_t>((larger + kTerrainShadowCells - 1) / kTerrainShadowCells);
    mShadowAcross = (static_cast<std::uint32_t>(mFieldWidth) + mShadowCellSize - 1U) / mShadowCellSize;
    mShadowDown = (static_cast<std::uint32_t>(mFieldHeight) + mShadowCellSize - 1U) / mShadowCellSize;
    scfa::gal::GpuBufferDesc shadowDesc{};
    shadowDesc.name = "TerrainShadow";
    shadowDesc.stride = sizeof(float);
    shadowDesc.capacity = mShadowAcross * mShadowDown;
    shadowDesc.shaderWrite = true;
    if (mTerrainShadow == nullptr) {
      mTerrainShadow = mDevice->CreateGpuBuffer(shadowDesc);
    }
    if (mTerrainShadow == nullptr) {
      return false;
    }

    AoConstants constants{};
    constants.sun[0] = sun[0];
    constants.sun[1] = sun[1];
    constants.sun[2] = sun[2];
    constants.terrainGrid[0] = static_cast<float>(mFieldWidth);
    constants.terrainGrid[1] = static_cast<float>(mFieldHeight);
    constants.terrainGrid[2] = static_cast<float>(mShadowCellSize);
    constants.terrainShadowSize[0] = static_cast<float>(mShadowAcross);
    constants.terrainShadowSize[1] = static_cast<float>(mShadowDown);
    scfa::gal::GpuDispatch bake{};
    bake.program = mBake.get();
    bake.bindings.constants = &constants;
    bake.bindings.constantBytes = sizeof(constants);
    bake.bindings.readBuffers[1] = mHeights.get();
    bake.bindings.writeBuffers[1] = mTerrainShadow.get();
    bake.groupsX = (mShadowAcross + 7U) / 8U;
    bake.groupsY = (mShadowDown + 7U) / 8U;
    mDevice->DispatchGpuProgram(bake);
    scfa::Logf(
      "Terrain shadows: baked %ux%u cells over a %dx%d heightfield, sun (%.3f, %.3f, %.3f) (ren_TerrainShadows)",
      mShadowAcross,
      mShadowDown,
      mFieldWidth,
      mFieldHeight,
      sun[0],
      sun[1],
      sun[2]
    );

    // Diagnostics: SCFA_TERRAIN_SHADOW_DUMP=<folder> writes the heightfield, the baked visibility and the sun
    // there, so a CPU march can check the bake cell by cell.
    std::size_t length = 0;
    char folder[512] = {};
    if (::getenv_s(&length, folder, sizeof(folder), SCFA_ENV("TERRAIN_SHADOW_DUMP")) == 0 && length > 1U) {
      std::vector<float> visibility(static_cast<std::size_t>(mShadowAcross) * mShadowDown);
      if (
        mDevice->ReadGpuBuffer(*mTerrainShadow, 0U, static_cast<std::uint32_t>(visibility.size()), visibility.data())
      ) {
        const std::string base(folder);
        if (std::FILE* const out = std::fopen((base + "/terrain_shadow.bin").c_str(), "wb")) {
          std::fwrite(visibility.data(), sizeof(float), visibility.size(), out);
          std::fclose(out);
        }
        if (std::FILE* const out = std::fopen((base + "/terrain_heights.bin").c_str(), "wb")) {
          std::fwrite(heights, sizeof(std::uint16_t), samples, out);
          std::fclose(out);
        }
        if (std::FILE* const out = std::fopen((base + "/terrain_meta.txt").c_str(), "w")) {
          std::println(
            out,
            "{} {} {} {} {} {:.9g} {:.9g} {:.9g}",
            mFieldWidth,
            mFieldHeight,
            mShadowCellSize,
            mShadowAcross,
            mShadowDown,
            sun[0],
            sun[1],
            sun[2]
          );
          std::fclose(out);
        }
        scfa::Logf("Terrain shadows: dumped to %s", folder);
      }
    }
    return true;
  }

  bool AmbientOcclusionRenderer::PreparePointComposite()
  {
    if (!mPointCompositeTried) {
      mPointCompositeTried = true;
      const std::string source = RayKernelSource(kAmbientOcclusionShaderSource, RayKernelPoints::Grid, 0U);
      mPointComposite = mDevice->CreateGpuProgram(
        CompositeDesc("AmbientOcclusionPointsComposite", source, "AoCompositeVS", "AoCompositePS")
      );
    }
    return mPointComposite != nullptr;
  }

  void AmbientOcclusionRenderer::Render(
    const GeomCamera3& camera,
    const int x,
    const int y,
    const int width,
    const int height,
    const float shadowReach,
    const Shadow* const shadow
  )
  {
    const int level = REN_GetAmbientOcclusionLevel();
    if (level <= 0 || (!mSupported && !mGtaoPossible) || width < 8 || height < 8) {
      return;
    }
    // At most one occlusion kernel runs. The traced one wins while the frame has a ray-traced scene (RayScene
    // published it); otherwise Standard is this file's kernel and Low to High are GTAO, which this file's compute pass
    // then only completes with the contact and terrain shadows (the kernel is switched off in it).
    const bool rayTraced = scfa::gal::effects::gRayShadows.vectors[4][0] > 0.0f;
    const bool rayAo = mSupported && rayTraced && ren_RayAo > 0 && ren_Ao != 0 &&
      (mDevice->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureRayQuery) != 0U;
    int gtaoQuality = rayAo ? 0 : REN_GtaoQualityFor(level, mSupported);
    if (level == 1 && mSupported && ren_Ao == 0) {
      return; // ren_Ao 0 switches the standard kernel off
    }
    if (gtaoQuality > 0 && !mGtaoPossible) {
      gtaoQuality = 0;
    }
    // This pass applies GTAO's result itself where it runs, to the sky's share of the light only.
    const bool kernelRuns = mSupported && ren_Ao != 0 && ren_AoRadius > 0.0f && ren_AoIntensity > 0.0f;
    const bool handOver = kernelRuns && ren_AoSunShare > 0.0f;
    scfa::gal::RenderTarget* gtaoResult = nullptr;
    if (gtaoQuality > 0 && REN_ApplyAmbientOcclusion(mDevice, camera, x, y, width, height, gtaoQuality, handOver)) {
      if (!kernelRuns) {
        return; // GTAO alone
      }
      gtaoResult = handOver ? scfa::gal::AmbientOcclusionPass::Instance().Result() : nullptr;
    } else if (gtaoQuality > 0) {
      gtaoQuality = 0; // GTAO could not draw (a refusal is logged once): this file's kernel stands in, where it can
    }
    if (!mSupported || ren_Ao == 0 || ren_AoRadius <= 0.0f || ren_AoIntensity <= 0.0f) {
      return;
    }
    const bool kernelOff = gtaoQuality > 0;
    // Added in our engine implementation (ren_RayPoints): over a large view the traced occlusion takes a coarser grid.
    RayPointGrid grid = RayPointGrid::EverySecond(width, height);
    // Added in our engine implementation (ren_LightLayer): with the lamps or bounce light after it, the traced
    // occlusion goes into the layer their call draws.
    LightLayer& layer = LightLayer::Get();
    // Added in our engine implementation: what the traced kernel leaves out without a change to the picture.
    scfa::gal::GpuBuffer* const roofs = rayAo ? RayScene::Instance().RoofBuffer() : nullptr;
    const std::uint32_t cuts =
      (roofs != nullptr ? RayScene::RoofCuts() : 0U) | (rayAo && ren_AoReadOnce > 0 ? kRayCutReadOnce : 0U);
    const auto kernelFor = [this, cuts](const RayKernelPoints points) {
      return mKernels.For(*mDevice, "AmbientOcclusion", kAmbientOcclusionShaderSource, "AoCS", points, cuts);
    };
    scfa::gal::GpuProgram* kernel = nullptr;
    if (rayAo && layer.Wanted()) {
      kernel = kernelFor(RayKernelPoints::Layer);
    }
    scfa::gal::GpuBuffer* const layered = kernel != nullptr ? layer.TakeAmbient(camera, x, y, width, height) : nullptr;
    if (layered != nullptr) {
      grid = layer.Grid();
    } else if (rayAo) {
      const RayPointGrid wanted = REN_RayPointGrid(camera, x, y, width, height, mPointFrame++);
      kernel = nullptr;
      if (wanted.Coarse() && PreparePointComposite()) {
        kernel = kernelFor(RayKernelPoints::Grid);
        if (kernel != nullptr) {
          grid = wanted;
        }
      }
      if (kernel == nullptr) {
        kernel = kernelFor(RayKernelPoints::EverySecond);
      }
      mPointLog.Note("ambient light", grid, width, height);
    }
    if (kernel == nullptr && !rayAo) {
      kernel = Probe();
    }
    if (kernel == nullptr) {
      kernel = mCompute.get();
    }
    const bool coarse = grid.Coarse();
    const std::uint32_t samplesAcross = grid.across;
    const std::uint32_t samplesDown = grid.down;
    const std::uint32_t needed = samplesAcross * samplesDown;
    const bool inQuads = ren_AoQuads > 0 && mQuadComposite != nullptr && QuadsShareSamples(x, y, 2, 0, 0);
    // The standard kernel alone, whose work the two switches below cut.
    const bool standard = kernel == mCompute.get() && !rayAo && !kernelOff && gtaoResult == nullptr;
    // A picture drawn aside (a map's preview) leaves the last frames of the views alone.
    const bool everyOther = standard && ren_AoEveryOther > 0 && !TemporalAA::Get().PreviewRender();
    // Added in our engine implementation (ren_AoOpenTiles): the kernel marks what its points darken. A view that has to
    // work out all points although ren_AoEveryOther is on (a preview, a third view) is drawn whole.
    const bool openTiles = standard && ren_AoOpenTiles > 0 && everyOther == (ren_AoEveryOther > 0) &&
      TileComposite(inQuads) != nullptr && Marking(everyOther) != nullptr;
    scfa::gal::GpuBuffer* terms = layered;
    if (layered != nullptr) {
      mTerms.Rest();
      mPointTerms.Rest();
    } else if (coarse) {
      terms = mPointTerms.Use(
        *mDevice, "AmbientOcclusionPoints", 4U * sizeof(std::uint32_t), RayPointElements(needed, grid.step)
      );
      mTerms.Rest();
    } else {
      // the terms, the distances of each sample's 2x2 pixels, GTAO's share where it runs (AoCS) or the marks
      terms = mTerms.Use(
        *mDevice,
        "AmbientOcclusionTerms",
        2U * sizeof(float),
        needed * (gtaoResult != nullptr ? 4U : 3U) + (openTiles ? AoMarkElements(samplesAcross, samplesDown) : 0U)
      );
      mPointTerms.Rest();
    }
    if (terms == nullptr) {
      return;
    }

    AoConstants constants{};
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.viewRect[0] = static_cast<float>(x);
    constants.viewRect[1] = static_cast<float>(y);
    constants.viewRect[2] = static_cast<float>(width);
    constants.viewRect[3] = static_cast<float>(height);
    constants.bufferSize[0] = static_cast<float>(samplesAcross);
    constants.bufferSize[1] = static_cast<float>(samplesDown);
    constants.bufferSize[2] = 1.0f / static_cast<float>(samplesAcross);
    constants.bufferSize[3] = 1.0f / static_cast<float>(samplesDown);
    constants.eye[0] = camera.inverseView.r[3].x;
    constants.eye[1] = camera.inverseView.r[3].y;
    constants.eye[2] = camera.inverseView.r[3].z;
    constants.radius = ren_AoRadius;
    constants.intensity = ren_AoIntensity;
    // Half the view's height spans one unit of the projection's y scale; samples are every second pixel.
    constants.projScale = camera.projection.r[1].y * static_cast<float>(height) * 0.25f;
    constants.bias = ren_AoBias;
    constants.fadeStart = ren_AoFadeStart;
    constants.fadeEnd = std::max(ren_AoFadeEnd, ren_AoFadeStart + 1.0f);
    constants.sunShare = std::clamp(ren_AoSunShare, 0.0f, 1.0f);
    constants.contact[2] = std::clamp(ren_AoFoliage, 0.0f, 1.0f);
    constants.viewProjection = camera.viewProjection;
    if (IWldTerrainRes* const terrain = REN_GetTerrainRes(); terrain != nullptr) {
      moho::math::Vector3f sun = terrain->GetSunDirection();
      sun.Normalize();
      constants.sun[0] = sun.X();
      constants.sun[1] = sun.Y();
      constants.sun[2] = sun.Z();
      if (ren_AoContact > 0.0f) {
        constants.sun[3] = std::min(ren_AoContact, 1.0f);
        constants.contact[0] = std::max(ren_AoContactLength, 0.1f);
        constants.contact[1] = std::max(ren_AoContactThickness, constants.contact[0] / 8.0f);
      }
      // The light field's march (Dynamic Lights) shades the hills in the lit passes when the terrain takes it
      // (ren_DynLightsTerrainSunShadow, off by default); the bake would darken the same hills again. With Hill Shadows
      // off neither shades them.
      if (
        ren_TerrainShadows > 0.0f && shadowfilter::ren_ShadowHills != 0 && shadowReach >= 0.0f &&
        !lights::TerrainSunShadowActive() && PrepareTerrainShadows(constants.sun)
      ) {
        constants.terrainGrid[0] = static_cast<float>(mFieldWidth);
        constants.terrainGrid[1] = static_cast<float>(mFieldHeight);
        constants.terrainGrid[2] = static_cast<float>(mShadowCellSize);
        constants.terrainGrid[3] = std::min(ren_TerrainShadows, 1.0f);
        constants.terrainShadowSize[0] = static_cast<float>(mShadowAcross);
        constants.terrainShadowSize[1] = static_cast<float>(mShadowDown);
        constants.terrainShadowSize[2] = shadowReach;
      }
    }

    // The sun's shadow texture, so contact shadows leave the points it shades alone and occlusion knows where the sun
    // reaches.
    ID3DRenderTarget::SurfaceHandle shadowSurface{};
    if ((constants.sun[3] > 0.0f || constants.sunShare > 0.0f) && shadow != nullptr && shadow->mShadowCameraValid) {
      if (const std::shared_ptr<CD3DRenderTarget> shadowTexture = shadow->GetShadowTexture(); shadowTexture) {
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

    // Added in our engine implementation (ren_RayAo): with the frame's ray-traced scene, occlusion is traced.
    if (rayAo) {
      constants.rayParams[0] = 1.0f;
      constants.rayParams[1] = static_cast<float>(std::clamp(ren_RayAoRays, 1, 16));
      constants.rayParams[2] = std::max(ren_RayAoLift, 0.0f);
      constants.rayParams[3] = scfa::gal::effects::gRayShadows.vectors[7][1];
      if (coarse || layered != nullptr) {
        std::copy(std::begin(grid.shader), std::end(grid.shader), constants.rayGrid);
      }
      if (roofs != nullptr) {
        constants.roofs = RayScene::Instance().Roofs().For(ren_AoRadius);
        constants.closerRoofs = RayScene::Instance().Roofs().Closer(ren_AoRadius);
      }
    }

    // Added in our engine implementation: GTAO's result, read at its own resolution (ShadowParams.yzw).
    if (gtaoResult != nullptr) {
      constants.shadowParams[1] = 1.0f;
      constants.shadowParams[2] = scfa::gal::AmbientOcclusionPass::Instance().ResultScale();
      constants.shadowParams[3] = scfa::gal::AmbientOcclusionPass::Instance().ResultIntensity();
    }

    if (kernelOff) {
      constants.kernelOff = 1.0f;
      // Only the contact and terrain shadows are left for this pass: nothing to do without them.
      if (constants.sun[3] <= 0.0f && constants.terrainGrid[3] <= 0.0f && gtaoResult == nullptr) {
        return;
      }
    }

    scfa::gal::GpuDispatch dispatch{};
    dispatch.program = kernel;
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.writeBuffers[0] = terms;
    if (shadowSurface) {
      dispatch.bindings.targets[0] = shadowSurface.get();
    }
    dispatch.bindings.targets[1] = gtaoResult;
    if (constants.terrainGrid[3] > 0.0f) {
      dispatch.bindings.readBuffers[1] = mHeights.get();
      dispatch.bindings.readBuffers[2] = mTerrainShadow.get();
    }
    dispatch.bindings.readBuffers[3] = roofs;
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = (samplesAcross + 7U) / 8U;
    dispatch.groupsY = (samplesDown + 7U) / 8U;
    bool marked = false;
    if (openTiles && !everyOther) {
      dispatch.program = Marking(false);
      marked = true;
    }
    // Added in our engine implementation (ren_AoEveryOther): the standard kernel works out half of a view's points and
    // takes the others from the view's last frame.
    if (
      scfa::gal::GpuProgram* const half = !everyOther ? nullptr
        : openTiles                                   ? Marking(true)
                                                      : EveryOther();
      half != nullptr
    ) {
      if (View* const view = ViewOf(&camera); view != nullptr) {
        const std::uint32_t halfAcross = AoHalfAcross(samplesAcross);
        scfa::gal::GpuBuffer* points[2]{};
        for (std::size_t i = 0; i < 2U; ++i) {
          points[i] =
            view->points[i].Use(*mDevice, "AmbientOcclusionKept", 2U * sizeof(float), halfAcross * samplesDown);
        }
        if (points[0] != nullptr && points[1] != nullptr) {
          const AoTurn turn = view->history.Next(ViewWith(constants, camera, {x, y, width, height}), mFrames.Now());
          std::ranges::copy(turn.lastFromHere, constants.lastFromHere);
          std::ranges::copy(turn.step, constants.lastStep);
          constants.lastStep[3] = turn.takesOver ? 1.0f : 0.0f;
          constants.turn[0] = static_cast<float>(turn.turn);
          dispatch.program = half;
          marked = openTiles;
          dispatch.bindings.writeBuffers[1] = points[turn.writes];
          dispatch.bindings.readBuffers[3] = points[turn.writes ^ 1U];
          dispatch.groupsX = (halfAcross + 7U) / 8U;
        } else {
          view->history.Forget();
        }
      }
    }
    if (marked) {
      constants.eye[3] = mMarks.Next();
    }
    {
      const scfa::gal::RenderProfileScope scope("AoKernel");
      mDevice->DispatchGpuProgram(dispatch);
    }
    if (layered != nullptr) {
      return; // the call the layer waits for draws it
    }

    scfa::gal::GpuDrawCall draw{};
    draw.program = coarse ? mPointComposite.get()
      : marked            ? TileComposite(inQuads)
      : inQuads           ? mQuadComposite.get()
                          : mComposite.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = terms;
    draw.bindings.targets[1] = gtaoResult; // GTAO's result at its own size, for each pixel's own value
    draw.vertexCountPerInstance = marked ? AoTileVertices(samplesAcross, samplesDown) : 3U;
    draw.instanceCount = 1U;
    const scfa::gal::RenderProfileScope scope("AoComposite");
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho
