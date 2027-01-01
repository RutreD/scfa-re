// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The matchmaker's lobby with carried players (data/scfa/lua/ui/lobby/autolobby/autolobbycontroller.lua): the host's
// game passes the match's game option ScfaCarriedPlayers to the engine as it starts hosting, and every game writes the
// host's plan under the connection grid.

#include <fstream>
#include <iterator>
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

  class LuaAutolobbyCarriedPlayers : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      // The engine's lobby methods are C functions, which this Lua's `type` names 'cfunction': the stand-ins are too.
      for (const char* const name : {"GetCarryPlan", "SetCarriedPlayers", "SetOwnPrograms"}) {
        lua_pushstring(L(), (std::string("Fake") + name).c_str());
        lua_pushcclosure(L(), &Forward, 1);
        lua_setglobal(L(), (std::string("Native") + name).c_str());
      }
      Run(scfa_lua_tests::kLobbyHookPrelude);
      // FAF's controller as far as the hook uses it, its screen, and the lobby object the engine makes of the class.
      Run(R"(
        warnings = {}
        function WARN(text) table.insert(warnings, tostring(text)) end
        calls = {}
        told = {}
        made = 0
        plan = { on = false, active = false, text = '', players = {} }
        function FakeGetCarryPlan() return plan end
        function FakeSetCarriedPlayers(self, on)
          table.insert(calls, 'choice')
          table.insert(told, on)
        end
        toldOwn = {}
        function FakeSetOwnPrograms(self, on) table.insert(toldOwn, on) end
        AutolobbyCommunications = {
          LaunchFailed = function(self, reason) fafTold = reason end,
          CreateLaunchStatus = function() return 'Ready' end,
          Hosting = function() table.insert(calls, 'hosting') end,
          GetCarryPlan = NativeGetCarryPlan,
          SetCarriedPlayers = NativeSetCarriedPlayers,
          SetOwnPrograms = NativeSetOwnPrograms,
        }
        AutolobbyEngineStrings = {}
        screen = { ConnectionMatrix = {} }
        lobbyImports['/lua/ui/lobby/autolobby/autolobbyinterface.lua'] = { GetSingleton = function() return screen end }
        lobbyImports['/lua/maui/layouthelpers.lua'] = {
          CenteredBelow = function(control, above) control.above = above end,
        }
        lobbyImports['/lua/ui/uiutil.lua'] = {
          CreateText = function(parent, text)
            made = made + 1
            return {
              text = text,
              parent = parent,
              SetText = function(self, value) self.text = value end,
              SetDropShadow = function() end,
              DisableHitTest = function() end,
            }
          end,
        }
        function Lobby(options)
          return setmetatable({ GameOptions = options }, { __index = AutolobbyCommunications })
        end
      )");
      LoadHook();
    }

    /**
     * The hook wraps its calls in pcall and writes a warning when one fails: no test here expects one.
     */
    void TearDown() override
    {
      EXPECT_EQ(Num("return table.getn(warnings)"), 0) << Str("return table.concat(warnings, '; ')");
    }

    void LoadHook()
    {
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/lobby/autolobby/autolobbycontroller.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };

  TEST_F(
    LuaAutolobbyCarriedPlayers,
    TheHostsGameTellsTheEngineTheMatchsOptionBeforeItHosts
  )
  {
    Run("Lobby({ ScfaCarriedPlayers = 'On' }):Hosting()");
    EXPECT_EQ(Str("return table.concat(calls, ' ')"), "choice hosting");
    EXPECT_TRUE(Bool("return told[1] == true"));

    // A match without the option, or with it off, is a game as before.
    Run("Lobby({}):Hosting()");
    EXPECT_TRUE(Bool("return told[2] == false"));
    Run("Lobby({ ScfaCarriedPlayers = 'Off' }):Hosting()");
    EXPECT_TRUE(Bool("return told[3] == false"));
    EXPECT_EQ(Num("return table.getn(told)"), 3.0);
  }

  TEST_F(
    LuaAutolobbyCarriedPlayers,
    TheMatchsOptionTurnsCrashProtectionOn
  )
  {
    Run("Lobby({ ScfaOwnPrograms = 'On' }):Hosting()");
    EXPECT_TRUE(Bool("return toldOwn[1] == true and told[1] == false"));
    Run("Lobby({ ScfaOwnPrograms = 'Off' }):Hosting()");
    Run("Lobby({}):Hosting()");
    EXPECT_TRUE(Bool("return toldOwn[2] == false and toldOwn[3] == false"));
  }

  TEST_F(
    LuaAutolobbyCarriedPlayers,
    ThePlanAndAFailedLaunchShowInThePlayersLanguage
  )
  {
    Run(R"(
      lobbyImports['/scfa/modules/lua/ui/launcher/enginetext.lua'] = { Say = function(text) return 'de:' .. text end }
      plan = { on = true, active = true, text = 'Simulating: Ann. Carried: Bob by Ann.', players = {} }
      lobby = Lobby({})
      lobby.LaunchFailure = 'shown by FAF'
      function FafOnline_MatchProblem(text) noted = text end
      lobby:CarryPlanChanged()
      lobby:LaunchFailed('This game has no address for the PC that simulates for it.')
      warnings = {} -- the reason, which goes to the log too
    )");
    EXPECT_EQ(Str("return screen.ScfaCarryPlan.text"), "de:Simulating: Ann. Carried: Bob by Ann.");
    EXPECT_EQ(Str("return lobby.ScfaLaunchFailure"), "de:This game has no address for the PC that simulates for it.");
    EXPECT_EQ(Str("return fafTold"), "de:This game has no address for the PC that simulates for it.");
    // The log and the launcher's note keep the engine's words.
    EXPECT_EQ(Str("return noted"), "This game has no address for the PC that simulates for it.");
  }

  TEST_F(
    LuaAutolobbyCarriedPlayers,
    AGameOnAServerKeepsTheModeOff
  )
  {
    Run("ServerLobbySession = true Lobby({ ScfaCarriedPlayers = 'On' }):Hosting()");
    EXPECT_EQ(Str("return table.concat(calls, ' ')"), "hosting");
  }

  TEST_F(
    LuaAutolobbyCarriedPlayers,
    EveryPlayersScreenShowsThePlanUnderTheConnectionGrid
  )
  {
    // A joined player's game: it never hosts, and the engine calls it when the host's plan arrives.
    Run(R"(
      joined = Lobby({})
      joined:CarryPlanChanged()
    )");
    EXPECT_EQ(Num("return made"), 0.0);

    Run("plan = { on = true, active = false, text = 'Every PC simulates this game: every PC is fast enough.' }");
    Run("joined:CarryPlanChanged()");
    EXPECT_EQ(Str("return screen.ScfaCarryPlan.text"), "Every PC simulates this game: every PC is fast enough.");
    EXPECT_TRUE(Bool("return screen.ScfaCarryPlan.parent == screen"));
    EXPECT_TRUE(Bool("return screen.ScfaCarryPlan.above == screen.ConnectionMatrix"));

    Run("plan = { on = true, active = true, text = 'Simulating: Ann, Bob. Carried: Cid by Ann.' }");
    Run("joined:CarryPlanChanged()");
    EXPECT_EQ(Str("return screen.ScfaCarryPlan.text"), "Simulating: Ann, Bob. Carried: Cid by Ann.");
    EXPECT_EQ(Num("return made"), 1.0);

    Run("plan = { on = false, active = false, text = 'Every PC simulates this game: the mode is off.' }");
    Run("joined:CarryPlanChanged()");
    EXPECT_EQ(Str("return screen.ScfaCarryPlan.text"), "");
    EXPECT_EQ(Num("return table.getn(told)"), 0.0);
  }

  TEST_F(
    LuaAutolobbyCarriedPlayers,
    APlanAfterTheScreenOrTheLobbyIsGoneShowsNothing
  )
  {
    Run(R"(
      plan = { on = true, active = true, text = 'Simulating: Ann, Bob. Carried: Cid by Ann.' }
      closed = Lobby({})
      closed.destroyed = true
      closed:CarryPlanChanged()
      screen.destroyed = true
      Lobby({}):CarryPlanChanged()
    )");
    EXPECT_EQ(Num("return made"), 0.0);
  }

  TEST_F(
    LuaAutolobbyCarriedPlayers,
    AnEngineWithoutTheModeHostsAsBefore
  )
  {
    Run(R"(
      AutolobbyCommunications.GetCarryPlan = nil
      AutolobbyCommunications.SetCarriedPlayers = nil
      old = Lobby({ ScfaCarriedPlayers = 'On' })
      old:Hosting()
      old:CarryPlanChanged()
    )");
    EXPECT_EQ(Str("return table.concat(calls, ' ')"), "hosting");
    EXPECT_EQ(Num("return made"), 0.0);
  }
} // namespace
