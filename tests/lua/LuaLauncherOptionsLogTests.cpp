// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The options model of the launcher's page and the game's options window (data/scfa/modules/lua/ui/launcher/
// optionspage.lua, Model): an apply says in the log which options it changed and to what, so that a log shows what a
// player changed before the game behaved otherwise. And their search, which finds an option by its English name too.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  using LuaLauncherOptionsLog = scfa_lua_tests::LuaFixture;

  [[nodiscard]] std::string ReadLuaFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  TEST_F(
    LuaLauncherOptionsLog,
    AnApplyNamesTheOptionsItChangedWithTheirValues
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function noop() end
      saved = { shadow_quality = 'low', fidelity = 1, vsync = 'on' }
      logic = { GetCurrent = function() return saved end, SetSummonVerifyDialogCallback = noop,
                SetSummonRestartDialogCallback = noop, SetCurrent = function(values) saved = values end }
      function import(path)
          if path == '/lua/options/optionsLogic.lua' then return logic end
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          return setmetatable({}, { __index = function() return noop end })
      end
      function GetFrame() return {} end
      logged = {}
      function LOG(text) table.insert(logged, text) end
      function WARN(text) warned = text end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionspage.lua") + R"LUA(
      local window = { data = {}, Paint = noop }
      Model(window)
      window:Load()
      window.pending.shadow_quality = 'high'
      window.pending.fidelity = 2
      window:Apply()
      -- Nothing changed since: the count alone.
      window:Apply()
      -- A value set back to the saved one is no change.
      window.pending.vsync = 'off'
      window.pending.vsync = 'on'
      window:Apply()
    )LUA");
    EXPECT_EQ(Str("return tostring(warned)"), "nil");
    EXPECT_EQ(Num("return table.getn(logged)"), 3.0);
    EXPECT_EQ(Str("return logged[1]"), "LAUNCHER: options applied (2 changed: fidelity=2, shadow_quality=high)");
    EXPECT_EQ(Str("return logged[2]"), "LAUNCHER: options applied (0 changed)");
    EXPECT_EQ(Str("return logged[3]"), "LAUNCHER: options applied (0 changed)");
  }

  /**
   * A button among the options opens something in the options window's place, so changes that wait for Apply come
   * first.
   */
  TEST_F(
    LuaLauncherOptionsLog,
    AButtonWaitsForTheChangesToBeApplied
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function noop() end
      saved = { vsync = 'on', arrange = false }
      logic = { GetCurrent = function() return saved end }
      function import(path)
          if path == '/lua/options/optionsLogic.lua' then return logic end
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          return setmetatable({}, { __index = function() return noop end })
      end
      presses = 0
      button = { key = 'arrange', type = 'button', default = false, custom = { text = 'Arrange' },
                 update = function(control, value) if value == 0 then presses = presses + 1 end end }
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionspage.lua") + R"LUA(
      window = { data = { ui = { items = { button } } }, tab = 'ui', Paint = noop }
      Model(window)
      window:Load()
    )LUA");
    EXPECT_TRUE(Bool("return window:Press(button)"));
    EXPECT_EQ(Num("return presses"), 1);
    Run("window.pending.vsync = 'off'");
    EXPECT_FALSE(Bool("return window:Press(button)"));
    Run("window:Revert() window:Defaults()");
    EXPECT_EQ(Num("return presses"), 1) << "a reset of the options is no press";
    EXPECT_EQ(Num("return window:Changed()"), 0);
  }

  /**
   * Off is always the left one of two cells, whatever the language calls it: a row stores 1 and 0, so On and Off are
   * known by the English text that ScfaTranslateRows keeps.
   */
  TEST_F(
    LuaLauncherOptionsLog,
    OffStandsLeftOfOnInEveryLanguage
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      function noop() end
      function LOC(text) return text end
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          return setmetatable({}, { __index = function() return noop end })
      end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionspage.lua"));
    Run(R"LUA(
      function First(one, other) return OrderedStates({ custom = { states = { one, other } } })[1].key end
    )LUA");
    EXPECT_EQ(Num("return First({ text = 'On', key = 1 }, { text = 'Off', key = 0 })"), 0.0);
    EXPECT_EQ(Num("return First({ text = '<LOC _On>', key = 1 }, { text = '<LOC _Off>', key = 0 })"), 0.0);
    EXPECT_EQ(
      Num(
        "return First({ text = 'Вкл.', scfaOwnText = 'On', key = 1 }, { text = 'Откл.', scfaOwnText = 'Off', key = 0 })"
      ),
      0.0
    );
    EXPECT_EQ(
      Num("return First({ text = 'Скрыты', scfaOwnText = 'Hidden', key = 1 }, { text = 'Показаны', key = 0 })"), 1.0
    );
    // what the choice comes to now follows its name
    EXPECT_EQ(
      Str("return StateName({ text = 'Вкл.', scfaOwnText = 'On', scfaNote = function() return '150%' end })"),
      "Вкл. (150%)"
    );
  }

  /**
   * The changelog and other players name an option in English, so a player with another language searches for that too.
   */
  TEST_F(
    LuaLauncherOptionsLog,
    TheSearchFindsAnOptionByTheNameItShowsAndByItsEnglishOne
  )
  {
    LoadLauncherLang();
    Run(R"LUA(
      __language = 'de'
      function noop() end
      -- The game's own strings, as LOC reads them: a tag's German text, else the English after the tag.
      local strings = { OPTIONS_0107 = 'Übersichtskarte' }
      function LOC(text)
          local _, _, key, english = string.find(text, '^<LOC ([^>]*)>(.*)$')
          return key and (strings[key] or english) or text
      end
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/optionhelp.lua' then
              return { Translated = function(key) return key == 'client_predict' and 'Der Server hat geantwortet.' end,
                       Help = function() return '' end }
          end
          return setmetatable({}, { __index = function() return noop end })
      end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionspage.lua"));
    Run(R"LUA(
      -- As ScfaTranslateRows (optionslogic.lua) leaves a row of the engine's: its title is German, its own one is kept.
      engines = { key = 'client_predict', type = 'toggle', title = 'Schnellere Reaktion der Einheiten',
                  scfaOwnTitle = 'Faster Unit Response', custom = { states = { { key = 0 }, { key = 1 } } } }
      games = { key = 'minimap', type = 'toggle', title = '<LOC OPTIONS_0107>Minimap',
                custom = { states = { { key = 0 }, { key = 1 } } } }
      russian = { key = 'x', title = 'Более быстрый отклик юнитов', scfaOwnTitle = 'Faster Unit Response' }
    )LUA");
    for (const char* query : {"Faster Unit Response", "faster unit", "REAKTION", "schnellere"}) {
      EXPECT_TRUE(Bool(std::string("return TitleHolds(engines, '") + query + "')")) << query;
    }
    for (const char* query : {"Minimap", "übersicht", "ÜBERSICHT"}) {
      EXPECT_TRUE(Bool(std::string("return TitleHolds(games, '") + query + "')")) << query;
    }
    EXPECT_TRUE(Bool("return TitleHolds(russian, 'более')"));
    EXPECT_FALSE(Bool("return TitleHolds(engines, 'minimap')"));
    EXPECT_FALSE(Bool("return TitleHolds(games, 'OPTIONS_0107')")) << "the tag is no name";

    // An option that got another name is found by the one it had, too.
    for (const char* query : {"UI scale", "In-game ui", "Interface size"}) {
      EXPECT_TRUE(
        Bool(std::string("return TitleHolds({ key = 'ui_scale', title = 'Interface size' }, '") + query + "')")
      ) << query;
    }
    EXPECT_FALSE(Bool("return TitleHolds({ key = 'ui_scale', title = 'Interface size' }, 'render')"));
    EXPECT_FALSE(Bool("return TitleHolds(engines, 'scale')"));

    // The game's window lists what the search holds of every tab, and looks into the help too.
    Run(R"LUA(
      local page, fromHere = { TitleHolds = TitleHolds, Holds = Holds, Help = Help }, import
      function import(path)
          if path == '/scfa/modules/lua/ui/launcher/optionspage.lua' then return page end
          if path == '/scfa/modules/lua/ui/remaster/vector.lua' then return { Parts = {} } end
          return fromHere(path)
      end
    )LUA");
    Run(ReadLuaFile(std::string(SCFA_GAME_UI_LUA_DIR) + "/optionsglass.lua") + R"LUA(
      function Found(query)
          local keys = {}
          local data = { gameplay = { title = 'Spielverlauf', items = { { type = 'header', title = 'Faster' }, engines } },
                         ui = { title = 'Oberfläche', items = { games } } }
          for _, row in SearchRows(data, { 'gameplay', 'ui' }, query) do
              table.insert(keys, row.k == 'h' and '#' or row.item.key)
          end
          return table.concat(keys, ' ')
      end
    )LUA");
    EXPECT_EQ(Str("return Found('Faster Unit Response')"), "# client_predict");
    EXPECT_EQ(Str("return Found('geantwortet')"), "# client_predict");
    EXPECT_EQ(Str("return Found('übersicht')"), "# minimap");
    EXPECT_EQ(Str("return Found('no such option')"), "");
  }
} // namespace
