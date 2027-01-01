// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The lobby with carried players (data/scfa/lua/ui/lobby/lobby.lua): the host's game tells the engine its game option
// (CLobby.SetCarriedPlayers), and every game shows the host's plan (CLobby.GetCarryPlan, CarryPlanChanged) in the
// players' rows: a simulating player's speed in green, "carried" for a carried one, and who carries whom in the tip.

#include <string>

#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  /**
   * Passes its arguments to the Lua function its upvalue names, and returns that function's first result.
   */
  int Forward(
    lua_State* const L
  )
  {
    const int count = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_gettable(L, LUA_GLOBALSINDEX);
    lua_insert(L, 1);
    lua_call(L, count, 1);
    return 1;
  }

  class LuaLobbyCarriedPlayers : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    void SetUp() override
    {
      // The engine's lobby methods are C functions, which this Lua's `type` names 'cfunction': the stand-ins are too.
      for (const char* const name : {"GetCarryPlan", "SetCarriedPlayers", "SetOwnPrograms", "IsHost"}) {
        lua_pushstring(L(), (std::string("Fake") + name).c_str());
        lua_pushcclosure(L(), &Forward, 1);
        lua_setglobal(L(), (std::string("Native") + name).c_str());
      }
      LuaLobbyHookFixture::SetUp();
    }

    /**
     * The hook wraps its calls in pcall and writes a warning when one fails: no test here expects one.
     */
    void TearDown() override
    {
      EXPECT_EQ(Num("return table.getn(warnings)"), 0) << Str("return table.concat(warnings, '; ')");
    }

    const char* BeforeHook() const override
    {
      return R"(
        -- This part's own warnings; the hook's other parts warn about names this prelude doesn't have.
        warnings = {}
        function WARN(text)
          if string.find(tostring(text), 'carried players', 1, true) then table.insert(warnings, tostring(text)) end
        end
        chat = {}
        function AddChatText(text, playerID) table.insert(chat, text) end
        bars = 0
        made = 0
        told = {}
        host = true
        plan = { active = false, players = {} }
        function FakeText()
          local text = { text = '', hidden = false, Depth = { Set = function() end }, Right = { Set = function() end } }
          function text:SetText(value) self.text = value end
          function text:SetColor(value) self.colour = value end
          function text:Show() self.hidden = false end
          function text:Hide() self.hidden = true end
          function text:SetDropShadow() end
          function text:DisableHitTest() end
          return text
        end
        UIUtil = { fontColor = 'plain', CreateText = function() made = made + 1 return FakeText() end }
        LayoutHelpers = { AtCenterIn = function() end, AtVerticalCenterIn = function() end }
        function SetSlotCPUBar(slot, playerInfo) bars = bars + 1 end
        function FakeGetCarryPlan() return plan end
        function FakeSetCarriedPlayers(self, on) table.insert(told, on) end
        ownTold = {}
        function FakeSetOwnPrograms(self, on) table.insert(ownTold, on) end
        function FakeIsHost() return host end
        function InitLobbyComm()
          lobbyComm = {
            GetCarryPlan = NativeGetCarryPlan,
            SetCarriedPlayers = NativeSetCarriedPlayers,
            SetOwnPrograms = NativeSetOwnPrograms,
            IsHost = NativeIsHost,
            SystemMessage = function(self, text) AddChatText(text) end,
            Ejected = function(self, reason) out = reason end,
          }
        end
        function Rows(count)
          GUI.slots = {}
          for slot = 1, count do
            GUI.slots[slot] = { CPUGroup = {}, CPUSpeedBar = { Depth = function() return 1 end } }
          end
        end
        function Seat(slot, id, name)
          gameInfo.PlayerOptions[slot] = { OwnerID = id, PlayerName = name, Human = true }
        end
      )";
    }
  };

  TEST_F(
    LuaLobbyCarriedPlayers,
    TheHostsGameTellsTheEngineItsOptionWhenItChanges
  )
  {
    Run(R"(
      InitLobbyComm()
      gameInfo.GameOptions.ScfaCarriedPlayers = 'On'
      UpdateGame()
      UpdateGame()
    )");
    EXPECT_EQ(Num("return table.getn(told)"), 1.0);
    EXPECT_TRUE(Bool("return told[1] == true"));

    Run("gameInfo.GameOptions.ScfaCarriedPlayers = 'Off' UpdateGame()");
    EXPECT_EQ(Num("return table.getn(told)"), 2.0);
    EXPECT_TRUE(Bool("return told[2] == false"));

    // A new lobby's engine knows nothing of the last one's choice: it is told again.
    Run("gameInfo.GameOptions.ScfaCarriedPlayers = 'On' UpdateGame() InitLobbyComm() UpdateGame()");
    EXPECT_EQ(Num("return table.getn(told)"), 4.0);
    EXPECT_TRUE(Bool("return told[4] == true"));
  }

  TEST_F(
    LuaLobbyCarriedPlayers,
    CrashProtectionIsToldApartFromCarriedPlayers
  )
  {
    Run("InitLobbyComm() gameInfo.GameOptions.ScfaOwnPrograms = 'On' UpdateGame() UpdateGame()");
    EXPECT_EQ(Str("return table.getn(ownTold) .. ' ' .. tostring(ownTold[1])"), "1 true");
    EXPECT_EQ(Str("return table.getn(told) .. ' ' .. tostring(told[1])"), "1 false");
    Run("gameInfo.GameOptions.ScfaCarriedPlayers = 'On' UpdateGame()");
    EXPECT_EQ(Num("return table.getn(ownTold)"), 1.0);
    EXPECT_EQ(Str("return table.getn(told) .. ' ' .. tostring(told[2])"), "2 true");

    // A game on a server is simulated there, and an engine without the choice isn't asked.
    Run("ServerLobbySession = true UpdateGame() ServerLobbySession = nil");
    EXPECT_EQ(Str("return table.getn(ownTold) .. ' ' .. tostring(ownTold[2])"), "2 false");
    Run("lobbyComm.SetOwnPrograms = nil gameInfo.GameOptions.ScfaOwnPrograms = 'Off' UpdateGame()");
    EXPECT_EQ(Num("return table.getn(ownTold)"), 2.0);
  }

  TEST_F(
    LuaLobbyCarriedPlayers,
    WhatTheEngineSaysShowsInThePlayersLanguage
  )
  {
    Run(R"(
      lobbyImports['/scfa/modules/lua/ui/launcher/enginetext.lua'] = {
        Say = function(text) return text == 'KickedByHost' and text or 'de:' .. text end,
      }
      InitLobbyComm()
      lobbyComm:SystemMessage('Simulating: Ann. Carried: Bob by Ann.')
      AddChatText('Every PC simulates this game: ha.', '20')
      AddChatText('<<From Ann>> Bob said no.')
      lobbyComm:Ejected('KickedByHost')
    )");
    EXPECT_EQ(Str("return chat[1]"), "de:Simulating: Ann. Carried: Bob by Ann.");
    EXPECT_EQ(Str("return chat[2]"), "Every PC simulates this game: ha."); // a player wrote it
    EXPECT_EQ(Str("return chat[3]"), "<<From Ann>> Bob said no."); // a whisper, which FAF's lobby adds with no player
    EXPECT_EQ(Str("return out"), "KickedByHost"); // one of FAF's own keys, which FAF's lobby translates
  }

  TEST_F(
    LuaLobbyCarriedPlayers,
    AServerLobbyAndARestoredSaveKeepTheModeOff
  )
  {
    Run(R"(
      InitLobbyComm()
      gameInfo.GameOptions.ScfaCarriedPlayers = 'On'
      ServerLobbySession = true
      UpdateGame()
    )");
    EXPECT_EQ(Num("return table.getn(told)"), 1.0);
    EXPECT_TRUE(Bool("return told[1] == false"));

    Run(R"(
      ServerLobbySession = nil
      restoring = true
      ScfaLobbyApi.Restore = { Active = function() return restoring end }
      UpdateGame()
    )");
    EXPECT_EQ(Num("return table.getn(told)"), 1.0);
    Run("restoring = false UpdateGame()");
    EXPECT_EQ(Num("return table.getn(told)"), 2.0);
    EXPECT_TRUE(Bool("return told[2] == true"));
  }

  TEST_F(
    LuaLobbyCarriedPlayers,
    TheTipSaysWhyAGameWithTheModeOnStaysPlain
  )
  {
    Run(R"(
      InitLobbyComm()
      Rows(2)
      Seat(1, '10', 'Ann')
      gameInfo.PlayerOptions[2] = { OwnerID = '0', PlayerName = 'AI', Human = false }
      plan = { on = true, active = false, reason = 'every PC is fast enough', players = {} }
      lobbyComm:CarryPlanChanged()
    )");
    EXPECT_EQ(
      Str("return ScfaLobbyApi.CarryNote(1)"),
      "Carried Players is on, and every PC simulates this game: every PC is fast enough."
    );
    EXPECT_TRUE(Bool("return ScfaLobbyApi.CarryNote(2) == nil"));
    EXPECT_EQ(Num("return made"), 0.0);

    Run("plan = { on = false, active = false, reason = 'the host turned carried players off', players = {} }");
    Run("lobbyComm:CarryPlanChanged()");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.CarryNote(1) == nil"));
  }

  TEST_F(
    LuaLobbyCarriedPlayers,
    AnotherPlayersGameDoesNotSetTheChoice
  )
  {
    Run(R"(
      host = false
      InitLobbyComm()
      gameInfo.GameOptions.ScfaCarriedPlayers = 'On'
      UpdateGame()
    )");
    EXPECT_EQ(Num("return table.getn(told)"), 0.0);
  }

  TEST_F(
    LuaLobbyCarriedPlayers,
    ThePlanShowsInThePlayersRows
  )
  {
    Run(R"(
      InitLobbyComm()
      Rows(4)
      Seat(1, '10', 'Ann')
      Seat(2, '11', 'Bob')
      Seat(3, '12', 'Cid')
      GUI.slots[2].CPUSpeedBar.scfaSpeedText = FakeText()
      GUI.slots[3].CPUSpeedBar.scfaSpeedText = FakeText()
      plan = { on = true, active = true, players = {
        ['10'] = { simulates = true, carries = { '12' } },
        ['11'] = { simulates = true, carries = {} },
        ['12'] = { carriedBy = '10' },
      } }
      lobbyComm:CarryPlanChanged()
    )");
    // FAF's update of each filled row ran first; the empty row was left alone.
    EXPECT_EQ(Num("return bars"), 3.0);
    // Without a speed over the bar, the word says it.
    EXPECT_EQ(Str("return GUI.slots[1].CPUSpeedBar.scfaCarryTag.text"), "simulates");
    EXPECT_EQ(Str("return GUI.slots[1].CPUSpeedBar.scfaCarryTag.colour"), "ff8fd97c");
    // With one, the speed turns green and no word covers it.
    EXPECT_EQ(Str("return GUI.slots[2].CPUSpeedBar.scfaSpeedText.colour"), "ff8fd97c");
    EXPECT_TRUE(Bool("return GUI.slots[2].CPUSpeedBar.scfaCarryTag == nil"));
    EXPECT_TRUE(Bool("return GUI.slots[2].CPUSpeedBar.scfaSpeedText.hidden == false"));
    // A carried player's speed doesn't count for the game: the word stands in its place.
    EXPECT_EQ(Str("return GUI.slots[3].CPUSpeedBar.scfaCarryTag.text"), "carried");
    EXPECT_TRUE(Bool("return GUI.slots[3].CPUSpeedBar.scfaSpeedText.hidden == true"));
    EXPECT_TRUE(Bool("return GUI.slots[4].CPUSpeedBar.scfaCarryTag == nil"));

    EXPECT_EQ(Str("return ScfaLobbyApi.CarryNote(1)"), "Simulates the game and carries Cid.");
    EXPECT_EQ(Str("return ScfaLobbyApi.CarryNote(2)"), "Simulates the game.");
    EXPECT_EQ(
      Str("return ScfaLobbyApi.CarryNote(3)"),
      "Carried: this PC doesn't simulate the game. Ann's PC sends it what its player sees and takes its orders."
    );
    EXPECT_TRUE(Bool("return ScfaLobbyApi.CarryNote(4) == nil"));
    EXPECT_TRUE(Bool("return ScfaLobbyApi.CarryPlan().active == true"));
    EXPECT_EQ(Str("return ScfaLobbyApi.CarryPart(1)"), "simulates");
    EXPECT_EQ(Str("return ScfaLobbyApi.CarryPart(3)"), "carried");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.CarryPart(4) == nil"));

    // Every PC simulates again: the words go and the speeds are plain.
    Run("plan = { active = false, players = {} } lobbyComm:CarryPlanChanged()");
    EXPECT_TRUE(Bool("return GUI.slots[1].CPUSpeedBar.scfaCarryTag.hidden == true"));
    EXPECT_TRUE(Bool("return GUI.slots[3].CPUSpeedBar.scfaCarryTag.hidden == true"));
    EXPECT_EQ(Str("return GUI.slots[3].CPUSpeedBar.scfaCarryTag.text"), "");
    EXPECT_EQ(Str("return GUI.slots[2].CPUSpeedBar.scfaSpeedText.colour"), "plain");
    EXPECT_TRUE(Bool("return ScfaLobbyApi.CarryNote(3) == nil"));
    EXPECT_EQ(Num("return made"), 2.0);
  }

  TEST_F(
    LuaLobbyCarriedPlayers,
    ALobbyOfAnEngineWithoutTheModeShowsNothing
  )
  {
    Run(R"(
      lobbyComm = { IsHost = function() return true end }
      Rows(2)
      Seat(1, '10', 'Ann')
      Seat(2, '11', 'Bob')
      gameInfo.GameOptions.ScfaCarriedPlayers = 'On'
      UpdateGame()
    )");
    EXPECT_EQ(Num("return made"), 0.0);
    EXPECT_EQ(Num("return table.getn(told)"), 0.0);
    EXPECT_TRUE(Bool("return ScfaLobbyApi.CarryNote(1) == nil"));
  }
} // namespace
