// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's pages built on first use (data/scfa/modules/lua/ui/launcher/launcher.lua): the menu over a lobby
// room preloads none, a replay asked for during the menu battle goes on on the Replays page even when that page
// was still waiting to be built, and a live game asked for when that page can't be built changes nothing. The checks
// are appended to the module's source so they reach its local tables.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  using LuaLauncherPreload = scfa_lua_tests::LuaFixture;

  [[nodiscard]] std::string ReadLuaFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  TEST_F(
    LuaLauncherPreload,
    TheHostedMenuPreloadsNothingAndABattleReplayGoesOnOnTheReplaysPage
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          return setmetatable({}, { __index = function() return function() end end })
      end
      function LOG() end
      function WARN() end
      function ForkThread() end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/launcher.lua") + R"LUA(
      local function Fake(hosted)
          local built = {}
          local menu = setmetatable({ hosted = hosted, preloadDelay = 0, pendingPages = { chat = 'chatpage' } },
              { __index = Launcher })
          function menu:PageView(name) table.insert(built, name) self.pendingPages[name] = nil end
          return menu, built
      end
      -- Over a lobby room: no page is built between refreshes.
      local hostedMenu, hostedBuilt = Fake(true)
      hostedMenu:PreloadStep(1)
      assert(table.getn(hostedBuilt) == 0 and hostedMenu.pendingPages.chat, 'the hosted menu preloaded')
      -- The launcher itself: the next page is built.
      local menu, built = Fake(false)
      menu:PreloadStep(1)
      assert(built[1] == 'chat', 'nothing preloaded')

      -- After the battle: the Replays page is built on asking, then the replay goes on there.
      local resumed = setmetatable({}, { __index = Launcher })
      local watched, shown, direct
      local view = { WatchPath = function(self, path) watched = path end }
      function resumed:PageView(name) if name == 'replays' then return view end end
      function resumed:Replays() shown = true end
      function resumed:WatchReplay(path) direct = path end
      resumed:ResumeAfterBattle({ method = 'WatchReplay', args = { 'replays/a.scfareplay' } })
      assert(watched == 'replays/a.scfareplay' and shown and not direct, 'not on the Replays page')
      -- No Replays page at all: the replay is watched directly.
      watched, shown = nil, nil
      function resumed:PageView() return nil end
      resumed:ResumeAfterBattle({ method = 'WatchReplay', args = { 'replays/b.scfareplay' } })
      assert(direct == 'replays/b.scfareplay' and not watched)

      -- A live game asked for while the Replays page can't be built: the launcher stays where it is.
      local live = setmetatable({ page = 'online' }, { __index = Launcher })
      function live:ShowPage() end
      live:WatchLiveReplay('12345')
      assert(live.page == 'online')
    )LUA");
  }
} // namespace
