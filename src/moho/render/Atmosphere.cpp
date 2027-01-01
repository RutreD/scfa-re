// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/Atmosphere.h"
#include "moho/render/camera/EyeRelative.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/AtmosphereShader.h"
#include "moho/render/SkySim.h"
#include "moho/render/Weather.h"
#include "moho/render/environment/Environment.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/DynamicLights.h"
#include "moho/render/LightLayer.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/QuadShare.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/shadow/ShadowFilter.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  /**
   * Added in our engine implementation (ren_Atmosphere): see Atmosphere.h.
   */
  int ren_Atmosphere = 0;
  float ren_AtmosphereDensity = 0.012f;
  float ren_AtmosphereFogHeight = 8.0f;
  float ren_AtmosphereShafts = 1.0f;
  float ren_AtmosphereMax = 0.3f;
  float ren_AtmosphereClear = 0.75f;
  float ren_AtmosphereReach = 600.0f;
  int ren_AtmosphereSteps = 16;
  int ren_AtmosphereVolume = 0;
  int ren_AtmospherePack = -1;
  int ren_AtmosphereQuads = 1;
  int ren_AtmosphereSunTiles = 1;
  int ren_AtmosphereLean = 1;
  int ren_AtmosphereSkipEmpty = 1;
  int ren_AtmosphereRowPad = 5;
  float ren_AtmosphereDrift = 0.5f;
  float ren_AtmosphereLightGlow = 1.0f;
  float ren_AtmosphereHaze = 0.003f;
  float ren_AtmosphereHazeMax = 0.5f;
  float ren_AtmosphereHazeStart = 1.5f;

  namespace
  {
    TConVar<int> gTConVar_ren_Atmosphere(
      "ren_Atmosphere",
      "Direct3D 12 and Vulkan: height fog over the low ground, lit by the sun, with shafts of light and shadow where "
      "hills block it. 1 on, 0 off (default).",
      &ren_Atmosphere
    );
    TConVar<float> gTConVar_ren_AtmosphereDensity(
      "ren_AtmosphereDensity",
      "ren_Atmosphere: the fog's density per world unit at the low ground (0.012 the default).",
      &ren_AtmosphereDensity
    );
    TConVar<float> gTConVar_ren_AtmosphereFogHeight(
      "ren_AtmosphereFogHeight",
      "ren_Atmosphere: the height in world units over which the fog thins to a third (8 the default).",
      &ren_AtmosphereFogHeight
    );
    TConVar<float> gTConVar_ren_AtmosphereShafts(
      "ren_AtmosphereShafts",
      "ren_Atmosphere: how much sunlight the fog scatters, so hills' shadows show in it (0 none, 1 the default).",
      &ren_AtmosphereShafts
    );
    TConVar<float> gTConVar_ren_AtmosphereMax(
      "ren_AtmosphereMax",
      "ren_Atmosphere: the most of a pixel's colour the fog takes, 0 to 1 (0.3 the default), so units stay visible.",
      &ren_AtmosphereMax
    );
    TConVar<float> gTConVar_ren_AtmosphereClear(
      "ren_AtmosphereClear",
      "ren_Atmosphere: the fog starts this far from the camera, times its distance to its focus (0.75 the default), "
      "and "
      "comes in over one focus distance, so the ground being looked at stays clear.",
      &ren_AtmosphereClear
    );
    TConVar<float> gTConVar_ren_AtmosphereHaze(
      "ren_AtmosphereHaze",
      "ren_Atmosphere: distance haze per world unit past the camera's focus (0.003 the default, 0 off): far land "
      "fades towards the sky's colour at the horizon in its direction (the computed sky's, or the fog's light).",
      &ren_AtmosphereHaze
    );
    TConVar<float> gTConVar_ren_AtmosphereHazeMax(
      "ren_AtmosphereHazeMax",
      "ren_AtmosphereHaze: the most of a pixel's colour the distance haze takes, 0 to 1 (0.5 the default).",
      &ren_AtmosphereHazeMax
    );
    TConVar<float> gTConVar_ren_AtmosphereHazeStart(
      "ren_AtmosphereHazeStart",
      "ren_AtmosphereHaze: the haze starts this many times the camera's focus distance away (1.5 the default), so the "
      "whole view stays clear from straight above; it also fades out between a fifth and 44% of the farthest zoom (the "
      "map overview).",
      &ren_AtmosphereHazeStart
    );
    TConVar<float> gTConVar_ren_AtmosphereReach(
      "ren_AtmosphereReach",
      "ren_Atmosphere: how far towards the sky the fog is marched, world units (600 the default).",
      &ren_AtmosphereReach
    );
    TConVar<int> gTConVar_ren_AtmosphereSteps(
      "ren_AtmosphereSteps",
      "ren_Atmosphere: samples per pixel along the view (4-64, 16 the default).",
      &ren_AtmosphereSteps
    );

    TConVar<int> gTConVar_ren_AtmosphereVolume(
      "ren_AtmosphereVolume",
      "ren_Atmosphere: 1 fills a fog volume aligned with the view (128x72 cells, 48 deep) and lights it with the sun, "
      "the hills' shadows and the dynamic lights near the camera (explosions and weapons glow in the fog), with a slow "
      "drifting density; 0 (default) marches each pixel as before.",
      &ren_AtmosphereVolume
    );
    TConVar<int> gTConVar_ren_AtmospherePack(
      "ren_AtmospherePack",
      "ren_Atmosphere: 1 keeps the fog of each second pixel in 12 bytes and reads each sample once in the blend over "
      "the view; 0 keeps 32 bytes and reads each twice; -1 (the default) 1 on a card with ray tracing, as older ones "
      "take longer to unpack it. Not with ren_AtmosphereVolume.",
      &ren_AtmospherePack
    );
    TConVar<int> gTConVar_ren_AtmosphereQuads(
      "ren_AtmosphereQuads",
      "ren_Atmosphere: 1 (the default) the four pixels of a 2x2 block share the fog's samples around them, each "
      "reading a quarter; 0 every pixel reads all sixteen, as before. The picture is the same. Only for a view at even "
      "pixels.",
      &ren_AtmosphereQuads
    );
    TConVar<int> gTConVar_ren_AtmosphereSunTiles(
      "ren_AtmosphereSunTiles",
      "ren_Atmosphere: 1 (the default) looks up how high hills shade the air only for the steps near that height, by "
      "the highest and lowest of each 8x8 cells; 0 for every step. The picture is the same.",
      &ren_AtmosphereSunTiles
    );
    TConVar<int> gTConVar_ren_AtmosphereLean(
      "ren_AtmosphereLean",
      "ren_AtmosphereSunTiles: 1 (the default) what the steps along a pixel's view share (the fog thinning with "
      "height, "
      "the light let through, the horizon's colour) is worked out once; 0 at every step, as before. The picture is the "
      "same.",
      &ren_AtmosphereLean
    );
    TConVar<int> gTConVar_ren_AtmosphereSkipEmpty(
      "ren_AtmosphereSkipEmpty",
      "ren_Atmosphere: 1 (the default) draws nothing where the camera is too high for fog and haze to show; 0 works "
      "them out all the same. The picture is the same.",
      &ren_AtmosphereSkipEmpty
    );
    TConVar<int> gTConVar_ren_AtmosphereRowPad(
      "ren_AtmosphereRowPad",
      "ren_Atmosphere: the samples left free after each row of the fog's half-size buffer (5 the default). In a view "
      "3840 pixels across, full rows start where the card reads several rows from the same part of its memory, one "
      "after the other; 0 for full rows, as before. The picture is the same.",
      &ren_AtmosphereRowPad
    );
    TConVar<float> gTConVar_ren_AtmosphereDrift(
      "ren_AtmosphereDrift",
      "ren_AtmosphereVolume: how much the fog's density varies as it drifts, 0 (even) to 1 (0.5 the default).",
      &ren_AtmosphereDrift
    );
    TConVar<float> gTConVar_ren_AtmosphereLightGlow(
      "ren_AtmosphereLightGlow",
      "ren_AtmosphereVolume: how brightly the dynamic lights glow in the fog, 0 to 4 (1 the default).",
      &ren_AtmosphereLightGlow
    );

    /**
     * The fog volume's cells across, down and deep, and the lights it takes.
     */
    constexpr std::uint32_t kVolumeWidth = 128U;
    constexpr std::uint32_t kVolumeHeight = 72U;
    constexpr std::uint32_t kVolumeDepth = 48U;
    constexpr std::size_t kVolumeLights = 32U;

    struct AtmosphereConstants
    {
      VMatrix4 inverseViewProjection;
      float viewRect[4];
      float bufferSize[4];
      float eye[4];
      float sun[4];
      float sunColor[4];
      float ambient[4];
      float fog[4];
      float grid[4];
      float gridSize[4];
      float range[4];
      float volume[4];
      float haze[4];
      float hazeColor[4];
      float lights[kVolumeLights * 2][4];
    };
    static_assert(
      sizeof(AtmosphereConstants) == 224 + 16 + 32 + kVolumeLights * 2 * 16,
      "AtmosphereConstants matches the shader's cbuffer"
    );
    static_assert(sizeof(AtmosphereConstants) <= scfa::gal::kGpuMaxConstantBytes, "AtmosphereConstants fits");

    /**
     * Sun-height cells across the larger side of the map at most.
     */
    constexpr std::int32_t kSunHeightCells = 1024;

    /**
     * Tiles of SunBounds over so many sun-height cells (the shader's kSunTile).
     */
    [[nodiscard]] constexpr std::uint32_t SunTiles(
      const std::uint32_t cells
    )
    {
      return (cells + 7U) / 8U;
    }

    /**
     * The fog's light is the scene's: this much of the sun's and the ambient light reaches the camera from it.
     */
    constexpr float kLightScale = 0.55f;

  } // namespace

  // Defined in moho/app/WxRuntimeTypes.cpp.
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();
  [[nodiscard]] int REN_GetGameTick();
  [[nodiscard]] float REN_GetSimDeltaSeconds();

  Atmosphere& Atmosphere::Get()
  {
    static Atmosphere sAtmosphere;
    return sAtmosphere;
  }

  bool Atmosphere::IsActive()
  {
    if (ren_Atmosphere <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = Atmosphere();
      mDevice = device;
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc compute{};
        compute.name = "Atmosphere";
        compute.source = kAtmosphereShaderSource;
        compute.sourceBytes = sizeof(kAtmosphereShaderSource) - 1U;
        compute.computeEntry = "AtmosphereCS";
        mCompute = device->CreateGpuProgram(compute);

        scfa::gal::GpuProgramDesc bake = compute;
        bake.name = "AtmosphereSunHeights";
        bake.computeEntry = "SunHeightCS";
        mBake = device->CreateGpuProgram(bake);

        scfa::gal::GpuProgramDesc composite{};
        composite.name = "AtmosphereComposite";
        composite.source = kAtmosphereShaderSource;
        composite.sourceBytes = sizeof(kAtmosphereShaderSource) - 1U;
        composite.vertexEntry = "AtmosphereCompositeVS";
        composite.pixelEntry = "AtmosphereCompositePS";
        composite.blend = scfa::gal::GpuBlend::AlphaBlend; // colour * (1 - opacity) + light
        composite.colorWriteMask = 0x07U;                  // alpha is the glow amount and the water mask
        composite.depthTest = false;
        composite.depthWrite = false;
        composite.cullBackFaces = false;
        mComposite = device->CreateGpuProgram(composite);

        scfa::gal::GpuProgramDesc packed = compute;
        packed.name = "AtmospherePacked";
        packed.computeEntry = "AtmospherePackedCS";
        mPackedCompute = device->CreateGpuProgram(packed);
        packed.name = "AtmospherePackedTiles";
        packed.computeEntry = "AtmospherePackedTilesCS";
        mPackedTilesCompute = device->CreateGpuProgram(packed);
        packed.name = "AtmosphereTiles";
        packed.computeEntry = "AtmosphereTilesCS";
        mTilesCompute = device->CreateGpuProgram(packed);
        packed.name = "AtmospherePackedLean";
        packed.computeEntry = "AtmospherePackedLeanCS";
        mPackedLeanCompute = device->CreateGpuProgram(packed);
        packed.name = "AtmosphereLean";
        packed.computeEntry = "AtmosphereLeanCS";
        mLeanCompute = device->CreateGpuProgram(packed);
        packed.name = "AtmosphereSunBounds";
        packed.computeEntry = "SunBoundsCS";
        mBounds = device->CreateGpuProgram(packed);
        packed = composite;
        packed.name = "AtmosphereCompositePacked";
        packed.pixelEntry = "AtmosphereCompositePackedPS";
        mPackedComposite = device->CreateGpuProgram(packed);

        const std::string quads =
          std::string(kQuadShareShaderHelpers) + kAtmosphereShaderSource + kAtmosphereQuadsShaderSource;
        scfa::gal::GpuProgramDesc shared = composite;
        shared.name = "AtmosphereCompositeInQuads";
        shared.source = quads.c_str();
        shared.sourceBytes = quads.size();
        shared.pixelEntry = "AtmosphereCompositeInQuadsPS";
        mCompositeInQuads = device->CreateGpuProgram(shared);
        shared.name = "AtmosphereCompositePackedInQuads";
        shared.pixelEntry = "AtmosphereCompositePackedInQuadsPS";
        mPackedCompositeInQuads = device->CreateGpuProgram(shared);
        shared.name = "AtmosphereCompositePackedByRows";
        shared.pixelEntry = "AtmosphereCompositePackedByRowsPS";
        mPackedCompositeByRows = device->CreateGpuProgram(shared);

        scfa::gal::GpuProgramDesc volume = compute;
        volume.name = "AtmosphereFroxels";
        volume.computeEntry = "FroxelCS";
        mFroxels = device->CreateGpuProgram(volume);
        volume.name = "AtmosphereFroxelSum";
        volume.computeEntry = "FroxelIntegrateCS";
        mFroxelSum = device->CreateGpuProgram(volume);
        volume.name = "AtmosphereFroxelApply";
        volume.computeEntry = "FroxelApplyCS";
        mFroxelApply = device->CreateGpuProgram(volume);
        scfa::gal::GpuProgramDesc glow = composite;
        glow.name = "AtmosphereGlow";
        glow.pixelEntry = "AtmosphereGlowPS";
        glow.blend = scfa::gal::GpuBlend::Additive;
        mGlow = device->CreateGpuProgram(glow);
        scfa::gal::GpuBufferDesc cells{};
        cells.name = "AtmosphereVolume";
        cells.stride = 4U * sizeof(float);
        cells.capacity = kVolumeWidth * kVolumeHeight * kVolumeDepth;
        cells.shaderWrite = true;
        mVolume = device->CreateGpuBuffer(cells);
        cells.name = "AtmosphereVolumeSum";
        mVolumeSum = device->CreateGpuBuffer(cells);
      }
      mSupported = mCompute != nullptr && mBake != nullptr && mComposite != nullptr;
      if (mSupported) {
        scfa::Logf("Atmosphere: on this renderer (ren_Atmosphere)");
      }
    }
    return mSupported;
  }

  bool Atmosphere::PrepareSunHeights(
    const float sun[3]
  )
  {
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (terrain == nullptr || terrain->mMap == nullptr) {
      return false;
    }
    CHeightField* const field = terrain->mMap->mHeightField.get();
    if (field == nullptr || field->Width() < 2 || field->Height() < 2) {
      return false;
    }
    // The revision moves on every terrain change and map load (RayScene.cpp uses it the same way): a building's
    // flattened ground synced into the view (CWldTerrainRes::SyncTerrain), the map editor's brush.
    const std::uint64_t revision = HeightFieldRevision(field);
    const bool sameShape =
      field == mBakedField && field->Width() == mFieldWidth && field->Height() == mFieldHeight && mHeights != nullptr;
    const bool sunMoved = sun[0] != mBakedSun[0] || sun[1] != mBakedSun[1] || sun[2] != mBakedSun[2];
    const bool hills = shadowfilter::ren_ShadowHills != 0;
    if (sameShape && revision == mBakedRevision && !mRepacking && !sunMoved && hills == mBakedHills) {
      return mBaked;
    }
    const auto started = std::chrono::steady_clock::now();
    const std::size_t samples = static_cast<std::size_t>(field->Width()) * static_cast<std::size_t>(field->Height());
    const std::uint16_t* const heights = field->GetArrayAt(0, 0);
    const char* reason = "";
    bool terrainChanged = false;

    if (!sameShape) {
      // A new field: everything at once (map load), with the low ground: a fifth of the samples lie under it.
      mBakedField = field;
      mFieldWidth = field->Width();
      mFieldHeight = field->Height();
      mRepacking = false;
      mPacked.assign((samples + 1U) / 2U, 0U);
      std::vector<std::uint32_t> histogram(65536U, 0U);
      for (std::size_t index = 0; index < samples; ++index) {
        mPacked[index >> 1U] |= static_cast<std::uint32_t>(heights[index]) << ((index & 1U) * 16U);
        ++histogram[heights[index]];
      }
      std::size_t seen = 0U;
      std::uint32_t low = 0U;
      std::uint32_t lowest = 65535U;
      std::uint32_t highest = 0U;
      for (std::uint32_t value = 0U; value < 65536U; ++value) {
        if (histogram[value] == 0U) {
          continue;
        }
        lowest = std::min(lowest, value);
        highest = value;
        if (seen * 5U < samples) {
          low = value;
        }
        seen += histogram[value];
      }
      mLowGround = static_cast<float>(low) * 0.0078125f;
      mHeightRange = static_cast<float>(highest - std::min(lowest, highest)) * 0.0078125f;

      scfa::gal::GpuBufferDesc heightDesc{};
      heightDesc.name = "AtmosphereHeights";
      heightDesc.stride = sizeof(std::uint32_t);
      heightDesc.capacity = static_cast<std::uint32_t>(mPacked.size());
      mHeights = mDevice->CreateGpuBuffer(heightDesc);
      if (mHeights == nullptr) {
        return false;
      }
      mDevice->UpdateGpuBuffer(*mHeights, 0U, static_cast<std::uint32_t>(mPacked.size()), mPacked.data());

      const std::int32_t larger = std::max(mFieldWidth, mFieldHeight);
      mCellSize = static_cast<std::uint32_t>((larger + kSunHeightCells - 1) / kSunHeightCells);
      mCellsAcross = (static_cast<std::uint32_t>(mFieldWidth) + mCellSize - 1U) / mCellSize;
      mCellsDown = (static_cast<std::uint32_t>(mFieldHeight) + mCellSize - 1U) / mCellSize;
      scfa::gal::GpuBufferDesc sunDesc{};
      sunDesc.name = "AtmosphereSunHeights";
      sunDesc.stride = sizeof(float);
      sunDesc.capacity = mCellsAcross * mCellsDown;
      sunDesc.shaderWrite = true;
      mSunHeights = mDevice->CreateGpuBuffer(sunDesc);
      if (mSunHeights == nullptr) {
        mHeights.reset();
        return false;
      }
      sunDesc.name = "AtmosphereSunBounds";
      sunDesc.stride = 2U * sizeof(float);
      sunDesc.capacity = SunTiles(mCellsAcross) * SunTiles(mCellsDown);
      mSunBounds = mDevice->CreateGpuBuffer(sunDesc);
      mBakedRevision = revision;
      mEditLogs = 0U;
    } else if (revision != mBakedRevision || mRepacking) {
      // The same field changed: its heights are packed and uploaded a slice per frame (about a million elements, a
      // couple of milliseconds; a 20 km map in one frame), and the sun heights are baked again once the last slice
      // is up. The last bake stays meanwhile. The low ground and the height range stay the map's.
      if (!mRepacking) {
        mRepacking = true;
        mRepackRevision = revision;
        mRepackNext = 0U;
      }
      constexpr std::size_t kElementsPerFrame = 1U << 20U;
      const std::size_t first = mRepackNext;
      const std::size_t last = std::min(first + kElementsPerFrame, mPacked.size());
      for (std::size_t element = first; element < last; ++element) {
        const std::size_t index = element * 2U;
        const std::uint32_t high = (index + 1U < samples) ? heights[index + 1U] : 0U;
        mPacked[element] = static_cast<std::uint32_t>(heights[index]) | (high << 16U);
      }
      mDevice->UpdateGpuBuffer(
        *mHeights, static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(last - first), mPacked.data() + first
      );
      mRepackNext = last;
      mRepackMilliseconds = std::max(
        mRepackMilliseconds,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count()
      );
      if (mRepackNext < mPacked.size()) {
        return mBaked;
      }
      mRepacking = false;
      mBakedRevision = mRepackRevision; // a change during the repack starts another one next frame
      reason = " (terrain changed)";
      terrainChanged = true;
    } else {
      reason = sunMoved ? " (sun moved)" : " (Hill Shadows switched)";
    }
    std::copy(sun, sun + 3, mBakedSun);
    mBakedHills = hills;
    mBaked = false;
    // The log's pack time: a repack's slowest slice, a new field's whole pack.
    const double packMilliseconds = terrainChanged
      ? mRepackMilliseconds
      : std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    mRepackMilliseconds = 0.0;

    AtmosphereConstants constants{};
    constants.sun[0] = sun[0];
    constants.sun[1] = sun[1];
    constants.sun[2] = sun[2];
    constants.grid[0] = static_cast<float>(mFieldWidth);
    constants.grid[1] = static_cast<float>(mFieldHeight);
    constants.grid[2] = static_cast<float>(mCellSize);
    // The march towards the sun ends at this height: at 0 it takes no step, and only the ground's own height is left.
    constants.grid[3] = hills ? mHeightRange + 1.0f : 0.0f;
    constants.gridSize[0] = static_cast<float>(mCellsAcross);
    constants.gridSize[1] = static_cast<float>(mCellsDown);
    scfa::gal::GpuDispatch bake{};
    bake.program = mBake.get();
    bake.bindings.constants = &constants;
    bake.bindings.constantBytes = sizeof(constants);
    bake.bindings.readBuffers[1] = mHeights.get();
    bake.bindings.writeBuffers[1] = mSunHeights.get();
    bake.groupsX = (mCellsAcross + 7U) / 8U;
    bake.groupsY = (mCellsDown + 7U) / 8U;
    mDevice->DispatchGpuProgram(bake);
    if (mBounds != nullptr && mSunBounds != nullptr) {
      scfa::gal::GpuDispatch bounds{};
      bounds.program = mBounds.get();
      bounds.bindings.constants = &constants;
      bounds.bindings.constantBytes = sizeof(constants);
      bounds.bindings.readBuffers[2] = mSunHeights.get();
      bounds.bindings.writeBuffers[1] = mSunBounds.get();
      bounds.groupsX = (SunTiles(mCellsAcross) + 7U) / 8U;
      bounds.groupsY = (SunTiles(mCellsDown) + 7U) / 8U;
      mDevice->DispatchGpuProgram(bounds);
    }
    // A new field, and the first few changes of one (a battle's buildings would fill the log).
    if (*reason == '\0' || mEditLogs < 3U) {
      mEditLogs += (*reason == '\0') ? 0U : 1U;
      scfa::Logf(
        "Atmosphere: sun heights baked, %ux%u cells over a %dx%d heightfield, low ground %.1f, height range %.1f, "
        "heights packed in %.1f ms%s (ren_Atmosphere)",
        mCellsAcross,
        mCellsDown,
        mFieldWidth,
        mFieldHeight,
        mLowGround,
        mHeightRange,
        packMilliseconds,
        reason
      );
    }
    mBaked = true;
    return true;
  }

  void Atmosphere::Render(
    const GeomCamera3& camera,
    const float focus,
    const float farthest,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    if (!mSupported || width < 8 || height < 8 || ren_AtmosphereDensity <= 0.0f || ren_AtmosphereMax <= 0.0f) {
      return;
    }
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (terrain == nullptr) {
      return;
    }
    moho::math::Vector3f sun = terrain->GetSunDirection();
    sun.Normalize();
    const float sunDirection[3] = {sun.X(), sun.Y(), sun.Z()};
    if (!PrepareSunHeights(sunDirection)) {
      return;
    }

    const auto samplesAcross = static_cast<std::uint32_t>(width + 1) / 2U;
    const auto samplesDown = static_cast<std::uint32_t>(height + 1) / 2U;
    const std::uint32_t rowSamples =
      samplesAcross + static_cast<std::uint32_t>(std::clamp(ren_AtmosphereRowPad, 0, 256));
    const std::uint32_t needed = rowSamples * samplesDown;
    const bool useVolume = ren_AtmosphereVolume > 0 && mFroxels != nullptr && mFroxelSum != nullptr &&
      mFroxelApply != nullptr && mVolume != nullptr && mVolumeSum != nullptr;
    // Automatic: a GTX 1060 unpacks 0.07 ms longer than it saves in reads.
    const bool unpacksFast = (mDevice->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureRayQuery) != 0U;
    const bool packed = (ren_AtmospherePack > 0 || (ren_AtmospherePack < 0 && unpacksFast)) && !useVolume &&
      mPackedCompute != nullptr && mPackedComposite != nullptr;
    if (mTerms == nullptr || needed > mTermCapacity || packed != mTermsPacked) {
      mTermsPacked = packed;
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "AtmosphereTerms";
      desc.stride = (packed ? 3U : 4U) * sizeof(float);
      desc.capacity = packed ? needed : needed * 2U;
      desc.shaderWrite = true;
      mTerms = mDevice->CreateGpuBuffer(desc);
      mTermCapacity = (mTerms != nullptr) ? needed : 0U;
      if (mTerms == nullptr) {
        return;
      }
    }

    const bool water = terrain->IsWaterEnabled();
    const float waterLevel = terrain->GetWaterElevation();
    // The map environment (Environment.h): the map's or a script's fog, mist at dawn, and what falls thickening
    // the air.
    const Environment& environment = Environment::Get();
    const float overcast = Weather::Get().Overcast();
    const float fogHeight = environment.FogHeight(std::max(ren_AtmosphereFogHeight, 0.5f));
    const float base = water ? std::max(mLowGround, waterLevel) : mLowGround;
    const float multiplier = std::max(terrain->GetLightingMultiplier(), 0.0f);
    const moho::math::Vector3f sunColor = terrain->GetSunColor();
    // The fog's own glow is the map's light times the hour's share of it, as the ground under it shows it. The
    // hour's own sky light would not do: at dusk and by night it is raised to keep the ground readable, and that
    // much light in the air would stand bright over dark land and water.
    moho::math::Vector3f glowSun = sunColor;
    moho::math::Vector3f ambience = terrain->GetSunAmbience();
    float hourTint[3] = {1.0f, 1.0f, 1.0f};
    if (environment.TimeRuns()) {
      const Environment::OwnLightScope own;
      glowSun = terrain->GetSunColor();
      ambience = terrain->GetSunAmbience();
      std::copy(environment.DisplayTint(), environment.DisplayTint() + 3, hourTint);
    }

    AtmosphereConstants constants{};
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.viewRect[0] = static_cast<float>(x);
    constants.viewRect[1] = static_cast<float>(y);
    constants.viewRect[2] = static_cast<float>(width);
    constants.viewRect[3] = static_cast<float>(height);
    constants.bufferSize[0] = static_cast<float>(samplesAcross);
    constants.bufferSize[1] = static_cast<float>(samplesDown);
    constants.bufferSize[2] = static_cast<float>(rowSamples);
    constants.eye[0] = camera.inverseView.r[3].x;
    constants.eye[1] = camera.inverseView.r[3].y;
    constants.eye[2] = camera.inverseView.r[3].z;
    constants.eye[3] = std::max(ren_AtmosphereReach, 1.0f);
    constants.sun[0] = sunDirection[0];
    constants.sun[1] = sunDirection[1];
    constants.sun[2] = sunDirection[2];
    constants.sun[3] = std::max(ren_AtmosphereShafts, 0.0f);
    constants.sunColor[0] = sunColor.X() * multiplier * kLightScale;
    constants.sunColor[1] = sunColor.Y() * multiplier * kLightScale;
    constants.sunColor[2] = sunColor.Z() * multiplier * kLightScale;
    constants.sunColor[3] = 0.4f; // Henyey-Greenstein g: mostly forward, so looking towards the sun the haze glows
    constants.ambient[0] =
      (std::max(ambience.X(), 0.0f) + 0.25f * glowSun.X() * multiplier * kLightScale) * hourTint[0];
    constants.ambient[1] =
      (std::max(ambience.Y(), 0.0f) + 0.25f * glowSun.Y() * multiplier * kLightScale) * hourTint[1];
    constants.ambient[2] =
      (std::max(ambience.Z(), 0.0f) + 0.25f * glowSun.Z() * multiplier * kLightScale) * hourTint[2];
    constants.ambient[3] = std::clamp(ren_AtmosphereMax, 0.0f, 1.0f);
    for (int k = 0; k < 3; ++k) {
      constants.sunColor[k] *= environment.FogColour()[k];
      constants.ambient[k] *= environment.FogColour()[k];
    }
    constants.fog[0] = ren_AtmosphereDensity * environment.FogDensity() * (1.0f + 0.8f * overcast);
    constants.fog[1] = base;
    constants.fog[2] = fogHeight;
    constants.fog[3] = base + fogHeight * 6.0f; // the density is under 1/400 of the base's above it
    constants.grid[0] = static_cast<float>(mFieldWidth);
    constants.grid[1] = static_cast<float>(mFieldHeight);
    constants.grid[2] = static_cast<float>(mCellSize);
    constants.grid[3] = mHeightRange + 1.0f;
    constants.gridSize[0] = static_cast<float>(mCellsAcross);
    constants.gridSize[1] = static_cast<float>(mCellsDown);
    constants.gridSize[2] = water ? waterLevel : -1.0e9f;
    constants.gridSize[3] = static_cast<float>(std::clamp(ren_AtmosphereSteps, 4, 64));
    // Clear up to three quarters of the way to the camera's focus, then in over one focus distance.
    constants.range[0] = std::max(focus, 1.0f) * std::max(ren_AtmosphereClear, 0.0f);
    constants.range[1] = std::max(focus, 1.0f);
    // Distance haze past the focus, coloured by the computed sky's horizon when it is drawn.
    scfa::gal::GpuBuffer* const horizon = SkySim::Get().TakeHorizonLight();
    // Far zooms are the map overview, where the whole map should read clearly: the haze fades out from a fifth of
    // the farthest zoom to 44 percent of it (200 to 450 on a 20 km map).
    const float reach = std::max(farthest, 1.0f);
    const float overview = std::clamp((0.44f * reach - focus) / (0.24f * reach), 0.0f, 1.0f);
    constants.haze[0] = std::max(ren_AtmosphereHaze, 0.0f) * environment.Haze() * (1.0f + 1.5f * overcast);
    constants.haze[1] = horizon != nullptr ? 1.0f : 0.0f;
    constants.haze[2] = std::max(focus, 1.0f) * std::max(ren_AtmosphereHazeStart, 0.0f);
    constants.haze[3] =
      std::min(std::clamp(ren_AtmosphereHazeMax, 0.0f, 1.0f) * (1.0f + 0.5f * overcast), 1.0f) * overview;
    constants.hazeColor[0] = constants.ambient[0];
    constants.hazeColor[1] = constants.ambient[1];
    constants.hazeColor[2] = constants.ambient[2];
    // An HDR view keeps light over 1, so a haze towards a bright sky meets it without a clipped edge.
    constants.hazeColor[3] = HdrRenderer::Get().InView() ? 64.0f : 1.0f;

    if (
      ren_AtmosphereSkipEmpty != 0 && !useVolume &&
      !AtmosphereShows(
        constants.haze[0], constants.haze[3], constants.range[0], constants.eye[1], constants.fog[3], constants.eye[3]
      )
    ) {
      return;
    }

    if (useVolume) {
      // Game time moves the drift, so a paused game holds still.
      const float now = (static_cast<float>(REN_GetGameTick()) + REN_GetSimDeltaSeconds()) * 0.1f;
      constants.range[2] = std::fmod(std::max(now, 0.0f), 100000.0f);
      constants.range[3] = std::clamp(ren_AtmosphereDrift, 0.0f, 1.0f);
      constants.volume[0] = static_cast<float>(kVolumeWidth);
      constants.volume[1] = static_cast<float>(kVolumeHeight);
      constants.volume[2] = static_cast<float>(kVolumeDepth);
      std::vector<DynamicLights::LitLight> lit;
      DynamicLights::Get().Collect(camera, kVolumeLights, lit);
      const float glow = std::clamp(ren_AtmosphereLightGlow, 0.0f, 4.0f) * kLightScale;
      for (std::size_t index = 0U; index < lit.size(); ++index) {
        float* const position = constants.lights[index * 2U];
        float* const color = constants.lights[index * 2U + 1U];
        position[0] = lit[index].position[0];
        position[1] = lit[index].position[1];
        position[2] = lit[index].position[2];
        position[3] = lit[index].radius * 1.5f; // the glow reaches a little past the ground's light
        color[0] = lit[index].color[0] * glow;
        color[1] = lit[index].color[1] * glow;
        color[2] = lit[index].color[2] * glow;
      }
      constants.volume[3] = static_cast<float>(lit.size());
      static bool sLoggedLights = false; // the first lights to reach the fog, once per process
      if (!sLoggedLights && !lit.empty()) {
        sLoggedLights = true;
        scfa::Logf("Atmosphere: %zu dynamic lights glow in the fog volume (ren_AtmosphereVolume)", lit.size());
      }

      const scfa::gal::RenderProfileScope profile("AtmosphereVolume");
      scfa::gal::GpuDispatch cells{};
      cells.program = mFroxels.get();
      cells.bindings.constants = &constants;
      cells.bindings.constantBytes = sizeof(constants);
      cells.bindings.writeBuffers[0] = mVolume.get();
      cells.bindings.readBuffers[2] = mSunHeights.get();
      cells.bindings.readBuffers[3] = horizon;
      cells.groupsX = (kVolumeWidth + 7U) / 8U;
      cells.groupsY = (kVolumeHeight + 7U) / 8U;
      cells.groupsZ = kVolumeDepth;
      mDevice->DispatchGpuProgram(cells);

      scfa::gal::GpuDispatch sum{};
      sum.program = mFroxelSum.get();
      sum.bindings.constants = &constants;
      sum.bindings.constantBytes = sizeof(constants);
      sum.bindings.readBuffers[0] = mVolume.get();
      sum.bindings.writeBuffers[0] = mVolumeSum.get();
      sum.groupsX = (kVolumeWidth + 7U) / 8U;
      sum.groupsY = (kVolumeHeight + 7U) / 8U;
      mDevice->DispatchGpuProgram(sum);
    }

    scfa::gal::GpuDispatch dispatch{};
    const std::shared_ptr<scfa::gal::GpuProgram>& tilesCompute = packed ? mPackedTilesCompute : mTilesCompute;
    const bool sunTiles = ren_AtmosphereSunTiles != 0 && !useVolume && tilesCompute != nullptr && mBounds != nullptr &&
      mSunBounds != nullptr;
    const std::shared_ptr<scfa::gal::GpuProgram>& leanCompute = packed ? mPackedLeanCompute : mLeanCompute;
    const bool lean = ren_AtmosphereLean != 0 && sunTiles && leanCompute != nullptr &&
      AtmosphereFallFits(mHeightRange, constants.fog[2]);
    dispatch.program = (useVolume    ? mFroxelApply
                          : lean     ? leanCompute
                          : sunTiles ? tilesCompute
                          : packed   ? mPackedCompute
                                     : mCompute)
                         .get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.writeBuffers[0] = mTerms.get();
    dispatch.bindings.readBuffers[0] = useVolume ? mVolumeSum.get() : sunTiles ? mSunBounds.get() : nullptr;
    dispatch.bindings.readBuffers[1] = mHeights.get();
    dispatch.bindings.readBuffers[2] = mSunHeights.get();
    dispatch.bindings.readBuffers[3] = horizon;
    dispatch.bindings.readBoundDepth = true;
    dispatch.groupsX = (samplesAcross + 7U) / 8U;
    dispatch.groupsY = (samplesDown + 7U) / 8U;
    {
      const scfa::gal::RenderProfileScope profile("AtmosphereTerms");
      mDevice->DispatchGpuProgram(dispatch);
    }

    const scfa::gal::RenderProfileScope profile("AtmosphereBlend");

    scfa::gal::GpuDrawCall draw{};
    const std::shared_ptr<scfa::gal::GpuProgram>& alone = packed ? mPackedComposite : mComposite;
    const std::shared_ptr<scfa::gal::GpuProgram>& shared = packed ? mPackedCompositeInQuads : mCompositeInQuads;
    const bool inQuads = ren_AtmosphereQuads > 0 && shared != nullptr && QuadsShareSamples(x, y, 2, 0, 0);
    draw.program = (inQuads ? shared : alone).get();
    if (inQuads && packed && ren_LightFuse > 0 && mPackedCompositeByRows != nullptr) {
      draw.program = mPackedCompositeByRows.get();
    }
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mTerms.get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
    if (useVolume && constants.volume[3] > 0.0f && mGlow != nullptr) {
      draw.program = mGlow.get();
      mDevice->DrawGpuProgram(draw);
    }
  }
} // namespace moho
