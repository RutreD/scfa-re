// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * Added in our engine implementation (`ren_ParticleMerge`): gathered particle buckets that follow one another and draw
 * with the same blend, depth and raster state go to the card in one instanced draw. What else tells the buckets apart
 * (the two textures, the drag flag, the vertex and the pixel shader) is looked up per bucket: the shaders find the run
 * of instances they are in from the instance's number, and with it the bucket's textures in a list of up to 48.
 *
 * Buckets only join their neighbours, so every particle keeps its place in the order they are blended in.
 *
 * AddMergedParticleTechniques (ParticleMergePatch.cpp) writes the shaders from the ones particle.fx has, when the
 * effect is built; a technique it doesn't know keeps its own draws. ParticleRenderBuckets.cpp gathers and draws.
 */
namespace moho::particlemerge
{
  constexpr std::uint32_t kMaxRuns = 64U;        // buckets in one draw; the shaders' search takes exactly this many
  constexpr std::uint32_t kMaxTextures = 48U;    // scfa::gal::effects::kTextureListSize
  constexpr std::uint32_t kMaxPixelShaders = 8U; // of one family
  constexpr float kNoRun = 1.0e9F;               // where the runs a draw doesn't have begin

  /**
   * What a run's shaders do, in `Variant::flags`: the merged shaders of ParticleMergePatch.cpp read the same bits.
   */
  constexpr std::uint32_t kDrag = 1U;     // SParticleRenderBucket::dragEnabled
  constexpr std::uint32_t kAnimated = 2U; // the vertex shader's first argument
  constexpr std::uint32_t kSecond = 4U;   // its second one: flat on the ground, or no movement for WorldVSAlign
  constexpr std::uint32_t kAlign = 8U;    // WorldVSAlign, not WorldVS
  constexpr std::uint32_t kFades = 16U;   // its third one, where ParticleRamp.h has given it one
  constexpr std::uint32_t kPixelShaderShift = 5U;

  /**
   * One technique of the effect that has a merged one.
   */
  struct Variant
  {
    std::string name;
    std::int32_t family = -1; // index into Techniques::families
    std::uint32_t flags = 0U;
  };

  /**
   * The merged techniques of one build of the effect.
   */
  struct Techniques
  {
    std::vector<Variant> variants;
    std::vector<std::string> families; // names of the merged techniques, one for each pass state
    bool coarse = false;               // their vertex shader gives a shading rate (`ren_ParticleCoarse`)

    /**
     * The variant of technique `name`; nullptr when that keeps its own draws.
     */
    [[nodiscard]] const Variant* Find(std::string_view name) const noexcept;
  };

  /**
   * Adds the merged techniques to particle.fx's text, behind everything else that is added to it, and says in
   * `techniques` which ones they stand for; false with the text untouched when it isn't what they are written from.
   * With `coarse` (`ren_ParticleCoarse`), and the polygons of ParticleTrim.h in the text, their vertex shader also says
   * which particles are shaded by blocks of 2x2 pixels: shader model 6.4, for Direct3D 12 alone.
   */
  bool AddMergedParticleTechniques(std::string& source, Techniques& techniques, bool coarse = false);

  /**
   * The merged techniques of the effect that is loaded now, set as it is built.
   */
  void SetBuiltTechniques(Techniques techniques);
  [[nodiscard]] const Techniques& BuiltTechniques() noexcept;
  /**
   * Counts the calls of SetBuiltTechniques: what was looked up in the last techniques is out of date with it.
   */
  [[nodiscard]] std::uint32_t BuiltVersion() noexcept;

  /**
   * One bucket about to be drawn, as the grouping sees it.
   */
  struct Candidate
  {
    std::int32_t family = -1; // of its technique; -1 for one without a merged technique
    std::uint32_t flags = 0U;
    const void* texture0 = nullptr;
    const void* texture1 = nullptr;
    std::uint32_t count = 0U; // particles
    bool joins = true;        // false where something else may be drawn between it and the one before
  };

  /**
   * Where a draw's texture comes from: the bucket's place among the candidates, and which of its two.
   */
  struct TextureSource
  {
    std::uint32_t candidate = 0U;
    bool ramp = false;
  };

  /**
   * One draw: the candidates `first`..`end`, those without particles included.
   */
  struct Group
  {
    std::uint32_t first = 0U;
    std::uint32_t end = 0U;
    std::int32_t family = -1; // -1: its one bucket draws on its own
    std::uint32_t count = 0U; // particles
    std::uint32_t runs = 0U;
    std::uint32_t textures = 0U;
    /**
     * Two floats a run, as the shaders read them: its first particle and PackRun.
     */
    std::array<float, 2U * kMaxRuns> table;
    std::array<TextureSource, kMaxTextures> sources;
  };

  /**
   * A run's textures and flags in one float, exact up to 2^24.
   */
  [[nodiscard]] constexpr float PackRun(
    const std::uint32_t texture0,
    const std::uint32_t texture1,
    const std::uint32_t flags
  ) noexcept
  {
    return static_cast<float>(texture0 + 64U * texture1 + 4096U * flags);
  }

  /**
   * The draw that begins with candidate `first`: it takes the ones behind it for as long as they draw with the same
   * state and it has room for their run and textures.
   */
  void MakeGroup(std::span<const Candidate> candidates, std::uint32_t first, Group& group) noexcept;

  /**
   * Whether shared draws pay now. They take about 0.3 ms from the frame thread and cost an older card about as much or
   * more, as each pixel finds its texture in a list: worth it unless the frame waits for the card.
   */
  class Payoff
  {
  public:
    /**
     * A frame of `frameMs` was shown, and the frame thread stood `cardWaitMs` of it waiting for the card (below 0: not
     * measured). Without merging the wait gets shorter by about 0.7 ms, so the two limits lie further apart than that.
     * Where it changes by more, the choice would swing: each change soon after the last one makes the next wait longer.
     */
    void Frame(
      const float frameMs,
      const float cardWaitMs
    ) noexcept
    {
      if (!(cardWaitMs >= 0.0f) || !(frameMs > 0.0f)) {
        return;
      }
      constexpr float kMostWait = 4.0f; // one long wait says little
      constexpr float kMemory = 500.0f; // of time
      const float wait = cardWaitMs < kMostWait ? cardWaitMs : kMostWait;
      mWaitMs += (wait - mWaitMs) * (frameMs / (kMemory + frameMs));
      mSinceMs += frameMs;
      if ((mMerges ? mWaitMs < 2.0f : mWaitMs < 0.5f) == mMerges || mSinceMs < mHoldMs) {
        return;
      }
      mMerges = !mMerges;
      mHoldMs = mSinceMs > 8.0f * mHoldMs ? kShortestHold : (mHoldMs < kLongestHold ? 2.0f * mHoldMs : mHoldMs);
      mSinceMs = 0.0f;
    }

    [[nodiscard]] bool Merges() const noexcept
    {
      return mMerges;
    }

  private:
    static constexpr float kShortestHold = 1000.0f;
    static constexpr float kLongestHold = 60000.0f;

    float mWaitMs = 0.0f;
    float mSinceMs = 0.0f; // the last change
    float mHoldMs = kShortestHold;
    bool mMerges = true;
  };
} // namespace moho::particlemerge
