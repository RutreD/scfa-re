// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/sim/COGrid.h"

namespace moho
{
  class Sim;
  class Unit;

  /**
   * Added in our engine implementation (64-bit): see the switches' texts in TargetGathers.cpp.
   */
  extern bool sim_TargetGatherSlots;

  /**
   * Added in our engine implementation (`sim_ParallelTargetGather`): the gathers of `Unit::UpdateBlipsInRange` ahead of
   * time.
   */
  void GATHER_PrepareTargets(Sim& sim);

  /**
   * The prepared gather of `unit` if it is what `EntitiesAroundPoint` would return now, else null.
   */
  [[nodiscard]] const scfa::core::FastVectorN<CollisionResult, 10>*
  GATHER_TakeTargets(const Unit& unit, float radius, const moho::math::Vector3f& center);

  /**
   * Notes a search, so the next one can be prepared. `lastTick` is the tick of the search before it.
   */
  void GATHER_NoteTargets(Unit& unit, float radius, std::uint32_t tick, std::uint32_t lastTick);
} // namespace moho
