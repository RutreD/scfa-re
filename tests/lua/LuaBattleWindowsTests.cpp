// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The smaller windows of a battle in the updated look, by the hooks that open them in place of FAF's: a replay to save
// or load (data/scfa/lua/ui/dialogs/replay.lua), a mission's choice of a side (data/scfa/lua/ui/game/factionselect.lua)
// and the tutorial's highlight (data/scfa/lua/ui/game/tutorial.lua).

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

  class LuaBattleWindows : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        warned, did = {}, {}
        function LOG() end
        function WARN(text) table.insert(warned, text) end
        function LOC(text) return text end
        function LOCF(text) return text end
        function PlaySound() end
        function Sound() end
        function GetCursor() return { Show = function() end, Hide = function() table.insert(did, 'cursor hidden') end } end
        available = true
        modules = {
          ['/scfa/modules/lua/ui/game/glasswin.lua'] = { Available = function() return available end },
          ['/scfa/modules/lua/ui/windowlook.lua'] = { Now = function() return available and 'battle' or 'original' end },
          ['/scfa/modules/lua/ui/uiscale.lua'] = { Fitted = function(_, _, build) build() end },
          ['/lua/factions.lua'] = { Factions = { { DefaultSkin = 'uef' }, { DefaultSkin = 'aeon' } },
            FactionIndexMap = { uef = 1, aeon = 2 } },
        }
        function import(path) return modules[path] or {} end
        function Load(source)
          local env = setmetatable({}, { __index = _G })
          local module = assert(loadstring(source))
          setfenv(module, env)
          module()
          return env
        end
        function Did()
          local text = table.concat(did, ', ')
          did = {}
          return text
        end
      )");
      Give("replayHook", LuaFile(SCFA_HOOK_LUA_DIR "/ui/dialogs/replay.lua"));
      Give("sideHook", LuaFile(SCFA_HOOK_LUA_DIR "/ui/game/factionselect.lua"));
      Give("tutorialHook", LuaFile(SCFA_HOOK_LUA_DIR "/ui/game/tutorial.lua"));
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
    LuaBattleWindows,
    AReplayIsSavedUnderAFreeNameAndAskedAboutOtherwise
  )
  {
    Run(R"(
      modules['/scfa/modules/lua/ui/game/saveglass.lua'] = {
        Open = function(over, isLoad, callback, exit, kind) opened = { load = isLoad, use = callback, exit = exit, kind = kind } end }
      local replay = Load([[
        forbiddenSaveNames = { LastGame = true }
        MenuCommon = { MenuCleanup = function() table.insert(did, 'menu gone') end }
        UIUtil = { ShowInfoDialog = function(_, text) table.insert(did, text) end,
          QuickDialog = function(_, _, _, yes) table.insert(did, 'asked') sure = yes end }
        function CreateDialog() table.insert(did, 'faf') end
      ]] .. '\n' .. replayHook)
      function CopyCurrentReplay(owner, name) table.insert(did, 'copied ' .. owner .. '/' .. name) end
      function GetSpecialFileInfo(_, name) return name == 'old' and {} end
      local over = { Destroy = function() table.insert(did, 'screen gone') end }
      replay.CreateDialog(over, false)
      assert(opened.kind == 'Replay' and not opened.load)
      local function Save(name)
        opened.use({ profile = 'me', fname = name, type = 'Replay', fspec = 'x/' .. name }, 'root',
          function() table.insert(did, 'closed') end)
        return Did()
      end
      local text = Save('new')
      assert(text == 'copied me/new, closed', text)
      assert(Save('old') == 'asked')
      replay.sure()
      assert(Did() == 'copied me/old, closed')
      assert(string.find(Save('LastGame'), 'protected'))

      -- what can't be saved says so and leaves the window
      function CopyCurrentReplay() return false, 'no replay here' end
      assert(Save('new') == 'no replay here')
      function CopyCurrentReplay() return true end
      assert(Save('new') == 'closed')

      -- a chosen replay starts, or says why not and leaves the window
      replay.CreateDialog(over, true)
      function LaunchReplaySession(file) return file == 'x/good' end
      function SetFrontEndData(_, file) table.insert(did, file) end
      function Basename(file) return file end
      assert(Save('good') == 'x/good, screen gone, menu gone')
      assert(string.find(Save('bad'), 'Unable to launch'))

      available = false
      replay.CreateDialog({ ApplyFunction = function() end }, true)
      assert(Did() == 'faf')
      -- FAF's own dialog closes in any case; the reason stays on the screen behind it
      function CopyCurrentReplay() return false, 'no replay here' end
      replay.CopyCurrentReplay('me', 'new')
      assert(Did() == 'no replay here')
      function CopyCurrentReplay() return true end
      replay.CopyCurrentReplay('me', 'new')
      assert(Did() == '')
    )");
  }

  TEST_F(
    LuaBattleWindows,
    TheChosenSideReachesTheMission
  )
  {
    Run(R"(
      modules['/scfa/modules/lua/ui/game/factionglass.lua'] = {
        Open = function(sides, onChosen)
          if broken then error('no drawing', 0) end
          chosen = onChosen
          table.insert(did, 'glass ' .. table.getn(sides))
        end,
        Abandon = function() table.insert(did, 'abandoned') end }
      function SimCallback(call) table.insert(did, call.Func .. ' ' .. call.Args.Faction) end
      local side = Load([[
        factionData = { { key = 'uef' }, { key = 'aeon' } }
        Prefs = { GetOption = function() return keep end }
        UIUtil = { SetCurrentSkin = function(skin) table.insert(did, 'skin ' .. skin) end }
        function RequestPlayerFaction() table.insert(did, 'faf') end
      ]] .. '\n' .. sideHook)
      side.RequestPlayerFaction()
      chosen('aeon')
      local text = Did()
      assert(text == 'glass 2, cursor hidden, skin aeon, FactionSelection aeon', text)
      keep = 'no'
      chosen('uef')
      text = Did()
      assert(text == 'cursor hidden, FactionSelection uef', text)
      broken = true
      side.RequestPlayerFaction()
      assert(Did() == 'abandoned, faf')
    )");
  }

  TEST_F(
    LuaBattleWindows,
    TheOriginalLookKeepsTheTutorialsPicture
  )
  {
    Run(R"(
      local tutorial = Load("function HighlightPanels(panels) table.insert(did, 'faf ' .. panels[1]) end\n" .. tutorialHook)
      available = false
      tutorial.HighlightPanels({ 'economy' })
      assert(Did() == 'faf economy')
    )");
  }

  TEST_F(
    LuaBattleWindows,
    AHighlightThatFailsLeavesNoDarkScreen
  )
  {
    Run(R"(
      local tutorial = Load([[
        LayoutHelpers = { FillParent = function() end }
        function HighlightPanels(panels) table.insert(did, 'faf ' .. panels[1]) end
        function Group() return { Depth = { Set = function() end },
          Destroy = function(self) self.gone = true table.insert(did, 'dark gone') end } end
      ]] .. '\n' .. tutorialHook)
      function IsDestroyed(control) return control.gone end
      function GetFrame() return { GetTopmostDepth = function() return 1 end } end
      -- no panel to point at, then a drawing that fails: the screen is dark by then
      for i, build in { function() end, function() modules['/lua/ui/game/economy.lua'] = { GUI = { bg = {} } } end } do
        build()
        tutorial.HighlightPanels({ 'economy' })
        local text = Did()
        assert(text == 'dark gone, faf economy' and table.getn(warned) == i, text)
      end
    )");
  }
} // namespace
