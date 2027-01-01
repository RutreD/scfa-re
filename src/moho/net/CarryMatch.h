// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

#include "CarryPlan.h"

namespace LuaPlus
{
  class LuaObject;
}

namespace moho
{
  /**
   * Added in our engine implementation (issue #722): `value` as Lua source text. A table's keys come in a fixed order
   * (numbers rising, then strings by their bytes) whatever order the table holds them in, so two games with the same
   * values write the same text. Functions, userdata and threads are left out.
   */
  [[nodiscard]] std::string LuaSourceText(const LuaPlus::LuaObject& value);

  /**
   * Added in our engine implementation (issue #722): the match file a simulating program plays a lobby's game with:
   * the lobby's game config as `MatchConfig`, the seed every game of the lobby holds, the plan's carried players and
   * the tokens this game was told. Every simulating PC writes the same `MatchConfig`, seed and carried players.
   */
  [[nodiscard]] std::string CarryMatchText(const LuaPlus::LuaObject& config, std::int32_t seed, const SCarryPlan& plan);

  /**
   * The only player of a lobby without a network has the id 0, which is nobody's in a match file. Gives `plan` the id 1
   * for it and returns a copy of `config` with that id; the lobby's own stays as it is.
   */
  [[nodiscard]] LuaPlus::LuaObject WithLonePlayersId(const LuaPlus::LuaObject& config, SCarryPlan& plan);
} // namespace moho
