// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Visual preset against the render feature registry the engine builds (issue #553): every feature the presets'
// table names is registered, each preset gives it a state it has, and Balanced and Original really move the costly
// features off their Enhanced default. The same for what each class of device starts on (issue #666). Linked with the
// engine, so the registrations are the shipped ones.

#include <algorithm>
#include <cstdlib>
#include <string>
#include <gtest/gtest.h>

#include "moho/render/DeviceClass.h"
#include "moho/render/RenderFeatures.h"
#include "scfa/gal/backends/common/RenderScale.h"

using moho::render::Api;
using moho::render::DeviceClass;
using moho::render::FeaturePresetLevel;
using moho::render::FindFeature;
using moho::render::PresetStateKey;
using moho::render::StartingStateKey;
using moho::render::Supported;
using moho::render::VisualPreset;
using moho::render::VisualPresetFeatureCount;
using moho::render::VisualPresetFeatureKey;

namespace
{
  TEST(
    VisualPresetRegistry,
    EveryTableEntryIsARegisteredFeatureWithThatState
  )
  {
    ASSERT_GT(VisualPresetFeatureCount(), 0U);
    for (std::size_t i = 0; i < VisualPresetFeatureCount(); ++i) {
      const std::string key(VisualPresetFeatureKey(i));
      const moho::render::Feature* const feature = FindFeature(key);
      ASSERT_NE(feature, nullptr) << key;
      for (const VisualPreset preset : {VisualPreset::Original, VisualPreset::Balanced, VisualPreset::High}) {
        const char* const want = PresetStateKey(key, preset);
        ASSERT_NE(want, nullptr) << key;
        bool found = false;
        for (const moho::render::FeatureState& state : feature->states) {
          found = found || state.key == want;
        }
        EXPECT_TRUE(found) << key << " has no state " << want;
      }
    }
  }

  TEST(
    VisualPresetRegistry,
    BalancedMovesTheCostlyFeaturesOffTheirDefaultOnDirect3D12
  )
  {
    for (const char* const key :
         {"ambient_occlusion",
          "water_caustics",
          "water_sim",
          "water_reflections",
          "water_detail",
          "shadow_cascades",
          "soft_particles"}) {
      const moho::render::Feature* const feature = FindFeature(key);
      ASSERT_NE(feature, nullptr) << key;
      ASSERT_TRUE(Supported(*feature, Api::D3D12)) << key;
      const int enhanced = FeaturePresetLevel(*feature, Api::D3D12, VisualPreset::Enhanced);
      const int balanced = FeaturePresetLevel(*feature, Api::D3D12, VisualPreset::Balanced);
      EXPECT_NE(enhanced, balanced) << key;
      EXPECT_EQ(feature->states[static_cast<std::size_t>(balanced)].key, PresetStateKey(key, VisualPreset::Balanced))
        << key;
    }
  }

  TEST(
    VisualPresetRegistry,
    Direct3D9WaterDetailFollowsTheVisualPreset
  )
  {
    const auto* const detail = FindFeature("water_detail");
    ASSERT_NE(detail, nullptr);
    ASSERT_TRUE(Supported(*detail, Api::D3D9));
    EXPECT_FALSE(Supported(*detail, Api::D3D11));
    for (const auto preset : {VisualPreset::Original, VisualPreset::Balanced, VisualPreset::Enhanced}) {
      const auto level = FeaturePresetLevel(*detail, Api::D3D9, preset);
      ASSERT_LT(static_cast<std::size_t>(level), detail->states.size());
      EXPECT_EQ(detail->states[static_cast<std::size_t>(level)].key, preset == VisualPreset::Enhanced ? "1" : "0");
    }
  }

  /**
   * 3D resolution's Default is stored and set as -1, which RenderScale.h draws at DefaultRenderShare.
   */
  TEST(
    VisualPresetRegistry,
    ANewProfileOnAComputerSetsTheDefaultRenderResolution
  )
  {
    const moho::render::Feature* const feature = FindFeature("render_scale");
    ASSERT_NE(feature, nullptr);
    const auto state = std::ranges::find(feature->states, std::string("-1"), &moho::render::FeatureState::key);
    ASSERT_NE(state, feature->states.end());
    EXPECT_EQ(state->value, "-1");
    EXPECT_NE(state->detail, nullptr) << "the option does not say which size Default draws";
#if !SCFA_PLATFORM_ANDROID // a phone's screen is its own size, 100 %
    EXPECT_STREQ(StartingStateKey("render_scale", DeviceClass::High, false), "-1");
#endif
  }

  /**
   * Each percentage of 3D resolution is stored as itself and sets that share, above 100 % too.
   */
  TEST(
    VisualPresetRegistry,
    ThreeDResolutionGoesFromAThirdToTwice
  )
  {
    const moho::render::Feature* const feature = FindFeature("render_scale");
    ASSERT_NE(feature, nullptr);
    float lowest = 100.0f;
    float highest = 0.0f;
    for (const moho::render::FeatureState& state : feature->states) {
      const float percent = std::stof(state.key);
      if (percent <= 0.0f) {
        continue; // Default and Adaptive
      }
      EXPECT_NEAR(std::stof(state.value), percent / 100.0f, 0.001f) << state.text;
      EXPECT_EQ(state.text, state.key + "%");
      lowest = std::min(lowest, percent);
      highest = std::max(highest, percent);
    }
    EXPECT_EQ(lowest, 33.0f);
    EXPECT_EQ(highest, 200.0f);
  }

  /**
   * Adaptive is one state of 3D resolution. What it holds and how far up it goes are the two rows under it, which offer
   * no state that would turn it off.
   */
  TEST(
    VisualPresetRegistry,
    AdaptiveHoldsAFrameRateUpToAHighestResolution
  )
  {
    const moho::render::Feature* const scale = FindFeature("render_scale");
    const moho::render::Feature* const target = FindFeature("render_scale_fps");
    const moho::render::Feature* const highest = FindFeature("render_scale_highest");
    ASSERT_TRUE(scale != nullptr && target != nullptr && highest != nullptr);
    EXPECT_EQ(scale->states.front().text, "Adaptive");
    EXPECT_EQ(scale->states.front().key, "0"); // what a profile's Automatic was
    EXPECT_EQ(target->after, "render_scale");
    EXPECT_EQ(highest->after, "render_scale_fps");
    EXPECT_EQ(target->states[static_cast<std::size_t>(target->defaultLevel)].key, "60");
    for (const moho::render::FeatureState& state : target->states) {
      EXPECT_GE(std::stof(state.value), 30.0f) << state.text;
    }
    ASSERT_LT(static_cast<std::size_t>(highest->defaultLevel), highest->states.size());
    for (const moho::render::FeatureState& state : highest->states) {
      EXPECT_NEAR(std::stof(state.value), std::stof(state.key) / 100.0f, 0.001f) << state.text;
      EXPECT_TRUE(state.key == "0" || std::stof(state.value) >= 1.0f) << state.text;
    }
    for (const moho::render::Feature* const row : {target, highest}) {
      EXPECT_FALSE(Supported(*row, Api::D3D11)) << row->key; // Adaptive is Default there
      EXPECT_TRUE(Supported(*row, Api::D3D12) && Supported(*row, Api::Vulkan)) << row->key;
    }
  }

  /**
   * Issue #1113: "resolution", "size" and "frame rate" each stand for one thing, and no title says "scale".
   */
  TEST(
    OptionNames,
    EveryFeatureSaysWhatItChanges
  )
  {
    using moho::render::Quantity;
    using moho::render::TitleFault;
    EXPECT_GT(moho::render::Features().size(), 30U);
    for (const moho::render::Feature& feature : moho::render::Features()) {
      EXPECT_EQ(TitleFault(feature.title, feature.quantity), "") << feature.key << ": " << feature.title;
    }
    EXPECT_EQ(FindFeature("render_scale")->quantity, Quantity::Resolution);
    EXPECT_EQ(FindFeature("render_scale_fps")->quantity, Quantity::FrameRate);
    EXPECT_EQ(FindFeature("render_scale_highest")->quantity, Quantity::Resolution);
    EXPECT_EQ(FindFeature("fps_limit")->quantity, Quantity::FrameRate);

    EXPECT_NE(TitleFault("UI scale", Quantity::Size), "");
    EXPECT_NE(TitleFault("Fast scaling", Quantity::Other), "");
    EXPECT_NE(TitleFault("Render scale", Quantity::Resolution), "");
    EXPECT_NE(TitleFault("3D resolution", Quantity::Size), "");
    EXPECT_NE(TitleFault("3D resolution", Quantity::Other), "");
    EXPECT_NE(TitleFault("Interface size", Quantity::Resolution), "");
    EXPECT_NE(TitleFault("Interface resolution and size", Quantity::Resolution), "") << "two settings in one";
    EXPECT_NE(TitleFault("Smoothness", Quantity::FrameRate), "");
    EXPECT_EQ(TitleFault("Grayscale", Quantity::Other), "") << "another word";
  }

  /**
   * A key no state has would quietly leave the registered default, on a Low device the unlimited one.
   */
  TEST(
    VisualPresetRegistry,
    EveryClassStartsOnAStateTheFeatureHas
  )
  {
    for (const char* const key : {"render_scale", "render_scale_highest", "fps_limit"}) {
      const moho::render::Feature* const feature = FindFeature(key);
      ASSERT_NE(feature, nullptr) << key;
      const std::string& registered = feature->states[static_cast<std::size_t>(feature->defaultLevel)].key;
      EXPECT_EQ(registered, StartingStateKey(key, DeviceClass::High, false)) << key;
      EXPECT_EQ(registered, StartingStateKey(key, DeviceClass::Medium, false)) << key;
      for (const char* const low :
           {StartingStateKey(key, DeviceClass::Lowest, true),
            StartingStateKey(key, DeviceClass::Lowest, false),
            StartingStateKey(key, DeviceClass::Low, false)}) {
        bool found = false;
        for (const moho::render::FeatureState& state : feature->states) {
          found = found || state.key == low;
        }
        EXPECT_TRUE(found) << key << " has no state " << low;
      }
    }
  }

  TEST(
    VisualPresetRegistry,
    PropellerWashIsOptInOnDirect3D9Only
  )
  {
    const auto* const wash = FindFeature("water_particle_wakes");
    ASSERT_NE(wash, nullptr);
    EXPECT_EQ(wash->console, "ren_WaterParticleWakes");
    EXPECT_TRUE(wash->numericKeys);
    EXPECT_FALSE(wash->needsRestart);
    ASSERT_EQ(wash->states.size(), 2U);
    EXPECT_EQ(wash->states[0].key, "1");
    EXPECT_EQ(wash->states[0].value, "1");
    EXPECT_EQ(wash->states[1].key, "0");
    EXPECT_EQ(wash->states[1].value, "0");
    for (const auto api : {Api::D3D9, Api::D3D10, Api::D3D11, Api::D3D12, Api::Vulkan}) {
      EXPECT_EQ(Supported(*wash, api), api == Api::D3D9);
    }
    for (const auto preset :
         {VisualPreset::Original, VisualPreset::Balanced, VisualPreset::Enhanced, VisualPreset::High}) {
      EXPECT_EQ(FeaturePresetLevel(*wash, Api::D3D9, preset), 1);
      EXPECT_EQ(PresetStateKey(wash->key, preset), nullptr);
    }
  }

  TEST(
    VisualPresetRegistry,
    FoamAndWakesFollowWaterSimulationAndKeepTheOldLook
  )
  {
    const auto* const sim = FindFeature("water_sim");
    ASSERT_NE(sim, nullptr);
    const auto* const foam = FindFeature("water_sim_foam");
    const auto* const wakes = FindFeature("water_sim_wakes");
    ASSERT_NE(foam, nullptr);
    ASSERT_NE(wakes, nullptr);
    EXPECT_EQ(foam->after, sim->key);
    EXPECT_EQ(wakes->after, foam->key);
    EXPECT_EQ(foam->console, "ren_WaterSimShowFoam");
    EXPECT_EQ(wakes->console, "ren_WaterSimHullWaves");
    for (const auto* feature : {foam, wakes}) {
      ASSERT_TRUE(feature->numericKeys);
      ASSERT_EQ(feature->states.size(), 2U);
      EXPECT_EQ(feature->states[0].key, "1");
      EXPECT_EQ(feature->states[0].value, "1");
      EXPECT_EQ(feature->states[1].key, "0");
      EXPECT_EQ(feature->states[1].value, "0");
      for (const auto api : {Api::D3D9, Api::D3D10, Api::D3D11, Api::D3D12, Api::Vulkan}) {
        EXPECT_EQ(Supported(*feature, api), Supported(*sim, api));
        if (Supported(*sim, api)) {
          for (const auto preset : {VisualPreset::Original, VisualPreset::Balanced, VisualPreset::Enhanced}) {
            EXPECT_EQ(FeaturePresetLevel(*feature, api, preset), 0) << feature->key;
          }
        }
      }
    }
  }

  TEST(
    VisualPresetRegistry,
    HillShadowsAreASwitchOfTheirOwnBesideShadowFiltering
  )
  {
    const auto* const filter = FindFeature("shadow_filtering");
    const auto* const hills = FindFeature("hill_shadows");
    ASSERT_NE(filter, nullptr);
    ASSERT_NE(hills, nullptr);
    EXPECT_EQ(hills->after, filter->key);
    EXPECT_EQ(hills->console, "ren_ShadowHills");
    ASSERT_TRUE(hills->numericKeys);
    ASSERT_EQ(hills->states.size(), 2U);
    EXPECT_EQ(hills->states[0].value, "0");
    EXPECT_EQ(hills->states[1].value, "1");
    // On, as the hills have cast since Shadow Filtering starts at Low; no preset takes the player's choice back.
    EXPECT_EQ(hills->defaultLevel, 1);
    EXPECT_EQ(PresetStateKey("hill_shadows", VisualPreset::Balanced), nullptr);
    for (const auto api : {Api::D3D9, Api::D3D10, Api::D3D11, Api::D3D12, Api::Vulkan}) {
      EXPECT_EQ(Supported(*hills, api), Supported(*filter, api));
    }
    const auto* const occlusion = FindFeature("ambient_occlusion");
    ASSERT_NE(occlusion, nullptr);
    EXPECT_EQ(occlusion->after, hills->key);
  }

  const moho::render::FeatureState& StateOf(
    const char* const key,
    const Api api,
    const VisualPreset preset
  )
  {
    const moho::render::Feature* const feature = FindFeature(key);
    return feature->states[static_cast<std::size_t>(FeaturePresetLevel(*feature, api, preset))];
  }

  /**
   * One row for one thing: rows that another row took in are gone, and the state that stands for each sets the same
   * console variables as the two rows did together.
   */
  TEST(
    VisualPresetRegistry,
    ARowThatTookAnotherInSetsBothSwitches
  )
  {
    for (const char* const gone : {"ray_traced_ao_optin", "ray_water_optin", "dynamic_lights_optin", "hdr_bloom"}) {
      EXPECT_EQ(FindFeature(gone), nullptr) << gone;
      EXPECT_EQ(PresetStateKey(gone, VisualPreset::High), nullptr) << gone;
    }
    struct Row
    {
      const char* key;
      const char* state;
      const char* value;
      const char* also;
      const char* alsoElsewhere; // what every other state of the row runs
      moho::render::StateNeeds needs;
    };
    const Row rows[] = {
      {"ambient_occlusion", "rays", "4", "ren_RayAo 1", "ren_RayAo 0", moho::render::StateNeeds::RayTracing},
      {"water_reflections",
       "2",
       "1",
       "ren_RayWaterReflections 1",
       "ren_RayWaterReflections 0",
       moho::render::StateNeeds::RayTracing},
      {"dynlights_quality",
       "simple",
       "0",
       "ren_DynamicLights 1",
       "ren_DynamicLights 0",
       moho::render::StateNeeds::Compute},
    };
    for (const Row& row : rows) {
      const moho::render::Feature* const feature = FindFeature(row.key);
      ASSERT_NE(feature, nullptr) << row.key;
      bool found = false;
      for (const moho::render::FeatureState& state : feature->states) {
        if (state.key == row.state) {
          found = true;
          EXPECT_EQ(state.value, row.value) << row.key;
          EXPECT_EQ(state.also, row.also) << row.key;
          EXPECT_EQ(state.needs, row.needs) << row.key;
        } else {
          EXPECT_EQ(state.also, row.alsoElsewhere) << row.key << " " << state.key;
          EXPECT_EQ(state.needs, moho::render::StateNeeds::Nothing) << row.key << " " << state.key;
        }
      }
      EXPECT_TRUE(found) << row.key;
    }
    // the levels of the light field keep their numbers beside Simple
    const moho::render::Feature* const lights = FindFeature("dynlights_quality");
    ASSERT_EQ(lights->states.size(), 6U);
    EXPECT_EQ(lights->states[0].key, "off");
    for (std::size_t level = 2; level < lights->states.size(); ++level) {
      EXPECT_EQ(lights->states[level].value, std::to_string(level - 1));
    }
  }

  /**
   * Direct3D 11 traces no rays: the Ultra preset gives it the state before the traced one, as before the rows were
   * joined. Without a device the traced one counts as there.
   */
  TEST(
    VisualPresetRegistry,
    AStateTheRendererLacksGivesTheOneBeforeIt
  )
  {
    EXPECT_EQ(StateOf("ambient_occlusion", Api::D3D11, VisualPreset::High).key, "high");
    EXPECT_EQ(StateOf("water_reflections", Api::D3D11, VisualPreset::High).key, "1");
    for (const Api api : {Api::D3D12, Api::Vulkan}) {
      EXPECT_EQ(StateOf("ambient_occlusion", api, VisualPreset::High).key, "rays");
      EXPECT_EQ(StateOf("water_reflections", api, VisualPreset::High).key, "2");
    }
    for (const Api api : {Api::D3D11, Api::D3D12, Api::Vulkan}) {
      EXPECT_EQ(StateOf("ambient_occlusion", api, VisualPreset::Balanced).key, "0");
      EXPECT_EQ(StateOf("water_reflections", api, VisualPreset::Enhanced).key, "1");
      EXPECT_EQ(StateOf("dynlights_quality", api, VisualPreset::High).key, "high");
    }
  }

  /**
   * The exposure row is the player's own: it starts at the map's brightness, and no preset moves it.
   */
  TEST(
    VisualPresetRegistry,
    TheExposureRowStartsAtNormalAndNoPresetSetsIt
  )
  {
    const moho::render::Feature* const exposure = FindFeature("hdr_exposure_level");
    ASSERT_NE(exposure, nullptr);
    EXPECT_EQ(exposure->console, "ren_HdrExposure");
    ASSERT_LT(static_cast<std::size_t>(exposure->defaultLevel), exposure->states.size());
    EXPECT_EQ(exposure->states[static_cast<std::size_t>(exposure->defaultLevel)].value, "1");
    for (std::size_t level = 1; level < exposure->states.size(); ++level) {
      EXPECT_LT(std::stof(exposure->states[level].value), std::stof(exposure->states[level - 1].value));
    }
    for (const auto preset :
         {VisualPreset::Original, VisualPreset::Balanced, VisualPreset::Enhanced, VisualPreset::High}) {
      EXPECT_EQ(PresetStateKey("hdr_exposure_level", preset), nullptr);
    }
    EXPECT_FALSE(Supported(*exposure, Api::D3D9));
    EXPECT_TRUE(Supported(*exposure, Api::D3D12));
  }

  TEST(
    VisualPresetRegistry,
    ThePresetEntryAndTheWaterSimulationAreListed
  )
  {
    const moho::render::Feature* const preset = FindFeature("scfa_visual_preset");
    ASSERT_NE(preset, nullptr);
    EXPECT_TRUE(preset->visualPreset);
    EXPECT_TRUE(preset->console.empty());
    const moho::render::Feature* const waterSim = FindFeature("water_sim");
    ASSERT_NE(waterSim, nullptr);
    EXPECT_EQ(waterSim->console, "ren_WaterSim");
    EXPECT_FALSE(Supported(*waterSim, Api::D3D9));
    EXPECT_TRUE(Supported(*waterSim, Api::Vulkan));
  }

  /**
   * Medium, what a phone starts on, may use Fast enlarging: a pass of the preset that rules it out costs a phone much
   * of its frame rate, as the colour grade did for a while.
   */
  TEST(
    VisualPresetRegistry,
    MediumLeavesFastScalingOn
  )
  {
    const auto value = [](const char* const key) {
      const moho::render::Feature* const feature = FindFeature(key);
      const char* const want = PresetStateKey(key, VisualPreset::Balanced);
      if (feature != nullptr && want != nullptr) {
        for (const moho::render::FeatureState& state : feature->states) {
          if (state.key == want) {
            return static_cast<float>(std::atof(state.value.c_str()));
          }
        }
      }
      ADD_FAILURE() << key;
      return -1.0f;
    };
    EXPECT_TRUE(
      scfa::gal::CanUseFastScale(
        true, static_cast<int>(value("taa")), static_cast<int>(value("fxaa_on")), value("sharpen_level"), 0.6f
      )
    );
  }
} // namespace
