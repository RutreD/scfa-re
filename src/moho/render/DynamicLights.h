// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// Added in our engine implementation (`ren_DynamicLights`): light from explosions, muzzle flashes, engines,
// projectiles and beams on the ground and the units around them. Forged Alliance's effects glow but light nothing;
// their particles carry no light data, so the lights are gathered from what reaches the renderer each beat
// (CWorldParticles::AddParticles):
//  - particles drawn additively, and the "TLight" particles the game's scripts create as lights;
//  - the newest end of each additive trail (projectile glows, engine trails);
//  (both in their ramp texture's colour, read once per texture)
//  - additive beams, in their own colour, where they hit and where they start.
// Nearby sources merge into one light per 3-unit cell. Each light is aged on the CPU in game ticks (the particle
// shader's time) and fades out over its source's life. A half-resolution compute pass sums them per pixel from the
// depth of terrain and opaque meshes, and a composite multiplies (1 + light) into the colour, so lit ground keeps
// its own hue. Direct3D 12 and Vulkan only (it reads the bound depth target, as ren_Ao does).
//
// This is the simple tier of the engine's two effect-light systems. The other one, the Dynamic Lights option
// (moho/render/lights, docs/graphics/DYNAMIC_LIGHTS.md), lights the world from an irradiance field with shadows, in the
// shaders of the materials, on every render API. The two never run together: while that one is on (lights::Enabled)
// this one collects and draws nothing.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
} // namespace scfa::gal

namespace moho
{
  struct GeomCamera3;
  struct PackedParticles;
  struct SParticleBuffer;

  extern int ren_DynamicLights;
  extern int ren_DynamicLightTiles;

  class DynamicLights
  {
  public:
    [[nodiscard]] static DynamicLights& Get();

    /**
     * Gathers the beat's light sources; `tick` is the game tick the beat brings. With `packed`, the same batch sorted,
     * each ramp is looked up once.
     */
    void AddParticles(const SParticleBuffer& batch, int tick, const PackedParticles* packed = nullptr);

    /**
     * `ren_DynamicLights` is on, the renderer is Direct3D 12 or Vulkan with compute, and the programs built. For the
     * view about to be lit: false when its bounce light draws the lamps too (ren_LightLayer).
     */
    [[nodiscard]] bool IsActive();

    /**
     * The lamps are on and their light can go into the light layer (ren_LightLayer).
     */
    [[nodiscard]] bool JoinsLayer();

    /**
     * The lamps are on and the light of at least one of them reaches the view.
     */
    [[nodiscard]] bool InView(const GeomCamera3& camera, int width, int height);

    /**
     * Adds the lamps to the light layer's points; false when none of them reaches the view.
     */
    [[nodiscard]] bool RenderInLayer(const GeomCamera3& camera, int x, int y, int width, int height);

    /**
     * How the lamps' light goes over a copy of the frame: LayerLampsOver's constants (LightLayerShader.h).
     */
    static void OverLimits(float (&limits)[8]);

    /**
     * Lights the bound colour target over the view at (`x`, `y`), `width` by `height`, from the bound depth. Call it
     * with the world view's viewport set, after the opaque meshes (and ambient occlusion), before effects and water.
     * With `frameCopy` (a copy of the frame so far, the size of the head) the light fills only the room left up to
     * white above each pixel; without it the target's colour is multiplied by (1 + light).
     */
    void Render(
      const GeomCamera3& camera,
      int x,
      int y,
      int width,
      int height,
      scfa::gal::RenderTarget* frameCopy = nullptr
    );

    /**
     * One of this frame's lights: aged, moved and faded, colour times strength.
     */
    struct LitLight
    {
      float position[3];
      float radius;
      float color[3];
      float weight; // what the strongest-first choice ranks by
    };

    /**
     * This frame's lights within reach of `camera`, the strongest `limit` of them (unordered). Empty when there are
     * none or no source is gathered (`ren_DynamicLights` and `ren_AtmosphereVolume` both off).
     */
    void Collect(const GeomCamera3& camera, std::size_t limit, std::vector<LitLight>& out) const;

    struct Light
    {
      float position[3]{};
      float velocity[3]{}; // world units per tick
      float color[3]{};
      float radius = 0.0f;
      float intensity = 0.0f;
      float birth = 0.0f;    // game tick
      float lifetime = 0.0f; // ticks
    };

  private:
    /**
     * IsActive() without the light layer's say.
     */
    [[nodiscard]] bool IsOn();

    struct RampColor
    {
      float color[3]{1.0f, 0.62f, 0.32f}; // the colour, brightest channel 1
      float strength = 1.0f;              // how bright and opaque the ramp is, 0..1
    };
    /**
     * The light colour of a particle ramp texture (its alpha-weighted colour over the first part of life), cached; null
     * while it waits for a later beat to be read (kRampReadsPerBeat).
     */
    [[nodiscard]] const RampColor* ColorOfRamp(const char* path);

    std::map<std::string, RampColor> mRampColors;
    static constexpr int kRampReadsPerBeat = 2;
    int mRampReadsLeft = kRampReadsPerBeat; // ramps this beat may still read

    void AddSource(
      const float position[3],
      const float velocity[3],
      const float color[3],
      float size,
      float birth,
      float lifetime
    );

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mCompute;
    std::shared_ptr<scfa::gal::GpuProgram> mComposite;
    std::shared_ptr<scfa::gal::GpuProgram> mOver; // over a copy of the frame
    std::shared_ptr<scfa::gal::GpuBuffer> mTerms;
    std::uint32_t mTermCapacity = 0U;
    std::shared_ptr<scfa::gal::GpuProgram> mLayerCompute;
    bool mLayerProgramTried = false;
    std::vector<Light> mLights;
    int mLastTick = -1;
  };

  class UserArmy;

  /**
   * Whether the player sees the place of a light (#514): a light out of sight must not glow in the fog or on the
   * ground, as it would show a fight the fog of war hides.
   */
  [[nodiscard]] bool LightPlaceVisible(const UserArmy* focusArmy, const float position[3]);
} // namespace moho
