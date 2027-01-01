// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Large particles in a lower-resolution target (docs/graphics/RENDERER_BACKENDS.md, "Large particles in a
 * lower-resolution target").
 *
 * The explosions of the game are a few hundred quads of 100,000 pixels and more, drawn over each other with blending:
 * 100 and more screens of overdraw, which costs blend/ROP bandwidth and nothing else. This path draws the quads at or
 * above a size threshold into a half (or quarter) resolution target and composites it onto the scene; everything
 * smaller stays at full resolution.
 *
 * How (all of it behind the effect patch of ParticleEffectPatch.h, so Direct3D 11, 12 and Vulkan and nothing else):
 *   - the scene depth is copied (the scene's own depth stays a depth output) and downsampled once per RenderEffects
 *     call (the farthest depth of each low-resolution pixel's footprint, into the depth buffer of the low-resolution
 *     target);
 *   - the large quads of a bucket are drawn into a cleared accumulation target with the `_LR` techniques (depth tested
 *     by the hardware), the target is composited onto the scene with a depth-aware upsample, then the small quads of
 *     the same bucket are drawn at full resolution;
 *   - only buckets with enough large quads from this camera take part (an estimate kept per pooled particle buffer);
 *     the others draw once at full resolution exactly as before;
 *   - one instanced draw per bucket is issued twice from the same data; the vertex shader collapses the quads of the
 *     other size class (the size is a function of the instance data and the camera only, so both draws agree on which
 *     quad is which).
 * The soft particles (docs/graphics/RENDERER_BACKENDS.md, "Soft particles") share this file's runtime because they need
 * the same thing: a sampled copy of the scene depth, taken once per RenderEffects call before the particle pass, and
 * the patched particle effect. They work with the low-resolution path off or on (the low-resolution passes read the
 * same copy at full resolution). ADD and the "over" blends (ALPHABLEND, PREMODALPHA) accumulate as
 * ParticleEffectPatch.h says, which is exact up to the 8 bit rounding of the accumulation (a half float target while
 * the scene is one, ren_Hdr). MODULATE*, REFRACT and TLight buckets are not touched.
 */
namespace moho
{
  struct GeomCamera3;
  struct SParticleRenderBucket;

  /**
   * 0 off, 1 half resolution, 2 quarter resolution (console variable `ren_ParticleLowRes`; SCFA_PARTICLE_LOWRES
   * overrides it).
   */
  extern int ren_ParticleLowRes;
  /**
   * Side in pixels (full resolution) of a square quad that counts as large (`ren_ParticleLowResSize`;
   * SCFA_PARTICLE_LOWRES_SIZE).
   */
  extern float ren_ParticleLowResSize;
  /**
   * Millions of pixels (full resolution, overdraw included) of large quads a run needs before it takes the
   * low-resolution path (`ren_ParticleLowResMinMpix`; SCFA_PARTICLE_LOWRES_MINMPIX).
   */
  extern float ren_ParticleLowResMinMpix;
  /**
   * How many times the large quads of a bucket must cover the screen rectangle they lie in, on average, before the
   * bucket takes the low-resolution path (`ren_ParticleLowResMinOverdraw`; SCFA_PARTICLE_LOWRES_MINOVERDRAW).
   */
  extern float ren_ParticleLowResMinOverdraw;
  /**
   * Millions of pixels the viewport needs before the path runs at all (`ren_ParticleLowResMinViewport`;
   * SCFA_PARTICLE_LOWRES_MINVIEWPORT).
   */
  extern float ren_ParticleLowResMinViewport;

  /**
   * Soft particles level (console variable `ren_SoftParticles`; SCFA_SOFT_PARTICLES overrides it): 0 off, 1 low, 2
   * high.
   */
  extern int ren_SoftParticles;
  /**
   * Multiplies the soft-edge distance of the level (`ren_SoftParticleScale`; SCFA_SOFT_PARTICLE_SCALE).
   */
  extern float ren_SoftParticleScale;
  /**
   * Added in our engine implementation: the strength below which a particle texel is discarded instead of blended
   * (`ren_ParticleDiscard`): -1 auto (just under 1/255 when the effect is patched anyway), 0 none, above 0 that
   * strength, patching the effect by itself.
   */
  extern float ren_ParticleDiscard;

  /**
   * Whether the active backend can run the path at all (Direct3D 11, 12 or Vulkan, effect patched). The settings
   * registry asks this.
   */
  [[nodiscard]] bool ParticleLowResSupported();

  /**
   * Whether the soft particles can run (same condition: the patched particle effect on a backend that copies the
   * depth).
   */
  [[nodiscard]] bool SoftParticlesSupported();

  /**
   * Whether a bucket may take part (a world-particle technique with the ADD, ALPHABLEND or PREMODALPHA blend).
   */
  [[nodiscard]] bool ParticleLowResEligible(const SParticleRenderBucket& bucket) noexcept;

  namespace particlelowres
  {
    /**
     * Whether particle.fx should be built with the patch (ParticleEffectPatch.h): soft particles, a faint-texel
     * discard set above 0, or the low-resolution path on a viewport that can take it.
     */
    [[nodiscard]] bool PatchWanted();

    /**
     * Whether particle.fx should be built with the techniques of `ren_ParticleVertices`.
     */
    [[nodiscard]] bool VerticesWanted();

    /**
     * The same for the techniques that draw several buckets at once (ParticleMergeWanted).
     */
    [[nodiscard]] bool MergeWanted();

    /**
     * The same for the vertex shaders that draw particles as polygons (ParticleTrimWanted).
     */
    [[nodiscard]] bool TrimWanted();

    /**
     * The same for the ramp colours read in the vertex shaders (ParticleRampWanted).
     */
    [[nodiscard]] bool RampWanted();

    /**
     * The same for the shader that says which particles are shaded in blocks of pixels (ParticleCoarseWanted).
     */
    [[nodiscard]] bool CoarseWanted();

    /**
     * Each frame.
     */
    bool ApplyLive();

    /**
     * Starts one RenderEffects call (the output target and viewport are the scene's). False: neither the low-resolution
     * path nor the soft particles are on or usable right now, and nothing in the other calls may be used.
     */
    [[nodiscard]] bool Begin(const GeomCamera3& camera);

    /**
     * Added in our engine implementation: states ren_ParticleDiscard to the effect, soft edge off, for a particle pass
     * that does not call Begin (Begin states it too).
     */
    void BindFaintDiscard();

    /**
     * Whether the per-particle estimate of the large quads (ParticleBucketLargeStats) is made: the low-resolution path
     * ran within the last 600 calls of Begin. While it is not, an uploaded particle is not copied for it.
     */
    [[nodiscard]] bool EstimateWanted() noexcept;

    /**
     * Draws one bucket of a successful Begin: binds the scene depth for the soft particles before the first bucket that
     * can use it, and takes a bucket with enough large quads through the low-resolution target.
     */
    [[nodiscard]] bool RenderBucket(SParticleRenderBucket& bucket, float frameValue, float frameAlpha);

    /**
     * Whether `RenderBucket` may draw the bucket in its two-resolution passes in the call `Begin` started.
     */
    [[nodiscard]] bool MayTakeBucket(const SParticleRenderBucket& bucket) noexcept;

    /**
     * Added in our engine implementation (`ren_ParticleLowResAhead`): whether it will, worked out before the draws and
     * kept for them. The buckets it won't are free to be gathered. Always true with the switch off, as nothing is
     * known until the draw then.
     */
    [[nodiscard]] bool TakesBucket(SParticleRenderBucket& bucket, float frameValue, float frameAlpha);

    /**
     * Which quads the next full-resolution draws take: only the small ones (the rest of a bucket whose large quads are
     * composited) or all.
     */
    void SelectQuads(bool onlySmall);

    /**
     * Ends the RenderEffects call.
     */
    void End();
  } // namespace particlelowres
} // namespace moho
