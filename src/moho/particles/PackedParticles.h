// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "moho/particles/SWorldParticle.h"

namespace moho
{
  struct SParticleBuffer;

  /**
   * One particle as the vertex shader reads it, in the order of its vertex format.
   */
  struct SParticleInstance
  {
    float posX = 0.0f;
    float posY = 0.0f;
    float posZ = 0.0f;
    float angle = 0.0f;
    float beginSize = 0.0f;
    float sizeDeltaPerFrame = 0.0f;
    float dirX = 0.0f;
    float dirY = 0.0f;
    float dirZ = 0.0f;
    float rotationCurve = 0.0f;
    float accelX = 0.0f;
    float accelY = 0.0f;
    float accelZ = 0.0f;
    float interop = 0.0f;
    float lifetime = 0.0f;
    float framerate = 0.0f;
    float value1 = 0.0f;
    float textureSelection = 0.0f;
    float rampSelection = 0.0f;
    float value3 = 0.0f;
    float resistance = 0.0f;
    float inverseResistance = 0.0f;
    float inverseResistanceSq = 0.0f;
  };

  static_assert(sizeof(SParticleInstance) == 0x5C, "SParticleInstance size must be 0x5C");

  /**
   * `particle` as the shader reads it; its birth stays relative to the tick it is put in at.
   */
  void PackParticle(const SWorldParticle& particle, SParticleInstance& instance) noexcept;

  /**
   * Added in our engine implementation (`wld_BeatAhead`): the particles of one beat, sorted by what decides how they
   * are drawn and packed for the card. Made on any thread, and freed on the main one, as its textures may be their last
   * holder.
   */
  struct PackedParticles
  {
    /**
     * Particles that share a render bucket: `instances` and `order` from `first` on.
     */
    struct Group
    {
      SWorldParticle like; ///< the first of them, for the bucket's key
      std::uint32_t first = 0U;
      std::uint32_t count = 0U;
    };

    std::vector<Group> groups;                         ///< by their first particle's place in the batch
    std::vector<SParticleInstance> instances;          ///< group by group, each in the batch's order
    std::vector<std::uint32_t> order;                  ///< the place in the batch of each of `instances`
    std::vector<std::uint32_t> groupOf;                ///< the group of each particle of the batch
    std::vector<CountedPtr_CParticleTexture> textures; ///< all that the batch has, each once
  };

  /**
   * Packs `particles`: two are in one group when their textures' paths, tag, layer, drag, blend and depth agree.
   */
  [[nodiscard]] std::shared_ptr<const PackedParticles> PackParticles(std::span<const SWorldParticle> particles);

  /**
   * One run of packed particles that waits for its bucket to be drawn.
   */
  struct PackedParticleRun
  {
    std::shared_ptr<const PackedParticles> packed;
    std::uint32_t first = 0U;
    std::uint32_t count = 0U;
  };

  /**
   * `particles`, which share a bucket already, as one run in their order.
   */
  [[nodiscard]] PackedParticleRun PackOneRun(std::span<const SWorldParticle> particles);

  /**
   * Both runs of the same batch as one, in the batch's order: two textures with different paths may turn out to be the
   * same picture, and then their particles share a bucket.
   */
  [[nodiscard]] PackedParticleRun MergePackedRuns(const PackedParticleRun& one, const PackedParticleRun& two);
} // namespace moho
