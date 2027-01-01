// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which army each connection belongs to (data/scfa/modules/lua/ui/game/clientarmies.lua), for the windows that list
// the connections with the player's faction, colour and whether they are out of the game.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaClientArmies : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = SCFA_GAME_UI_LUA_DIR "/clientarmies.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };

  /**
   * The clients are the people alone, the armies are everybody in the order of their places.
   */
  TEST_F(
    LuaClientArmies,
    AnAiBeforeAPlayerShiftsNobodysArmy
  )
  {
    Run(R"(
      local armies = {
        { nickname = 'AI: Rush', human = false, outOfGame = true },
        { nickname = 'Ann', human = true, faction = 1 },
        { nickname = 'AI: Tech', human = false },
        { nickname = 'Bo', human = true, faction = 3, outOfGame = true },
        { nickname = 'civilian', human = false, civilian = true },
      }
      of = Of({ { name = 'Ann' }, { name = 'Bo' }, { name = 'Watching' } }, armies)
      assert(of[1] == armies[2] and of[2] == armies[4])
      assert(of[3] == nil, 'an observer has no army')
      -- As the clients are numbered by when they came in, not by their place:
      of = Of({ { name = 'Bo' }, { name = 'Ann' } }, armies)
      assert(of[1] == armies[4] and of[2] == armies[2])
    )");
  }

  TEST_F(
    LuaClientArmies,
    AnAiWithAPlayersNameIsNotTheirArmy
  )
  {
    Run(R"(
      local armies = { { nickname = 'Ann', human = true }, { nickname = 'Ann', human = false } }
      assert(Of({ { name = 'Ann' } }, armies)[1] == armies[1])
      -- Before a session has its armies, and a client that has no name yet.
      assert(next(Of({ {} }, armies)) == nil and next(Of({ { name = 'Ann' } }, nil)) == nil)
    )");
  }
} // namespace
