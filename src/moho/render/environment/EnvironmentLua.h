// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// The map environment's Lua side (docs/modding/MAP_ENVIRONMENT.md): the table a map's environment file, the sim's
// scripts and the interface's scripts all write, read into a `Spec`; and the sim's copy of what its scripts asked,
// which it hands to the renderer with every tick. Visual only: the sim reads none of it back and none of it is in a
// checksum or a saved game, and the functions return nothing a script could branch on.

#include <string>

#include "moho/render/environment/EnvironmentModel.h"

struct lua_State;

namespace moho
{
  class Sim;
} // namespace moho

namespace moho::environment
{
  /**
   * The help lines of the Lua functions, shared by the sim's and the interface's registrations.
   */
  inline constexpr const char* kSetEnvironmentHelp =
    "SetEnvironment(table) - asks for a time of day, weather, fog and exposure, laid over what was asked before: "
    "{ time = { cycle, hour, dayMinutes, dayShare, nightLight, nightColor, duskColor }, weather = { kind, amount, "
    "ramp, programme, loopMinutes }, fog = { density, height, color, dawn, haze }, exposure = { bias, key } }. "
    "Visual only; the player's options decide what of it shows.";
  inline constexpr const char* kResetEnvironmentHelp =
    "ResetEnvironment() - takes back everything SetEnvironment asked on this side.";
  inline constexpr const char* kGetEnvironmentHelp =
    "table GetEnvironment() - the hour, daylight, weather, fog and exposure being drawn now, whether the map has an "
    "environment file, and what the map and the scripts ask (asked).";

  /**
   * Reads the environment table at stack index `index` into `out`, which keeps only the fields the table names. False
   * when that value is no table. `problems` gets every key it does not know and every value of the wrong kind.
   */
  bool ReadSpec(lua_State* L, int index, Spec& out, std::string& problems);

  /**
   * Reads argument 1 as an environment table for `side`'s SetEnvironment; warns about what it could not use.
   */
  [[nodiscard]] bool ReadSpecArgument(lua_State* L, const char* side, Spec& out);

  /**
   * Pushes a table with `spec`'s given fields, as `ReadSpec` reads them.
   */
  void PushSpec(lua_State* L, const Spec& spec);

  /**
   * The sim's scripts lay `spec` over what they asked before. Sim thread.
   */
  void SimSet(Sim* sim, const Spec& spec);
  /**
   * The sim's scripts take back everything they asked. Sim thread.
   */
  void SimReset(Sim* sim);
  /**
   * Writes what the sim's scripts ask into this tick's effect buffer, once they asked anything. Sim thread.
   */
  void SimTick(Sim* sim);
  /**
   * The sim is going away: forget what its scripts asked.
   */
  void SimOnDestroyed(Sim* sim);
} // namespace moho::environment
