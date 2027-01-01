// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/ParticleLowRes.h"
#include "platform/EnvNames.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/DepthStencilTarget.hpp"
#include "scfa/gal/DepthStencilTargetContext.hpp"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/RenderTargetContext.hpp"
#include "scfa/gal/Head.hpp"
#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleLowResChoice.h"
#include "moho/particles/ParticleRenderBuckets.h"
#include "moho/render/CRenFrame.h"
#include "moho/render/RenderFeatures.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DDeviceResources.h"
#include "moho/render/d3d/ShaderVar.h"

namespace moho
{
  int ren_ParticleLowRes = 1;
  float ren_ParticleLowResSize = 320.0f;
  float ren_ParticleLowResMinMpix = 150.0f;
  float ren_ParticleLowResMinOverdraw = 14.0f;
  float ren_ParticleLowResMinViewport = 5.0f;
  int ren_ParticleLowResAhead = 1;
  int ren_SoftParticles = 1;
  float ren_SoftParticleScale = 1.0f;
  float ren_ParticleDiscard = -1.0f;

  namespace
  {
    TConVar<int> gTConVar_ren_ParticleLowRes(
      "ren_ParticleLowRes",
      "Draw the large soft particles (explosions, smoke, fire: quads of ren_ParticleLowResSize pixels and more) into a "
      "lower-resolution "
      "target and composite it onto the scene, which cuts the blend and fill cost of big explosions. 0 off, 1 half "
      "resolution, 2 quarter "
      "resolution. The default is 1; Options, Video has the same setting. Direct3D 11, 12 and Vulkan only. The "
      "environment variable SCFA_PARTICLE_LOWRES overrides it.",
      &ren_ParticleLowRes
    );

    TConVar<float> gTConVar_ren_ParticleLowResSize(
      "ren_ParticleLowResSize",
      "The side, in pixels at full resolution, of a square particle quad from which ren_ParticleLowRes draws it at the "
      "lower resolution.",
      &ren_ParticleLowResSize
    );

    /**
     * The Options > Video entry (render features registry): Full / Half / Quarter resolution are ren_ParticleLowRes 0,
     * 1, 2. Live, no restart: the particle effect is patched whenever it loads on the Direct3D 10 effect dialect, the
     * console variable only decides whether the passes run.
     */
    const bool gRegisteredFeature = [] {
      using render::Api;
      render::Feature feature;
      feature.key = "particle_quality";
      feature.after = "ambient_occlusion"; // Options > Video lists the render features in one chain
      feature.title = "Large Particle Quality";
      feature.tip = "Big explosions (nukes, experimentals, smoke and fire clouds) are drawn from the same particles, "
                    "but the biggest ones into a smaller "
                    "image that is blended onto the scene, which is much cheaper for the graphics card. Half "
                    "resolution looks like full; Quarter resolution is "
                    "for slower cards. Render only, never affects the game.";
      feature.console = "ren_ParticleLowRes";
      feature.states = {{"Full resolution", "full"}, {"Half resolution", "half"}, {"Quarter resolution", "quarter"}};
      feature.defaultLevel = 1;
      feature.apis[static_cast<int>(Api::D3D10)].reason = "the Direct3D 10 renderer does not start";
      feature.apis[static_cast<int>(Api::D3D11)].supported = true;
      feature.apis[static_cast<int>(Api::D3D12)].supported = true;
      feature.apis[static_cast<int>(Api::Vulkan)].supported = true;
      feature.apply = [](const int level) {
        ren_ParticleLowRes = level;
      };
      render::RegisterFeature(feature);
      return true;
    }();

    TConVar<int> gTConVar_ren_SoftParticles(
      "ren_SoftParticles",
      "Soft particles: ADD, ALPHABLEND and PREMODALPHA particles fade out where they meet terrain, units or water "
      "instead of showing a hard cut line, "
      "by the distance between the particle and the scene depth behind it. 0 off, 1 low (narrow fade), 2 high (wide "
      "fade). The default is 1; Options, "
      "Video has the same setting. Direct3D 11, 12 and Vulkan only. The environment variable SCFA_SOFT_PARTICLES "
      "overrides it.",
      &ren_SoftParticles
    );

    TConVar<float> gTConVar_ren_SoftParticleScale(
      "ren_SoftParticleScale",
      "Multiplies the soft-edge distance of the ren_SoftParticles level (1 = the level's own distance in world units; "
      "SCFA_SOFT_PARTICLE_SCALE overrides it).",
      &ren_SoftParticleScale
    );

    TConVar<float> gTConVar_ren_ParticleDiscard(
      "ren_ParticleDiscard",
      "ADD, ALPHABLEND and PREMODALPHA particle texels fainter than this (0 to 1) are skipped instead of blended, "
      "which saves the fill of a smoke quad's empty corners and rim. -1 (the default): just under 1/255 while "
      "Soft Particles or Large Particle Quality has the effect patched anyway; above 0: always, patching "
      "particle.fx by itself; 0: never. Direct3D 11, 12 and Vulkan.",
      &ren_ParticleDiscard
    );

    /**
     * Added in our engine implementation: SoftParams.z from ren_ParticleDiscard; auto (-1) is just under 1/255,
     * which only reaches a patched effect (the variable exists only there).
     */
    float DiscardStrength() noexcept
    {
      return ren_ParticleDiscard < 0.0f ? 0.0039f : std::min(ren_ParticleDiscard, 1.0f);
    }

    /**
     * The soft edge of each ren_SoftParticles level (0 is off): a part of the particle's half size, up to a distance in
     * world units along the view axis.
     */
    constexpr float kSoftDistance[3] = {0.0f, 1.0f, 3.0f};
    constexpr float kSoftSizePart[3] = {0.0f, 0.25f, 0.5f};

    /**
     * Options > Video: Off / Low / High are ren_SoftParticles 0, 1, 2. Live; the patched particle effect carries the
     * shaders whatever the level, the level decides whether the scene depth is copied and bound for the particle pass
     * and how wide the fade is.
     */
    const bool gRegisteredSoftFeature = [] {
      using render::Api;
      render::Feature feature;
      feature.key = "soft_particles";
      feature.after = "particle_quality";
      feature.title = "Soft Particles";
      feature.tip = "Smoke, fire and explosion particles fade out where they touch the ground, units or water instead "
                    "of showing a hard line where the "
                    "flat particle cuts into the surface. High fades over a wider distance. Cheap for the graphics "
                    "card. Render only, never affects the game.";
      feature.console = "ren_SoftParticles";
      feature.states = {{"Off", "off"}, {"Low", "low"}, {"High", "high"}};
      feature.defaultLevel = 1;
      feature.apis[static_cast<int>(Api::D3D10)].reason = "the Direct3D 10 renderer does not start";
      feature.apis[static_cast<int>(Api::D3D11)].supported = true;
      feature.apis[static_cast<int>(Api::D3D12)].supported = true;
      feature.apis[static_cast<int>(Api::Vulkan)].supported = true;
      feature.apply = [](const int level) {
        ren_SoftParticles = level;
      };
      render::RegisterFeature(feature);
      return true;
    }();

    TConVar<float> gTConVar_ren_ParticleLowResMinMpix(
      "ren_ParticleLowResMinMpix",
      "Millions of pixels of large particle quads (overdraw included) that one particle bucket must be estimated "
      "to cover before ren_ParticleLowRes "
      "takes over for it: below that the extra passes cost more than they save. 0 uses the low-resolution path "
      "whenever there is a large quad (and ren_ParticleLowResMinOverdraw 0).",
      &ren_ParticleLowResMinMpix
    );

    TConVar<float> gTConVar_ren_ParticleLowResMinViewport(
      "ren_ParticleLowResMinViewport",
      "Millions of pixels the viewport must have before ren_ParticleLowRes takes over for any bucket (1600x900 is "
      "1.44, "
      "2560x1440 3.7, 3840x2160 8.3). Below that the fill of the biggest explosion costs less than the extra passes on "
      "the cards measured (RX 7900 XTX). 0 = no such condition; the environment variable "
      "SCFA_PARTICLE_LOWRES_MINVIEWPORT overrides it.",
      &ren_ParticleLowResMinViewport
    );

    TConVar<float> gTConVar_ren_ParticleLowResMinOverdraw(
      "ren_ParticleLowResMinOverdraw",
      "How many times the large quads of one particle bucket must cover the screen rectangle they lie in (their "
      "pixels divided by the rectangle's area) before ren_ParticleLowRes takes over for it. The composite costs by the "
      "rectangle, the fill it saves by the overdraw, so the same explosion pays at a high resolution and loses at a "
      "low "
      "one. 0 = no such condition.",
      &ren_ParticleLowResMinOverdraw
    );

    TConVar<int> gTConVar_ren_ParticleLowResAhead(
      "ren_ParticleLowResAhead",
      "Which particle buckets ren_ParticleLowRes takes is worked out before the particles are drawn, so all the others "
      "are drawn gathered, merged and trimmed (ren_ParticleBatch, ren_ParticleMerge, ren_ParticleTrim) on a large view "
      "too. The picture stays the same. 1 (the default); 0 draws every bucket it might take buffer by buffer.",
      &ren_ParticleLowResAhead
    );

    [[nodiscard]] bool EnvironmentValue(
      const char* const name,
      double& value
    )
    {
      char text[32] = {};
      std::size_t length = 0U;
      if (::getenv_s(&length, text, sizeof(text), name) != 0 || length == 0U) {
        return false;
      }
      value = std::atof(text);
      return true;
    }

    /**
     * The effect variables of the patched particle.fx (ParticleEffectPatch.cpp).
     */
    struct Variables
    {
      ShaderVar params;
      ShaderVar target;
      ShaderVar view;
      ShaderVar scene;
      ShaderVar ratio;
      ShaderVar quad;
      ShaderVar rect;
      ShaderVar accum;
      ShaderVar depth;
      ShaderVar sceneDepth;
      ShaderVar soft;
      ShaderVar flash;
    };

    Variables& GetVariables()
    {
      static Variables variables;
      static const bool registered = [] {
        RegisterShaderVar("LRParams", &variables.params, "particle");
        RegisterShaderVar("LRTarget", &variables.target, "particle");
        RegisterShaderVar("LRView", &variables.view, "particle");
        RegisterShaderVar("LRScene", &variables.scene, "particle");
        RegisterShaderVar("LRRatio", &variables.ratio, "particle");
        RegisterShaderVar("LRQuad", &variables.quad, "particle");
        RegisterShaderVar("LRRect", &variables.rect, "particle");
        RegisterShaderVar("LRAccumTexture", &variables.accum, "particle");
        RegisterShaderVar("LRDepthTexture", &variables.depth, "particle");
        RegisterShaderVar("LRSceneDepthTexture", &variables.sceneDepth, "particle");
        RegisterShaderVar("SoftParams", &variables.soft, "particle");
        RegisterShaderVar("FlashParams", &variables.flash, "particle");
        return true;
      }();
      static_cast<void>(registered);
      return variables;
    }

    void SetVector(
      ShaderVar& variable,
      const float x,
      const float y,
      const float z,
      const float w
    )
    {
      if (variable.Exists()) {
        const float values[4] = {x, y, z, w};
        variable.mEffectVariable->SetVector(values);
      }
    }

    struct State
    {
      scfa::gal::Device* device = nullptr;
      std::shared_ptr<scfa::gal::RenderTarget> accum; // premultiplied colour, coverage in alpha
      std::shared_ptr<scfa::gal::DepthStencilTarget>
        depth; // the downsampled scene depth (also the depth buffer of the accumulation passes)
      std::shared_ptr<scfa::gal::DepthStencilTarget>
        sceneCopy; // a sampled copy of the scene depth, made once per RenderEffects call
      std::uint32_t sceneCopyWidth = 0U;
      std::uint32_t sceneCopyHeight = 0U;
      std::uint32_t sceneCopyFormat = 0U;
      bool copyFailed = false;
      bool sceneCopyFresh = false;                    // sceneCopy holds the scene depth of this RenderEffects call
      std::weak_ptr<scfa::gal::Effect> checkedEffect; // the effect whose techniques were looked up last
      bool checkedOk = false;                         // and whether it has the passes of the patch
      std::uint32_t lowWidth = 0U;
      std::uint32_t lowHeight = 0U;
      std::uint32_t accumFormat = 0U;
      std::uint32_t scale = 0U;
      CRenFrame lowQuad;   // a full-screen quad of the low-resolution size
      CRenFrame sceneQuad; // and of the scene target's
      float lowQuadWidth = 0.0f;
      float lowQuadHeight = 0.0f;
      float sceneQuadWidth = 0.0f;
      float sceneQuadHeight = 0.0f;
      float compositeRect[4] = {}; // the scene pixels the next composite covers: left, top, right, bottom

      // One RenderEffects call.
      bool active = false;    // the soft particles, the low-resolution path, or both are running
      bool lowActive = false; // the low-resolution path is
      bool softActive =
        false; // the soft particles are (the scene depth is bound once the first soft bucket asks, EnsureSoftDepth)
      bool softBound = false; // the scene depth copy is bound to the particle effect for the rest of the call
      float softDistance = 0.0f;
      bool depthReady = false;
      bool depthOk = false;
      int currentMode = 0; // LRParams.x as last set
      scfa::gal::OutputContext saved;
      D3DVIEWPORT9 savedViewport{};
      std::uint32_t sceneWidth = 0U;
      std::uint32_t sceneHeight = 0U;
      LargeQuadGate gate; // scale: projection scale times half the viewport: a quad of half size s at depth d is
                          // 2*s*scale/d pixels wide
      std::optional<scfa::gal::RenderProfileScope> accumScope; // SCFA_GPU_PROFILE: the accumulation draws of a run
      std::uint32_t runs = 0U;
      bool ahead = false; // TakesBucket was asked for the buckets of this call, and `taken` are those it said yes to
      std::vector<std::pair<const SParticleRenderBucket*, LargeQuadStats>> taken;
      /**
       * SCFA_PARTICLE_LOWRES_DEBUG: what this call found and took (large quads' pixels by the estimate, composite
       * rectangles).
       */
      float callLargePixels = 0.0f;
      float callRectPixels = 0.0f;
      std::uint32_t callBuckets = 0U;
      std::uint32_t frames = 0U;
      std::uint32_t totalRuns = 0U;
    };

    State& GetState()
    {
      static State* const state = new State(); // never destroyed: its resources belong to a device that is gone by then
      return *state;
    }

    [[nodiscard]] bool Debugging()
    {
      static const bool debugging = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("PARTICLE_LOWRES_DEBUG"), value) && value != 0.0;
      }();
      return debugging;
    }

    [[nodiscard]] int Mode()
    {
      static const int envMode = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("PARTICLE_LOWRES"), value) ? static_cast<int>(value) : -1;
      }();
      return envMode >= 0 ? envMode : ren_ParticleLowRes;
    }

    [[nodiscard]] float SizeSetting()
    {
      static const float envSize = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("PARTICLE_LOWRES_SIZE"), value) ? static_cast<float>(value) : -1.0f;
      }();
      return envSize > 0.0f ? envSize : ren_ParticleLowResSize;
    }

    /**
     * Muzzle flashes (small, short-lived billboards) are pulled toward the camera by this fraction of their half size.
     */
    [[nodiscard]] float FlashPull()
    {
      static const float pull = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("FLASH_PULL"), value) ? std::max(static_cast<float>(value), 0.0f) : 0.9f;
      }();
      return pull;
    }

    /**
     * The largest half size (world units) and the longest lifetime (game ticks) of a particle that is pulled.
     */
    constexpr float kFlashHalfSize = 2.5f;
    constexpr float kFlashLifetimeTicks = 6.0f;

    /**
     * Millions of pixels the viewport needs before the low-resolution path runs at all.
     */
    [[nodiscard]] float MinViewportMpix()
    {
      static const float envViewport = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("PARTICLE_LOWRES_MINVIEWPORT"), value) ? static_cast<float>(value) : -1.0f;
      }();
      return envViewport >= 0.0f ? envViewport : ren_ParticleLowResMinViewport;
    }

    /**
     * Begin calls so far, and the call before which the per-particle estimate is still wanted (EstimateWanted).
     */
    std::uint64_t sBeginCalls = 0U;
    std::uint64_t sEstimateWantedUntil = 0U;
    bool sEstimateReleased = true;

    /**
     * The soft particles level, 0 to 2.
     */
    [[nodiscard]] int SoftLevel()
    {
      static const int envLevel = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("SOFT_PARTICLES"), value) ? static_cast<int>(value) : -1;
      }();
      return std::clamp(envLevel >= 0 ? envLevel : ren_SoftParticles, 0, 2);
    }

    /**
     * The longest soft edge in world units (0: off).
     */
    [[nodiscard]] float SoftDistance()
    {
      static const float envScale = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("SOFT_PARTICLE_SCALE"), value) ? static_cast<float>(value) : -1.0f;
      }();
      const float scale = envScale >= 0.0f ? envScale : ren_SoftParticleScale;
      return kSoftDistance[SoftLevel()] * std::max(scale, 0.0f);
    }

    /**
     * The effect patch (PatchWanted / ApplyLive): the viewport the low-resolution path could use. Until a particle pass
     * has measured the viewport it draws into, the back buffer's size stands in (a head of the device context; unknown
     * counts as big enough, which patches, as before); after that the viewports of the last 600 passes decide, so a
     * second, smaller view does not drop the patch and a resize to a big window takes it again.
     */
    bool sViewportMeasured = false;
    std::uint64_t sBigViewportUntil = 0U;
    /**
     * What the particle effect in use was built for: the last answers of PatchWanted and those below it.
     */
    bool sBuiltWanted = false;
    bool sBuiltVertices = false;
    bool sBuiltMerge = false;
    bool sBuiltTrim = false;
    bool sBuiltRamp = false;
    bool sBuiltCoarse = false;

    [[nodiscard]] bool ViewportCanTakeLowRes()
    {
      if (sViewportMeasured) {
        return sBeginCalls < sBigViewportUntil;
      }
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
      if (context == nullptr || context->GetHeadCount() <= 0) {
        return true;
      }
      const scfa::gal::Head& head = context->GetHead(0U);
      if (head.mWidth == 0U || head.mHeight == 0U) {
        return true;
      }
      return static_cast<float>(head.mWidth) * static_cast<float>(head.mHeight) >= MinViewportMpix() * 1.0e6f;
    }

    /**
     * Whether the particle effect should have the patch now: the soft particles are on, or the low-resolution path is
     * on and the viewport can take it. SCFA_NO_RENDER_ADDITIONS=1 and /noparticlelowres leave the effect alone.
     */
    [[nodiscard]] bool PatchWantedNow()
    {
      static const bool noLowRes =
        CFG_GetArgOption("/noparticlelowres", 0U, nullptr); // the command line does not change
      if (ParticleAdditionsDisabled() || noLowRes) {
        return false;
      }
      return SoftDistance() > 0.0f || ren_ParticleDiscard > 0.0f || (Mode() > 0 && ViewportCanTakeLowRes());
    }

    /**
     * Called by every particle pass before it decides anything: with the low-resolution path on, remembers whether the
     * viewport is one it could use.
     */
    void NoteViewport(
      const int mode
    )
    {
      if (mode <= 0) {
        return;
      }
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      if (device == nullptr) {
        return;
      }
      D3DVIEWPORT9 viewport{};
      device->GetViewport(&viewport);
      if (viewport.Width == 0U || viewport.Height == 0U) {
        return;
      }
      sViewportMeasured = true;
      if (static_cast<float>(viewport.Width) * static_cast<float>(viewport.Height) >= MinViewportMpix() * 1.0e6f) {
        sBigViewportUntil = sBeginCalls + 600U;
      }
    }

    /**
     * Whether the effect has the full-screen passes of the patch. Looked up once per effect object: a lookup by name
     * walks the effect's techniques, and every particle pass of every view asks.
     */
    [[nodiscard]] bool HasPatchTechniques(
      State& state,
      CD3DEffect& effect
    )
    {
      const std::shared_ptr<scfa::gal::Effect> base = effect.GetBaseEffect();
      if (base == nullptr || base != state.checkedEffect.lock()) {
        state.checkedEffect = base;
        try {
          state.checkedOk = base != nullptr && base->GetTechnique("LRComposite") != nullptr &&
            base->GetTechnique("LRDownsample2") != nullptr && base->GetTechnique("LRDownsample4") != nullptr;
        } catch (const scfa::gal::Error&) {
          state.checkedOk = false;
        }
      }
      return state.checkedOk;
    }

    void SelectAndDraw(
      CD3DDevice& device,
      CRenFrame& quad,
      const char* const technique
    )
    {
      device.SelectTechnique(technique);
      SD3DVertexRange range{};
      range.sheet = quad.mVertexSheet;
      range.startVertex = 0;
      range.baseVertex = 0;
      range.endVertex = 3;
      std::int32_t primitiveType = 5; // D3DPT_TRIANGLESTRIP
      static_cast<void>(device.DrawPrimitiveList(&range, &primitiveType));
    }

    void BindQuad(
      CRenFrame& quad,
      float& cachedWidth,
      float& cachedHeight,
      const float width,
      const float height
    )
    {
      if (quad.mVertexSheet == nullptr || cachedWidth != width || cachedHeight != height) {
        quad.InitTransformedVerts(width, height);
        cachedWidth = width;
        cachedHeight = height;
      }
    }

    void ReleaseTargets(
      State& state
    )
    {
      state.accum.reset();
      state.depth.reset();
      state.lowWidth = 0U;
      state.lowHeight = 0U;
      state.depthReady = false;
    }

    /**
     * Render target formats of the backends' table (DxgiFormats.cpp): B8G8R8A8 and R16G16B16A16_FLOAT.
     */
    constexpr std::uint32_t kByteTargetFormat = 2U;
    constexpr std::uint32_t kFloatTargetFormat = 9U;

    /**
     * The low-resolution targets for this viewport; false when they cannot be made.
     */
    bool EnsureTargets(
      State& state,
      const std::uint32_t scale,
      const D3DVIEWPORT9& viewport
    )
    {
      const std::uint32_t width = std::max<std::uint32_t>((viewport.Width + scale - 1U) / scale, 1U);
      const std::uint32_t height = std::max<std::uint32_t>((viewport.Height + scale - 1U) / scale, 1U);
      // A float scene (ren_Hdr) keeps fire brighter than white: the accumulation has to hold it too.
      const std::uint32_t accumFormat =
        state.saved.surface->GetContext()->format_ == kFloatTargetFormat ? kFloatTargetFormat : kByteTargetFormat;
      if (
        state.accum != nullptr && state.depth != nullptr && state.lowWidth == width && state.lowHeight == height &&
        state.scale == scale && state.accumFormat == accumFormat
      ) {
        return true;
      }
      ReleaseTargets(state);
      try {
        // Depth format 3: D24S8, sampled (the composite reads it).
        state.accum = scfa::gal::RenderTarget::Create(scfa::gal::RenderTargetContext(width, height, accumFormat));
        state.depth =
          scfa::gal::DepthStencilTarget::Create(scfa::gal::DepthStencilTargetContext(width, height, 3U, true));
      } catch (const scfa::gal::Error& error) {
        scfa::Warnf("ParticleLowRes: cannot create the %ux%u targets: %s", width, height, error.what());
        ReleaseTargets(state);
        return false;
      }
      state.lowWidth = width;
      state.lowHeight = height;
      state.accumFormat = accumFormat;
      state.scale = scale;
      if (Debugging()) {
        scfa::Logf("ParticleLowRes: low-resolution targets %ux%u (scale %u)", width, height, scale);
      }
      return state.accum != nullptr && state.depth != nullptr;
    }

    void SetSceneUniforms(
      State& state,
      const D3DVIEWPORT9& viewport
    )
    {
      Variables& vars = GetVariables();
      const float lowWidth = static_cast<float>(state.lowWidth);
      const float lowHeight = static_cast<float>(state.lowHeight);
      SetVector(vars.target, lowWidth, lowHeight, 1.0f / lowWidth, 1.0f / lowHeight);
      SetVector(
        vars.view,
        static_cast<float>(viewport.X),
        static_cast<float>(viewport.Y),
        static_cast<float>(viewport.Width),
        static_cast<float>(viewport.Height)
      );
      SetVector(
        vars.scene,
        static_cast<float>(state.sceneWidth),
        static_cast<float>(state.sceneHeight),
        1.0f / static_cast<float>(state.sceneWidth),
        1.0f / static_cast<float>(state.sceneHeight)
      );
      SetVector(
        vars.ratio,
        static_cast<float>(viewport.Width) / lowWidth,
        static_cast<float>(viewport.Height) / lowHeight,
        static_cast<float>(state.scale),
        0.0f
      );
    }

    /**
     * What the shaders read as the scene depth: the copy, or the depth target itself where a draw may read it (the
     * particle pass writes no depth).
     */
    std::shared_ptr<scfa::gal::DepthStencilTarget> SceneDepth(
      const State& state
    )
    {
      return state.device->SamplesDepth(state.saved.depthStencil) ? state.saved.depthStencil : state.sceneCopy;
    }

    /**
     * The soft particles keep it bound from the first bucket that needs it to the end of the call, whatever the
     * low-resolution passes do.
     */
    void BindSceneDepth(
      State& state,
      const bool bind
    )
    {
      Variables& vars = GetVariables();
      if (vars.sceneDepth.Exists()) {
        vars.sceneDepth.mEffectVariable->SetDepthStencil(
          bind || state.softBound ? SceneDepth(state) : std::shared_ptr<scfa::gal::DepthStencilTarget>()
        );
      }
    }

    /**
     * A sampled copy of the scene depth where the depth buffer itself has to stay a depth output (sampling it would
     * move it between states for every run).
     */
    bool CopySceneDepth(
      State& state
    )
    {
      if (state.device->SamplesDepth(state.saved.depthStencil)) {
        return true;
      }
      if (state.sceneCopyFresh) {
        return true; // the soft particles took it already in this call; the particle pass writes no depth
      }
      // A scene depth of another size or format gets a copy of its own, and a new try after one that failed.
      scfa::gal::DepthStencilTargetContext* const source = state.saved.depthStencil->GetContext();
      const bool other = state.sceneCopyWidth != source->width_ || state.sceneCopyHeight != source->height_ ||
        state.sceneCopyFormat != source->format_;
      if (!other && state.copyFailed) {
        return false;
      }
      if (other || state.sceneCopy == nullptr) {
        state.sceneCopy.reset();
        state.copyFailed = false;
        state.sceneCopyWidth = source->width_;
        state.sceneCopyHeight = source->height_;
        state.sceneCopyFormat = source->format_;
        try {
          state.sceneCopy = scfa::gal::DepthStencilTarget::Create(
            scfa::gal::DepthStencilTargetContext(source->width_, source->height_, source->format_, true)
          );
        } catch (const scfa::gal::Error& error) {
          scfa::Warnf("ParticleLowRes: cannot create the scene depth copy: %s", error.what());
          state.copyFailed = true;
          return false;
        }
      }
      if (state.sceneCopy == nullptr || !state.device->CopyDepthStencil(*state.sceneCopy, *state.saved.depthStencil)) {
        scfa::Warnf("ParticleLowRes: the backend cannot copy the scene depth; the path stays off");
        state.copyFailed = true;
        return false;
      }
      state.sceneCopyFresh = true;
      return true;
    }

    void BindTexture(
      ShaderVar& variable,
      const std::shared_ptr<scfa::gal::RenderTarget>& target
    )
    {
      if (variable.Exists()) {
        variable.mEffectVariable->SetRenderTarget(target);
      }
    }

    void BindDepthTexture(
      ShaderVar& variable,
      const std::shared_ptr<scfa::gal::DepthStencilTarget>& target
    )
    {
      if (variable.Exists()) {
        variable.mEffectVariable->SetDepthStencil(target);
      }
    }

    void SetMode(
      State& state,
      const int mode
    )
    {
      state.currentMode = mode;
      Variables& vars = GetVariables();
      const float side = SizeSetting();
      SetVector(
        vars.params,
        static_cast<float>(mode),
        side * side,
        static_cast<float>(state.savedViewport.Width) * 0.5f,
        static_cast<float>(state.savedViewport.Height) * 0.5f
      );
    }

    /**
     * The farthest scene depth of each low-resolution pixel's footprint, into the depth target (once per RenderEffects
     * call).
     */
    bool DownsampleDepth(
      State& state
    )
    {
      if (state.depthReady) {
        return state.depthOk;
      }
      state.depthReady = true;
      state.depthOk = false;
      const scfa::gal::RenderProfileScope profileDepth("LRDepth");
      if (!CopySceneDepth(state)) {
        return false;
      }
      state.depthOk = true;
      CD3DDevice* const d3d = D3D_GetDevice();
      scfa::gal::Device* const device = state.device;

      SetSceneUniforms(state, state.savedViewport);
      BindSceneDepth(state, true);

      // The pixel shader writes the depth; the colour target is the accumulation target, with every write masked.
      const scfa::gal::OutputContext output(state.accum, state.depth);
      device->ClearTarget(&output);
      D3DVIEWPORT9 viewport{};
      viewport.Width = state.lowWidth;
      viewport.Height = state.lowHeight;
      viewport.MaxZ = 1.0f;
      device->SetViewport(&viewport);
      device->SetColorWriteState(false, false);
      SetVector(
        GetVariables().quad,
        static_cast<float>(state.lowWidth),
        static_cast<float>(state.lowHeight),
        1.0f / static_cast<float>(state.lowWidth),
        1.0f / static_cast<float>(state.lowHeight)
      );
      SetVector(
        GetVariables().rect, 0.0f, 0.0f, static_cast<float>(state.lowWidth), static_cast<float>(state.lowHeight)
      );
      BindQuad(
        state.lowQuad,
        state.lowQuadWidth,
        state.lowQuadHeight,
        static_cast<float>(state.lowWidth),
        static_cast<float>(state.lowHeight)
      );
      SelectAndDraw(*d3d, state.lowQuad, state.scale == 4U ? "LRDownsample4" : "LRDownsample2");

      BindSceneDepth(state, false);
      device->ClearTarget(&state.saved);
      device->SetViewport(&state.savedViewport);
      device->SetColorWriteState(true, false);
      return true;
    }
  } // namespace

  bool ParticleLowResSupported()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
    if (context == nullptr) {
      return false;
    }
    const scfa::gal::DeviceApi api = context->mDeviceType;
    return (api == scfa::gal::DeviceApi::Direct3D11 || api == scfa::gal::DeviceApi::Direct3D12 ||
            api == scfa::gal::DeviceApi::Vulkan) &&
      ParticleEffectPatched();
  }

  bool SoftParticlesSupported()
  {
    return ParticleLowResSupported();
  }

  bool ParticleLowResEligible(
    const SParticleRenderBucket& bucket
  ) noexcept
  {
    if (bucket.tag.size() < 5U || bucket.tag.compare(0U, 5U, "TRamp", 5U) != 0) {
      return false;
    }
    return bucket.blendMode == 0 || bucket.blendMode == 3 || bucket.blendMode == 4;
  }

  namespace particlelowres
  {
    bool EstimateWanted() noexcept
    {
      return sBeginCalls < sEstimateWantedUntil;
    }

    bool PatchWanted()
    {
      const bool wanted = PatchWantedNow();
      sBuiltWanted = wanted;
      return wanted;
    }

    bool VerticesWanted()
    {
      sBuiltVertices = ParticleVerticesWanted();
      return sBuiltVertices;
    }

    bool MergeWanted()
    {
      sBuiltMerge = ParticleMergeWanted();
      return sBuiltMerge;
    }

    bool TrimWanted()
    {
      sBuiltTrim = ParticleTrimWanted();
      return sBuiltTrim;
    }

    bool RampWanted()
    {
      sBuiltRamp = ParticleRampWanted();
      return sBuiltRamp;
    }

    bool CoarseWanted()
    {
      sBuiltCoarse = ParticleCoarseWanted();
      return sBuiltCoarse;
    }

    bool ApplyLive()
    {
      const bool wanted = PatchWantedNow();
      const bool vertices = ParticleVerticesWanted(); // turned off, their techniques may stay: nothing selects them
      const bool merge = ParticleMergeWanted();
      const bool trim = ParticleTrimWanted();
      const bool ramp = ParticleRampWanted();
      const bool coarse = ParticleCoarseWanted();
      if (
        wanted == sBuiltWanted && ramp == sBuiltRamp && (!vertices || sBuiltVertices) && (!merge || sBuiltMerge) &&
        (!trim || sBuiltTrim) && (!coarse || sBuiltCoarse)
      ) {
        return false;
      }
      scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
      const scfa::gal::DeviceContext* const context = galDevice != nullptr ? galDevice->GetDeviceContext() : nullptr;
      CD3DDevice* const d3dDevice = D3D_GetDevice();
      ID3DDeviceResources* const resources = d3dDevice != nullptr ? d3dDevice->GetResources() : nullptr;
      if (context == nullptr || !scfa::gal::UsesD3D10EffectDialect(context->mDeviceType) || resources == nullptr) {
        return false;
      }
      sBuiltWanted = wanted; // set first: a failed rebuild must not repeat every frame
      sBuiltVertices = vertices;
      sBuiltMerge = merge;
      sBuiltTrim = trim;
      sBuiltRamp = ramp;
      sBuiltCoarse = coarse;
      const auto started = std::chrono::steady_clock::now();
      const bool rebuilt = static_cast<CD3DDeviceResources*>(resources)->ReloadEffectNamed("particle");
      scfa::Logf(
        "ParticleLowRes: particle.fx rebuilt %s the patch in %.0f ms (%s)",
        wanted ? "with" : "without",
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
        rebuilt ? "ok" : "the effect could not be rebuilt"
      );
      return rebuilt;
    }

    void BindFaintDiscard()
    {
      SetVector(GetVariables().soft, 0.0f, 0.0f, DiscardStrength(), 0.0f);
    }

    bool Begin(
      const GeomCamera3& camera
    )
    {
      ++sBeginCalls;
      State& state = GetState();
      state.active = false;
      state.lowActive = false;
      state.softActive = false;
      state.softBound = false;
      state.sceneCopyFresh = false;
      state.ahead = false;
      state.taken.clear();
      const int mode = Mode();
      const float softDistance = SoftDistance();
      NoteViewport(mode); // before any early return: it is what decides whether the effect gets the patch at all
      // Added in our engine implementation: every pass states the discard strength (soft edge off until
      // EnsureSoftDepth), so a switch back to 0 takes effect even when the pass then returns early.
      SetVector(GetVariables().soft, 0.0f, 0.0f, DiscardStrength(), 0.0f);
      if ((mode <= 0 && softDistance <= 0.0f) || ParticleAdditionsDisabled() || !ParticleLowResSupported()) {
        return false;
      }
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      if (device != state.device) {
        state.device = device;
        ReleaseTargets(state); // all of it belonged to the old device
        state.sceneCopy.reset();
        state.copyFailed = false;
        state.checkedEffect.reset();
        state.lowQuad.mVertexSheet = nullptr;
        state.sceneQuad.mVertexSheet = nullptr;
        state.lowQuadWidth = state.lowQuadHeight = state.sceneQuadWidth = state.sceneQuadHeight = 0.0f;
      }

      CD3DDevice* const d3d = D3D_GetDevice();
      CD3DEffect* const effect = d3d != nullptr ? d3d->GetCurEffect() : nullptr;
      if (effect == nullptr || !HasPatchTechniques(state, *effect)) {
        return false;
      }

      // `state.saved` holds the scene colour and depth targets (the back buffer) only while the pass runs: a copy that
      // outlived the frame kept the swap chain's buffer referenced, ResizeBuffers failed with DXGI_ERROR_INVALID_CALL
      // and a window resize froze the renderer.
      device->GetContext(&state.saved);
      if (state.saved.surface == nullptr || state.saved.depthStencil == nullptr) {
        state.saved = scfa::gal::OutputContext();
        return false;
      }
      device->GetViewport(&state.savedViewport);
      state.sceneWidth = state.saved.surface->GetContext()->width_;
      state.sceneHeight = state.saved.surface->GetContext()->height_;
      state.softActive = softDistance > 0.0f;
      state.softDistance = softDistance;
      const std::uint32_t scale = mode >= 2 ? 4U : 2U;
      // A viewport below ren_ParticleLowResMinViewport never takes the path (WorthIt says no to every bucket): the
      // targets, the per-particle estimate and the passes are then not made at all. The estimate's per-particle copy
      // (ParticleRenderBuckets.cpp) stays wanted for a while after the last call that could use it, so a second,
      // smaller view in between does not stop it.
      const bool viewportBigEnough =
        static_cast<float>(state.savedViewport.Width) * static_cast<float>(state.savedViewport.Height) >=
        MinViewportMpix() * 1.0e6f;
      state.lowActive = mode > 0 && viewportBigEnough && state.savedViewport.Width >= 256U &&
        state.savedViewport.Height >= 128U && EnsureTargets(state, scale, state.savedViewport);
      if (state.lowActive) {
        sEstimateWantedUntil = sBeginCalls + 600U;
        sEstimateReleased = false;
      } else if (!sEstimateReleased && !EstimateWanted()) {
        sEstimateReleased = true;
        ReleaseParticleEstimates(); // the copies of an estimate that is no longer made
      }
      if (!state.lowActive && !state.softActive) {
        state.saved = scfa::gal::OutputContext();
        return false;
      }
      if (state.lowActive) {
        BindQuad(
          state.sceneQuad,
          state.sceneQuadWidth,
          state.sceneQuadHeight,
          static_cast<float>(state.sceneWidth),
          static_cast<float>(state.sceneHeight)
        );
      }

      const float side = SizeSetting();
      state.gate.area = side * side;
      for (int row = 0; row < 4; ++row) {
        state.gate.viewProjection[row * 4 + 0] = camera.viewProjection.r[row].x;
        state.gate.viewProjection[row * 4 + 1] = camera.viewProjection.r[row].y;
        state.gate.viewProjection[row * 4 + 2] = camera.viewProjection.r[row].z;
        state.gate.viewProjection[row * 4 + 3] = camera.viewProjection.r[row].w;
      }
      state.gate.viewportWidth = static_cast<float>(state.savedViewport.Width);
      state.gate.viewportHeight = static_cast<float>(state.savedViewport.Height);
      state.gate.scaleX = camera.projection.r[0].x * static_cast<float>(state.savedViewport.Width) * 0.5f;
      state.gate.scaleY = camera.projection.r[1].y * static_cast<float>(state.savedViewport.Height) * 0.5f;

      state.active = true;
      state.depthReady = false;
      state.runs = 0U;
      state.callLargePixels = 0.0f;
      state.callRectPixels = 0.0f;
      state.callBuckets = 0U;
      SetVector(GetVariables().flash, FlashPull(), kFlashHalfSize, kFlashLifetimeTicks, 0.0f);
      SetMode(state, 0);
      return true;
    }

    /**
     * Soft particles: copies the scene depth once per call (shared with the low-resolution path) and binds it to the
     * particle effect. A copy that fails turns them off.
     */
    static void EnsureSoftDepth()
    {
      State& state = GetState();
      if (!state.softActive || state.softBound) {
        return;
      }
      const scfa::gal::RenderProfileScope profileCopy("SoftDepth");
      if (!CopySceneDepth(state)) {
        state.softActive = false;
        return;
      }
      state.softBound = true;
      SetVector(
        GetVariables().scene,
        static_cast<float>(state.sceneWidth),
        static_cast<float>(state.sceneHeight),
        1.0f / static_cast<float>(state.sceneWidth),
        1.0f / static_cast<float>(state.sceneHeight)
      );
      const int level = SoftLevel();
      // The part of the size scales with the distance (ren_SoftParticleScale).
      const float part = kSoftSizePart[level] * state.softDistance / kSoftDistance[level];
      SetVector(GetVariables().soft, state.softDistance, part, DiscardStrength(), 0.0f);
      BindSceneDepth(state, true);
    }

    /**
     * What a bucket's large quads have to come to before its passes are worth their cost, on the call's viewport.
     */
    static Price CurrentPrice()
    {
      static const float envMinimum = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("PARTICLE_LOWRES_MINMPIX"), value) ? static_cast<float>(value) : -1.0f;
      }();
      static const float envOverdraw = [] {
        double value = 0.0;
        return EnvironmentValue(SCFA_ENV("PARTICLE_LOWRES_MINOVERDRAW"), value) ? static_cast<float>(value) : -1.0f;
      }();
      const float minimum = envMinimum >= 0.0f ? envMinimum : ren_ParticleLowResMinMpix;
      const float overdraw = envOverdraw >= 0.0f ? envOverdraw : ren_ParticleLowResMinOverdraw;
      const State& state = GetState();
      return {
        minimum * 1.0e6f,
        overdraw,
        static_cast<float>(state.savedViewport.Width),
        static_cast<float>(state.savedViewport.Height)
      };
    }

    /**
     * Opens the accumulation of one bucket whose large quads are estimated as `stats`: switches to the accumulation
     * target. False (nothing changed): the scene depth could not be copied, draw the bucket as ever.
     */
    static bool BeginAccumulate(
      const LargeQuadStats& stats
    )
    {
      State& state = GetState();
      if (!DownsampleDepth(state)) {
        return false;
      }
      // The composite only has work where the large quads are: their rectangle (viewport pixels), a low-resolution
      // texel more on each side for the upsample's neighbours, on whole low-resolution texels, inside the viewport.
      {
        const float scale = static_cast<float>(state.scale);
        const float margin = 2.0f * scale;
        const float viewWidth = static_cast<float>(state.savedViewport.Width);
        const float viewHeight = static_cast<float>(state.savedViewport.Height);
        const bool known = stats.right > stats.left && stats.bottom > stats.top;
        const float left =
          known ? std::clamp(std::floor((stats.left - margin) / scale) * scale, 0.0f, viewWidth) : 0.0f;
        const float top = known ? std::clamp(std::floor((stats.top - margin) / scale) * scale, 0.0f, viewHeight) : 0.0f;
        const float right =
          known ? std::clamp(std::ceil((stats.right + margin) / scale) * scale, 0.0f, viewWidth) : viewWidth;
        const float bottom =
          known ? std::clamp(std::ceil((stats.bottom + margin) / scale) * scale, 0.0f, viewHeight) : viewHeight;
        state.compositeRect[0] = static_cast<float>(state.savedViewport.X) + left;
        state.compositeRect[1] = static_cast<float>(state.savedViewport.Y) + top;
        state.compositeRect[2] = static_cast<float>(state.savedViewport.X) + right;
        state.compositeRect[3] = static_cast<float>(state.savedViewport.Y) + bottom;
        state.callRectPixels +=
          (state.compositeRect[2] - state.compositeRect[0]) * (state.compositeRect[3] - state.compositeRect[1]);
        ++state.callBuckets;
      }

      scfa::gal::Device* const device = state.device;
      SetSceneUniforms(state, state.savedViewport);
      Variables& vars = GetVariables();
      BindDepthTexture(vars.depth, std::shared_ptr<scfa::gal::DepthStencilTarget>());
      BindTexture(vars.accum, std::shared_ptr<scfa::gal::RenderTarget>());

      const scfa::gal::OutputContext output(state.accum, state.depth);
      device->ClearTarget(&output);
      D3DVIEWPORT9 viewport{};
      viewport.Width = state.lowWidth;
      viewport.Height = state.lowHeight;
      viewport.MaxZ = 1.0f;
      device->SetViewport(&viewport);
      device->SetColorWriteState(true, true);
      device->Clear(true, false, false, 0x00000000U, 1.0f, 0);
      SetMode(state, 2);
      ++state.runs;
      state.accumScope.reset();
      state.accumScope.emplace("LRAccum");
      return true;
    }

    /**
     * Composites the accumulation onto the scene, over the rectangle of the large quads that BeginAccumulate was
     * given, and restores the scene target and every quad (mode 0).
     */
    static void Composite()
    {
      State& state = GetState();
      state.accumScope.reset();
      const scfa::gal::RenderProfileScope profileComposite("LRComposite");
      scfa::gal::Device* const device = state.device;
      CD3DDevice* const d3d = D3D_GetDevice();
      Variables& vars = GetVariables();

      // Output: the scene colour target, no depth (the scene depth is sampled).
      const scfa::gal::OutputContext output(state.saved.surface, std::shared_ptr<scfa::gal::DepthStencilTarget>());
      device->ClearTarget(&output);
      device->SetViewport(&state.savedViewport);
      device->SetColorWriteState(true, false);

      BindTexture(vars.accum, state.accum);
      BindDepthTexture(vars.depth, state.depth);
      BindSceneDepth(state, true);
      SetVector(
        vars.quad,
        static_cast<float>(state.sceneWidth),
        static_cast<float>(state.sceneHeight),
        1.0f / static_cast<float>(state.sceneWidth),
        1.0f / static_cast<float>(state.sceneHeight)
      );
      SetVector(
        vars.rect, state.compositeRect[0], state.compositeRect[1], state.compositeRect[2], state.compositeRect[3]
      );
      SelectAndDraw(*d3d, state.sceneQuad, "LRComposite");
      BindSceneDepth(state, false);
      BindTexture(vars.accum, std::shared_ptr<scfa::gal::RenderTarget>());
      BindDepthTexture(vars.depth, std::shared_ptr<scfa::gal::DepthStencilTarget>());

      device->ClearTarget(&state.saved);
      device->SetViewport(&state.savedViewport);
      SetMode(state, 0);
    }

    /**
     * SCFA_PARTICLE_LOWRES_DEBUG: describes one bucket with large quads now and then.
     */
    static void NoteBucket(
      const SParticleRenderBucket& bucket,
      const LargeQuadStats& stats
    )
    {
      State& state = GetState();
      state.callLargePixels += stats.pixels;
      if (Debugging() && stats.count != 0U && (state.frames / 2U) % 120U == 0U) {
        scfa::Logf(
          "ParticleLowRes: bucket %s: %u large quads, about %.1f Mpix, rectangle (%.0f %.0f)-(%.0f %.0f)",
          bucket.tag.c_str(),
          stats.count,
          stats.pixels * 1.0e-6f,
          stats.left,
          stats.top,
          stats.right,
          stats.bottom
        );
      }
    }

    void SelectQuads(
      const bool onlySmall
    )
    {
      State& state = GetState();
      if (state.currentMode != (onlySmall ? 1 : 0)) {
        SetMode(state, onlySmall ? 1 : 0);
      }
    }

    bool RenderBucket(
      SParticleRenderBucket& bucket,
      const float frameValue,
      const float frameAlpha
    )
    {
      if (!ParticleLowResEligible(bucket)) {
        return false;
      }
      if (!PrepareParticleBucket(bucket, frameValue)) {
        return true; // nothing to draw: no depth copy for it either
      }
      EnsureSoftDepth();
      State& state = GetState();
      if (!state.lowActive) {
        DrawParticleBucket(bucket, ParticleDrawPass::Normal);
        return true;
      }
      // Only a bucket with enough large quads to pay for the passes takes the two-resolution path. Its large quads are
      // composited before its small ones are drawn and before the next bucket, so the order between buckets (blend
      // classes, textures) stays that of the full-resolution pass. (One composite for several buckets drew every small
      // quad over every large one, which moved the picture.)
      LargeQuadStats stats;
      bool takes = false;
      if (state.ahead) {
        const auto found = std::find_if(state.taken.begin(), state.taken.end(), [&bucket](const auto& one) {
          return one.first == &bucket;
        });
        takes = found != state.taken.end();
        stats = takes ? found->second : stats;
      } else {
        ParticleBucketLargeStats(bucket, state.gate, frameValue + frameAlpha, stats);
        NoteBucket(bucket, stats);
        takes = Pays(stats, CurrentPrice());
      }
      if (!takes || !BeginAccumulate(stats)) {
        DrawParticleBucket(bucket, ParticleDrawPass::Normal);
        return true;
      }
      DrawParticleBucket(bucket, ParticleDrawPass::LowResolution);
      Composite();
      DrawParticleBucket(bucket, ParticleDrawPass::SmallOnly);
      SetMode(state, 0);
      return true;
    }

    bool MayTakeBucket(
      const SParticleRenderBucket& bucket
    ) noexcept
    {
      const State& state = GetState();
      return state.active && state.lowActive && ParticleLowResEligible(bucket);
    }

    bool TakesBucket(
      SParticleRenderBucket& bucket,
      const float frameValue,
      const float frameAlpha
    )
    {
      if (ren_ParticleLowResAhead <= 0) {
        return true;
      }
      State& state = GetState();
      state.ahead = true;
      const Price price = CurrentPrice();
      if (!PrepareParticleBucket(bucket, frameValue) || !CanPay(ParticleBucketCount(bucket), price)) {
        return false;
      }
      LargeQuadStats stats;
      ParticleBucketLargeStats(bucket, state.gate, frameValue + frameAlpha, stats);
      NoteBucket(bucket, stats);
      if (!Pays(stats, price)) {
        return false;
      }
      state.taken.emplace_back(&bucket, stats);
      return true;
    }

    void End()
    {
      State& state = GetState();
      if (!state.active) {
        return;
      }
      state.active = false;
      if (state.softBound) {
        // No soft edge for anything else that draws with the effect; the faint-texel discard stays, as
        // BindFaintDiscard.
        SetVector(GetVariables().soft, 0.0f, 0.0f, DiscardStrength(), 0.0f);
        state.softBound = false;
        BindSceneDepth(state, false);
      }
      state.softActive = false;
      state.lowActive = false;
      SetVector(GetVariables().flash, 0.0f, kFlashHalfSize, kFlashLifetimeTicks, 0.0f); // nor the flash pull
      SetMode(state, 0);
      // The saved output holds the swap chain's back buffer: kept past the frame, ResizeBuffers fails with
      // DXGI_ERROR_INVALID_CALL when the window is resized and the game stops drawing.
      state.saved = scfa::gal::OutputContext();
      ++state.frames;
      state.totalRuns += state.runs;
      if (Debugging() && state.frames % 120U == 0U) {
        scfa::Logf(
          "ParticleLowRes: %u calls, %u runs so far (%u in the last one)", state.frames, state.totalRuns, state.runs
        );
      }
      if (Debugging() && state.frames % 30U == 0U && state.callLargePixels > 0.0f) {
        scfa::Logf(
          "ParticleLowRes: call: %.1f Mpix of large quads, %u buckets composited over %.2f Mpix, viewport %.2f Mpix, "
          "scale %u",
          state.callLargePixels * 1.0e-6f,
          state.callBuckets,
          state.callRectPixels * 1.0e-6f,
          static_cast<float>(state.savedViewport.Width) * static_cast<float>(state.savedViewport.Height) * 1.0e-6f,
          state.scale
        );
      }
    }
  } // namespace particlelowres
} // namespace moho
