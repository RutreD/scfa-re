// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class Unit;
  struct SNavGoal;

  /**
   * Additions made in our engine implementation (flow-field pathing, `EScfaSimFix::FlowFieldPathing`): crowds that
   * reach their goal stop instead of pushing for one spot. Build range stop.
   */
  void NAV_SetBuildRangeStop(const Unit& builder, const Unit& target);

  /**
   * Drops `builder`'s entry, if any.
   */
  void NAV_ClearBuildRangeStop(const Unit& builder);

  /**
   * Whether `builder` has an entry, is within build range of its target and has been held still for a second.
   */
  [[nodiscard]] bool NAV_InBuildRangeStop(const Unit& builder);

  /**
   * The same range measure the repair task uses: planar distance less both footprints' larger sides.
   */
  [[nodiscard]] float NAV_BuildRangeGap(const Unit& builder, const Unit& target);

  /**
   * Called by the land navigator every tick of a walk: whether `unit`, held still for a second, is close enough
   * to `goal` for the number of units that already arrived there.
   */
  [[nodiscard]] bool NAV_CrowdArrived(const Unit& unit, const SNavGoal& goal);

  /**
   * Counts an arrival at `goal` (any walk that ends there, by the path or by `NAV_CrowdArrived`).
   */
  void NAV_NoteArrival(const Unit& unit, const SNavGoal& goal);

  /**
   * Drops `unit`'s stall record when its walk ends.
   */
  void NAV_ForgetWalk(const Unit& unit);

  /**
   * Drops every record (a game begins): what one game left must not reach the next.
   */
  void NAV_ResetSession();

  /**
   * Every record, for an exact save (replay keyframes, a rejoin, multiplayer saves): a walk held by a crowd ends on
   * the same tick as in the game that was saved.
   */
  void NAV_SaveExact(scfa::WriteArchive* archive);
  void NAV_LoadExact(scfa::ReadArchive* archive);

  /**
   * Formation settle. A formation move ends only when every ground unit stands within its arrival distance of its slot,
   * facing the formation's way; in a crowd a few never get there.
   */
  [[nodiscard]] bool NAV_FormationSettled(std::uint32_t leaderId, std::uint32_t tick, int nearCount, int checked);
  inline constexpr std::int32_t kFormationSettleTicks = 30;

  /**
   * What the feature's crowd rules do (`path_AssistSpread`, for measuring; every player the same): bit 0 picks the
   * assist spot at the edge of build range (`Unit::PrepareMoveWithinReach`), bit 1 the build range stop, bit 2 the
   * crowd arrival.
   */
  inline constexpr int kAssistSpreadOuterSpot = 1;
  inline constexpr int kAssistSpreadRangeStop = 2;
  inline constexpr int kCrowdArrival = 4;
  [[nodiscard]] int NAV_AssistSpread() noexcept;
} // namespace moho
