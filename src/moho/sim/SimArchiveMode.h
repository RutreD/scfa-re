// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

namespace moho
{
  /**
   * Added in our engine implementation (replay keyframes).
   *
   * While set, sim serializers save and load the exact runtime state. A save taken this way leaves
   * the sim as it was, and loading it gives back the same state.
   *
   * Set on the sim thread right before `Sim::SaveState`, by whoever asks for the keyframe; the
   * driver clears it as soon as the save is written.
   */
  inline std::atomic<bool> gSimExactArchive{false};

  /**
   * The exact save being loaded has what decides which numbers SimBlockLane gives out next: each id set's room and
   * number (`BVIntSet::MemberSerialize`), and whether a decal was walked over (`CDecalHandle::MemberSerialize`).
   */
  inline std::atomic<bool> gSimArchiveHasLaneState{true};

  /**
   * Counts exact saves, from 1; whoever sets gSimExactArchive to save bumps it first.
   */
  inline std::atomic<std::uint32_t> gSimExactSaveCount{0u};

  /**
   * Set from the start of a keyframe restore until the driver's opening sync is over.
   */
  inline std::atomic<bool> gSimKeyframeRestoring{false};
} // namespace moho
