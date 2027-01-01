// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #753): "Observe" in the launcher's game details. The launcher keeps the
// wish (launcher/joinobserve.lua), a full game stays joinable for it (gamecards.lua WhyNotJoinable), and the room view
// (room/roomview.lua TakeObserveWish) presses FAF's Become observer once the lobby has seated the player.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  std::string ReadFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  /**
   * `text` as a Lua string literal (Lua 5.0 has no long brackets with levels).
   */
  std::string Quoted(
    const std::string& text
  )
  {
    std::string out = "\"";
    for (const char c : text) {
      switch (c) {
      case '\\':
        out += "\\\\";
        break;
      case '"':
        out += "\\\"";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      default:
        out += c;
      }
    }
    return out + "\"";
  }

  class LuaLauncherObserve : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * `path` (under the launcher's Lua folder) run as a module of its own, into the global `name`.
     */
    void LoadModule(
      const std::string& name,
      const std::string& path
    )
    {
      Run(
        "local chunk = assert(loadstring(" + Quoted(ReadFile(path)) + "))\n" + name +
        " = setmetatable({}, { __index = _G })\n"
        "setfenv(chunk, " +
        name + ")\nchunk()"
      );
    }

    void SetUp() override
    {
      LoadLauncherLang();
      Run(R"(
        now = 1000
        function GetSystemTimeSeconds() return now end
        function LOG() end
        modules = {}
        function import(path)
          return modules[path] or {}
        end
        modules['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang
      )");
      LoadModule("JoinObserve", std::string(SCFA_LAUNCHER_LUA_DIR) + "/joinobserve.lua");
      Run("modules['/scfa/modules/lua/ui/launcher/joinobserve.lua'] = JoinObserve");
    }
  };

  TEST_F(
    LuaLauncherObserve,
    AWishLastsUntilClearedOrFiveMinutes
  )
  {
    EXPECT_FALSE(Bool("return JoinObserve.Pending()"));
    Run("JoinObserve.Request('42')");
    EXPECT_TRUE(Bool("return JoinObserve.Pending()"));
    EXPECT_EQ(Str("return JoinObserve.Uid()"), "42");
    Run("now = now + 299");
    EXPECT_TRUE(Bool("return JoinObserve.Pending()"));
    Run("now = now + 2");
    EXPECT_FALSE(Bool("return JoinObserve.Pending()"));
    Run("JoinObserve.Request('43') JoinObserve.Clear()");
    EXPECT_FALSE(Bool("return JoinObserve.Pending()"));
  }

  TEST_F(
    LuaLauncherObserve,
    FullCustomLobbiesAcceptJoinAndObserve
  )
  {
    LoadModule("Cards", std::string(SCFA_LAUNCHER_LUA_DIR) + "/gamecards.lua");
    Run(R"(
      status = { loadedMod = 'faf' }
      full = { source = 'faf', state = 'open', featuredMod = 'faf', maxPlayers = 2, players = 2 }
      function Why(game, asObserver) return tostring(Cards.WhyNotJoinable(game, status, asObserver)) end
    )");
    EXPECT_TRUE(Bool("return Cards.JoinAsObserver(full)"));
    Run("full.teams = { {team = -1, players = {'Watcher'}} }");
    EXPECT_FALSE(Bool("return Cards.JoinAsObserver(full)"));
    Run("full.players = 3");
    EXPECT_TRUE(Bool("return Cards.JoinAsObserver(full)"));
    Run("full.maxPlayers = 0");
    EXPECT_FALSE(Bool("return Cards.JoinAsObserver(full)"));
    Run("full.maxPlayers = 2");
    EXPECT_FALSE(Bool("return Cards.JoinAsObserver({source = 'server', state = 'open', players = 2, maxPlayers = 2})"));
    EXPECT_EQ(Str("return Why(full)"), "nil");
    EXPECT_EQ(Str("return Why(full, true)"), "nil");
    EXPECT_EQ(Str("return Why({ source = 'server', joinable = false, why = 'Full' })"), "Full");
    Run("status.loadedMod = 'coop'; full.featuredMod = 'coop'");
    EXPECT_FALSE(Bool("return Cards.JoinAsObserver(full)"));
    EXPECT_EQ(Str("return Why(full)"), "The game is full.");
    // Started games and games on our servers stay closed to it.
    Run("full.state = 'playing'; full.featuredMod = 'faf'");
    EXPECT_FALSE(Bool("return Cards.JoinAsObserver(full)"));
    EXPECT_EQ(Str("return Why(full, true)"), "The game has started.");
    EXPECT_NE(Str("return Why({ source = 'server', joinable = true }, true)"), "nil");
    EXPECT_EQ(Str("return Why({ source = 'server', joinable = true })"), "nil");
    // FAF's lobby lets a player who searches for a match join none of its games.
    Run("full.state = 'open'; status.loadedMod = 'faf'; status.matchmaking = 'searching'");
    EXPECT_EQ(Str("return Why(full)"), "Stop the search for a match first, on the Matchmaking page.");
    EXPECT_EQ(Str("return Why({ source = 'server', joinable = true })"), "nil");
    Run("status.matchmaking = 'cancelled'");
    EXPECT_EQ(Str("return Why(full)"), "nil");
  }

  class LuaRoomObserveWish : public LuaLauncherObserve
  {
  protected:
    void SetUp() override
    {
      LuaLauncherObserve::SetUp();
      Run(R"(
        modules['/scfa/modules/lua/ui/launcher/theme.lua'] = { Colors = {}, Scale = function(n) return n end,
          SetVisible = function(cell, visible) cell.visible = visible end,
          SetText = function(cell, text) cell.shown = text end, SetColor = function() end }
      )");
      Run(ReadFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../room/roomview.lua"));
      Run(R"(
        local Room
        for i = 1, 100 do
          local name, value = debug.getupvalue(Create, i)
          if name == 'LobbyView' then Room = value end
        end
        room = setmetatable({}, Room)
        clicks = 0
        button = { hidden = false, disabled = false,
                   IsHidden = function(self) return self.hidden end,
                   IsDisabled = function(self) return self.disabled end,
                   OnClick = function(self) clicks = clicks + 1 end }
        api = { host = false, single = false, observer = false,
                IsHost = function() return api.host end, IsSinglePlayer = function() return api.single end,
                IsLocalObserver = function() return api.observer end }
        function Take(seated) room:TakeObserveWish(api, seated, button) return clicks end
      )");
    }
  };

  TEST_F(
    LuaRoomObserveWish,
    ASeatedJoinerMovesToTheObserversOnce
  )
  {
    Run("JoinObserve.Request('42')");
    EXPECT_EQ(Num("return Take(false)"), 0.0); // not seated yet: the wish waits
    EXPECT_TRUE(Bool("return JoinObserve.Pending()"));
    EXPECT_EQ(Num("return Take(true)"), 1.0);
    EXPECT_FALSE(Bool("return JoinObserve.Pending()"));
    EXPECT_EQ(Num("return Take(true)"), 1.0); // the button swaps back: never a second press
  }

  TEST_F(
    LuaRoomObserveWish,
    AJoinerSeatedAsAnObserverOrAHostIsLeftAsItIs
  )
  {
    Run("JoinObserve.Request('42') api.observer = true");
    EXPECT_EQ(Num("return Take(false)"), 0.0);
    EXPECT_FALSE(Bool("return JoinObserve.Pending()"));
    Run("JoinObserve.Request('42') api.observer = false api.host = true");
    EXPECT_EQ(Num("return Take(true)"), 0.0);
    EXPECT_FALSE(Bool("return JoinObserve.Pending()"));
  }

  /**
   * FAF's own screen (the classic lobby, or the fallback after an error) still turns the seat into an observer's.
   */
  TEST_F(
    LuaRoomObserveWish,
    TheClassicScreenStillMovesASeatedJoiner
  )
  {
    Run(R"(
      slot = nil
      api.LocalSlot = function() return slot end
      api.GUI = function() return { becomeObserver = button } end
      room.classic = true
      room.api = api
      JoinObserve.Request('42')
    )");
    Run("room:Refresh()");
    EXPECT_EQ(Num("return clicks"), 0.0);
    Run("slot = 3 room:Refresh()");
    EXPECT_EQ(Num("return clicks"), 1.0);
    EXPECT_FALSE(Bool("return JoinObserve.Pending()"));
  }

  TEST_F(
    LuaRoomObserveWish,
    AReadyPlayerOrNoWishPressesNothing
  )
  {
    EXPECT_EQ(Num("return Take(true)"), 0.0);
    Run("JoinObserve.Request('42') button.disabled = true");
    EXPECT_EQ(Num("return Take(true)"), 0.0);
    EXPECT_TRUE(Bool("return JoinObserve.Pending()")); // pressed once the button is back
    Run("button.disabled = false");
    EXPECT_EQ(Num("return Take(true)"), 1.0);
  }
} // namespace
