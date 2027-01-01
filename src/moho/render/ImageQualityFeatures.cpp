// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the Options > Video entries of the image-quality features (anti-aliasing,
// sharpening, colour grading, the wide glow, texture filtering and the render scale) in the render feature registry
// (RenderFeatures.h), and of the scene effects upstream added as Lua blocks of options.lua: temporal anti-aliasing,
// sun shafts and height fog, and bounce light by ray.
//
// They are registered from one function so that their order is fixed: each entry is listed after the one it names in
// `after`. Every one keeps the option key it had as a Lua block of options.lua, with the same state keys (numbers), so
// a saved profile still selects the same state; the state's `value` is what the console variable takes (ren_Sharpen is
// a strength, ren_TextureAnisotropy a number of samples, not the index of the state).

#include <algorithm>
#include <string_view>

#include "moho/render/DeviceClass.h"
#include "moho/render/RenderFeatures.h"
#include "moho/render/RenderScale.h"

namespace moho::render
{
  namespace
  {
    void SupportOn(
      Feature& feature,
      const bool d3d11,
      const bool d3d12,
      const bool vulkan,
      const char* const reasonWhenNot = ""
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
      set(Api::D3D11, d3d11);
      set(Api::D3D12, d3d12);
      set(Api::Vulkan, vulkan);
    }

    const bool gRegistered = [] {
      {
        Feature feature;
        feature.key = "fxaa_on";
        feature.title = "Fast anti-aliasing (FXAA, SMAA)";
        feature.tip =
          "Smooths jagged edges in each frame by itself. FXAA is fast and soft; SMAA keeps thin lines such as wires "
          "and antennas sharper. While temporal anti-aliasing (TAA) is on, that smooths the edges instead. The "
          "interface and the strategic icons are not touched.";
        feature.console = "ren_Fxaa";
        feature.after = "antialiasing";
        feature.numericKeys = true;
        feature.states = {{"<LOC _Off>", "0", "0"}, {"FXAA", "1", "1"}, {"SMAA", "2", "2"}};
        feature.defaultLevel = 1;
        SupportOn(feature, true, true, true);
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "sharpen_level";
        feature.title = "Sharpening";
        feature.tip = "Brings back edge and texture detail that anti-aliasing and scaling soften.";
        feature.console = "ren_Sharpen";
        feature.after = "fxaa_on";
        feature.numericKeys = true;
        feature.states = {
          {"<LOC _Off>", "0", "0"},
          {"<LOC _Low>", "1", "0.25"},
          {"<LOC _Medium>", "2", "0.5"},
          {"<LOC _High>", "3", "1"}
        };
        feature.defaultLevel = 2;
        SupportOn(feature, true, true, true);
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "grade_on";
        feature.title = "Colour grading";
        feature.tip = "On: livelier dull colours and slightly deeper contrast; team colours stay as they are. Film: "
                      "calmer colours like a photograph, softest near black and white.";
        feature.console = "ren_Grade";
        feature.after = "sharpen_level";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}, {"Film", "2", "2"}};
        feature.defaultLevel = 0;
        SupportOn(feature, true, true, true);
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "bloom_wide_level";
        feature.title = "Wide glow";
        feature.tip =
          "A soft, wide halo around lights, explosions and shields, added to the bloom. With HDR lighting on, "
          "everything brighter than white glows too. Needs Bloom Render.";
        feature.console = "ren_BloomWide";
        feature.after = "grade_on";
        feature.numericKeys = true;
        feature.states = {{"<LOC _Off>", "0", "0"}, {"Normal", "1", "1"}, {"Strong", "2", "2"}};
        feature.defaultLevel = 0;
        SupportOn(feature, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "texture_anisotropy";
        feature.title = "Texture filtering";
        feature.tip =
          "Keeps ground and unit textures sharp when seen at a slant (anisotropic filtering). Applies at once.";
        feature.console = "ren_TextureAnisotropy";
        feature.after = "texture_level";
        feature.numericKeys = true;
        feature.states = {{"Trilinear", "0", "0"}, {"4x", "1", "4"}, {"8x", "2", "8"}, {"16x", "3", "16"}};
        feature.defaultLevel = 2;
        SupportOn(feature, true, true, true);
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "render_scale";
        feature.title = "3D resolution";
        feature.quantity = Quantity::Resolution;
        feature.tip =
          "The pixels of the 3D world, as a share of the window's width and height. The interface and text stay sharp "
          "at every size. Adaptive goes by the frame time: it draws less while the graphics card is too slow for the "
          "Target frame rate, down to 960x540 pixels, or 33% on a 4K display, and more again when it has time to "
          "spare, "
          "up to the Highest 3D resolution; "
          "on Direct3D 11 it is Default. Default takes 75% of each side, but at least 1920x1080, and the whole window "
          "where it is smaller. Below 100% the picture is rebuilt from the last frames with temporal anti-aliasing "
          "on, otherwise it is enlarged by a sharp filter. Above 100% the world is drawn larger and shrunk to the "
          "window: smoother edges and finer detail, but 200% is four times the work for the graphics card. Render "
          "only, never affects the game. Takes effect at once.";
        feature.console = "ren_RenderScale";
        feature.numericKeys = true;
        feature.after = "texture_anisotropy";
        feature.states = {
          {"Adaptive", "0", "0"},
          {"Default", "-1", "-1", &REN_DefaultPictureText},
          {"200%", "200", "2"},
          {"150%", "150", "1.5"},
          {"125%", "125", "1.25"},
          {"100%", "100", "1"},
          {"85%", "85", "0.85"},
          {"75%", "75", "0.75"},
          {"67%", "67", "0.67"},
          {"50%", "50", "0.5"},
          {"33%", "33", "0.33"}
        };
        // DeviceClass.cpp names the default, for every class.
        const std::string_view start = StartingStateKey(feature.key, DeviceClass::High, false);
        feature.defaultLevel =
          static_cast<int>(std::ranges::find(feature.states, start, &FeatureState::key) - feature.states.begin());
        SupportOn(feature, true, true, true);
        RegisterFeature(feature);
      }
      {
        // Added in our engine implementation: what Adaptive holds (DynamicResolution.cpp), listed right under the 3D
        // resolution row it belongs to, as the next one.
        Feature feature;
        feature.key = "render_scale_fps";
        feature.title = "Target frame rate";
        feature.quantity = Quantity::FrameRate;
        feature.tip =
          "The frame rate that 3D resolution holds on Adaptive: while the graphics card is too slow for it, the 3D "
          "world is drawn at a lower resolution. Spare time gives more frames than that, up to the Frame rate limit, "
          "which is never passed. Without Adaptive this changes nothing.";
        feature.console = "ren_RenderScaleFps";
        feature.numericKeys = true;
        feature.after = "render_scale";
        feature.states = {
          {"30 fps", "30", "30"},
          {"60 fps", "60", "60"},
          {"90 fps", "90", "90"},
          {"120 fps", "120", "120"},
          {"144 fps", "144", "144"}
        };
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "render_scale_highest";
        feature.title = "Highest 3D resolution";
        feature.quantity = Quantity::Resolution;
        feature.tip =
          "How far up 3D resolution goes on Adaptive. Above 100% the world is drawn larger and shrunk to the window, "
          "for smoother edges and finer detail, but only while the graphics card holds the Frame rate limit at 100%, "
          "and never with an unlimited frame rate. Automatic takes the size that leaves about 1.5 million pixels, for "
          "phones and weak graphics chips. Without Adaptive this changes nothing.";
        feature.console = "ren_RenderScaleHighest";
        feature.numericKeys = true;
        feature.after = "render_scale_fps";
        feature.states = {
          {"Automatic", "0", "0"},
          {"100%", "100", "1"},
          {"125%", "125", "1.25"},
          {"150%", "150", "1.5"},
          {"200%", "200", "2"}
        };
        // DeviceClass.cpp names the default, for every class.
        const std::string_view start = StartingStateKey(feature.key, DeviceClass::High, false);
        feature.defaultLevel =
          static_cast<int>(std::ranges::find(feature.states, start, &FeatureState::key) - feature.states.begin());
        SupportOn(feature, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      // Registered last of the anti-aliasing group: each entry that names `fxaa_on` goes right after it, so this one
      // does too, ahead of sharpening and the grade, which were placed before it.
      {
        Feature feature;
        feature.key = "taa";
        feature.title = "Temporal anti-aliasing (TAA)";
        feature.tip =
          "Smooths edges and stops thin lines and far detail from crawling, by blending each frame with the "
          "last ones. Replaces FXAA while on.";
        feature.console = "ren_Taa";
        feature.after = "fxaa_on";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "splat_stack";
        feature.title = "Fewer piled-up scorch marks";
        feature.tip = "A unit under fire gets a scorch mark on the ground for every hit, which piles up into a black "
                      "patch under it. On: at most three are drawn over one another at a spot.";
        feature.console = "ren_SplatStack";
        feature.after = "splat_budget_tier";
        feature.numericKeys = true;
        feature.states = {{"<LOC _Off>", "0", "0"}, {"<LOC _On>", "3", "3"}};
        feature.defaultLevel = 0;
        feature.apis[static_cast<int>(Api::D3D9)].supported = true;
        SupportOn(feature, true, true, true);
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "atmosphere";
        feature.title = "Sun shafts and height fog";
        feature.tip = "A light haze over the low ground and water, lit by the sun, darker where hills shade it. Far "
                      "land fades towards the sky near the horizon, but not in the map overview. Never thick enough to "
                      "hide units.";
        feature.console = "ren_Atmosphere";
        feature.after = "dynlights_quality";
        feature.numericKeys = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      {
        Feature feature;
        feature.key = "ray_bounce_optin";
        feature.title = "Ray-traced bounce light";
        feature.tip = "Light bounces once off the ground, cliffs and buildings onto what "
                      "stands next to them, in their own colour.";
        feature.console = "ren_RayBounce";
        feature.after = "ambient_occlusion";
        feature.numericKeys = true;
        feature.needsRayTracing = true;
        feature.states = {{"<LOC _On>", "1", "1"}, {"<LOC _Off>", "0", "0"}};
        feature.defaultLevel = 1;
        SupportOn(feature, false, true, true, "needs Direct3D 12 or Vulkan");
        RegisterFeature(feature);
      }
      return true;
    }();
  } // namespace
} // namespace moho::render
