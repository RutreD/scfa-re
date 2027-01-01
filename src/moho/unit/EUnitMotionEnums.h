// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace moho
{
  /**
   * Opaque reflected enum lane used by CUnitMotion state metadata/serializers.
   */
  enum EUnitMotionState : std::int32_t;

  /**
   * Opaque reflected enum lane for carrier-side CUnitMotion events.
   */
  enum EUnitMotionCarrierEvent : std::int32_t;

  /**
   * Opaque reflected enum lane for horizontal CUnitMotion events.
   */
  enum EUnitMotionHorzEvent : std::int32_t;

  /**
   * Vertical-motion event, reported to Lua as `OnMotionVertEventChange`.
   *
   * The Lua name table has exactly five entries.
   */
  enum EUnitMotionVertEvent : std::int32_t
  {
    UMVE_Top = 0,
    UMVE_Bottom = 1,
    UMVE_Up = 2,
    UMVE_Down = 3,
    UMVE_Hover = 4,
  };

  /**
   * Turn-sharpness hint computed by `CUnitMotion::CalcMoveAir` from the dot
   * product between the current heading and the desired-velocity direction,
   * and reported to Lua as `OnMotionTurnEventChange`.
   *
   * The Lua name table has exactly three entries. This enum grades how sharp
   * the turn is; it does not pick a side.
   *
   * `CalcMoveAir` maps dot < 0.5 to SharpTurn, dot > 0.95 to Straight, and
   * anything between to Turn -- i.e. better alignment means a straighter flight.
   */
  enum EUnitMotionTurnEvent : std::int32_t
  {
    UMTE_Straight = 0,
    UMTE_Turn = 1,
    UMTE_SharpTurn = 2,
  };
} // namespace moho
