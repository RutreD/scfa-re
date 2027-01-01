// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// FAF's servers in the launcher (data/scfa/modules/lua/ui/launcher/servers.lua): the engine's four entries are two
// servers and two ways to each, directly or through FAF's relay in Russia, and the launcher offers them as two choices.
// The checks are appended to the launcher's source so they reach its local functions.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherServers : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LoadLauncherLang();
      LoadLauncherServers();
      Run(R"LUA(
        -- A control that takes any call; what the checks look at is noted on it.
        function Control()
          local control = { visible = true }
          for _, name in { 'Left', 'Right', 'Top', 'Bottom', 'Width', 'Height', 'Depth' } do
            local edge = { Set = function(self, value) self.value = value end }
            control[name] = setmetatable(edge, { __call = function(self)
              if type(self.value) == 'function' then return self.value() end
              return type(self.value) == 'number' and self.value or 0
            end })
          end
          return setmetatable(control, { __index = function() return function() return Control() end end })
        end
        choices = {}
        theme = {
          Colors = {}, Scale = function(n) return n end, Low = function() return low end,
          SetText = function(control, text) control.shown = text end,
          SetVisible = function(control, visible) control.visible = visible end,
          Text = function() return Control() end,
          Choice = function(parent, label, width, pick)
            local choice = Control()
            choice.shown, choice.text, choice.wide, choice.onPick = label, choice, width, pick
            table.insert(choices, choice)
            return choice
          end,
        }
        setmetatable(theme, { __index = function() return Control end })
        layout = setmetatable({ AtTopIn = function(control, parent, offset) control.at = offset end },
          { __index = function() return function() end end })
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/servers.lua' then return launcherServers end
          if path == '/scfa/modules/lua/ui/launcher/theme.lua' then return theme end
          if path == '/lua/maui/layouthelpers.lua' then return layout end
          return setmetatable({}, { __index = function() return Control end })
        end
        function LOG() end
        function WARN() end
        function GetPreference() return nil end
        function GetFrame() return Control() end
        function GetSystemTimeSeconds() return 0 end
        -- The engine's four, as FafOnline_Server lists them: a server's two entries keep one sign-in.
        accounts = { main = 'Scout', test = '' }
        function FafOnline_Server()
          return { name = 'main', servers = {
            { name = 'main', account = accounts.main }, { name = 'test', account = accounts.test },
            { name = 'main-ru', account = accounts.main }, { name = 'test-ru', account = accounts.test } } }
        end
        function FafOnline_SetServer(name) picked = name return true end
        status = { signIn = 'signedout', lobby = 'off', login = '', message = '', code = '', url = '', server = 'main' }
        function FafOnline_Status() return status end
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
    LuaLauncherServers,
    AnEntryIsAServerAndTheWayToIt
  )
  {
    Run(R"LUA(
      local S = launcherServers
      for _, want in { { 'main', 'main', '' }, { 'test', 'test', '' }, { 'main-ru', 'main', '-ru' },
          { 'test-ru', 'test', '-ru' }, { 'elsewhere', 'main', '' } } do
        local name, base, region = want[1], want[2], want[3]
        assert(S.Base(name) == base and S.Region(name) == region, name)
        assert(S.IsTest(name) == (base == 'test'), name)
        assert(name == 'elsewhere' or S.Named(base, region) == name)
        assert(S.Names(name) == S.Names(base))
      end
      -- No name yet: the main server, directly, as the engine takes it.
      assert(S.Base(nil) == 'main' and S.Region(nil) == '')
      assert(S.Short(nil) == 'FAF' and S.Short('main-ru') == 'FAF via Russia')
      assert(S.Short('test') == 'FAF test server' and S.Short('test-ru') == 'FAF test server via Russia')
    )LUA");
  }

  TEST_F(
    LuaLauncherServers,
    TheMenusOfferBothServersAndBothWays
  )
  {
    RunInLauncher(R"LUA(
      local function Labels(server)
        local labels = {}
        for _, item in setmetatable({ lastStatus = { server = server } }, { __index = Launcher }):ProfileMenuItems() do
          if type(item.key) == 'string' and string.sub(item.key, 1, 7) == 'server:' then
            table.insert(labels, string.sub(item.key, 8) .. '=' .. item[1] .. (item.chosen and '*' or ''))
          end
        end
        return table.concat(labels, '|')
      end
      local function Same(got, want) assert(got == want, got) end
      -- The other server keeps the way, the other way keeps the server, and what is in use is marked. Only another
      -- server names the account it keeps a sign-in for.
      Same(Labels('main'), 'main=Main server*|test=Test server|main=Direct connection*|main-ru=Relay in Russia')
      Same(Labels('main-ru'), 'main-ru=Main server*|test-ru=Test server|main=Direct connection|main-ru=Relay in Russia*')
      Same(Labels('test-ru'), 'main-ru=Main server (Scout)|test-ru=Test server*|test=Direct connection|' ..
        'test-ru=Relay in Russia*')
      -- Picking the way in use changes nothing; the other one is taken.
      local pickItem
      Widgets.Dropdown = function(anchor, items, pick) pickItem = pick end
      local launcher = setmetatable({ lastStatus = { server = 'main-ru' }, ShowPage = function() end }, { __index = Launcher })
      launcher:ProfileMenu(nil)
      pickItem({ key = 'server:main-ru' })
      assert(picked == nil, tostring(picked))
      pickItem({ key = 'server:main' })
      Same(picked, 'main')
    )LUA");
  }

  /**
   * Two rows of buttons, inside the card and clear of each other; the way to the server makes room for the sign-in's
   * code and its buttons, which stand there once there is a code.
   */
  TEST_F(
    LuaLauncherServers,
    TheSignInCardChoosesTheServerAndTheWayToIt
  )
  {
    for (const char* const low : {"false", "true"}) {
      SCOPED_TRACE(low);
      Run(std::string("choices, low = {}, ") + low);
      RunInLauncher(R"LUA(
        local launcher = setmetatable({ page = 'online', ShowPage = function() end }, { __index = Launcher })
        BuildOnlinePage(launcher, Control())
        local view = launcher.online
        view.signIn.Left:Set(0)
        view.signIn.Width:Set(560)
        local rows = { view.regionChoices, view.serverChoices }
        for i, labels in { { 'FAF directly', 'FAF relay in Russia' }, { 'Main server (Scout)', 'Test server' } } do
          assert(table.getn(rows[i]) == 2)
          for j, label in labels do
            local choice = rows[i][j]
            assert(choice.shown == label, tostring(choice.shown))
            assert(choice.Left() >= 0 and choice.Left() + choice.wide <= 560, label)
          end
          assert(rows[i][1].at == rows[i][2].at and rows[i][2].Left() - rows[i][1].Left() >= rows[i][1].wide)
        end
        -- The line that says it is the same server stands between the rows (16 units of text).
        local way, server, line = rows[1][1].at, rows[2][1].at, view.regionTexts[2].at
        assert(line >= way + 32 and line + 16 <= server, way .. ' ' .. line .. ' ' .. server)

        local function Shown(name, code)
          status.server, status.code, status.signIn = name, code, code ~= '' and 'waiting' or 'signedout'
          status.secondsLeft = 60
          launcher.lastStatus = status
          RefreshOnline(launcher)
          local shown = {}
          for i, row in rows do
            for _, choice in row do
              if choice.visible then
                table.insert(shown, (i == 1 and 'way' .. choice.region or choice.server) .. (choice.selected and '*' or ''))
              end
            end
          end
          return table.concat(shown, ' ') .. (view.regionTexts[2].visible and ' +' or '')
        end
        local function Same(got, want) assert(got == want, got) end
        Same(Shown('main', ''), 'way* way-ru main* test +')
        Same(Shown('test-ru', ''), 'way way-ru* main test* +')
        Same(Shown('test-ru', 'ABCD-EFGH'), 'main test*')
        Same(Shown('main-ru', ''), 'way way-ru* main* test +')
        -- A pick changes one of the two and keeps the other.
        local function Pick(name, choice)
          status.server = name
          choice.onPick()
          return picked
        end
        Same(Pick('main-ru', view.serverChoices[2]), 'test-ru')
        Same(Pick('main', view.serverChoices[2]), 'test')
        Same(Pick('test', view.regionChoices[2]), 'test-ru')
        Same(Pick('test-ru', view.regionChoices[1]), 'test')
      )LUA");
    }
  }
} // namespace
