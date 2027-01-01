// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <memory>

namespace moho
{
  struct PackedParticles;
  struct SParticleBuffer;
  struct SSyncData;

  extern bool wld_BeatAhead;
} // namespace moho

/**
 * Added in our engine implementation (`wld_BeatAhead`): a thread that prepares what a beat brings before the frame
 * takes the beat, and frees what is left of it afterwards. It prepares the beat's particles. The frame applies as much
 * as before, in the same order; only the sorting, packing and freeing of each particle leaves it. Render only.
 */
namespace moho::beat_ahead
{
  /**
   * A beat that will be queued for the frame. On the thread that made it, before anyone else has it.
   */
  void Queued(const SSyncData& beat);

  /**
   * The packed particles of a beat's batch, or null when the thread has not begun with them or never had the batch: a
   * game on a server adds effects to a beat until the frame takes it. Waits only for a batch that the thread is at.
   * Main thread.
   */
  [[nodiscard]] std::shared_ptr<const PackedParticles> Take(const std::shared_ptr<const SParticleBuffer>& batch);

  /**
   * Hands over a beat that the frame is done with, for the thread to free its large lists. Textures and models are the
   * main thread's to free: `packed`, which may be null, keeps those of the particles, and the rest comes back with the
   * next beat. Main thread.
   */
  void GiveBack(std::unique_ptr<SSyncData> beat, std::shared_ptr<const PackedParticles> packed);

  /**
   * Drops everything, as the session ends or a replay goes to another sim. Main thread.
   */
  void Clear();
} // namespace moho::beat_ahead
