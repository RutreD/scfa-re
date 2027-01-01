// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #553): the Visual preset entry of Options > Video, and the water and
// shadow entries that were Lua blocks of data/scfa/lua/options/options.lua, in the render feature registry
// (RenderFeatures.h). As registry entries their defaults are the engine's: the starting preset for the graphics
// card (VisualPreset.h).
//
// The moved entries keep their option keys and number keys, so saved profiles still select the same state; the
// state's `value` is what the console variable takes (ren_WaterCaustics is a strength, not the index of the state).

#include "moho/render/RenderFeatures.h"

namespace moho::render
{
  namespace
  {
    void SupportOn(
      Feature& feature,
      const bool d3d9,
      const bool d3d11,
      const bool d3d12,
      const bool vulkan,
      const char* const reasonWhenNot
    )
    {
      const auto set = [&](const Api api, const bool supported) {
        ApiSupport& support = feature.apis[static_cast<int>(api)];
        support.supported = supported;
        if (!supported) {
          support.reason = reasonWhenNot;
        }
      };
      feature.apis[static_cast<int>(Api::D3D10)].reason = "the Direct3D 10 renderer does not start";
      set(Api::D3D9, d3d9);
      set(Api::D3D11, d3d11);
      set(Api::D3D12, d3d12);
      set(Api::Vulkan, vulkan);
    }

    void RegisterWaterSwitch(
      const char* key,
      const char* title,
      const char* tip,
      const char* console,
      const char* after
    )
    {
      Feature feature;
      feature.key = key;
      feature.title = title;
      feature.tip = tip;
      feature.console = console;
      feature.after = after;
      feature.numericKeys = true;
      feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
      feature.defaultLevel = 0;
      SupportOn(feature, false, true, true, true, "Direct3D 9 draws the shipped water");
      RegisterFeature(feature);
    }

    const bool gRegistered = [] {
      {
        Feature feature;
        feature.key = "scfa_visual_preset";
        feature.title = "Graphics preset";
        feature.tip = "One choice for every graphics row below it. Low: the original game's look, lightest on the "
                      "graphics card. Medium: the same look with smoother edges and sharper textures. High: adds the "
                      "new lighting, water and effects. Ultra: everything at its best, for a strong graphics card. "
                      "Custom: you changed a row by hand. At the first start the game picks one for this computer.";
        feature.after = "graphics_api";
        feature.visualPreset = true;
        // the keys stay as profiles store them; the names are the game's own, translated
        feature.states = {
          {"<LOC _Low>Low", "original"},
          {"<LOC _Medium>Medium", "balanced"},
          {"<LOC _High>High", "enhanced"},
          {"<LOC _Ultra>Ultra", "high"},
          {"Custom", "custom"} // the game's own word for it means "user" in some languages (optionhelp.lua has ours)
        };
        feature.defaultLevel = 2;
        SupportOn(feature, true, true, true, true, "");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "water_quality";
        feature.title = "Water Quality";
        feature.tip = "Reflection and refraction of the water. Low draws the mirrored units at half the screen size "
                      "and filters their lookup, Medium also filters the refraction and softens the shoreline, High "
                      "draws the reflection at 1.5 times the screen size. Changes apply at once. Off is the original "
                      "look.";
        feature.console = "ren_WaterQuality";
        feature.after = "texture_anisotropy";
        feature.numericKeys = true;
        feature.states = {
          {"Off (original)", "0", "0"}, {"Low (half size)", "1", "1"}, {"Medium", "2", "2"}, {"High (1.5x)", "3", "3"}
        };
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, true, "Direct3D 9 draws the shipped water");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "water_reflections";
        feature.title = "Water Reflections";
        feature.tip =
          "Seen from a low camera, the water reflects the terrain, buildings and units around it, not only the sky "
          "and the mirrored units. \"Ray traced\" also reflects what is off the screen or hidden in it; it costs "
          "frame rate and needs a graphics card that traces rays, on Direct3D 12 or Vulkan. Applies at once.";
        feature.console = "ren_WaterSSR";
        feature.after = "water_quality";
        feature.numericKeys = true;
        feature.states = {
          {"<LOC _Off>", "0", "0", nullptr, "ren_RayWaterReflections 0"},
          {"Standard", "1", "1", nullptr, "ren_RayWaterReflections 0"},
          {"Ray traced", "2", "1", nullptr, "ren_RayWaterReflections 1", StateNeeds::RayTracing}
        };
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, true, "Direct3D 9 draws the shipped water");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "water_caustics";
        feature.title = "Water Caustics";
        feature.tip = "Moving light patterns on the sea bed seen through shallow water. They follow the wave "
                      "simulation. Changes apply at once.";
        feature.console = "ren_WaterCaustics";
        feature.after = "water_reflections";
        feature.numericKeys = true;
        feature.states = {
          {"<LOC _Off>", "0", "0"}, {"<LOC _Low>", "1", "25"}, {"<LOC _Medium>", "2", "50"}, {"<LOC _High>", "3", "100"}
        };
        feature.defaultLevel = 2;
        SupportOn(feature, false, true, true, true, "Direct3D 9 draws the shipped water");
        RegisterFeature(feature);
      }
      RegisterWaterSwitch(
        "water_sim",
        "Water Simulation",
        "Wind and shore waves, with splashes from shells and wrecks. Runs on the graphics card every frame. "
        "Off also turns off simulated foam and ship wakes. Fully applies at the next map load.",
        "ren_WaterSim",
        "water_caustics"
      );
      RegisterWaterSwitch(
        "water_sim_foam",
        "Simulated foam",
        "Whitecaps and foam on breaking waves, wakes and splashes. Requires Water Simulation.",
        "ren_WaterSimShowFoam",
        "water_sim"
      );
      RegisterWaterSwitch(
        "water_sim_wakes",
        "Ship wakes",
        "Waves at the bow and behind units moving through water. Off keeps the original unit effects. "
        "Existing waves fade away. Requires Water Simulation.",
        "ren_WaterSimHullWaves",
        "water_sim_foam"
      );
      {
        Feature feature;
        feature.key = "modern_lighting";
        feature.title = "Modern lighting";
        feature.tip =
          "Direct3D 11, 12 and Vulkan: units and ground lit in linear light, with the sky's light in the "
          "shade and on metal, exposure and a filmic curve. Best with HDR on. Off is the original lighting.";
        feature.console = "ren_ModernLighting";
        feature.after = "atmosphere";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, true, "needs Direct3D 11, 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "hdr_auto_exposure";
        feature.title = "Brighten dark views";
        feature.tip = "Direct3D 11, 12 and Vulkan, with HDR lighting on: the picture brightens over about a second "
                      "when the view turns murky (under cloud, in a dark map), as an eye does; bright views keep the "
                      "map's own brightness. Off keeps the map's brightness everywhere.";
        feature.console = "ren_HdrAutoExposure";
        feature.after = "modern_lighting";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, true, "needs Direct3D 11, 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        // The player's own taste, like a monitor's brightness: no preset sets it.
        Feature feature;
        feature.key = "hdr_exposure_level";
        feature.title = "Picture brightness";
        feature.tip = "Direct3D 11, 12 and Vulkan, with HDR lighting on: how bright the whole picture is. Each step "
                      "is about a third brighter or darker than the one beside it. It works with Brighten dark views "
                      "on or off: with that off, raise this on maps that look dark.";
        feature.console = "ren_HdrExposure";
        feature.after = "hdr_auto_exposure";
        feature.numericKeys = true;
        feature.states = {
          {"Brightest", "6", "2.4"},
          {"Brighter", "5", "1.8"},
          {"Bright", "4", "1.35"},
          {"Normal", "3", "1"},
          {"Dark", "2", "0.75"},
          {"Darker", "1", "0.55"}
        };
        feature.defaultLevel = 3;
        SupportOn(feature, false, true, true, true, "needs Direct3D 11, 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        // The player's own taste, as the exposure: no preset sets it.
        Feature feature;
        feature.key = "hdr_contrast";
        feature.title = "Contrast";
        feature.tip = "Direct3D 11, 12 and Vulkan, with HDR lighting on: how far apart the light and the dark "
                      "parts of the world's picture are. The interface is not changed.";
        feature.console = "ren_HdrContrast";
        feature.after = "hdr_exposure_level";
        feature.numericKeys = true;
        feature.states = {
          {"Strongest", "4", "1.3"}, {"Strong", "3", "1.15"}, {"Normal", "2", "1"}, {"Soft", "1", "0.85"}
        };
        feature.defaultLevel = 2;
        SupportOn(feature, false, true, true, true, "needs Direct3D 11, 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        // Off unless the player asks for it, and left alone by the presets (docs/modding/MAP_ENVIRONMENT.md).
        Feature feature;
        feature.key = "day_night";
        feature.title = "Day and night";
        feature.tip =
          "The sun rises, sets and leaves a moonlit night during the game. From the map: only on maps whose "
          "author set a day. Always: on every map. Seen only by you; it never affects the game, and every "
          "player and replay sees the same hour.";
        feature.console = "ren_DayNight";
        feature.after = "atmosphere";
        feature.numericKeys = true;
        feature.states = {{"Always", "2", "2"}, {"From the map", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 2;
        SupportOn(feature, true, true, true, true, "");
        RegisterFeature(feature);
      }
      {
        // The player's own say over what a lobby's host picked (docs/playing/LOBBY_WEATHER.md); no preset sets it.
        Feature feature;
        feature.key = "lobby_look";
        feature.title = "Host's weather and time";
        feature.tip =
          "In a game whose host picked the weather or the time of day for everyone: On shows the host's choice, Off "
          "your own Weather and Day and night. It is only a look and never affects the game.";
        feature.console = "ren_LobbyEnvironment";
        feature.after = "day_night";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 0;
        SupportOn(feature, true, true, true, true, "");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "water_detail";
        feature.title = "Sun glitter and clear shallows";
        feature.tip = "Direct3D 9, 12 and Vulkan, high fidelity: rolling waves, a sun path and sparkles on the water, "
                      "clear shallows and foam at the shore.";
        feature.console = "ren_WaterDetail";
        feature.after = "atmosphere";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 0;
        SupportOn(feature, true, false, true, true, "needs Direct3D 9, 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "water_particle_wakes";
        feature.title = "Propeller wash";
        feature.tip = "Start the white wake at the stern of moving ships. Off keeps the original wakes.";
        feature.console = "ren_WaterParticleWakes";
        feature.after = "water_detail";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, true, false, false, false, "other renderers use Ship wakes under Water Simulation");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "shadow_cascades";
        feature.title = "Sharper near shadows";
        feature.tip = "Extra shadow detail close to the camera when it is tilted.";
        feature.console = "ren_ShadowCascades";
        feature.after = "shadow_resolution";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "3", "3"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 0;
        SupportOn(feature, false, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "grass_tufts";
        feature.title = "Grass";
        feature.tip =
          "Direct3D 12 and Vulkan: tufts of grass on grassy ground when the camera is close, coloured from "
          "the ground and stirring in the wind; farther off, the grassy ground is shaded as a meadow of "
          "lush and dry patches, so grass reads from high up. None on decals, cliffs, water or under units.";
        feature.console = "ren_Grass";
        feature.after = "cloud_shadows";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "wreck_glow";
        feature.title = "Glowing wrecks";
        feature.tip = "Fresh wrecks have melted metal that cools to dark in a few seconds, with burnt ground and torn "
                      "pieces of metal round them.";
        feature.console = "ren_WreckGlow";
        feature.after = "splat_stack";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, true, "needs Direct3D 11, 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "hit_marks";
        feature.title = "Craters and burnt ground";
        feature.tip = "Direct3D 12 and Vulkan: weapon hits leave craters and burnt ground that stay for five minutes.";
        feature.console = "ren_HitMarks";
        feature.after = "wreck_glow";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "shield_ripples";
        feature.title = "Shield waves";
        feature.tip =
          "Direct3D 11, 12 and Vulkan: a hit on a shield sends a wave over the dome. The waves of several "
          "hits add up and carry on into overlapping shields. Electric arcs, a lightning ring, bolts from the "
          "hit or a ring of light.";
        feature.console = "ren_ShieldRipples";
        feature.after = "hit_marks";
        feature.numericKeys = true;
        feature.states = {
          {"Electric arcs", "1", "1"},
          {"Lightning ring", "2", "2"},
          {"Bolts from the hit", "3", "3"},
          {"Ring of light", "4", "4"},
          {"<LOC _Off>", "0", "0"}
        };
        feature.defaultLevel = 4;
        SupportOn(feature, false, true, true, true, "needs Direct3D 11, 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "unit_wet";
        feature.title = "Wet units";
        feature.tip = "Direct3D 12 and Vulkan: units that come out of the water are wet and glossy until they dry, and "
                      "water runs down their sides and drips from them.";
        feature.console = "ren_UnitWet";
        feature.after = "shield_ripples";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "sun_disc";
        feature.title = "Sun in the sky";
        feature.tip = "Direct3D 12 and Vulkan: the sun stands in the sky with a glow round it, low enough for the "
                      "camera to see it, and the moon by night. Land, clouds and bad weather hide it.";
        feature.console = "ren_SunDisc";
        feature.after = "atmosphere";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "ground_relief";
        feature.title = "Ground depth";
        feature.tip = "Direct3D 12 and Vulkan: real depth in sand, rock and dirt near the camera: ripples, cracks and "
                      "gaps between stones sink into the ground.";
        feature.console = "ren_TerrainTessellation";
        feature.after = "texture_anisotropy";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      return true;
    }();
  } // namespace
} // namespace moho::render
