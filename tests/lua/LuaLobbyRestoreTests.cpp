// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Restoring a saved game in a lobby (data/scfa/modules/lua/ui/lobby/restore.lua): which options have to be the saved
// game's before the host may launch it.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLobbyRestore : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        import = function(path) error('not in this test: ' .. path) end
        LOG = function() end
        WARN = LOG
        ForkThread = function() end
        ScfaSave_Launch = function()
          return { sameBuild = true, id = 'save', map = 'Map', gameSeconds = 60, players = {},
            armies = { { Human = true, PlayerName = 'Host', OwnerID = '1', StartSpot = 1 } },
            scenario = { file = '/maps/map/map_scenario.lua',
              Options = { Victory = 'demoralization', ScfaRejoinWait = '300', ScfaSpectatorDelay = '0' } } }
        end
        ScfaSave_Arm = function() return true end

        gameInfo = { GameOptions = {}, PlayerOptions = { { Human = true, PlayerName = 'Host', OwnerID = '1' } } }
        function gameInfo.PlayerOptions:pairs()
          return function(players, slot)
            if not slot then return 1, players[1] end
          end, self, nil
        end
        lobby = {
          GameInfo = function() return gameInfo end,
          LocalPlayerID = function() return '1' end,
          FindSlotForID = function() return 1 end,
          SetPlayerOptions = function() end,
          SetGameOptions = function(options)
            for key, value in options do gameInfo.GameOptions[key] = value end
          end,
          AddChatText = function() end,
          Comm = function() return { BroadcastData = function() end } end,
        }
      )");
      const std::string path = SCFA_GAME_UI_LUA_DIR "/../lobby/restore.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
      Run("assert(Start(lobby, 'save.scfasave')) assert(Check(lobby) == nil, Check(lobby))");
    }
  };

  /**
   * Each belongs to the room and not to the saved game.
   */
  TEST_F(
    LuaLobbyRestore,
    ASaveLoadsWithAnotherWaitForPlayersWhoFellOut
  )
  {
    Run("gameInfo.GameOptions.ScfaRejoinWait = '60' assert(Check(lobby) == nil, Check(lobby))");
    Run("gameInfo.GameOptions.ScfaRejoinWait = '0' assert(Check(lobby) == nil, Check(lobby))");
    Run("gameInfo.GameOptions.ScfaSpectatorDelay = '300' assert(Check(lobby) == nil, Check(lobby))");
  }

  TEST_F(
    LuaLobbyRestore,
    ASaveIsRefusedWithAnotherRuleOfTheGame
  )
  {
    EXPECT_EQ(
      Str("gameInfo.GameOptions.Victory = 'sandbox' return Check(lobby)"),
      "The option Victory is sandbox, but the save was played with demoralization."
    );
  }
} // namespace
