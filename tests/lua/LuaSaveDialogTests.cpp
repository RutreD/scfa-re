// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The save and load windows: which files they list and in what order (data/scfa/modules/lua/ui/savelist.lua), and the
// hook that opens one in place of the original dialog (data/scfa/lua/ui/dialogs/saveload.lua). Which one:
// LuaWindowLookTests.cpp.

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
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  class LuaSaveDialog : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        warned = {}
        function LOG() end
        function WARN(text) table.insert(warned, text) end
        modules = {
          ['/scfa/modules/lua/ui/remaster/vector.lua'] = { Parts = {} },
          ['/scfa/modules/lua/ui/remaster/glass.lua'] = {},
          ['/scfa/modules/lua/ui/uiscale.lua'] = { Fitted = function(w, h, build) fitted = w .. 'x' .. h return build() end },
        }
        function import(path) return modules[path] or {} end
        -- A module of the game's in an environment of its own, as its import makes it.
        function Load(source)
          local env = setmetatable({}, { __index = _G })
          local module = assert(loadstring(source))
          setfenv(module, env)
          module()
          return env
        end
      )");
      Give("saveSource", LuaFile(SCFA_LAUNCHER_LUA_DIR "/../savelist.lua"));
      Give("hookSource", LuaFile(SCFA_HOOK_LUA_DIR "/ui/dialogs/saveload.lua"));
      Run(R"(
        save = Load(saveSource)
        files = { Draiget = { 'beta', 'Alpha' }, Kazbek_77 = { 'alpha' } }
        local function At(stamp)
          return { TimeStamp = stamp, WriteTime = { year = 2026, month = 1, mday = 2, hour = 3, minute = 4, second = 5 } }
        end
        info = { Draiget = { At('01dc9'), At('01dc7') }, Kazbek_77 = { At('01dc8') } }
        -- What `mine` (a profile's name, or nil for everybody's) lists, sorted, as owner/name.
        function Listed(mine, field, ascending)
          local out = {}
          local model = save.Model('SaveGame', mine or 'nobody', { files = function() return { files = files, info = info } end })
          model.Mine(mine ~= nil)
          model.SortBy(field, ascending)
          for _, entry in model.list do
            table.insert(out, entry.owner .. '/' .. entry.name)
          end
          return table.concat(out, ' ')
        end
        -- The dialog module with the hook appended, as the game loads it: which dialog CreateSaveDialog opens.
        function Dialog()
          return Load([[
            local dlg = false
            local function CreateDialog(over, isLoad) return isLoad and 'faf load' or 'faf save' end
            function CreateSaveDialog(parent) dlg = CreateDialog(parent, false) return dlg end
            function CreateLoadDialog(parent) dlg = CreateDialog(parent, true) return dlg end
          ]] .. '\n' .. hookSource)
        end
        look = 'battle'
        modules['/scfa/modules/lua/ui/windowlook.lua'] = { Now = function(window) return window == 'saves' and look end }
        modules['/scfa/modules/lua/ui/game/saveglass.lua'] = {
          Open = function(over, isLoad)
            if broken then error('no drawing', 0) end
            return isLoad and 'glass load' or 'glass save'
          end,
          Abandon = function() abandoned = true end,
        }
      )");
    }

    void Give(
      const char* const name,
      const std::string& text
    )
    {
      lua_pushlstring(L(), text.data(), text.size());
      lua_setglobal(L(), name);
    }
  };

  TEST_F(
    LuaSaveDialog,
    ListsOnlyTheProfilesOwnFilesWhateverTheCaseOfItsName
  )
  {
    EXPECT_EQ(Str("return Listed('draiget', 'name', true)"), "Draiget/Alpha Draiget/beta");
    EXPECT_EQ(Str("return Listed('nobody', 'name', true)"), "");
    EXPECT_EQ(Str("return save.Collect({ files = files, info = info })[1].date"), "2026-01-02 03:04");
    // A file without a record has no date and sorts as the oldest.
    Run("info.Draiget[1] = nil info.Kazbek_77 = nil");
    EXPECT_EQ(Str("return save.Collect({ files = { Kazbek_77 = files.Kazbek_77 }, info = info })[1].date"), "");
    EXPECT_EQ(Str("return Listed('draiget', 'stamp', false)"), "Draiget/Alpha Draiget/beta");
  }

  TEST_F(
    LuaSaveDialog,
    SortsByNameOwnerOrTimeBothWays
  )
  {
    EXPECT_EQ(Str("return Listed(nil, 'name', true)"), "Draiget/Alpha Kazbek_77/alpha Draiget/beta");
    EXPECT_EQ(Str("return Listed(nil, 'owner', false)"), "Kazbek_77/alpha Draiget/Alpha Draiget/beta");
    EXPECT_EQ(Str("return Listed(nil, 'stamp', false)"), "Draiget/beta Kazbek_77/alpha Draiget/Alpha");
    EXPECT_EQ(Str("return Listed(nil, 'stamp', true)"), "Draiget/Alpha Kazbek_77/alpha Draiget/beta");
  }

  TEST_F(
    LuaSaveDialog,
    TheUpdatedLookOpensItsOwnWindow
  )
  {
    EXPECT_EQ(Str("return Dialog().CreateSaveDialog({})"), "glass save");
    EXPECT_EQ(Str("return Dialog().CreateLoadDialog({})"), "glass load");
  }

  TEST_F(
    LuaSaveDialog,
    TheOriginalDialogStaysForTheOriginalLookAndTheMenusOwnScreen
  )
  {
    EXPECT_EQ(Str("look = 'original' return Dialog().CreateSaveDialog({})"), "faf save");
    EXPECT_EQ(Str("return fitted"), "740x620");
    EXPECT_EQ(Str("look = 'battle' return Dialog().CreateLoadDialog(nil)"), "faf load");
  }

  TEST_F(
    LuaSaveDialog,
    AWindowThatFailsIsTakenDownAndTheOriginalOneOpens
  )
  {
    EXPECT_EQ(Str("broken = true return Dialog().CreateSaveDialog({})"), "faf save");
    EXPECT_TRUE(Bool("return abandoned and table.getn(warned) == 1"));
  }
} // namespace
