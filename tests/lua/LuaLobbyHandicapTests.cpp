// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The lobby's Player Handicap option (data/scfa/lua/ui/lobby/lobby.lua): with it on, the host gives a player more
// income from the player's menu, FAF's server is told the game is unrated, and the launch waits for a player whose
// engine hasn't announced the feature. With it off, nothing changes.

#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbyHandicap : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    const char* BeforeHook() const override
    {
      return R"(
        launches, host = 0, true
        chat, public, sent, server, peers, saved, behaviors = {}, {}, {}, {}, {}, {}, {}
        Prefs.SetToCurrentProfile = function(key, value) saved[key] = value end
        function GpgNetSend(command, key, value) table.insert(server, key .. '=' .. tostring(value)) end
        function PublicChat(text) table.insert(public, text) end
        function AddChatText(text) table.insert(chat, text) end
        function TryLaunch() launches = launches + 1 end
        function wasConnected(id) return id ~= '30' end
        function GetPlayerDisplayName(player) return player.PlayerName end
        lobbyComm = {
          IsHost = function() return host end,
          GetPeers = function() return peers end,
          BroadcastData = function(self, data) table.insert(sent, data) end,
        }
        function SetGameOptions(options)
          for key, value in options do
            if type(value) == 'table' then error('a table went to the server: ' .. key) end
            Prefs.SetToCurrentProfile('LobbyOpt_' .. key, value)
            gameInfo.GameOptions[key] = value
            GpgNetSend('GameOption', key, value)
          end
        end
        function GetSlotMenuTables() return { 'pm' }, { 'Whisper' }, {} end
        function DoSlotBehavior(slot, key) table.insert(behaviors, key) end
        local function Name()
          return {
            ClearItems = function(self) self.items = {} end,
            AddItems = function(self, items) self.items = items end,
            SetTitleText = function(self, text) self.title = text end,
            Enable = function(self) self.enabled = true end,
          }
        end
        GUI.slots = { { name = Name() }, { name = Name() }, { name = Name() }, { name = Name() } }
        function SetSlotInfo(slot, player)
          local name = GUI.slots[slot].name
          name.enabled, name.slotKeys, name.title = false, nil, 'faf ' .. player.PlayerName
        end
        gameInfo.PlayerOptions = {
          { PlayerName = 'Host', OwnerID = '10', Human = true },
          { PlayerName = 'Weak', OwnerID = '20', Human = true },
          { PlayerName = 'Joining', OwnerID = '30', Human = true },
          { PlayerName = 'AI', OwnerID = '10', Human = false },
        }
        gameInfo.GameOptions.Unranked = 'No'
      )";
    }
  };

  TEST_F(
    LuaLobbyHandicap,
    OffChangesNothing
  )
  {
    Run("ScfaSetResourceBonus(2, 30) TryLaunch() SetSlotInfo(2, gameInfo.PlayerOptions[2])");
    EXPECT_EQ(Num("return table.getn((GetSlotMenuTables('player', 'host', 2)))"), 1.0);
    EXPECT_EQ(Num("return table.getn(sent) + table.getn(public) + table.getn(server)"), 0.0);
    EXPECT_EQ(Num("return launches"), 1.0);
    EXPECT_EQ(Str("return GUI.slots[2].name.title"), "faf Weak");
    // Bonuses left from before it was turned off don't count.
    Run("gameInfo.GameOptions.ScfaResourceBonus = { Weak = 30 }");
    EXPECT_EQ(Num("return ScfaResourceBonusOf(gameInfo.PlayerOptions[2])"), 0.0);
  }

  TEST_F(
    LuaLobbyHandicap,
    TheOtherPlayersReadABonusInEnglish
  )
  {
    // The host's game is in another language: the host's menu is too, the message to every player isn't.
    Run("lobbyImports['/scfa/modules/lua/ui/launcher/lang.lua'] = { T = function() return 'translated' end }");
    Run("SetGameOptions({ ScfaPlayerHandicap = 'On' }) keys, strings = GetSlotMenuTables('player', 'host', 2)");
    EXPECT_EQ(Str("return strings[5]"), "translated");
    Run("ScfaSetResourceBonus(2, 30) ScfaSetResourceBonus(2, 0)");
    EXPECT_EQ(Str("return public[1]"), "Weak now has +30% income.");
    EXPECT_EQ(Str("return public[2]"), "Weak now has the normal income.");
  }

  TEST_F(
    LuaLobbyHandicap,
    TheHostGivesAPlayerABonusFromTheirMenu
  )
  {
    Run("SetGameOptions({ ScfaPlayerHandicap = 'On' }) keys, strings = GetSlotMenuTables('player', 'host', 2)");
    EXPECT_EQ(Num("return table.getn(keys)"), 8.0);
    EXPECT_EQ(Str("return strings[2]"), "Income: normal (now)");
    EXPECT_EQ(Str("return strings[5]"), "Income: +30%");
    Run("DoSlotBehavior(2, keys[5], strings[5])");
    EXPECT_EQ(Num("return ScfaResourceBonusOf(gameInfo.PlayerOptions[2])"), 30.0);
    EXPECT_EQ(Str("return sent[1].Type"), "GameOptions");
    EXPECT_EQ(Num("return sent[1].Options.ScfaResourceBonus.Weak"), 30.0);
    EXPECT_EQ(Str("return public[1]"), "Weak now has +30% income.");
    // Another player's bonus leaves the first one; the same one again says nothing.
    Run("ScfaSetResourceBonus(1, 10) ScfaSetResourceBonus(1, 10)");
    EXPECT_EQ(Num("return sent[2].Options.ScfaResourceBonus.Weak"), 30.0);
    EXPECT_EQ(Num("return table.getn(sent)"), 2.0);
    Run("DoSlotBehavior(2, 'scfa_bonus0')");
    EXPECT_EQ(Num("return ScfaResourceBonusOf(gameInfo.PlayerOptions[2])"), 0.0);
    EXPECT_EQ(Str("return public[3]"), "Weak now has the normal income.");
    // FAF's own menu entries still reach FAF's function; an AI gets no bonus.
    Run("DoSlotBehavior(2, 'pm') ScfaSetResourceBonus(4, 50)");
    EXPECT_EQ(Str("return behaviors[1]"), "pm");
    EXPECT_EQ(Num("return table.getn(sent)"), 3.0);
  }

  TEST_F(
    LuaLobbyHandicap,
    OnlyTheHostChangesABonusAndOnlyThePlayerTheMenuShowed
  )
  {
    Run("SetGameOptions({ ScfaPlayerHandicap = 'On' })");
    Run("DoSlotBehavior(2, 'scfa_bonus50', '', { PlayerName = 'Gone', OwnerID = '99', Human = true })");
    EXPECT_EQ(Num("return table.getn(sent)"), 0.0);
    EXPECT_EQ(Str("return chat[1]"), "Gone has left seat 2 meanwhile. Nothing was changed.");
    Run("host = false ScfaSetResourceBonus(2, 50)");
    EXPECT_EQ(Num("return table.getn(sent)"), 0.0);
    EXPECT_EQ(Num("return table.getn((GetSlotMenuTables('player', 'client', 2)))"), 1.0);
    // A restored game goes on with the bonuses of its save.
    Run("host = true ScfaLobbyApi.Restore = { Active = function() return true end } ScfaSetResourceBonus(2, 50)");
    EXPECT_EQ(Num("return table.getn(sent)"), 0.0);
  }

  TEST_F(
    LuaLobbyHandicap,
    NamesShowTheBonusAndTheHostHasAMenuOnTheirOwn
  )
  {
    Run(R"(
      SetGameOptions({ ScfaPlayerHandicap = 'On' })
      ScfaSetResourceBonus(2, 20)
      ScfaSetResourceBonus(3, 20)
      for slot = 1, 4 do SetSlotInfo(slot, gameInfo.PlayerOptions[slot]) end
    )");
    EXPECT_EQ(Str("return GUI.slots[1].name.title"), "Host");
    EXPECT_EQ(Str("return GUI.slots[1].name.slotKeys[2]"), "scfa_bonus10");
    EXPECT_EQ(Num("return GUI.slots[1].name.enabled and 1 or 0"), 1.0);
    EXPECT_EQ(Str("return GUI.slots[2].name.title"), "Weak  +20%");
    EXPECT_EQ(Str("return GUI.slots[3].name.title"), "faf Joining"); // still "Connecting to ..."
    EXPECT_EQ(Str("return GUI.slots[4].name.title"), "faf AI");
  }

  TEST_F(
    LuaLobbyHandicap,
    TheServerHearsUnratedAndTheNextLobbyStartsWithItOff
  )
  {
    Run("SetGameOptions({ ScfaPlayerHandicap = 'On' })");
    EXPECT_EQ(Str("return server[table.getn(server)]"), "Unranked=Yes");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Unranked"), "No");
    EXPECT_EQ(Str("return tostring(saved.LobbyOpt_ScfaPlayerHandicap)"), "nil");
    // Unrate set to No can't make the game rated again while the option is on.
    Run("SetGameOptions({ Unranked = 'No' })");
    EXPECT_EQ(Str("return server[table.getn(server)]"), "Unranked=Yes");
    Run("SetGameOptions({ ScfaPlayerHandicap = 'Off' })");
    EXPECT_EQ(Str("return server[table.getn(server)]"), "Unranked=No");
    Run("SetGameOptions({ Unranked = 'Yes' }) SetGameOptions({ ScfaPlayerHandicap = 'Off' })");
    EXPECT_EQ(Str("return server[table.getn(server)]"), "Unranked=Yes");
    // A preset's bonuses go to the players, not to FAF's server or the profile.
    Run("preset = { ScfaPlayerHandicap = 'On', ScfaResourceBonus = { Weak = 75 } } SetGameOptions(preset)");
    EXPECT_EQ(Num("return ScfaResourceBonusOf(gameInfo.PlayerOptions[2])"), 75.0);
    EXPECT_EQ(Num("return preset.ScfaResourceBonus.Weak"), 75.0);
    EXPECT_EQ(Str("return tostring(saved.LobbyOpt_ScfaResourceBonus)"), "nil");
  }

  TEST_F(
    LuaLobbyHandicap,
    APlayerWithoutTheFeatureHoldsTheLaunch
  )
  {
    Run(R"(
      peers = {
        { id = '20', name = 'Weak', status = 'Established', features = { ResourceBonus = true } },
        { id = '30', name = 'Older', status = 'Established', features = { InstantAssist = true } },
        { id = '40', name = 'Retail', status = 'Established' },
        { id = '50', name = 'Leaving', status = 'Disconnected' },
      }
      SetGameOptions({ ScfaPlayerHandicap = 'On' })
      TryLaunch()
    )");
    EXPECT_EQ(Num("return launches"), 0.0);
    EXPECT_EQ(
      Str("return chat[1]"),
      "Player Handicap is on, and these players' games don't have it (turn it off to play with them): Older, Retail"
    );
    Run("peers = { peers[1] } TryLaunch()");
    EXPECT_EQ(Num("return launches"), 1.0);
  }
} // namespace
