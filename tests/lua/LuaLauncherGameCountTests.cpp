// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The open games' count beside Custom games in Play's strip (data/scfa/modules/lua/ui/launcher/launcher.lua): it counts
// FAF's and our servers' open games, stays on every page of Play and on no other strip, and the list under it starts at
// the page's top with no heading of its own. The checks are appended to the launcher's source so they reach its local
// functions.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherGameCount : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LoadLauncherLang();
      Run(R"LUA(
        low = false
        -- A control that takes any call, with edges that keep what they are set to.
        function Control()
          local control = {}
          for _, name in { 'Left', 'Right', 'Top', 'Bottom', 'Width', 'Height', 'Depth' } do
            local edge = { Set = function(self, value) self.value = value end }
            control[name] = setmetatable(edge, { __call = function(self)
              if type(self.value) == 'number' then return self.value end
              return self.value and self.value() or 0
            end })
          end
          return setmetatable(control, { __index = function() return function() return Control() end end })
        end
        theme = setmetatable({
          Colors = {}, Scale = function(n) return n end, Low = function() return low end,
          SetVisible = function(control, visible) control.visible = visible end,
        }, { __index = function() return Control end })
        fafGames = {}
        cards = setmetatable({ OpenGames = function() return fafGames end }, { __index = function() return Control end })
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/theme.lua' then return theme end
          if path == '/scfa/modules/lua/ui/launcher/gamecards.lua' then return cards end
          return setmetatable({}, { __index = function() return Control end })
        end
        function LOG() end
        function WARN() end
        function GetPreference() return nil end
        function GetFrame() return Control() end
        function GetSystemTimeSeconds() return 0 end
        status = { signIn = 'signedin', lobby = 'signedin' }
        function FafOnline_Status() return status end
        serverGames = {}
        function FafOnline_ServerGames() return serverGames end
        -- A strip whose tabs note the page they mark, the count they show and how often they were set.
        function Strip()
          local strip = Control()
          strip.tabs = { sets = 0, Set = function(self, chosen, counts)
            self.chosen, self.online, self.sets = chosen, counts.online, self.sets + 1
          end }
          return strip
        end
      )LUA");
    }

    void RunInLauncher(
      const std::string& checks
    )
    {
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()} + checks);
    }
  };

  TEST_F(
    LuaLauncherGameCount,
    AClientServerGameKeepsItsRegionAndWhetherAPlayerMadeIt
  )
  {
    RunInLauncher(R"LUA(
      local function Item(kind, region)
        return ServerGameItem({ key = 'k', name = 'Game', state = 'lobby', kind = kind, region = region, host = 'Ann' })
      end
      assert(Item('player', 'Moscow').byPlayer and Item('player', 'Moscow').region == 'Moscow')
      assert(Item('room', 'Moscow').byPlayer)
      assert(not Item('server').byPlayer and Item('server').region == nil)
    )LUA");
  }

  TEST_F(
    LuaLauncherGameCount,
    TheStripCountsTheOpenGamesOnEveryPageOfPlay
  )
  {
    RunInLauncher(R"LUA(
      local launcher = setmetatable({
        page = 'matchmaking', low = false, hosted = true, lastStatus = status,
        topBar = false, content = Control(), playStrip = Strip(), vaultStrip = Strip(),
      }, { __index = Launcher })
      launcher.TakeFafAnswer, launcher.FollowPartySearch = function() end, function() end
      local play, vault = launcher.playStrip.tabs, launcher.vaultStrip.tabs

      -- Open games of both lists count; a game being played and a lobby that ended don't.
      fafGames = { { state = 'open' }, { state = 'open' }, { state = 'playing' } }
      serverGames = { { key = 'a', name = 'A', state = 'lobby' }, { key = 'b', name = 'B', state = 'game' },
        { key = 'c', name = 'C', state = 'ended' } }
      launcher:Refresh()
      assert(play.chosen == 'matchmaking' and play.online == 3, tostring(play.online))
      -- The same count again leaves the strip alone; a game more is shown while the player is on another page of Play.
      local sets = play.sets
      launcher:Refresh()
      assert(play.sets == sets)
      table.insert(fafGames, { state = 'open' })
      launcher:Refresh()
      assert(play.online == 4)

      -- The count stays when the page changes, and no other strip gets it.
      launcher.topBar = Control()
      launcher.page = 'lan'
      launcher:PlaceContent()
      assert(play.chosen == 'lan' and play.online == 4)
      launcher.page = 'maps'
      launcher:PlaceContent()
      assert(vault.chosen == 'maps' and vault.online == nil)

      -- No game, or signed out: no count.
      launcher.page = 'matchmaking'
      fafGames, serverGames = {}, {}
      launcher:CountOpenGames()
      assert(play.online == nil)
      fafGames = { { state = 'open' } }
      launcher:CountOpenGames()
      assert(play.online == 1)
      status.signIn = 'signedout'
      launcher:CountOpenGames()
      assert(play.online == nil)
      -- A low window's strip has no room for it.
      status.signIn, low = 'signedin', true
      launcher:CountOpenGames()
      assert(play.online == nil)
    )LUA");
  }

  TEST_F(
    LuaLauncherGameCount,
    TheListStartsAtThePagesTop
  )
  {
    for (const char* const isLow : {"false", "true"}) {
      SCOPED_TRACE(isLow);
      Run(std::string("low = ") + isLow);
      RunInLauncher(R"LUA(
        local page = Control()
        page.Top:Set(120)
        local launcher = setmetatable({ page = 'online' }, { __index = Launcher })
        function FafOnline_Games() return {} end
        BuildOnlinePage(launcher, page)
        assert(launcher.online.games.Top() == 120, tostring(launcher.online.games.Top()))
        assert(rawget(launcher.online, 'tabs') == nil)
      )LUA");
    }
  }
} // namespace
