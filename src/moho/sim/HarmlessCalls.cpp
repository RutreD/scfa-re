// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/HarmlessCalls.h"

#include <algorithm>
#include <array>

#include "moho/entity/Entity.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/CPlatoon.h"
#include "moho/task/CLuaTask.h"
#include "moho/unit/core/UnitPrivate.h"
#include "moho/unit/core/UnitWeapon.h"

namespace
{
  /**
   * A function belongs here only when neither it nor what it calls
   * - writes a unit's place, shape, layer, states, formation, orders, focus, guard, footprint or motion, the ground, an
   *   army's path capacity or alliances, a path finder or a navigator;
   * - reads what a path queue writes (a unit's path states, a navigator's path or target), as a queue may still wait
   *   for its turn (sim_PathWorkLater).
   * To fetch the script's object reads too, and marks it for the units' ticks ahead, which don't run meanwhile.
   */
  constexpr std::array<moho::LuaCFunctionPtr, 7> kHarmless{
    &moho::cfunc_UnitWeaponHasTarget, // the kind of target; wakes the pose of the weapon's unit, marks of the actor
    &moho::cfunc_CPlatoonGetBrain,    // the script object of the platoon's army
    &moho::cfunc_UnitGetFuelRatio,    // the unit's fuel
    &moho::cfunc_IsDestroyed,         // whether the script's object still has its engine object
    &moho::cfunc_EntityBeenDestroyed, // the same, or whether it waits for its deletion
    &moho::cfunc_ForkThread,          // makes a script thread with its task, which runs when its stage does, not here
    &moho::cfunc_KillThread,          // ends such a thread and its wait for an event
  };
} // namespace

bool moho::SIM_IsHarmlessCall(
  const LuaCFunctionPtr function
) noexcept
{
  return std::ranges::find(kHarmless, function) != kHarmless.end();
}
