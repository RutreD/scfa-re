// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lights/LightField.h"
#include "scfa/gal/D3D9Utils.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "moho/console/CConCommand.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/lights/LightCollector.h"
#include "moho/render/lights/LightFieldHistory.h"
#include "moho/render/lights/LightFieldPlan.h"
#include "moho/render/lights/LightFieldShader.h"
#include "moho/render/lights/LightFeeds.h"
#include "moho/render/shadow/ShadowFilter.h"
#include "moho/sim/STIMap.h"

namespace moho::lights
{
  int ren_DynLightsMode = 1;

  static TConVar<int> gTConVar_ren_DynLightsMode(
    "ren_DynLightsMode",
    "How the dynamic lights reach the shaders: 1 (the default) the irradiance field, 0 the light grid (every pixel "
    "loops over the lights of its cell). The field: "
    "a compute pass lights a world-fixed field once, the terrain and mesh shaders sample it. "
    "docs/graphics/LIGHTING_V2.md.",
    &ren_DynLightsMode
  );

  int ren_DynLightsFieldShadows = 1;
  int ren_DynLightsSunShadows = 1;
  int ren_DynLightsTerrainSunShadow = 0;
  int ren_DynLightsWaterLevels = 1;

  static TConVar<int> gTConVar_ren_DynLightsWaterLevels(
    "ren_DynLightsWaterLevels",
    "A map with water bodies (lakes and pools at their own levels): 1 (the default) the light field and the sun under "
    "water use the water level of each cell; 0 they use the level of the sea only, as on a map without bodies. No "
    "effect on a map without water bodies.",
    &ren_DynLightsWaterLevels
  );

  static TConVar<int> gTConVar_ren_DynLightsSunShadows(
    "ren_DynLightsSunShadows",
    "The terrain's shadow of the sun (ridges shade valleys, units and water) from the irradiance field "
    "(ren_DynLightsMode 1): 1 (the default) on, 0 off.",
    &ren_DynLightsSunShadows
  );

  static TConVar<int> gTConVar_ren_DynLightsTerrainSunShadow(
    "ren_DynLightsTerrainSunShadow",
    "Whether the terrain itself takes the light field's march of the sun over the height field "
    "(ren_DynLightsSunShadows 1): 0 (the default) no, the ground is shaded by the shadow map and its filter only "
    "(the march gives blocky, axis-aligned patches on hill faces); 1 the old look. Units, buildings, props and the "
    "water keep the field's sun shadow either way.",
    &ren_DynLightsTerrainSunShadow
  );

  static TConVar<int> gTConVar_ren_DynLightsFieldShadows(
    "ren_DynLightsFieldShadows",
    "Shadows of the units and buildings in the irradiance field (ren_DynLightsMode 1): 1 (the default) on, 0 off.",
    &ren_DynLightsFieldShadows
  );

  int ren_LightFieldLean = kFieldLeanRest;

  static TConVar<int> gTConVar_ren_LightFieldLean(
    "ren_LightFieldLean",
    "Which parts of the light field a frame works out: 5 (the default) what the view shows and something "
    "changed near; 0 all of it, every frame. In steps: 1 only the tiles that hold light or changed, 2 also "
    "lists of the lights and units near each block of tiles, 3 also no light for heights out of its reach, 4 also "
    "only tiles in view or close to it, 5 also none whose lights and units stay as they were. The field is the same "
    "but for the rounding of the sums; among many lights a "
    "shadow ray may pick another one.",
    &ren_LightFieldLean
  );

  namespace
  {
    using namespace scfa::gal;

    constexpr std::uint32_t kCellsMax = 512;         // cells of the field per side at the top levels (High, Ultra)
    constexpr std::uint32_t kLayers = kFieldLayers;  // sea bed, then four heights above the surface
    constexpr std::uint32_t kTile = kFieldTileCells; // cells per side of a thread group
    constexpr std::uint32_t kAtlasFormat = 9U;       // gal render target format: RGBA16F (DxgiFormats.cpp)
    constexpr float kCellLadder[] = {0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f};

    /**
     * Cells per side by quality level (ren_DynLights): the field is cells x cells x kLayers cells of 48 bytes, an atlas
     * of 8 bytes a texel and two visibility buffers (105 MB at 512).
     */
    std::uint32_t CellsForLevel(
      const int level
    )
    {
      return level == 1 ? 256U : (level == 2 ? 384U : kCellsMax);
    }

    struct FieldConstants
    {
      float origin[4]; // originX, originZ, cellSize, lightCount
      float dims[4];   // cells, layers, height samples per side, world units per height sample
      float layerH[4];
      float map[4];    // unused, unused, water elevation of the sea, water on (a sea or water bodies)
      float absorb[4]; // light absorbed per world unit of water, per colour channel
      float sun[4];    // unit vector towards the sun, 1 when it is above the horizon
      float misc[4];   // frame seed, occluder count, frames the visibility is averaged over at most, shadows on
      float hist[4];  // window shift in cells since the previous frame (x, z), 1 when the history is usable, what to do
                      // with the sun of the cells it knows (SunWork); FieldTilesCS reads x and z alone, as the place
                      // of the window's first cell in the memory of the visibility
      float water[4]; // water bodies (the variant with SCFA_WATER_LEVELS): the word offset of the level table, blocks
                      // in x, blocks in z
    };

    constexpr std::uint32_t kSunLayers = 2U; // sea bed and surface: the ones the sun's shadow is read from

    // The programs of one way to work the field out, made when it first runs.
    struct Programs
    {
      std::shared_ptr<GpuProgram> compute;
      std::shared_ptr<GpuProgram> computeLevels; // the same pass for a map with water bodies, made when one is played
      std::shared_ptr<GpuProgram> copy;
      bool levelsFailed = false;
    };

    /**
     * A frame between its three steps: PrepareField, which knows the view, the ground and the device; PlanField, which
     * has the lights and touches neither; and RunField. A step reads what the ones before it filled.
     */
    struct Preparation
    {
      bool ready = false; // PrepareField ran and RunField has not yet
      FieldTerrain terrain;
      FieldView view;
      bool viewOnly = false; // no other view reads the field
      bool sunShadows = false;
      bool casterShadows = false;
      bool levelsOn = false;
      bool newHeights = false;
      int lean = 0;
      std::uint32_t cells = 0U;
      float cellSize = 0.0f;
      float originX = 0.0f;
      float originZ = 0.0f;
      /**
       * PlanField's
       */
      std::uint32_t lightCount = 0U;
      std::uint32_t casterCount = 0U;
      std::uint32_t groups = 0U; // to run; 0 when the atlas holds all of it already
      FieldConstants constants{};
    };

    struct State
    {
      Preparation next;
      FieldFrame frame;
      FieldStats stats;
      std::shared_ptr<GpuBuffer> lightBuffer;
      std::shared_ptr<GpuBuffer> heightBuffer;
      std::shared_ptr<GpuBuffer> fieldBuffer;
      std::shared_ptr<GpuBuffer> casterBuffer;
      std::shared_ptr<GpuBuffer> visBuffer[2]; // the visibility of the previous frame and of this one
      std::uint32_t cells = 0U; // cells per side of the buffers and the atlas that exist (CellsForLevel of the level)
      std::uint32_t frameIndex = 0U;
      std::vector<float> lastCasters; // the casters of the last frame, to see whether one moved
      int settling = 0;               // frames left of the short average after one did
      float lastOriginX = 0.0f;
      float lastOriginZ = 0.0f;
      float lastCellSize = 0.0f;
      bool historyValid = false;
      FieldConstants last{}; // of the last frame that ran, and how many lights it had
      std::uint32_t lastLights = 0U;
      SunRefresh sunRefresh;
      Programs whole; // every cell of the window
      Programs tiles; // the tiles of the plan (ren_LightFieldLean)
      bool tilesFailed = false;
      bool lean = false; // which of the two the last frame was worked out by
      FieldPlan plan;
      HeightBounds bounds; // of the heights in the buffer
      std::shared_ptr<GpuBuffer> workBuffer;
      int otherViews = 0; // frames left in which a view that has no field of its own may read this
      Device* device = nullptr;
      bool failed = false;
      bool loggedRefusal = false;
      /**
       * what the height buffer holds
       */
      float heightOriginX = 0.0f;
      float heightOriginZ = 0.0f;
      float heightCell = 0.0f;
      std::uint32_t heightAge = 1000U;
      std::uint64_t heightRevision = ~0ULL;
      bool sunActive = false;
      std::uint32_t heightWidth = 0U;
      std::uint32_t heightHeight = 0U;
      /**
       * the water bodies' level table behind the heights (empty: one level for the map)
       */
      const void* waterContext = nullptr;
      std::uint32_t waterGeneration = 0U;
      std::uint32_t levelOffset = 0U; // word offset of the table in the height buffer
      std::uint32_t levelBlocksX = 0U;
      std::uint32_t levelBlocksZ = 0U;
      std::vector<std::uint32_t> levelWords;
      float levelHigh = kNoWaterLevel; // the highest of the levels
    };

    State& GetState()
    {
      static State* const state = new State();
      return *state;
    }

    /**
     * Makes the programs that work out the whole field, or (`tiles`) the tiles of a plan.
     */
    bool EnsurePrograms(
      Programs& programs,
      Device& device,
      const bool tiles
    )
    {
      if (programs.compute != nullptr && programs.copy != nullptr) {
        return true;
      }
      const std::string source = tiles ? FieldTilesSource(false, kFieldWorkItems) : FieldSource(false);
      const std::string copySource = tiles ? FieldTilesCopySource(kFieldWorkItems) : source;
      GpuProgramDesc desc;
      desc.name = tiles ? "LightFieldTiles" : "LightFieldCompute";
      desc.source = source.c_str();
      desc.sourceBytes = source.size();
      desc.computeEntry = tiles ? "FieldTilesCS" : "FieldCS";
      programs.compute = device.CreateGpuProgram(desc);
      GpuProgramDesc draw;
      draw.name = tiles ? "LightFieldTilesCopy" : "LightFieldCopy";
      draw.source = copySource.c_str();
      draw.sourceBytes = copySource.size();
      draw.vertexEntry = tiles ? "FieldTilesVS" : "FieldVS";
      draw.pixelEntry = "FieldCopyPS";
      draw.blend = GpuBlend::Opaque;
      draw.sampler = GpuSampler::PointClamp;
      programs.copy = device.CreateGpuProgram(draw);
      return programs.compute != nullptr && programs.copy != nullptr;
    }

    /**
     * Uploads the plan's work list, into a larger buffer when it has outgrown the one there is.
     */
    bool UploadWork(
      State& s,
      Device& device
    )
    {
      const std::span<const std::uint32_t> words = s.plan.Words();
      const auto count = static_cast<std::uint32_t>(words.size());
      if (s.workBuffer == nullptr || s.workBuffer->Desc().capacity < count) {
        GpuBufferDesc work;
        work.name = "LightFieldWork";
        work.stride = 4U;
        work.capacity = std::bit_ceil(std::max(count, 1U << 16U));
        s.workBuffer = device.CreateGpuBuffer(work);
        if (s.workBuffer == nullptr) {
          return false;
        }
      }
      device.UpdateGpuBuffer(*s.workBuffer, 0U, count, words.data());
      return true;
    }

    bool EnsureResources(
      State& s,
      Device& device
    )
    {
      if (s.device != &device) {
        s = State();
        s.device = &device;
      }
      if (s.failed) {
        return false;
      }
      // The buffers that depend on the cell count are made at the size of the level in use, when the field first runs,
      // and again when the level changes to one with another count (the history of the visibility goes with them).
      const std::uint32_t kCells = CellsForLevel(ren_DynLights);
      if (s.cells != kCells) {
        if (s.cells != 0U) {
          scfa::Logf("Light field: %u cells a side, was %u: the buffers are made again", kCells, s.cells);
        }
        s.fieldBuffer.reset();
        s.visBuffer[0].reset();
        s.visBuffer[1].reset();
        s.frame.atlas.reset();
        s.historyValid = false;
        s.cells = kCells;
      }
      bool lean = ren_LightFieldLean > 0 && !s.tilesFailed;
      if (lean && !EnsurePrograms(s.tiles, device, true)) {
        scfa::Warnf("Light field: the programs of ren_LightFieldLean did not compile; every cell is worked out");
        s.tilesFailed = true;
        lean = false;
      }
      if (!lean && !EnsurePrograms(s.whole, device, false)) {
        scfa::Warnf("Light field disabled: its GPU programs did not compile");
        s.failed = true;
        return false;
      }
      if (lean != s.lean) {
        s.lean = lean;
        s.historyValid = false; // the two keep the visibility of a cell in different places
      }
      if (s.lightBuffer == nullptr || s.fieldBuffer == nullptr) {
        if (s.lightBuffer == nullptr) {
          GpuBufferDesc lights;
          lights.name = "LightFieldLights";
          lights.stride = 16U;
          lights.capacity = static_cast<std::uint32_t>(kMaxGridLights * kTexelsPerLight);
          s.lightBuffer = device.CreateGpuBuffer(lights);
          GpuBufferDesc casters;
          casters.name = "LightFieldCasters";
          casters.stride = 16U;
          casters.capacity = static_cast<std::uint32_t>(kMaxOccluders * kOccluderTexels);
          s.casterBuffer = device.CreateGpuBuffer(casters);
        }
        GpuBufferDesc field;
        field.name = "LightFieldCells";
        field.stride = 16U;
        field.capacity = kCells * kCells * kLayers * 3U;
        field.shaderWrite = true;
        s.fieldBuffer = device.CreateGpuBuffer(field);
        GpuBufferDesc vis;
        vis.name = "LightFieldVisibility";
        vis.stride = 4U;
        vis.capacity = kCells * kCells * (kLayers + kSunLayers);
        vis.shaderWrite = true;
        s.visBuffer[0] = device.CreateGpuBuffer(vis);
        s.visBuffer[1] = device.CreateGpuBuffer(vis);
        if (
          s.lightBuffer == nullptr || s.fieldBuffer == nullptr || s.casterBuffer == nullptr ||
          s.visBuffer[0] == nullptr || s.visBuffer[1] == nullptr
        ) {
          scfa::Warnf("Light field disabled: its GPU buffers could not be created");
          s.failed = true;
          return false;
        }
      }
      if (s.frame.atlas == nullptr) {
        const RenderTargetContext context(kCells * kLayers, kCells * 3U, kAtlasFormat);
        s.frame.atlas = device.CreateRenderTarget(&context);
        if (s.frame.atlas == nullptr) {
          scfa::Warnf("Light field disabled: no %ux%u RGBA16F render target", kCells * kLayers, kCells * 3U);
          s.failed = true;
          return false;
        }
        scfa::Logf(
          "Light field: %ux%u RGBA16F atlas, %u cells x %u layers, %zu light slots",
          kCells * kLayers,
          kCells * 3U,
          kCells,
          kLayers,
          kMaxGridLights
        );
      }
      return true;
    }

    /**
     * The ground rectangle the view sees: the corners' rays against the terrain (the camera's own centre ray when a
     * corner looks past the horizon).
     */
    bool ViewGround(
      const GeomCamera3& camera,
      const void* terrain,
      const ElevationFunction elevation,
      float (&minXZ)[2],
      float (&maxXZ)[2]
    )
    {
      const float w = camera.viewport.r[3].z;
      const float h = camera.viewport.r[3].w;
      if (!(w > 0.0f && h > 0.0f)) {
        return false;
      }
      const float corners[5][2] = {{0.0f, 0.0f}, {w, 0.0f}, {0.0f, h}, {w, h}, {w * 0.5f, h * 0.5f}};
      // How far each ray runs to the ground (6000 for one that misses it), and the nearest of them.
      GeomLine3 rays[5];
      float reached[5];
      float nearest = 6000.0f;
      for (int index = 0; index < 5; ++index) {
        rays[index] = camera.Unproject(moho::math::Vector2f(corners[index][0], corners[index][1]));
        const GeomLine3& ray = rays[index];
        float t = 1.0f;
        for (; t < 6000.0f; t += 6.0f) {
          if (ray.pos.y + ray.dir.y * t <= elevation(terrain, ray.pos.x + ray.dir.x * t, ray.pos.z + ray.dir.z * t)) {
            break;
          }
        }
        reached[index] = std::min(t, 6000.0f);
        nearest = std::min(nearest, reached[index]);
      }
      if (nearest >= 6000.0f) {
        return false; // no ground in view
      }
      // The window takes the ground up to four times as far as the nearest in view, and at least kNearReach: a view
      // along the ground with the horizon in it would otherwise stretch the window over thousands of units, its cells
      // would grow to match, and a light a few units wide would spread over a whole meadow. Which side of the horizon
      // a corner's ray fell on also flipped the window between two sizes from one frame to the next.
      constexpr float kNearReach = 320.0f;
      const float reach = std::max(kNearReach, 4.0f * nearest);
      bool any = false;
      for (int index = 0; index < 5; ++index) {
        const float t = std::min(reached[index], reach);
        const float lastX = rays[index].pos.x + rays[index].dir.x * t;
        const float lastZ = rays[index].pos.z + rays[index].dir.z * t;
        if (!any) {
          minXZ[0] = maxXZ[0] = lastX;
          minXZ[1] = maxXZ[1] = lastZ;
          any = true;
        } else {
          minXZ[0] = std::min(minXZ[0], lastX);
          maxXZ[0] = std::max(maxXZ[0], lastX);
          minXZ[1] = std::min(minXZ[1], lastZ);
          maxXZ[1] = std::max(maxXZ[1], lastZ);
        }
      }
      return any;
    }

    /**
     * The rays through the corners of the view, one after the other round it.
     */
    [[nodiscard]] FieldView CornerRays(
      const GeomCamera3& camera
    )
    {
      const float w = camera.viewport.r[3].z;
      const float h = camera.viewport.r[3].w;
      const float corners[4][2] = {{0.0f, 0.0f}, {w, 0.0f}, {w, h}, {0.0f, h}};
      FieldView view;
      for (int index = 0; index < 4; ++index) {
        const GeomLine3 ray = camera.Unproject(moho::math::Vector2f(corners[index][0], corners[index][1]));
        view.pos[index][0] = ray.pos.x;
        view.pos[index][1] = ray.pos.y;
        view.pos[index][2] = ray.pos.z;
        view.dir[index][0] = ray.dir.x;
        view.dir[index][1] = ray.dir.y;
        view.dir[index][2] = ray.dir.z;
      }
      return view;
    }
  } // namespace

  bool FieldRunsWithoutLights(
    const FieldTerrain& terrain
  )
  {
    return ren_DynLightsMode == 1 && ren_DynLightsSunShadows != 0 && shadowfilter::ren_ShadowHills != 0 &&
      terrain.sunValid;
  }

  bool UpdateField(
    const GeomCamera3& camera,
    const LightGridImage& image,
    const FieldTerrain& terrain
  )
  {
    if (ren_DynLightsMode != 1 || (image.lightCount == 0 && !FieldRunsWithoutLights(terrain))) {
      State& s = GetState();
      s.next.ready = false;
      s.frame.params2[0] = 0.0f;
      s.frame.valid = false;
      s.historyValid = false; // the visibility buffers go stale while the field is not run
      return false;
    }
    if (PrepareField(camera, terrain)) {
      PlanField(image);
    }
    return RunField(image);
  }

  bool PrepareField(
    const GeomCamera3& camera,
    const FieldTerrain& terrain
  )
  {
    State& s = GetState();
    if (std::exchange(s.next.ready, false)) {
      s.historyValid = false; // planned and never run: the plan takes tiles for written that aren't
    }
    if (
      terrain.context == nullptr || terrain.elevation == nullptr || terrain.sample == nullptr || terrain.width < 2U ||
      terrain.height < 2U
    ) {
      s.historyValid = false; // the visibility buffers go stale while the field is not run
      return false;
    }
    Device* const device = Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    const auto refuse = [&](const char* const reason) {
      if (!s.loggedRefusal) {
        s.loggedRefusal = true;
        scfa::Warnf("Light field is not available: %s; the light grid is used", reason);
      }
      return false;
    };
    const std::uint32_t features = device->GetGpuDrivenFeatures();
    if ((features & kGpuFeatureVertexPulling) == 0U || (features & kGpuFeatureCompute) == 0U) {
      return refuse("this render API has no GPU programs with compute");
    }
    if (!EnsureResources(s, *device)) {
      return false;
    }

    const std::uint32_t kCells = s.cells;
    float minXZ[2];
    float maxXZ[2];
    if (!ViewGround(camera, terrain.context, terrain.elevation, minXZ, maxXZ)) {
      return false;
    }
    // The cell size from a ladder (the field does not shimmer when the zoom changes a little); the origin snaps to
    // whole thread groups.
    const float margin = 24.0f;
    const float extent = std::max(maxXZ[0] - minXZ[0], maxXZ[1] - minXZ[1]) + 2.0f * margin;
    float cellSize = kCellLadder[sizeof(kCellLadder) / sizeof(kCellLadder[0]) - 1];
    for (const float candidate : kCellLadder) {
      if (static_cast<float>(kCells - 2U * kTile) * candidate >= extent) {
        cellSize = candidate;
        break;
      }
    }
    const float tileSpan = static_cast<float>(kTile) * cellSize;
    const float centreX = 0.5f * (minXZ[0] + maxXZ[0]);
    const float centreZ = 0.5f * (minXZ[1] + maxXZ[1]);
    const float originX = std::floor((centreX - 0.5f * static_cast<float>(kCells) * cellSize) / tileSpan) * tileSpan;
    const float originZ = std::floor((centreZ - 0.5f * static_cast<float>(kCells) * cellSize) / tileSpan) * tileSpan;

    // The terrain: the map's raw heights go to the GPU once (and again when they change), two samples to a word.
    // A new revision comes with every building that flattens ground; the whole map goes up at most every 90 frames of
    // the field (the sun's ridge shadows do not need the last foundation).
    if (s.heightAge < 1000000U) {
      ++s.heightAge;
    }
    // The pass for a map with water bodies is the same text with SCFA_WATER_LEVELS defined in front of it, compiled the
    // first time one is lit; when it does not compile the map is lit at the one level of its sea, as before.
    Programs& programs = s.lean ? s.tiles : s.whole;
    const auto ensureLevelsProgram = [&]() {
      if (programs.computeLevels != nullptr) {
        return true;
      }
      if (programs.levelsFailed) {
        return false;
      }
      const std::string source = s.lean ? FieldTilesSource(true, kFieldWorkItems) : FieldSource(true);
      GpuProgramDesc desc;
      desc.name = s.lean ? "LightFieldTilesLevels" : "LightFieldComputeLevels";
      desc.source = source.c_str();
      desc.sourceBytes = source.size();
      desc.computeEntry = s.lean ? "FieldTilesCS" : "FieldCS";
      programs.computeLevels = device->CreateGpuProgram(desc);
      if (programs.computeLevels == nullptr) {
        programs.levelsFailed = true;
        scfa::Warnf("Light field: the pass for water bodies did not compile; the sea level is used for all waters");
        return false;
      }
      return true;
    };

    // A map with water bodies: the level of each block goes behind the heights (rebuilt when the bodies change, which
    // is not a revision of the heights).
    const bool levelsWanted = terrain.waterGeneration != 0U && terrain.waterLevel != nullptr &&
      terrain.waterContext != nullptr && WaterBlocksPerSide(terrain.width) > 0U &&
      WaterBlocksPerSide(terrain.height) > 0U;
    const bool levelsChanged = levelsWanted
      ? (terrain.waterContext != s.waterContext || terrain.waterGeneration != s.waterGeneration || s.levelWords.empty())
      : !s.levelWords.empty();
    if (levelsChanged) {
      s.waterContext = levelsWanted ? terrain.waterContext : nullptr;
      s.waterGeneration = levelsWanted ? terrain.waterGeneration : 0U;
      s.levelBlocksX = levelsWanted ? WaterBlocksPerSide(terrain.width) : 0U;
      s.levelBlocksZ = levelsWanted ? WaterBlocksPerSide(terrain.height) : 0U;
      s.levelWords.clear();
      if (levelsWanted) {
        s.levelWords = BuildWaterLevelWords(terrain.waterContext, terrain.waterLevel, s.levelBlocksX, s.levelBlocksZ);
        s.levelHigh = kNoWaterLevel;
        for (const std::uint32_t word : s.levelWords) {
          for (const std::uint32_t raw : {word & 0xFFFFU, word >> 16U}) {
            s.levelHigh = std::max(s.levelHigh, UnpackWaterLevel(static_cast<std::uint16_t>(raw)));
          }
        }
        scfa::Logf(
          "Light field: water bodies generation %u, a level for each of %ux%u blocks",
          terrain.waterGeneration,
          s.levelBlocksX,
          s.levelBlocksZ
        );
      }
      s.heightRevision = ~0ULL; // the table is part of the height buffer: upload it again now
      s.heightAge = 1000U;
    }
    bool newHeights = false;
    if (
      s.heightBuffer == nullptr || (terrain.revision != s.heightRevision && s.heightAge >= 90U) ||
      terrain.width != s.heightWidth || terrain.height != s.heightHeight
    ) {
      const RenderProfileScope profile("LightFieldHeights");
      s.heightAge = 0U;
      s.sunRefresh.left = kSunRefreshFrames;
      const std::size_t samples = static_cast<std::size_t>(terrain.width) * terrain.height;
      const std::uint32_t heightWords = static_cast<std::uint32_t>((samples + 1U) / 2U);
      s.levelOffset = heightWords;
      const std::uint32_t words = heightWords + static_cast<std::uint32_t>(s.levelWords.size());
      if (s.heightBuffer == nullptr || s.heightBuffer->Desc().capacity != words) {
        GpuBufferDesc heights;
        heights.name = "LightFieldHeights";
        heights.stride = 4U;
        heights.capacity = words;
        s.heightBuffer = device->CreateGpuBuffer(heights);
        if (s.heightBuffer == nullptr) {
          s.failed = true;
          return refuse("no GPU buffer for the terrain heights");
        }
      }
      std::vector<std::uint32_t> packed(words, 0U);
      std::copy(s.levelWords.begin(), s.levelWords.end(), packed.begin() + heightWords);
      if (terrain.samples != nullptr) {
        // Two to a word with the first in the low half: how they lie in memory. A large map has millions of them.
        std::memcpy(packed.data(), terrain.samples, samples * sizeof(std::uint16_t));
      }
      for (std::uint32_t z = 0; z < terrain.height && terrain.samples == nullptr; ++z) {
        for (std::uint32_t x = 0; x < terrain.width; ++x) {
          const std::size_t index = static_cast<std::size_t>(z) * terrain.width + x;
          packed[index >> 1U] |=
            static_cast<std::uint32_t>(
              terrain.sample(terrain.context, static_cast<std::int32_t>(x), static_cast<std::int32_t>(z))
            )
            << ((index & 1U) * 16U);
        }
      }
      device->UpdateGpuBuffer(*s.heightBuffer, 0U, words, packed.data());
      s.bounds.Build(std::span<const std::uint32_t>(packed).first(heightWords), terrain.width, terrain.height);
      newHeights = true;
      scfa::Logf(
        "Light field: sun direction (%.3f, %.3f, %.3f), %s",
        terrain.sunDirection[0],
        terrain.sunDirection[1],
        terrain.sunDirection[2],
        terrain.sunValid ? "valid" : "not valid"
      );
      s.heightRevision = terrain.revision;
      s.heightWidth = terrain.width;
      s.heightHeight = terrain.height;
      // a check of the unit: the raw sample against the engine's own elevation
      scfa::Logf(
        "Light field: terrain %ux%u samples uploaded; sample (200,200) = %.3f, engine elevation %.3f; water %s at %.2f",
        terrain.width,
        terrain.height,
        static_cast<float>(terrain.sample(terrain.context, 200, 200)) * 0.0078125f,
        terrain.elevation(terrain.context, 200.0f, 200.0f),
        terrain.waterEnabled ? "on" : "off",
        terrain.waterElevation
      );
    }

    Preparation& next = s.next;
    next.terrain = terrain;
    next.sunShadows = ren_DynLightsSunShadows != 0 && shadowfilter::ren_ShadowHills != 0;
    next.casterShadows = ren_DynLightsFieldShadows != 0;
    next.levelsOn = !s.levelWords.empty() && ensureLevelsProgram();
    next.newHeights = newHeights;
    next.lean = std::min(ren_LightFieldLean, static_cast<int>(kFieldLeanRest));
    next.cells = kCells;
    next.cellSize = cellSize;
    next.originX = originX;
    next.originZ = originZ;
    if (s.lean) {
      next.view = CornerRays(camera);
      next.viewOnly = s.otherViews <= 0; // another view that reads this field may show any of it
      s.otherViews = std::max(s.otherViews - 1, 0);
    }
    next.ready = true;
    return true;
  }

  void PlanField(
    const LightGridImage& image
  )
  {
    State& s = GetState();
    Preparation& next = s.next;
    if (!next.ready) {
      return;
    }
    const FieldTerrain& terrain = next.terrain;
    const bool levelsOn = next.levelsOn;
    const std::uint32_t kCells = next.cells;
    const float cellSize = next.cellSize;
    const float originX = next.originX;
    const float originZ = next.originZ;

    const std::uint32_t lightCount =
      std::min<std::uint32_t>(image.lightCount, static_cast<std::uint32_t>(kMaxGridLights));
    // the casters of the frame (the box of each unit and building in view)
    const std::uint32_t casterCount =
      next.casterShadows ? std::min<std::uint32_t>(image.occluderCount, static_cast<std::uint32_t>(kMaxOccluders)) : 0U;
    next.lightCount = lightCount;
    next.casterCount = casterCount;
    // the visibility history: the window moves in whole thread groups, so a cell of this frame is a cell of the last
    // frame (shifted)
    const bool sameScale = s.historyValid && cellSize == s.lastCellSize;
    const float shiftX = sameScale ? std::round((originX - s.lastOriginX) / cellSize) : 0.0f;
    const float shiftZ = sameScale ? std::round((originZ - s.lastOriginZ) / cellSize) : 0.0f;
    const bool usable =
      sameScale && std::fabs(shiftX) < static_cast<float>(kCells) && std::fabs(shiftZ) < static_cast<float>(kCells);
    // Whether any unit or building in view moved since the last frame.
    const std::size_t casterFloats =
      std::min(image.occluders.size(), static_cast<std::size_t>(casterCount) * kOccluderTexels * 4U);
    const std::span<const float> casters(image.occluders.data(), casterFloats);
    const bool still = std::ranges::equal(casters, s.lastCasters);
    if (!still) {
      s.lastCasters.assign(casters.begin(), casters.end());
      s.settling = kFieldFramesSettling;
    } else if (s.settling > 0) {
      --s.settling;
    }
    FieldConstants& constants = next.constants;
    constants = {};
    constants.misc[1] = static_cast<float>(casterCount);
    constants.misc[2] = s.settling > 0 ? kFieldFramesMoving : kFieldFramesStill;
    constants.misc[3] = casterCount > 0U ? 1.0f : 0.0f;
    constants.hist[0] = shiftX;
    constants.hist[1] = shiftZ;
    constants.hist[2] = usable ? 1.0f : 0.0f;
    constants.origin[0] = originX;
    constants.origin[1] = originZ;
    constants.origin[2] = cellSize;
    constants.origin[3] = static_cast<float>(lightCount);
    constants.dims[0] = static_cast<float>(kCells);
    constants.dims[1] = static_cast<float>(kLayers);
    constants.dims[2] = static_cast<float>(terrain.width);
    constants.dims[3] = static_cast<float>(terrain.height);
    constants.map[2] = terrain.waterElevation;
    constants.map[3] = (terrain.waterEnabled || levelsOn) ? 1.0f : 0.0f;
    constants.water[0] = static_cast<float>(s.levelOffset);
    constants.water[1] = static_cast<float>(s.levelBlocksX);
    constants.water[2] = static_cast<float>(s.levelBlocksZ);
    constants.absorb[0] = 0.25f; // per world unit: red is gone in a few units, blue goes on
    constants.absorb[1] = 0.06f;
    constants.absorb[2] = 0.03f;
    constants.sun[0] = terrain.sunDirection[0];
    constants.sun[1] = terrain.sunDirection[1];
    constants.sun[2] = terrain.sunDirection[2];
    constants.sun[3] = (next.sunShadows && terrain.sunValid && terrain.sunDirection[1] > 0.02f)
      ? (ren_DynLightsSunShadows >= 2 ? static_cast<float>(ren_DynLightsSunShadows) : 1.0f)
      : 0.0f; // 2: a checker, to see that the sun term reaches the shaders

    const auto same = [](const float (&now)[4], const float (&before)[4]) {
      return std::ranges::equal(now, before);
    };
    const bool sameGround = same(constants.dims, s.last.dims) && same(constants.map, s.last.map) &&
      same(constants.water, s.last.water) && constants.sun[3] == s.last.sun[3];
    const float sunTurned = constants.sun[0] * s.last.sun[0] + constants.sun[1] * s.last.sun[1] +
      constants.sun[2] * s.last.sun[2]; // the cosine of the angle
    const SunWork sunWork = s.sunRefresh.Next(sameGround, !same(constants.sun, s.last.sun), sunTurned);
    constants.hist[3] = static_cast<float>(sunWork);

    // No light in this frame or the last, the same window and the same sun: the field holds what it would be given.
    const bool unchanged = usable && lightCount == 0U && s.lastLights == 0U && sunWork == SunWork::Keep &&
      same(constants.origin, s.last.origin);
    if (!unchanged) {
      ++s.frameIndex;
    }
    constants.misc[0] = static_cast<float>(s.frameIndex);
    s.last = constants;
    s.lastLights = lightCount;

    next.groups = unchanged ? 0U : 1U; // for the whole field any number but 0
    if (s.lean) {
      if (!s.historyValid) {
        s.plan.Forget();
      }
      FieldPlanInput plan;
      plan.window = {originX, originZ, cellSize, kCells};
      plan.lights = std::span<const float>(image.data)
                      .first(std::min(image.data.size(), static_cast<std::size_t>(lightCount) * kTexelsPerLight * 4U));
      plan.casters = casters;
      plan.heights = &s.bounds;
      if (levelsOn) {
        plan.waterHigh = s.levelHigh;
      } else if (terrain.waterEnabled) {
        plan.waterLow = terrain.waterElevation;
        plan.waterHigh = terrain.waterElevation;
      }
      plan.view = next.viewOnly ? &next.view : nullptr;
      const float span = static_cast<float>(kCells) * cellSize;
      // A mirrored unit stands as far under the water as the unit over it.
      constexpr float kMirrored = 16.0f;
      plan.viewLow = s.bounds.Over(originX, originZ, originX + span, originZ + span).low -
        (constants.map[3] > 0.5f ? kMirrored : 0.0f);
      plan.frame = s.frameIndex;
      plan.sun = sunWork;
      plan.sunOn = constants.sun[3] > 0.5f;
      plan.shadows = constants.misc[3] > 0.5f;
      plan.groundChanged = next.newHeights || !sameGround;
      plan.lean = next.lean;
      next.groups = s.plan.Make(plan);
      constants.hist[0] = static_cast<float>(s.plan.HomeX());
      constants.hist[1] = static_cast<float>(s.plan.HomeZ());
    }
  }

  bool FieldPrepared()
  {
    return GetState().next.ready;
  }

  bool RunField(
    const LightGridImage& image
  )
  {
    State& s = GetState();
    s.frame.params2[0] = 0.0f;
    s.frame.valid = false;
    Preparation& next = s.next;
    Device* const device = Device::GetInstance();
    if (!std::exchange(next.ready, false) || device == nullptr) {
      return false;
    }
    const std::uint32_t kCells = next.cells;
    const std::uint32_t lightCount = next.lightCount;
    const std::uint32_t groups = next.groups;
    const bool levelsOn = next.levelsOn;
    const FieldConstants& constants = next.constants;
    const Programs& programs = s.lean ? s.tiles : s.whole;
    const std::uint32_t cur = s.frameIndex & 1U;
    if (lightCount > 0U) {
      device->UpdateGpuBuffer(
        *s.lightBuffer, 0U, lightCount * static_cast<std::uint32_t>(kTexelsPerLight), image.data.data()
      );
    }
    if (next.casterCount > 0U) {
      device->UpdateGpuBuffer(
        *s.casterBuffer, 0U, next.casterCount * static_cast<std::uint32_t>(kOccluderTexels), image.occluders.data()
      );
    }
    if (s.lean && groups != 0U && !UploadWork(s, *device)) {
      s.tilesFailed = true; // the next frame works out the whole field
      s.historyValid = false;
      if (!std::exchange(s.loggedRefusal, true)) {
        scfa::Warnf("Light field is not available: no GPU buffer for its work list; the light grid is used");
      }
      return false;
    }

    OutputContext saved;
    device->GetContext(&saved);
    D3DVIEWPORT9 savedViewport{};
    device->GetViewport(&savedViewport);
    if (groups != 0U) {
      {
        const RenderProfileScope profile("LightField");
        GpuDispatch dispatch;
        dispatch.program = (levelsOn ? programs.computeLevels : programs.compute).get();
        dispatch.bindings.constants = &constants;
        dispatch.bindings.constantBytes = sizeof(constants);
        dispatch.bindings.readBuffers[0] = s.lightBuffer.get();
        dispatch.bindings.readBuffers[1] = s.heightBuffer.get();
        dispatch.bindings.readBuffers[2] = s.casterBuffer.get();
        dispatch.bindings.writeBuffers[0] = s.fieldBuffer.get();
        if (s.lean) {
          dispatch.bindings.readBuffers[3] = s.workBuffer.get();
          dispatch.bindings.writeBuffers[1] = s.visBuffer[0].get();
          dispatch.groupsX = groups;
        } else {
          dispatch.bindings.readBuffers[3] = s.visBuffer[cur ^ 1U].get();
          dispatch.bindings.writeBuffers[1] = s.visBuffer[cur].get();
          dispatch.groupsX = kCells / kTile;
          dispatch.groupsY = kCells / kTile;
          dispatch.groupsZ = kLayers;
        }
        device->DispatchGpuProgram(dispatch);
      }

      const RenderProfileScope profile("LightFieldCopy");
      const std::shared_ptr<DepthStencilTarget> noDepth;
      const OutputContext target(s.frame.atlas, noDepth);
      device->ClearTarget(&target);
      D3DVIEWPORT9 viewport{};
      viewport.Width = kCells * kLayers;
      viewport.Height = kCells * 3U;
      viewport.MaxZ = 1.0f;
      device->SetViewport(&viewport);
      GpuDrawCall call;
      call.program = programs.copy.get();
      call.bindings.constants = &constants;
      call.bindings.constantBytes = sizeof(constants);
      call.bindings.readBuffers[0] = s.fieldBuffer.get();
      if (s.lean) {
        call.bindings.readBuffers[1] = s.workBuffer.get();
      }
      call.vertexCountPerInstance = s.lean ? 18U : 3U;
      call.instanceCount = s.lean ? groups : 1U;
      device->DrawGpuProgram(call);
    }
    device->ClearTarget(&saved);
    device->SetViewport(&savedViewport);

    s.lastOriginX = next.originX;
    s.lastOriginZ = next.originZ;
    s.lastCellSize = next.cellSize;
    s.historyValid = true;
    FieldFrame& f = s.frame;
    f.params[0] = next.originX;
    f.params[1] = next.originZ;
    f.params[2] = 1.0f / next.cellSize;
    f.params[3] = static_cast<float>(kCells);
    f.params2[0] = 1.0f;
    f.params2[1] = static_cast<float>(kLayers);
    f.params2[2] = 1.0f / static_cast<float>(kCells * kLayers);
    f.params2[3] = 1.0f / static_cast<float>(kCells * 3U);
    f.water[0] = levelsOn ? 1.0f : 0.0f;
    f.water[1] = (constants.sun[3] > 0.5f && ren_DynLightsTerrainSunShadow != 0) ? 1.0f : 0.0f;
    f.valid = true;
    s.sunActive = constants.sun[3] > 0.5f;
    ++s.stats.frames;
    s.stats.cellSize = next.cellSize;
    s.stats.cells = kCells;
    s.stats.lights = lightCount;
    s.stats.tiles = s.lean || groups == 0U ? groups : kCells / kTile * (kCells / kTile) * kLayers;
    return true;
  }

  void NoteOtherView()
  {
    GetState().otherViews = 60;
  }

  const FieldFrame& CurrentField()
  {
    return GetState().frame;
  }

  bool SunShadowActive()
  {
    const State& s = GetState();
    return s.frame.valid && s.sunActive;
  }

  bool TerrainSunShadowActive()
  {
    return SunShadowActive() && GetState().frame.water[1] > 0.5f;
  }

  void ReleaseField()
  {
    State& s = GetState();
    s = State();
  }

  const FieldStats& GetFieldStats()
  {
    return GetState().stats;
  }
} // namespace moho::lights
