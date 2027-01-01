// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "SourceLines.h"

/**
 * Fields that the sim thread writes while sim workers may read them are written through SIM_SharedWrite only.
 *
 * Path searches that run ahead on the sim workers (sim_ParallelPath, 64-bit) read other units' state bits and
 * alt-footprint flags while the sim thread changes them. Both sides go through src/moho/sim/SimSharedField.h: a plain
 * write at the same time as a worker's read is a data race, even when the search's answers are checked again later.
 *
 * Refused under src/moho: an assignment (=, |=, &=, ^=, +=, -=, <<=, >>=) or an increment of mUnitStates,
 * mUsingAltFootprint or mUsingAltFootprintSecondary that is no call of SIM_SharedWrite. Write
 * `SIM_SharedWrite(unit->mUnitVarDat.mUnitStates, unit->mUnitVarDat.mUnitStates | bit);` instead of
 * `unit->mUnitVarDat.mUnitStates |= bit;`.
 *
 * The declaration of a member and SimSharedField.h itself are no writes. Not seen: a write through a pointer or
 * reference to the field, so don't take its address.
 */
namespace scfa::gates::shared_fields
{
  [[nodiscard]] const source::LineRule& Rule();
} // namespace scfa::gates::shared_fields
