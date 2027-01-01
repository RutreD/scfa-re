// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/water/WaterReflections.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/DepthStencilTarget.hpp"
#include "scfa/gal/DepthStencilTargetContext.hpp"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/HalfFloat.h"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/Texture.hpp"
#include "scfa/gal/TextureContext.h"
#include "scfa/gal/effects/RayTracedShadows.h"
#include "moho/console/CConCommand.h"
#include "moho/mesh/Mesh.h"
#include "moho/mesh/MeshBatchKey.h"
#include "moho/render/Shadow.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/lighting/ModernLighting.h"
#include "moho/render/tess/CTesselator.h"
#include "moho/render/WRenViewport.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/TerrainTessellation.h"
#include "moho/terrain/water/BedHeights.h"
#include "moho/terrain/water/UnderWater.h"
#include "moho/terrain/water/WaterBodySurfaces.h"
#include "moho/terrain/water/WaterInView.h"
#include "moho/terrain/water/WaterOcean.h"
#include "moho/terrain/water/WaterSimulation.h"
#include "moho/render/IEdRenderHook.h"

namespace moho
{
  extern float ren_ShoreTessCell;
} // namespace moho

namespace moho::water
{
  static int ren_WaterSSR = 1;
  static int ren_WaterSSRDebug = 0;
  static int ren_WaterSSRStrength = 100;
  static int ren_WaterSSRDistance = 800;
  static int ren_WaterSSRTilt = 20;
  static int ren_WaterAbsorb = 1;
  static int ren_WaterAbsorbDepth = 10;
  static int ren_WaterDepthLook = -1;
  static int ren_WaterDepthHue = 100;
  static int ren_WaterUnitShapes = -1;
  static int ren_WaterUnitShapesSkip = 1;
  static int ren_WaterSkipUnseen = 2;
  static int ren_WaterDepthShared = 1;
  static int ren_WaterMirror = -1;
  static int ren_WaterWaveSize = -1;
  static int ren_WaterCaustics = 50;
  static int ren_WaterUnitShadows = 45;
  static int ren_WaterSheen = 55;
  static int ren_RayWaterDepthTest = 1;

  static TConVar<int> gTConVar_ren_WaterSSR(
    "ren_WaterSSR",
    "Screen-space reflections in the water (terrain, buildings and units show in it): 0 off, 1 (the default) on, where "
    "the view is flat over the water (below 30 degrees). A fixed march of 32 steps "
    "through a copy of the scene depth; Direct3D 11, 12 and Vulkan. Live. docs/graphics/WATER_REFLECTIONS.md.",
    &ren_WaterSSR
  );
  static TConVar<int> gTConVar_ren_WaterSSRStrength(
    "ren_WaterSSRStrength",
    "How much of the water reflection the screen-space hits replace, in percent (default 100).",
    &ren_WaterSSRStrength
  );
  static TConVar<int> gTConVar_ren_WaterSSRDistance(
    "ren_WaterSSRDistance",
    "The longest reflected ray the march follows, in world units (default 800).",
    &ren_WaterSSRDistance
  );
  static TConVar<int> gTConVar_ren_WaterSSRTilt(
    "ren_WaterSSRTilt",
    "How much of the wave normal's tilt the ray of the screen-space reflections keeps, in percent (default 20; 100 is "
    "the sharpened per-pixel normal the "
    "sky reflection uses, which makes the reflection of anything dark and detailed, a forest on a far hill, speckle; 0 "
    "a flat mirror).",
    &ren_WaterSSRTilt
  );
  static TConVar<int> gTConVar_ren_WaterAbsorb(
    "ren_WaterAbsorb",
    "Water thickness from the real scene depth instead of the map's baked depth map: 0 off (the shipped look), 1 (the "
    "default) tint and "
    "refraction follow the water the view ray really crosses, objects in front of the water are not refracted into it, "
    "2 also absorbs red "
    "faster than green and blue. Live; Direct3D 11, 12 and Vulkan. docs/graphics/WATER_REFLECTIONS.md.",
    &ren_WaterAbsorb
  );
  static TConVar<int> gTConVar_ren_WaterDepthLook(
    "ren_WaterDepthLook",
    "Water by depth: clear at the shore, losing its reds first, closed and dark where it is deep; what is under water "
    "is "
    "darker the deeper it is. 1 on, 0 the map's one tint up to its own limit, -1 (the default) on with "
    "ren_ModernLighting. "
    "ren_WaterAbsorbDepth sets how far one sees. Direct3D 11, 12 and Vulkan.",
    &ren_WaterDepthLook
  );
  static TConVar<int> gTConVar_ren_WaterDepthHue(
    "ren_WaterDepthHue",
    "With ren_WaterDepthLook: a sea is navy where it is deep and turquoise over a bed, in percent (100 the default). "
    "0: its colour goes toward a pale grey with depth. Direct3D 11, 12 and Vulkan.",
    &ren_WaterDepthHue
  );
  static TConVar<int> gTConVar_ren_WaterUnitShapes(
    "ren_WaterUnitShapes",
    "With ren_WaterDepthLook: how much darker than the water around them units on the sea bed and submarines show "
    "where "
    "the water is too deep to see their colours, in percent (0 off, -1, the default, 55). Direct3D 11, 12 and Vulkan.",
    &ren_WaterUnitShapes
  );
  static TConVar<int> gTConVar_ren_WaterUnitShapesSkip(
    "ren_WaterUnitShapesSkip",
    "ren_WaterUnitShapes: 1 (the default) the water looks for units under it only while one in the view reaches below "
    "its surface, 0 always.",
    &ren_WaterUnitShapesSkip
  );
  static TConVar<int> gTConVar_ren_WaterSkipUnseen(
    "ren_WaterSkipUnseen",
    "A view that shows no water draws neither the water nor its reflections: 2 (the default) where no ground under "
    "the water comes near the view, 1 where no ground lower than 8 units over it does, 0 every view draws them. The "
    "picture is the same.",
    &ren_WaterSkipUnseen
  );
  static TConVar<int> gTConVar_ren_WaterDepthShared(
    "ren_WaterDepthShared",
    "1 (the default) the water reads the scene's depth itself where the renderer can (Direct3D 12 with "
    "d3d_DepthShared 2), 0 a copy of it made every frame. The picture is the same.",
    &ren_WaterDepthShared
  );
  static TConVar<int> gTConVar_ren_WaterMirror(
    "ren_WaterMirror",
    "How clearly the water mirrors ships when seen from above, in percent: 100 mixes in 35 percent of their image, 0 "
    "only what the viewing angle gives (next to nothing from the usual camera), -1 (the default) 100 with "
    "ren_ModernLighting. Shores and what stands on them show as well below 30 degrees of view, and from above with "
    "ray-traced reflections. Direct3D 11, 12 and Vulkan.",
    &ren_WaterMirror
  );
  static TConVar<int> gTConVar_ren_WaterWaveSize(
    "ren_WaterWaveSize",
    "Size of the wind's waves on the water, in percent of the full swell (10 to 100); -1 (the default) 35 with "
    "ren_ModernLighting, else 100. Wakes, splashes and the waves on the beach stay as they are. Direct3D 11, 12 and "
    "Vulkan.",
    &ren_WaterWaveSize
  );
  static TConVar<int> gTConVar_ren_WaterAbsorbDepth(
    "ren_WaterAbsorbDepth",
    "The water thickness, in world units, at which the real-depth tint is 63 percent of the way to the map's deep "
    "colour (default 10; "
    "smaller is murkier).",
    &ren_WaterAbsorbDepth
  );
  static TConVar<int> gTConVar_ren_WaterCaustics(
    "ren_WaterCaustics",
    "Caustics on the sea bed seen through shallow water, in percent (0 off, default 50): the light the wave "
    "simulation's surface focuses, "
    "fading with the water's thickness. Needs ren_WaterAbsorb; on the detailed water (ren_WaterDetail), the strength "
    "of "
    "its own caustics. Live; Direct3D 11, 12 and Vulkan.",
    &ren_WaterCaustics
  );
  static TConVar<int> gTConVar_ren_WaterSheen(
    "ren_WaterSheen",
    "How far the Fresnel reflection of the water is moved from the shipped look (F0 0.08, the sharpened per-pixel "
    "normal, a grey cast from the "
    "sky) to a physical one (F0 0.03, a smoothed normal so grazing streaks do not light up one by one, the sky "
    "reflection tinted toward the "
    "water's own colour), in percent (0 = shipped, default 55: at 100 the sea loses its surface detail). Live.",
    &ren_WaterSheen
  );
  static TConVar<int> gTConVar_ren_WaterUnitShadows(
    "ren_WaterUnitShadows",
    "How much the sun shadow map (units, buildings, trees) darkens the water it falls on, in percent (0 off, default "
    "45); the sun glint is "
    "cut there as well. Live; Direct3D 11, 12 and Vulkan.",
    &ren_WaterUnitShadows
  );
  static TConVar<int> gTConVar_ren_RayWaterDepthTest(
    "ren_RayWaterDepthTest",
    "ren_RayWaterReflections: 1 (the default) takes the colour of a traced hit from the frame only where the scene "
    "depth there is the hit's own, so something nearer the camera is not mirrored in its place (the sky stays "
    "there); 0 takes it unchecked. Live.",
    &ren_RayWaterDepthTest
  );
  static TConVar<int> gTConVar_ren_WaterSSRDebug(
    "ren_WaterSSRDebug",
    "1: the water shows where the screen-space march found a hit (red) and where it did not (blue); 2: the unit sun "
    "shadow on the water "
    "(white lit, black shade, yellow no shadow map); 3: only the sun glint, 4: only the Fresnel weighted reflection, "
    "5: the Fresnel weight "
    "(red); 6: the caustic factor of the sea bed (grey, 0.5 = none), 7: the height of the wave simulation (red up, "
    "blue down, full scale 0.25 "
    "units), 8: its foam (white), 9: its slope (red x, green z). 0 (the default) normal.",
    &ren_WaterSSRDebug
  );

  namespace
  {
    using namespace scfa::gal;

    struct EffectVars
    {
      ShaderVar depth{};
      ShaderVar params{};
      ShaderVar params2{};
      ShaderVar absorb{};
      ShaderVar look{};
      ShaderVar bed{};
      ShaderVar bedParams{};
      ShaderVar shadowMatrix{};
      ShaderVar shadowTexture{};
      ShaderVar shadowParams{};
      EffectVars()
      {
        RegisterShaderVar("waterShadowMatrix", &shadowMatrix, "water2");
        // Named like the terrain's and the meshes' shadow texture: the effect layer reads a texture of that name
        // through the cascade atlas.
        RegisterShaderVar("ShadowTexture", &shadowTexture, "water2");
        RegisterShaderVar("waterShadowParams", &shadowParams, "water2");
        RegisterShaderVar("waterAbsorbParams", &absorb, "water2");
        RegisterShaderVar("waterLook", &look, "water2");
        RegisterShaderVar("waterBed", &bed, "water2");
        RegisterShaderVar("waterBedParams", &bedParams, "water2");
        RegisterShaderVar("waterSceneDepth", &depth, "water2");
        RegisterShaderVar("waterSsrParams", &params, "water2");
        RegisterShaderVar("waterSsrParams2", &params2, "water2");
      }
    };

    struct State
    {
      EffectVars vars;
      Device* device = nullptr;
      std::shared_ptr<DepthStencilTarget> copy;
      std::uint32_t copyWidth = 0U;
      std::uint32_t copyHeight = 0U;
      bool failed = false;
      bool shared = false;        // the water effect holds the depth target itself
      bool meshUnderWater = true; // whether a mesh of this view reaches under water (NoteMeshesUnderWater)
      /**
       * The height of the ground for the shapes of units under deep water, and what it was made from.
       */
      std::shared_ptr<Texture> bed;
      const CHeightField* bedField = nullptr;
      std::uint64_t bedRevision = 0U;
      BedHeights bedHeights;
      std::array<float, 4U> bedParams{};
    };

    State& GetState()
    {
      static State* const state =
        new State(); // the effect unlinks its shader vars on its own schedule: never destroyed
      return *state;
    }

    bool DepthLook()
    {
      return ren_WaterDepthLook > 0 || (ren_WaterDepthLook < 0 && lighting::ModernLightingWanted());
    }

    /**
     * Two half floats a texel, the format the strategic map's heights have; the shader reads the first.
     */
    constexpr std::uint32_t kBedFormat = 14U;

    /**
     * Sends the kept heights to the texture.
     */
    bool SendBed(
      State& s
    )
    {
      const RECT whole{};
      const TextureLockRect lock = s.bed->Lock(0, whole, 0);
      if (lock.bits == nullptr) {
        return false;
      }
      const std::int32_t across = s.bedHeights.Across();
      const std::uint16_t* kept = s.bedHeights.Kept().data();
      for (std::int32_t z = 0; z < s.bedHeights.Down(); ++z, kept += across) {
        auto* const row = reinterpret_cast<std::uint16_t*>(
          static_cast<std::uint8_t*>(lock.bits) + static_cast<std::size_t>(z) * static_cast<std::size_t>(lock.pitch)
        );
        for (std::int32_t x = 0; x < across; ++x) {
          row[x * 2] = FloatToHalf(static_cast<float>(kept[x]) * (1.0f / 128.0f));
          row[x * 2 + 1] = 0U;
        }
      }
      (void)s.bed->Unlock(lock);
      return true;
    }

    /**
     * The heights of the ground as a texture: made once a map, and sent again when a foundation, a crater or a script
     * moved the ground.
     */
    bool PrepareBed(
      State& s,
      Device& device,
      CHeightField& field
    )
    {
      const std::int32_t width = field.Width();
      const std::int32_t height = field.Height();
      if (width < 2 || height < 2) {
        return false;
      }
      const std::uint16_t* const heights = field.GetArrayAt(0, 0);
      const std::uint64_t revision = HeightFieldRevision(&field);
      const bool moved = revision != s.bedRevision;
      s.bedRevision = revision;
      if (s.bed != nullptr && s.bedField == &field && (!moved || !s.bedHeights.IsAnotherMap(heights, width, height))) {
        if (moved) {
          s.bedHeights.GroundChanged();
        }
        return !s.bedHeights.Look(heights) || SendBed(s);
      }
      s.bed.reset();
      s.bedHeights.Take(heights, width, height);
      TextureContext context;
      context.source_ = 2U; // empty, filled below
      context.type_ = 1U;   // two dimensions
      context.usage_ = 1U;  // static
      context.format_ = kBedFormat;
      context.mipmapLevels_ = 1U;
      context.width_ = static_cast<std::uint32_t>(s.bedHeights.Across());
      context.height_ = static_cast<std::uint32_t>(s.bedHeights.Down());
      s.bed = device.CreateTexture(&context);
      if (s.bed == nullptr) {
        return false;
      }
      if (!SendBed(s)) {
        s.bed.reset();
        return false;
      }
      const float perX = 1.0f / static_cast<float>(s.bedHeights.Across());
      const float perZ = 1.0f / static_cast<float>(s.bedHeights.Down());
      const float perSample = 1.0f / static_cast<float>(s.bedHeights.Stride());
      s.bedParams = {perSample * perX, perSample * perZ, 0.5f * perX, 0.5f * perZ};
      s.bedField = &field;
      return true;
    }

    /**
     * Binds the bed and returns how dark a unit under deep water shows (0: off).
     */
    float BindBed(
      State& s,
      Device& device,
      CHeightField* const field
    )
    {
      const int percent = ren_WaterUnitShapes >= 0 ? std::min(ren_WaterUnitShapes, 100) : 55;
      if (
        !DepthLook() || percent == 0 || field == nullptr || !s.vars.bed.Exists() || !s.vars.bedParams.Exists() ||
        !PrepareBed(s, device, *field)
      ) {
        return 0.0f;
      }
      // The bed is made all the same: made with the first ship to come into view, it would hold up that frame.
      if (!s.meshUnderWater) {
        return 0.0f;
      }
      s.vars.bed.mEffectVariable->SetTexture(s.bed);
      s.vars.bedParams.mEffectVariable->SetVector(s.bedParams.data());
      return 0.01f * static_cast<float>(percent);
    }

    /**
     * The shader constants of the sheen, the caustics' strength and the debug view. `depthBound`: the scene depth copy
     * is bound (params2.w), so a traced reflection can be checked against it and the thickness can be on.
     */
    void BindSheen(
      State& s,
      const bool depthBound = false,
      const float shapes = 0.0f
    )
    {
      const float absorb[4] = {
        !depthBound     ? 0.0f
          : DepthLook() ? 3.0f + 0.01f * static_cast<float>(std::clamp(ren_WaterDepthHue, 0, 100))
                        : static_cast<float>(std::clamp(ren_WaterAbsorb, 0, 2)),
        static_cast<float>(std::max(ren_WaterAbsorbDepth, 1)),
        0.005f * static_cast<float>(std::max(ren_WaterCaustics, 0)),
        0.01f * static_cast<float>(std::clamp(ren_WaterSheen, 0, 100))
      };
      if (s.vars.absorb.Exists()) {
        s.vars.absorb.mEffectVariable->SetVector(absorb);
      }
      if (s.vars.look.Exists()) {
        const float waves = WaterWaveSize();
        // shorter waves of the same steepness look rougher, not smaller: they lie flatter too
        const float look[4] = {WaterMirrorShare(), waves, 0.4f + 0.6f * waves, shapes};
        s.vars.look.mEffectVariable->SetVector(look);
      }
      if (s.vars.params2.Exists()) {
        const float params2[4] = {
          0.01f * static_cast<float>(ren_WaterSSRStrength),
          static_cast<float>(ren_WaterSSRDebug),
          0.01f * static_cast<float>(std::clamp(ren_WaterSSRTilt, 0, 100)),
          (depthBound && ren_RayWaterDepthTest > 0) ? 1.0f : 0.0f
        };
        s.vars.params2.mEffectVariable->SetVector(params2);
      }
    }

    /**
     * The scene depth is not available: the march, the thickness, the caustics and the shadow are off, the sheen stays.
     */
    void BindOff(
      State& s
    )
    {
      const float off[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      if (s.vars.params.Exists()) {
        s.vars.params.mEffectVariable->SetVector(off);
      }
      if (s.vars.shadowParams.Exists()) {
        s.vars.shadowParams.mEffectVariable->SetVector(off);
      }
      BindSheen(s);
    }

    /**
     * Where the water traces its reflections (ren_RayWaterReflections, a ray-tracing device) the marched ones step
     * aside: the traced ones are exact where the march is approximate. The frame's scene must be published.
     */
    bool TracedReflections()
    {
      return scfa::gal::effects::gRayShadows.vectors[8][0] > 0.0f;
    }

    /**
     * The traced reflections check their hit against the scene depth, so they need its copy as well.
     */
    bool AnythingOn()
    {
      return ren_WaterSSR > 0 || ren_WaterAbsorb > 0 || DepthLook() || ren_WaterCaustics > 0 ||
        ren_WaterUnitShadows > 0 || TracedReflections();
    }

    /**
     * Another device: nothing made on the last one is of use.
     */
    void TakeDevice(
      State& s,
      Device& device
    )
    {
      if (s.device == &device) {
        return;
      }
      s.copy.reset();
      s.copyWidth = 0U;
      s.copyHeight = 0U;
      s.failed = false;
      s.bed.reset();
      s.device = &device;
    }

    /**
     * The march reads a copy of the depth where the depth buffer itself has to stay a depth output while the water pass
     * draws into it.
     */
    bool CopyDepth(
      State& s,
      Device& device,
      DepthStencilTarget& source
    )
    {
      DepthStencilTargetContext* const context = source.GetContext();
      if (context == nullptr) {
        return false;
      }
      if (s.failed) {
        return false;
      }
      if (s.copy == nullptr || s.copyWidth != context->width_ || s.copyHeight != context->height_) {
        s.copy.reset();
        try {
          s.copy = DepthStencilTarget::Create(
            DepthStencilTargetContext(context->width_, context->height_, context->format_, true)
          );
        } catch (const Error& error) {
          scfa::Warnf("Water reflections: cannot create the depth copy: %s", error.what());
          s.failed = true;
          return false;
        }
        s.copyWidth = context->width_;
        s.copyHeight = context->height_;
      }
      if (s.copy == nullptr || !device.CopyDepthStencil(*s.copy, source)) {
        scfa::Warnf(
          "Water reflections: the backend cannot copy the scene depth; the screen-space reflections stay off"
        );
        s.failed = true;
        return false;
      }
      return true;
    }
  } // namespace

  float WaterWaveSize()
  {
    const int percent = ren_WaterWaveSize >= 0 ? ren_WaterWaveSize : lighting::ModernLightingWanted() ? 35 : 100;
    return 0.01f * static_cast<float>(std::clamp(percent, 10, 100));
  }

  float WaterMirrorShare()
  {
    const int percent = ren_WaterMirror >= 0 ? ren_WaterMirror : lighting::ModernLightingWanted() ? 100 : 0;
    return 0.0035f * static_cast<float>(std::min(percent, 200));
  }

  bool ReflectionPatchWanted(
    const DeviceApi api
  )
  {
    return scfa::gal::UsesD3D10EffectDialect(api);
  }

  void NoteMeshesUnderWater(
    const MeshRenderer& renderer,
    const std::span<MeshInstance* const> border
  )
  {
    State& s = GetState();
    s.meshUnderWater = true;
    const IWldTerrainRes* const terrain = REN_GetTerrainRes();
    const STIMap* const map = terrain != nullptr ? terrain->mMap : nullptr;
    const CHeightField* const field = map != nullptr ? map->GetHeightField() : nullptr;
    if (ren_WaterUnitShapesSkip == 0 || ren_WaterUnitShapes == 0 || field == nullptr || !DepthLook()) {
      return;
    }
    float highest = map->IsWaterEnabled() ? map->GetWaterElevation() : kWaterBodyNoWater;
    if (const std::vector<WaterBodySurfaces::Level>* const levels = WaterBodySurfaces::For(REN_GetTerrainRes())) {
      for (const WaterBodySurfaces::Level& body : *levels) {
        highest = std::max(highest, body.elevation);
      }
    }
    const float lastX = static_cast<float>(field->Width() - 1);
    const float lastZ = static_cast<float>(field->Height() - 1);
    const auto ground = [&](const float x, const float z) {
      return field->GetElevation(std::clamp(x, 0.0f, lastX), std::clamp(z, 0.0f, lastZ));
    };
    const auto level = [&](const float x, const float z) {
      const auto column = static_cast<std::int32_t>(std::clamp(x, 0.0f, lastX - 1.0f));
      const auto row = static_cast<std::int32_t>(std::clamp(z, 0.0f, lastZ - 1.0f));
      return WaterOfBlock(*map, column & ~1, row & ~1).level;
    };
    for (const MeshBatchBucket& bucket : renderer.meshes) {
      for (const MeshInstance* const instance : bucket.second) {
        if (instance == nullptr || std::ranges::find(border, instance) != border.end()) {
          continue;
        }
        Reach at{
          instance->sphere.Center.x, instance->sphere.Center.y, instance->sphere.Center.z, instance->sphere.Radius
        };
        if (!at.IsKnown()) {
          // A mesh that got the same stance twice before it was first drawn has no sphere, a building for example.
          const moho::math::AxisAlignedBox3f box = instance->GetSweptAlignedBox();
          at = ReachOfBox(box.Min.x, box.Min.y, box.Min.z, box.Max.x, box.Max.y, box.Max.z);
        }
        if (at.y - at.radius >= highest) {
          continue; // most of what stands ashore
        }
        if (!at.IsKnown() || ReachesUnderWater(at.x, at.y, at.z, at.radius, ground, level)) {
          return;
        }
      }
    }
    s.meshUnderWater = false;
  }

  namespace
  {
    /**
     * The largest a texel of the simulation's result can be in this view (ResultCell): it grows with the width of the
     * water across the middle row, up to 8 cells of half a unit.
     */
    float WidestWaveCell(
      const GeomCamera3& camera,
      const float level
    )
    {
      const auto& eye = camera.inverseView.r[3];
      const auto& back = camera.inverseView.r[2];
      if (!(back.y > 1.0e-3f)) {
        return 4.0f;
      }
      const float ahead = (eye.y - level) / back.y;
      const Vector4f& across = camera.viewport.r[0];
      const float width =
        across.x * (eye.x - ahead * back.x) + across.y * level + across.z * (eye.z - ahead * back.z) + across.w;
      return std::clamp(width / 350.0f, 0.5f, 4.0f);
    }
  } // namespace

  bool WaterInView(
    const GeomCamera3& camera,
    const STIMap* const map
  )
  {
    if (
      ren_WaterSkipUnseen <= 0 || map == nullptr || !map->mHeightField || map->HasWaterBodies() || ed_Hook != nullptr
    ) {
      return true;
    }
    if (map->mWaterEnabled == 0U) {
      return false;
    }
    // The first views of a map draw the water all the same: what it needs is made then, not in the frame in which the
    // player first looks at the sea.
    static std::weak_ptr<CHeightField> sGround;
    static int sFirstViews = 0;
    if (sGround.lock() != map->mHeightField) {
      sGround = map->mHeightField;
      sFirstViews = 8;
    }
    if (sFirstViews > 0) {
      --sFirstViews;
      return true;
    }
    const CHeightField& field = *map->mHeightField;
    const float level = map->mWaterElevation;
    const auto& eye = camera.inverseView.r[3];
    WaterSight sight;
    sight.level = level;
    sight.eye[0] = eye.x;
    sight.eye[1] = eye.y;
    sight.eye[2] = eye.z;
    const Vector4f& across = camera.viewport.r[0];
    sight.across[0] = across.x;
    sight.across[1] = across.y;
    sight.across[2] = across.z;
    sight.across[3] = across.w;
    // The narrow check needs the ground drawn finely at the shore, which a mesh without room for that gives up, and
    // waves whose height is known, which the ocean's isn't.
    const bool narrow =
      ren_WaterSkipUnseen > 1 && ren_ShoreTessCell > 0.0f && CTesselator::LastRebuildPassCount() == 1 && !OceanActive();
    if (narrow) {
      const WaveLift waves = SimWaveLift();
      // Ground is drawn between its height samples, so it only dips under the water in a cell with a sample under it.
      constexpr float kRelief = 0.3f; // how deep the relief of terrain_tess.fx goes
      sight.wet = level + 0.02f + waves.ashore + (ren_TerrainTessellation ? kRelief : 0.0f);
      sight.lift = waves.water + 0.05f;
      // The cut of the shore is made in blocks of 2 units, and a texel of the waves is mixed with its neighbours.
      sight.spread = 2.0f + 1.5f * WidestWaveCell(camera, level);
      sight.groundCell = ren_ShoreTessCell * camera.lodScale;
      if (waves.water > 0.0f) {
        const float tall = std::fabs(camera.projection.r[0].x / camera.projection.r[1].y);
        sight.surfaceCell = kSurfaceGridMargin * std::max(1.0f, tall) / static_cast<float>(kSurfaceGridCells);
      }
      sight.smallestShare = 1.0f / 64.0f;
    } else {
      const float farX = std::max(std::fabs(eye.x), std::fabs(eye.x - static_cast<float>(field.width)));
      const float farZ = std::max(std::fabs(eye.z), std::fabs(eye.z - static_cast<float>(field.height)));
      const float farthest = std::hypot(farX, eye.y - level, farZ);
      sight.wet = level + std::max(kWetMargin, kWetMarginByDistance * farthest);
      sight.lift = kWaveReach;
      sight.spread = kWaveReach;
      sight.smallest = 3;
    }
    return AnyWaterSeen(
      sight,
      [&field](const int tier, const int x, const int z) {
      return field.GetTierBox(x, z, tier).Min.y;
    },
      [&camera](
        const float minX, const float minY, const float minZ, const float maxX, const float maxY, const float maxZ
      ) {
      moho::math::AxisAlignedBox3f box{};
      box.Min = {minX, minY, minZ};
      box.Max = {maxX, maxY, maxZ};
      return camera.solid2.Intersects(box);
    },
      field.width - 1,
      field.height - 1,
      static_cast<int>(field.mGrids.size())
    );
  }

  void BindWaterReflections(
    Device* const device,
    const GeomCamera3& camera,
    const moho::Shadow* const shadow,
    CHeightField* const ground
  )
  {
    State& s = GetState();
    if (!s.vars.params.Exists() || !s.vars.depth.Exists()) {
      return; // the effect was not patched (another backend, or the source was not recognised)
    }
    const auto& projection = camera.projection;
    const bool perspective = std::fabs(projection.r[2].w) > 0.5f && std::fabs(projection.r[3].w) < 0.5f;
    if (!AnythingOn() || device == nullptr || !perspective) {
      BindOff(s);
      return;
    }
    const RenderProfileScope profile("WaterDepth");
    OutputContext context;
    device->GetContext(&context);
    TakeDevice(s, *device);
    const DepthStencilTargetContext* const size =
      context.depthStencil != nullptr ? context.depthStencil->GetContext() : nullptr;
    // Added in our engine implementation (ren_WaterDepthShared): no pass of the water writes depth, so it can read the
    // target it is tested against.
    s.shared = ren_WaterDepthShared > 0 && device->SamplesDepth(context.depthStencil);
    if (size == nullptr || (!s.shared && !CopyDepth(s, *device, *context.depthStencil))) {
      BindOff(s);
      return;
    }
    if (s.shared) {
      s.copy.reset();
    }
    s.vars.depth.mEffectVariable->SetDepthStencil(s.shared ? context.depthStencil : s.copy);
    const float steps = (ren_WaterSSR <= 0 || TracedReflections()) ? 0.0f : 32.0f;
    const float params[4] = {
      steps,
      static_cast<float>(ren_WaterSSRDistance),
      static_cast<float>(size->width_),
      static_cast<float>(size->height_)
    };
    s.vars.params.mEffectVariable->SetVector(params);
    BindSheen(s, true, BindBed(s, *device, ground));
    // The sun shadow map of the units (the terrain pass binds the same one, an atlas of cascade tiles when
    // ren_ShadowCascades is on; the water reads it by the whole-view coordinate and the effect layer picks the tile).
    // Off where the shadow pass did not run this frame.
    if (s.vars.shadowParams.Exists()) {
      std::shared_ptr<CD3DRenderTarget> shadowTexture;
      if (shadow != nullptr && shadow->mShadowCameraValid && ren_WaterUnitShadows > 0) {
        shadowTexture = shadow->GetShadowTexture();
      }
      if (shadowTexture != nullptr && s.vars.shadowMatrix.Exists() && s.vars.shadowTexture.Exists()) {
        s.vars.shadowMatrix.SetMatrix4x4(&shadow->mCamera.viewProjection);
        s.vars.shadowTexture.SetRenderTargetTexture(shadowTexture);
        const auto& vp = shadow->mCamera.viewProjection;
        const float depthAxis = std::sqrt(vp.r[0].z * vp.r[0].z + vp.r[1].z * vp.r[1].z + vp.r[2].z * vp.r[2].z);
        const float worldPerDepth = depthAxis > 1.0e-6f ? 1.0f / depthAxis : 0.0f;
        const float shade[4] = {
          0.01f * static_cast<float>(std::min(ren_WaterUnitShadows, 100)), worldPerDepth, 8.0f, 8.0f
        };
        s.vars.shadowParams.mEffectVariable->SetVector(shade);
      } else {
        const float off[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        s.vars.shadowParams.mEffectVariable->SetVector(off);
      }
    }
  }

  void UnbindSceneDepth()
  {
    State& s = GetState();
    if (!s.shared) {
      return;
    }
    s.shared = false;
    if (s.vars.depth.Exists()) {
      s.vars.depth.mEffectVariable->SetDepthStencil(std::shared_ptr<DepthStencilTarget>());
    }
  }

  void ReleaseWaterReflections()
  {
    State& s = GetState();
    s.shared = false;
    if (s.vars.depth.mEffectVariable && s.vars.depth.Exists()) {
      s.vars.depth.mEffectVariable->SetDepthStencil(std::shared_ptr<DepthStencilTarget>());
    }
    if (s.vars.shadowTexture.mEffectVariable && s.vars.shadowTexture.Exists()) {
      s.vars.shadowTexture.SetRenderTargetTexture(std::shared_ptr<CD3DRenderTarget>());
    }
    if (s.vars.bed.mEffectVariable && s.vars.bed.Exists()) {
      s.vars.bed.mEffectVariable->SetTexture(std::shared_ptr<Texture>());
    }
    s.bed.reset();
    s.bedField = nullptr;
    s.copy.reset();
    s.copyWidth = 0U;
    s.copyHeight = 0U;
    s.device = nullptr;
    s.failed = false;
  }
} // namespace moho::water
