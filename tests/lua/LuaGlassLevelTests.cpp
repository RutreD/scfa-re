// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Options > Interface > Glass: the levels (data/scfa/modules/lua/ui/remaster/glasslevel.lua) and their rows
// (data/scfa/lua/options/options.lua).

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  [[nodiscard]] std::string LuaFile(
    const std::string& name
  )
  {
    std::ifstream in(name, std::ios::binary);
    EXPECT_TRUE(in.good()) << name;
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r');
    return text;
  }

  /**
   * The game's network window (data/scfa/modules/lua/ui/game/netglass.lua): what its Mode and Links chips say.
   */
  class LuaNetworkWindow : public scfa_lua_tests::LuaFixture
  {};

  TEST_F(
    LuaNetworkWindow,
    TheChipsNameSteamWhereTheLinksRunOverIt
  )
  {
    Run("function import() return {} end");
    Run(LuaFile(SCFA_GAME_UI_LUA_DIR "/netglass.lua"));
    Run(R"(
      function Chips(steam, a, b)
        local peers = { { connected = a ~= nil, path = a }, { connected = b ~= nil, path = b } }
        local mode, by = LinkChips({ mode = 'peer', links = 'native', steam = steam, peers = peers })
        return mode .. ' / ' .. by
      end)");
    EXPECT_EQ(Str("return Chips(false, 'direct', 'relayed')"), "P2P (ICE) / Native ICE (this game)");
    EXPECT_EQ(Str("return (LinkChips({ mode = 'peer', links = 'none', peers = {} }))"), "P2P"); // a LAN game
    EXPECT_EQ(Str("return Chips(true, 'steam', 'steam')"), "P2P (Steam) / Steam");
    EXPECT_EQ(Str("return Chips(true, 'steam', 'direct')"), "P2P (Steam) / Steam + ICE");
    EXPECT_EQ(Str("return Chips(true, 'steam', nil)"), "P2P (Steam) / Steam");
    EXPECT_EQ(Str("return Chips(true, 'direct', nil)"), "P2P (Steam) / Native ICE (this game)");
    EXPECT_TRUE(
      Bool("local mode, by = LinkChips({ mode = 'server' }) return mode == 'Game server' and by == 'The server'")
    );
  }

  /**
   * Issue #1478: a client's ping is 0 until something of it was timed.
   */
  TEST_F(
    LuaNetworkWindow,
    APingThatIsNotMeasuredIsADash
  )
  {
    Run("function import() return {} end");
    Run(LuaFile(SCFA_GAME_UI_LUA_DIR "/netglass.lua"));
    EXPECT_EQ(Str("return PingText(0)"), "\xE2\x80\x93");
    EXPECT_EQ(Str("return PingText(nil)"), "\xE2\x80\x93");
    EXPECT_EQ(Str("return PingText(100)"), "100 ms");
    EXPECT_EQ(Str("return PingText(0.4)"), "0 ms");      // measured, between two PCs in one house
    Run(LuaFile(SCFA_GAME_UI_LUA_DIR "/connglass.lua")); // the window for a player who doesn't answer
    EXPECT_EQ(Num("return PingBars({ ping = 0 })"), 0.0);
    EXPECT_EQ(Num("return PingBars({ ping = 0, ['local'] = true })"), 4.0);
    EXPECT_EQ(Num("return PingBars({ ping = 40 })"), 4.0);
    EXPECT_EQ(Num("return PingBars({ ping = 100 })"), 3.0);
    EXPECT_EQ(Num("return PingBars({ ping = 400, ['local'] = true })"), 1.0);
  }

  TEST_F(
    LuaNetworkWindow,
    ARenamedPlayersRowShowsTheirOwnLink
  )
  {
    Run("function import() return {} end");
    Run(LuaFile(SCFA_GAME_UI_LUA_DIR "/netglass.lua"));
    // The lobby cut the name of the player 42 to 24 bytes, and that is just what the player 7 is called.
    Run(R"(
      local cut = 'abcdefghijklmnopqrstuvwx'
      local links = { peers = { { id = '7', login = cut }, { id = '42', login = cut .. 'y' } } }
      assert(PeerOf(links, { uid = '42', name = cut }) == links.peers[2])
      assert(PeerOf(links, { uid = '7', name = 'abcdefghijklmnopqrstuv.1' }) == links.peers[1])
      assert(PeerOf(links, { uid = '9', name = cut }) == nil)
      assert(PeerOf({}, { uid = '42', name = cut }) == nil)
    )");
  }

  class LuaGlassLevel : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        saved, refreshed = {}, 0
        function IsDestroyed(c) return c.destroyed == true end
        function WARN(text) error(text) end
        local modules = {
          ['/lua/user/prefs.lua'] = { GetOption = function(key) return saved[key] end },
          ['/scfa/modules/lua/ui/remaster/backdrop.lua'] = { Refresh = function() refreshed = refreshed + 1 end },
        }
        function import(path)
          if path == '/scfa/modules/lua/ui/remaster/glasslevel.lua' then return Level end
          return modules[path]
        end
        function Near(a, b) assert(math.abs(a - b) < 0.0001, tostring(a) .. ' is not ' .. tostring(b)) end
        Level = setmetatable({}, { __index = _G })
      )");
      const std::string source = LuaFile(SCFA_GAME_UI_LUA_DIR "/../remaster/glasslevel.lua");
      lua_pushlstring(L(), source.data(), source.size());
      lua_setglobal(L(), "source");
      Run("local module = assert(loadstring(source)) setfenv(module, Level) module()");
    }
  };

  TEST_F(
    LuaGlassLevel,
    APanelHasItsOwnLevelOrTheBattles
  )
  {
    Run(R"(
      assert(Level.OfFrame('menuwin') == 70 and Level.OfFrame('c_build') == 70)
      Level.Choose('hud', 40)
      assert(Level.OfFrame('menuwin') == 70 and Level.OfFrame('c_build') == 40 and Level.OfFrame('c_score') == 40)
      Level.Choose('bar', 0)
      Level.Choose('map', 100)
      assert(Level.OfFrame('c_build') == 0 and Level.OfFrame('c_orders') == 0 and Level.OfFrame('c_unit') == 40)
      assert(Level.OfFrame('c_mfd') == 100 and Level.OfFrame('c_minimap') == 100 and Level.OfFrame('c_economy') == 40)
      Level.Choose('bar', 'hud')
      assert(Level.OfFrame('c_build') == 40)
      -- a value out of range or of another kind is taken as the nearest one that works
      Level.Choose('hud', 900)
      assert(Level.Level('hud') == 100)
      Level.Choose('hud', 'x')
      assert(Level.Level('hud') == 70)
    )");
  }

  TEST_F(
    LuaGlassLevel,
    TheDesignIsSeventyClearIsZeroSolidIsHundred
  )
  {
    Run(R"(
      Near(Level.Scaled(0.62, 70), 0.62)
      Near(Level.Scaled(0.62, 0), 0)
      Near(Level.Scaled(0.62, 100), 1)
      Near(Level.Scaled(0.62, 35), 0.31)
      Near(Level.Under(0.55, 70), 0.55)
      Near(Level.Under(0.55, 100), 0.55)
      Near(Level.Under(0.55, 0), 0)
      -- dark under the design's glass and the glass over it are together as solid as the level says
      Near(1 - (1 - Level.Scaled(0, 85)) * (1 - 0.62), Level.Scaled(0.62, 85))
    )");
  }

  TEST_F(
    LuaGlassLevel,
    AChangeDrawsTheOpenWindowsAgain
  )
  {
    Run(R"(
      local drawn, a, b = {}, { name = 'a' }, { name = 'b' }
      for _, one in { a, b } do
        Level.Watch(one, function(self) table.insert(drawn, self.name) end)
      end
      local before = Level.Version()
      Level.Choose('windows', 70) -- what it is already
      assert(refreshed == 0 and Level.Version() == before)
      Level.Choose('windows', 30)
      assert(refreshed == 1 and Level.Version() == before + 1 and table.getn(drawn) == 2)
      b.destroyed, drawn = true, {}
      Level.Choose('windows', 35)
      assert(table.concat(drawn) == 'a')
      -- closed without Apply: what is saved, or the design's
      Level.Restore('windows')
      assert(Level.Level('windows') == 70)
      saved.scfa_glass_unit = 15
      Level.Restore('unit')
      assert(Level.OfFrame('c_unit') == 15)
    )");
  }

  TEST_F(
    LuaGlassLevel,
    TheRowsStandUnderTheirOwnHeaderAndPreviewWhileMoved
  )
  {
    const std::string hook = LuaFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua");
    const std::size_t from = hook.find("-- Glass (/scfa/modules/lua/ui/remaster/glasslevel.lua)");
    ASSERT_NE(from, std::string::npos);
    const std::size_t to = hook.find("\nend", from);
    ASSERT_NE(to, std::string::npos);
    Run(R"(
      function HasOptionKey(items, key)
        for _, item in items do if item.key == key then return true end end
        return false
      end
      options = { ui = { items = { { key = '', type = 'header' }, { key = 'scfa_ui_remaster' },
        { key = 'interface_text' }, { key = '', type = 'header', title = 'Building' }, { key = 'last' } } } }
    )");
    Run(hook.substr(from, to + 4 - from));
    Run(R"(
      local keys = {}
      for _, item in options.ui.items do table.insert(keys, item.scfaGroup or item.title == 'Building' and 'Building' or item.key) end
      local text = table.concat(keys, ' ')
      assert(text == ' scfa_ui_remaster interface_text glass scfa_glass_windows scfa_glass_hud scfa_glass_bar ' ..
        'scfa_glass_resources scfa_glass_map scfa_glass_unit scfa_glass_score Building last', text)
      local rows = {}
      for _, item in options.ui.items do rows[item.key] = item end
      -- every group of the level module has a row, and the rows' defaults are the module's
      for part, key in Level.Keys do assert(rows[key], key) end
      assert(rows.scfa_glass_windows.default == Level.Level('windows') and rows.scfa_glass_bar.default == 'hud')
      rows.scfa_glass_bar.update(nil, 15)
      assert(Level.OfFrame('c_build') == 15 and Level.OfFrame('c_unit') == 70)
      rows.scfa_glass_bar.cancel()
      assert(Level.OfFrame('c_build') == 70)
      rows.scfa_glass_windows.set('scfa_glass_windows', 50, true)
      assert(Level.OfFrame('menuwin') == 50)
      -- the battle's panels have glass only with the look on
      assert(rows.scfa_glass_hud.locked({ scfa_ui_remaster = false }) and rows.scfa_glass_unit.locked({ scfa_ui_remaster = false }))
      assert(rows.scfa_glass_hud.locked({ scfa_ui_remaster = 'replay' }) == nil and rows.scfa_glass_windows.locked == nil)
    )");
  }
} // namespace
