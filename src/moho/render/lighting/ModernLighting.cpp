// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lighting/ModernLighting.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/EffectVariable.hpp"
#include "moho/console/CConCommand.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/Weather.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DDeviceResources.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/environment/Environment.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/lighting/MapGroundColour.h"
#include "moho/render/lighting/ModernLightingPatch.h"
#include "moho/render/lighting/SkyIrradiance.h"
#include "moho/sim/CWldMap.h"

namespace moho
{
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();
} // namespace moho

namespace moho::lighting
{
  int ren_ModernLighting = 0;
  static float ren_ModernSun = 1.4f;
  static float ren_ModernSky = 1.1f;
  static float ren_ModernExposure = 0.75f;
  static float ren_ModernReflection = 0.7f;
  static float ren_ModernFill = 0.5f;
  static float ren_ModernAmbient = 0.5f;
  static float ren_ModernSkyMip = 7.0f;
  static float ren_ModernGroundSky = 1.0f;
  static float ren_ModernGroundBounce = 1.0f;
  static float ren_ModernGroundCreases = 1.0f;
  static int ren_ModernProps = 1;
  static float ren_ModernLeaves = 2.0f;
  static float ren_ModernRocks = 0.045f;

  static TConVar<int> gTConVar_ren_ModernLighting(
    "ren_ModernLighting",
    "Lighting of units and ground: 1 modern (linear light, the sun through a GGX highlight, the sky from the "
    "environment, exposure and a filmic curve), 0 (the default) FAF's lighting. Direct3D 11, 12 and Vulkan; mesh.fx "
    "and "
    "terrain.fx are built again when it changes. See docs/graphics/MODERN_LIGHTING.md",
    &ren_ModernLighting
  );
  static TConVar<int> gTConVar_ren_ModernProps(
    "ren_ModernProps",
    "Modern lighting (ren_ModernLighting) of trees, rocks and what else a map places: 1 (the default) as units and "
    "ground, with the sun coming through leaves; 0 FAF's lighting, whose shaded trees are near black.",
    &ren_ModernProps
  );
  static TConVar<float> gTConVar_ren_ModernLeaves(
    "ren_ModernLeaves",
    "Modern lighting: how much brighter upright needles and leaves are than their texture, which was painted for the "
    "old light; what faces the sky stays as it is (2).",
    &ren_ModernLeaves
  );
  static TConVar<float> gTConVar_ren_ModernRocks(
    "ren_ModernRocks",
    "Modern lighting: the share of light a rock or other solid prop gives back at the least (0.045, dark stone); some "
    "are painted near black. 0 keeps their texture's brightness.",
    &ren_ModernRocks
  );
  static TConVar<float> gTConVar_ren_ModernSun(
    "ren_ModernSun",
    "Modern lighting: the sun's strength on the map's sun colour and multiplier (1.4).",
    &ren_ModernSun
  );
  static TConVar<float> gTConVar_ren_ModernSky(
    "ren_ModernSky",
    "Modern lighting: the sky's strength, its diffuse light and its reflection (1.1).",
    &ren_ModernSky
  );
  static TConVar<float> gTConVar_ren_ModernExposure(
    "ren_ModernExposure",
    "Modern lighting: exposure of the lit surface before the curve (0.75).",
    &ren_ModernExposure
  );
  static TConVar<float> gTConVar_ren_ModernReflection(
    "ren_ModernReflection",
    "Modern lighting: share of the highlight and the environment's reflection kept (0.7; the game's sky pictures "
    "hold no light above white, so all of it turns metal into a pale mirror).",
    &ren_ModernReflection
  );
  static TConVar<float> gTConVar_ren_ModernFill(
    "ren_ModernFill",
    "Modern lighting: share of the map's shadow fill colour in the shadow side's light (0.5).",
    &ren_ModernFill
  );
  static TConVar<float> gTConVar_ren_ModernAmbient(
    "ren_ModernAmbient",
    "Modern lighting: share of the map's ambient colour (times its light multiplier) in the shadow side's light (0.5).",
    &ren_ModernAmbient
  );
  static TConVar<float> gTConVar_ren_ModernGroundSky(
    "ren_ModernGroundSky",
    "Modern lighting: share of the sky's light, from the map's environment cube, in the ground's shadow side (1; 0 "
    "leaves the ground the map's fill and ambient colours only).",
    &ren_ModernGroundSky
  );
  static TConVar<float> gTConVar_ren_ModernGroundBounce(
    "ren_ModernGroundBounce",
    "Modern lighting: strength of the light the ground throws up onto the undersides of units, from the colour of "
    "the map's preview (and white while snow lies) (1; 0 leaves them the environment cube's floor).",
    &ren_ModernGroundBounce
  );
  static TConVar<float> gTConVar_ren_ModernGroundCreases(
    "ren_ModernGroundCreases",
    "Modern lighting: how much the cracks and hollows of the ground's texture darken and its ridges brighten (1; 0 "
    "lights them like level ground).",
    &ren_ModernGroundCreases
  );
  static TConVar<float> gTConVar_ren_ModernSkyMip(
    "ren_ModernSkyMip",
    "Modern lighting: the environment cube's level that lights units from all sides (7; the rough mirror goes up to "
    "it).",
    &ren_ModernSkyMip
  );

  namespace
  {
    struct Built
    {
      bool known = false;
      bool wanted = false;
      bool patched = false; // the effect in use lights in linear light: the wish can be refused (a text it can't patch)
    };

    Built gMesh;
    Built gTerrain;

    /**
     * The parameters of one effect. Never destroyed: the effect unlinks its shader-vars when it goes, which may be
     * after static destruction would have run.
     */
    struct EffectVars
    {
      ShaderVar light{};
      ShaderVar light2{};
      ShaderVar sky{};
      ShaderVar sunLinear{};
      ShaderVar fillLinear{};

      explicit EffectVars(
        const char* effectFile
      )
      {
        RegisterShaderVar(kLightParameter, &light, effectFile);
        RegisterShaderVar(kLightParameter2, &light2, effectFile);
        RegisterShaderVar(kSkyParameter, &sky, effectFile);
        RegisterShaderVar(kSunLinearParameter, &sunLinear, effectFile);
        RegisterShaderVar(kFillLinearParameter, &fillLinear, effectFile);
      }
    };

    struct State
    {
      EffectVars mesh{"mesh"};
      EffectVars terrain{"terrain"};
      ShaderVar ground{};
      ShaderVar props{};
      bool propsCarrySnow = false;
      ShaderVar propSun{};
      ShaderVar propUp{};
      ShaderVar propDown{};

      State()
      {
        RegisterShaderVar(kPropParameter, &props, "mesh");
        RegisterShaderVar(kPropSunParameter, &propSun, "mesh");
        RegisterShaderVar(kPropUpParameter, &propUp, "mesh");
        RegisterShaderVar(kPropDownParameter, &propDown, "mesh");
        RegisterShaderVar(kGroundParameter, &ground, "mesh");
      }
    };

    State& GetState()
    {
      static State* const state = new State();
      return *state;
    }

    /**
     * The sky's light on level ground from the map's default environment cube, read once per cube (the file the
     * terrain's "<default>" environment names): the ground's effect has no cube of its own.
     */
    struct SkyCache
    {
      std::string path;
      bool valid = false;
      float rgb[3] = {0.0f, 0.0f, 0.0f};
      const IWldTerrainRes* terrain = nullptr; // the terrain the path was looked up on
      std::chrono::steady_clock::time_point looked{};
    };

    const SkyCache& GroundSky()
    {
      static SkyCache cache;
      IWldTerrainRes* const terrainRes = REN_GetTerrainRes();
      if (terrainRes == nullptr) {
        return cache;
      }
      // the lookup copies the map's environment names: once per terrain, and again each second (a new map can reuse
      // the old terrain's address)
      const auto now = std::chrono::steady_clock::now();
      if (terrainRes == cache.terrain && now - cache.looked < std::chrono::seconds(1)) {
        return cache;
      }
      cache.terrain = terrainRes;
      cache.looked = now;
      TerrainEnvironmentLookupPairs pairs;
      terrainRes->EnumerateEnvLookup(pairs);
      std::string path;
      for (const TerrainEnvironmentLookupPair& pair : pairs) {
        if (std::strcmp(pair.first.c_str(), "<default>") == 0) {
          path = pair.second.c_str();
        }
      }
      if (path == cache.path) {
        return cache;
      }
      cache.path = path;
      cache.valid = false;
      scfa::MemBuffer<const char> file;
      if (
        FWaitHandleSet* const waitHandleSet = FILE_GetWaitHandleSet();
        !path.empty() && waitHandleSet != nullptr && waitHandleSet->mHandle != nullptr
      ) {
        fa::string resolved{};
        (void)waitHandleSet->mHandle->FindFile(&resolved, path.c_str(), nullptr);
        if (!resolved.empty()) {
          file = DISK_MemoryMapFile(resolved.c_str());
        }
      }
      const std::size_t size = file.Size();
      if (size > 0 && size <= (16u << 20)) {
        const auto* const bytes = reinterpret_cast<const std::uint8_t*>(file.GetPtr(0U, 0U));
        cache.valid = bytes != nullptr && SkyIrradianceFromCube(bytes, size, cache.rgb);
      }
      if (cache.valid) {
        scfa::Logf(
          "Modern lighting: the sky's light on the ground from %s: %.3f %.3f %.3f",
          path.c_str(),
          cache.rgb[0],
          cache.rgb[1],
          cache.rgb[2]
        );
      } else if (path.empty()) {
        scfa::Logf("Modern lighting: the map names no <default> environment cube, the ground takes no sky light");
      } else {
        scfa::Warnf("Modern lighting: no sky light from the environment cube '%s'", path.c_str());
      }
      return cache;
    }

    void SetVec(
      ShaderVar& var,
      const float (&v)[4]
    )
    {
      if (var.Exists()) {
        var.mEffectVariable->SetVector(v);
      }
    }

    void Bind(
      EffectVars& vars,
      const float (&light)[4],
      const float (&light2)[4],
      const float (&sky)[4]
    )
    {
      SetVec(vars.light, light);
      SetVec(vars.light2, light2);
      SetVec(vars.sky, sky);
    }

    bool Rebuild(
      CD3DDeviceResources& resources,
      const char* effect,
      Built& built
    )
    {
      if (!built.known || built.wanted == ModernLightingWanted()) {
        return false;
      }
      built.wanted = ModernLightingWanted(); // first: a failed rebuild must not repeat every frame
      const bool rebuilt = resources.ReloadEffectNamed(effect);
      scfa::Logf(
        "Modern lighting: %s.fx rebuilt %s the patch (%s)",
        effect,
        built.wanted ? "with" : "without",
        rebuilt ? "ok" : "the effect could not be rebuilt"
      );
      return rebuilt;
    }

    /**
     * The light on trees and rocks (ScfaModernProp), worked out once a frame: the shader lights a forest many layers
     * deep.
     */
    void BindPropLight(
      State& state,
      const float (&light)[4],
      const float (&light2)[4],
      const float (&sky)[4],
      const float (&ground)[4]
    )
    {
      IWldTerrainRes* const terrain = REN_GetTerrainRes();
      const bool lit = ren_ModernProps != 0 && terrain != nullptr;
      const float on[4] = {lit ? 1.0f : 0.0f, Weather::Get().SnowCover(), 0.0f, 0.0f};
      SetVec(state.props, on);
      state.propsCarrySnow = lit && state.props.Exists() && graphics_Fidelity > 0; // the low shaders draw no snow
      if (terrain == nullptr) {
        return;
      }
      const auto rgb = [](const moho::math::Vector3f& colour) {
        return std::array<float, 3>{colour.X(), colour.Y(), colour.Z()};
      };
      const std::array<float, 3> sunColour = rgb(terrain->GetSunColor());
      const std::array<float, 3> ambient = rgb(terrain->GetSunAmbience());
      const std::array<float, 3> fill = rgb(terrain->GetShadowFillColor());
      const float strength = terrain->GetLightingMultiplier();
      const auto linear = [](const float colour) {
        return std::pow(std::max(colour, 0.0f), 2.2f);
      };
      const float rock = std::clamp(ren_ModernRocks, 0.0f, 0.5f);
      float sun[4] = {0.0f, 0.0f, 0.0f, std::pow(std::clamp(ren_ModernLeaves, 0.1f, 8.0f), 1.0f / 2.2f)};
      float up[4] = {0.0f, 0.0f, 0.0f, 0.35f};
      float down[4] = {0.0f, 0.0f, 0.0f, rock * rock};
      for (int k = 0; k < 3; ++k) {
        const float own = linear(fill[k]) * light2[0] + linear(ambient[k]) * strength * light2[1];
        sun[k] = linear(sunColour[k]) * strength * light[0] * light[2];
        up[k] = (sky[k] + own) * light[1] * light[2];
        down[k] = (std::lerp(0.6f * sky[k], ground[k], ground[3]) + 0.5f * own) * light[1] * light[2];
      }
      SetVec(state.propSun, sun);
      SetVec(state.propUp, up);
      SetVec(state.propDown, down);
    }
  } // namespace

  bool ModernLightingWanted()
  {
    return ren_ModernLighting != 0;
  }

  void SetModernLightingBuilt(
    const char* const effect,
    const bool wanted
  )
  {
    Built& built = std::strcmp(effect, "terrain") == 0 ? gTerrain : gMesh;
    built.known = true;
    built.wanted = wanted;
  }

  void SetModernLightingPatched(
    const char* const effect,
    const bool patched
  )
  {
    (std::strcmp(effect, "terrain") == 0 ? gTerrain : gMesh).patched = patched;
  }

  bool ModernGroundLit()
  {
    return ModernLightingWanted() && gTerrain.patched;
  }

  bool ApplyModernLightingLive()
  {
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
    if (resources == nullptr) {
      return false;
    }
    auto& concrete = *static_cast<CD3DDeviceResources*>(resources);
    const bool mesh = Rebuild(concrete, "mesh", gMesh);
    const bool terrain = Rebuild(concrete, "terrain", gTerrain);
    return mesh || terrain;
  }

  void BindModernLightingFrame()
  {
    if (!ModernLightingWanted()) {
      return;
    }
    // the curve here unless the HDR pass maps the frame with one of its own
    const bool hdrCurve = HdrRenderer::Get().InView() && ren_HdrCurve != 0;
    // The hour of the day (Environment.h) on what comes from the map's sky texture: its light and its reflection.
    const float* const hour = Environment::Get().LightTint();
    const float hourGrey = 0.2126f * hour[0] + 0.7152f * hour[1] + 0.0722f * hour[2];
    const float light[4] = {
      std::clamp(ren_ModernSun, 0.0f, 8.0f),
      std::clamp(ren_ModernSky, 0.0f, 8.0f),
      std::clamp(ren_ModernExposure, 0.05f, 8.0f),
      std::clamp(ren_ModernReflection, 0.0f, 1.0f) * std::min(hourGrey, 1.0f),
    };
    const float light2[4] = {
      std::clamp(ren_ModernFill, 0.0f, 4.0f),
      std::clamp(ren_ModernAmbient, 0.0f, 4.0f),
      hdrCurve ? 0.0f : 1.0f,
      std::clamp(ren_ModernSkyMip, 0.0f, 10.0f),
    };
    const SkyCache& groundSky = GroundSky();
    const float skyShare = groundSky.valid ? std::clamp(ren_ModernGroundSky, 0.0f, 4.0f) : 0.0f;
    const float sky[4] = {
      groundSky.rgb[0] * skyShare * hour[0],
      groundSky.rgb[1] * skyShare * hour[1],
      groundSky.rgb[2] * skyShare * hour[2],
      groundSky.valid ? 1.0f : 0.0f
    };
    State& state = GetState();
    Bind(state.mesh, light, light2, sky);
    Bind(state.terrain, light, light2, sky);
    float groundRgb[3] = {0.0f, 0.0f, 0.0f};
    const bool groundKnown = ActiveMapGroundColour(groundRgb);
    float ground[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float bounce = std::clamp(ren_ModernGroundBounce, 0.0f, 4.0f);
    GroundBounceLight(groundRgb, groundKnown, Weather::Get().SnowCover(), light[2], bounce, ground);
    SetVec(state.ground, ground);
    BindPropLight(state, light, light2, sky, ground);
    if (IWldTerrainRes* const terrain = REN_GetTerrainRes(); terrain != nullptr) {
      BindModernMapLight(
        "terrain",
        terrain->GetSunColor(),
        terrain->GetSunAmbience(),
        terrain->GetShadowFillColor(),
        terrain->GetLightingMultiplier()
      );
    }
    static float logged[3] = {-1.0f, -1.0f, -1.0f};
    if (groundKnown && (groundRgb[0] != logged[0] || groundRgb[1] != logged[1] || groundRgb[2] != logged[2])) {
      std::copy(groundRgb, groundRgb + 3, logged);
      scfa::Logf(
        "Modern lighting: the ground's colour from the map preview: %.3f %.3f %.3f", logged[0], logged[1], logged[2]
      );
    }
  }

  bool PropsCarrySnow()
  {
    return ModernLightingWanted() && GetState().propsCarrySnow;
  }

  void BindModernMapLight(
    const char* const effect,
    const moho::math::Vector3f& sun,
    const moho::math::Vector3f& ambience,
    const moho::math::Vector3f& fill,
    const float multiplier
  )
  {
    if (!ModernLightingWanted()) {
      return;
    }
    const auto linear = [](const float colour) {
      return std::pow(std::max(colour, 0.0f), 2.2f);
    };
    const float suns[3] = {sun.X(), sun.Y(), sun.Z()};
    const float ambients[3] = {ambience.X(), ambience.Y(), ambience.Z()};
    const float fills[3] = {fill.X(), fill.Y(), fill.Z()};
    float sunLinear[4] = {};
    float fillLinear[4] = {};
    for (std::size_t c = 0U; c < 3U; ++c) {
      sunLinear[c] = linear(suns[c]) * multiplier * std::clamp(ren_ModernSun, 0.0f, 8.0f);
      fillLinear[c] = linear(fills[c]) * std::clamp(ren_ModernFill, 0.0f, 4.0f) +
        linear(ambients[c]) * multiplier * std::clamp(ren_ModernAmbient, 0.0f, 4.0f);
    }
    EffectVars& vars = std::strcmp(effect, "terrain") == 0 ? GetState().terrain : GetState().mesh;
    fillLinear[3] = std::clamp(ren_ModernGroundCreases, 0.0f, 1.4f);
    SetVec(vars.sunLinear, sunLinear);
    SetVec(vars.fillLinear, fillLinear);
  }

  bool ModernGroundShadowFactor(
    const IWldTerrainRes& terrain,
    std::array<float, 3>& left
  )
  {
    if (!ModernGroundLit()) {
      return false;
    }
    // As ScfaModernGround and ScfaGroundSky (ModernLightingPatch.cpp) light ground that faces up, with nothing over it.
    moho::math::Vector3f direction = terrain.GetSunDirection();
    direction.Normalize();
    const float height = std::max(direction.Y(), 0.0f);
    const moho::math::Vector3f sunColour = terrain.GetSunColor();
    const moho::math::Vector3f ambient = terrain.GetSunAmbience();
    const moho::math::Vector3f fill = terrain.GetShadowFillColor();
    const float strength = terrain.GetLightingMultiplier();
    const SkyCache& groundSky = GroundSky();
    const float skyShare = groundSky.valid ? std::clamp(ren_ModernGroundSky, 0.0f, 4.0f) : 0.0f;
    const float* const hour = Environment::Get().LightTint();
    const auto linear = [](const float colour) {
      return std::pow(std::max(colour, 0.0f), 2.2f);
    };
    const float suns[3] = {sunColour.X(), sunColour.Y(), sunColour.Z()};
    const float ambients[3] = {ambient.X(), ambient.Y(), ambient.Z()};
    const float fills[3] = {fill.X(), fill.Y(), fill.Z()};
    for (std::size_t c = 0U; c < 3U; ++c) {
      const float sun = linear(suns[c]) * strength * std::clamp(ren_ModernSun, 0.0f, 8.0f) * height;
      const float sky = (linear(fills[c]) * std::clamp(ren_ModernFill, 0.0f, 4.0f) +
                         linear(ambients[c]) * strength * std::clamp(ren_ModernAmbient, 0.0f, 4.0f) +
                         groundSky.rgb[c] * skyShare * hour[c]) *
        std::clamp(ren_ModernSky, 0.0f, 8.0f);
      left[c] = FrameFactorInShadow(sun, sky);
    }
    return true;
  }

  void ModernGroundLightWeights(
    const IWldTerrainRes& terrain,
    float& sun,
    float& ambience,
    float& fill
  )
  {
    const float strength = terrain.GetLightingMultiplier();
    const float sky = std::clamp(ren_ModernSky, 0.0f, 8.0f);
    sun = strength * std::clamp(ren_ModernSun, 0.0f, 8.0f);
    ambience = strength * std::clamp(ren_ModernAmbient, 0.0f, 4.0f) * sky;
    fill = std::clamp(ren_ModernFill, 0.0f, 4.0f) * sky;
  }
} // namespace moho::lighting
