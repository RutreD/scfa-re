// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #553): see VisualPreset.h.

#include "moho/render/VisualPreset.h"

#include <cstdio>
#include <iterator>

namespace moho::render
{
  namespace
  {
    /**
     * The features the presets set, with the state key of Original, of Balanced and of High. Enhanced leaves each at
     * the default it registers for the running API. High turns every addition on at its best look, short of the two
     * costliest levels (the 4096 shadow map, every light of Ultra dynamic lights). Balanced stays as close to the
     * shipped look as it can and keeps only what makes that look cleaner without changing it (anti-aliasing,
     * sharpening, 4x texture filtering, the half-size water reflection, shadows that stop at hills) and the plain
     * colour grade, which comes with the sharpening's pass and keeps the ground from looking grey; it turns off what
     * changes the look or costs the most: the film grade (High), ambient occlusion, the wave simulation, the water's
     * screen-space reflections, caustics and detail, the near shadow cascades, soft particles and the opt-in effects.
     */
    struct PresetChoice
    {
      std::string_view key;
      const char* original;
      const char* balanced;
      const char* high;
    };

    constexpr PresetChoice kChoices[] = {
      {"ambient_occlusion", "0", "0", "rays"}, // High where the graphics card traces no rays
      {"water_sim", "0", "0", "1"},
      // Dormant when water_sim is off. Turning it on alone still gives the full effect on an older profile.
      {"water_sim_foam", "1", "1", "1"},
      {"water_sim_wakes", "1", "1", "1"},
      {"water_quality", "0", "1", "3"},
      {"water_reflections", "0", "0", "2"}, // Standard where it traces none
      {"water_caustics", "0", "0", "3"},
      {"water_detail", "0", "0", "1"},
      {"modern_lighting", "0", "0", "1"},
      {"hdr_auto_exposure", "0", "0", "1"},
      {"shadow_cascades", "0", "0", "3"},
      {"shadow_filtering", "off", "low", "high"},
      {"fxaa_on", "0", "1", "0"},
      {"sharpen_level", "0", "1", "2"},
      {"grade_on", "0", "1", "2"},
      {"texture_anisotropy", "0", "1", "3"},
      {"soft_particles", "off", "off", "high"},
      {"taa", "0", "0", "1"},
      {"atmosphere", "0", "0", "1"},
      {"bloom_wide_level", "0", "0", "1"},
      {"dynlights_quality", "off", "off", "high"},
      {"ray_bounce_optin", "0", "0", "1"},
      {"splat_stack", "0", "0", "3"},
      {"grass_tufts", "0", "0", "1"},
      {"wreck_glow", "0", "0", "1"},
      {"hit_marks", "0", "0", "1"},
      {"shield_ripples", "0", "0", "1"},
      {"unit_wet", "0", "0", "1"},
      {"sun_disc", "0", "0", "1"},
      {"ground_relief", "0", "0", "1"},
      // On wherever the player has not asked for the shipped picture: it shows what the ground hides and changes
      // nothing that was visible before.
      {"hidden_units", "off", "silhouette", "silhouette"},
      {"far_trees", "0", "1", "1"}, // the original drops whole forests at one step of the zoom
    };

    const PresetChoice* FindChoice(
      const std::string_view key
    ) noexcept
    {
      for (const PresetChoice& choice : kChoices) {
        if (choice.key == key) {
          return &choice;
        }
      }
      return nullptr;
    }
  } // namespace

  const char* VisualPresetKey(
    const VisualPreset preset
  ) noexcept
  {
    switch (preset) {
    case VisualPreset::Original:
      return "original";
    case VisualPreset::Balanced:
      return "balanced";
    case VisualPreset::Enhanced:
      return "enhanced";
    case VisualPreset::High:
      return "high";
    default:
      return "custom";
    }
  }

  GpuVerdict ClassifyGpu(
    const GpuFacts& facts,
    const int forced
  )
  {
    GpuVerdict verdict;
    if (forced >= 0) {
      verdict.lowPower = forced != 0;
      verdict.reason = "ren_LowPowerGpu";
      return verdict;
    }
    if (!facts.known) {
      return verdict;
    }
    if (facts.software) {
      verdict.lowPower = true;
      verdict.reason = "the processor draws, no graphics card has a driver";
      return verdict;
    }
    if (facts.integrated) {
      verdict.lowPower = true;
      verdict.reason = "integrated";
      return verdict;
    }
    if (facts.battery) {
      verdict.lowPower = true;
      verdict.reason = "battery";
      return verdict;
    }
    if (facts.dedicatedVideoMemory != 0U && facts.dedicatedVideoMemory < kLowPowerDedicatedMemory) {
      char text[64]{};
      std::snprintf(
        text,
        sizeof(text),
        "%llu MiB of video memory",
        static_cast<unsigned long long>(facts.dedicatedVideoMemory >> 20U)
      );
      verdict.lowPower = true;
      verdict.reason = text;
    }
    return verdict;
  }

  const char* PresetStateKey(
    const std::string_view featureKey,
    const VisualPreset preset
  ) noexcept
  {
    const PresetChoice* const choice = FindChoice(featureKey);
    if (choice == nullptr) {
      return nullptr;
    }
    switch (preset) {
    case VisualPreset::Original:
      return choice->original;
    case VisualPreset::Balanced:
      return choice->balanced;
    case VisualPreset::High:
      return choice->high;
    default:
      return nullptr;
    }
  }

  bool InVisualPresets(
    const std::string_view featureKey
  ) noexcept
  {
    return FindChoice(featureKey) != nullptr;
  }

  std::size_t VisualPresetFeatureCount() noexcept
  {
    return std::size(kChoices);
  }

  std::string_view VisualPresetFeatureKey(
    const std::size_t index
  ) noexcept
  {
    return index < std::size(kChoices) ? kChoices[index].key : std::string_view();
  }

  VisualPreset MatchVisualPreset(
    const PresetMatchEntry* const entries,
    const std::size_t count
  )
  {
    constexpr VisualPreset kOrder[] = {
      VisualPreset::Enhanced, VisualPreset::High, VisualPreset::Balanced, VisualPreset::Original
    };
    for (const VisualPreset preset : kOrder) {
      bool all = true;
      for (std::size_t i = 0; i < count && all; ++i) {
        const PresetMatchEntry& entry = entries[i];
        const std::string& want = preset == VisualPreset::Original ? entry.original
          : preset == VisualPreset::Balanced                       ? entry.balanced
          : preset == VisualPreset::High                           ? entry.high
                                                                   : entry.enhanced;
        all = entry.held == want;
      }
      if (all) {
        return preset;
      }
    }
    return VisualPreset::Custom;
  }
} // namespace moho::render
