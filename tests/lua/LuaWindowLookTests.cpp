// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which drawing the game's own windows get (data/scfa/modules/lua/ui/windowlook.lua, issue #1412): the look of the
// screen that opens them, through the hooks of the original windows; that the new menus open every one of them there;
// and what the menus' windows list (savelist.lua, presetlist.lua, profilelist.lua).

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  const std::string kUi = std::string(SCFA_LAUNCHER_LUA_DIR) + "/..";

  [[nodiscard]] std::string LuaFile(
    const std::string& name
  )
  {
    std::ifstream in(name, std::ios::binary);
    EXPECT_TRUE(in.good()) << name;
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  [[nodiscard]] std::string Lower(
    std::string text
  )
  {
    std::ranges::transform(text, text.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    return text;
  }

  /**
   * An original window by what opens it, in lower case, and its name in windowlook.lua. "" is any name.
   */
  struct Original
  {
    const char* opener;
    const char* window;
  };

  constexpr Original kOriginals[] = {
    {"/lua/ui/dialogs/saveload.lua", "saves"},
    {"/lua/ui/dialogs/replay.lua", "replays"},
    {"/lua/ui/dialogs/profile.lua", "profiles"},
    {"/lua/ui/dialogs/options.lua", "options"},
    {"/lua/ui/lobby/unitsmanager.lua", "restrictions"},
    {"/lua/ui/lobby/presets.lua", "presets"},
    {"/lua/ui/lobby/modsmanager.lua", "mods"},
    {"/lua/ui/lobby/gameselect.lua", "lan"},
    {"gui.loadbutton.onclick", "saves"},
    {"gui.gameoptionsbutton.onclick", ""},
  };

  /**
   * The windows the Lua in `text` opens through WindowLook.Open, counted into `opened`, and the lines that name one of
   * the original windows past it.
   */
  [[nodiscard]] std::vector<std::string> PastWindowLook(
    const std::string& text,
    std::map<std::string, int>& opened
  )
  {
    std::vector<std::string> found;
    std::istringstream lines(Lower(text));
    for (std::string line; std::getline(lines, line);) {
      line = line.substr(0, line.find("--"));
      for (const Original& original : kOriginals) {
        const std::size_t at = line.find(original.opener);
        if (at == std::string::npos) {
          continue;
        }
        const std::string open = std::string("windowlook.open('") + original.window;
        const std::size_t through = line.find(open);
        if (through == std::string::npos || through > at) {
          found.push_back(line);
          continue;
        }
        const std::size_t name = line.find('\'', through) + 1;
        ++opened[line.substr(name, line.find('\'', name) - name)];
      }
    }
    return found;
  }

  class LuaWindowLook : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        warned, modules, inMenu, updated, shown = {}, {}, false, false, {}
        function LOG() end
        function WARN(text) table.insert(warned, text) end
        function LOC(text) return (string.gsub(text or '', '^<LOC [^>]*>', '')) end
        function import(path) return modules[path] or {} end
        function Load(source, base)
          local env = setmetatable(base or {}, { __index = _G })
          local module = assert(loadstring(source))
          setfenv(module, env)
          module()
          return env
        end
        local ui = '/scfa/modules/lua/ui/'
        -- A window's drawing that shows itself as `name`.
        local function Drawing(name)
          return { Open = function()
            if broken then error('no drawing', 0) end
            table.insert(shown, name)
            return {}
          end, Abandon = function() end }
        end
        modules[ui .. 'uiscale.lua'] = { Fitted = function(_, _, build) return build() end,
          InMenu = function() return inMenu end }
        modules[ui .. 'game/glasswin.lua'] = { Available = function() return updated end }
        modules[ui .. 'game/saveglass.lua'] = Drawing('battle')
        modules[ui .. 'launcher/savewindow.lua'] = Drawing('menus')
        modules[ui .. 'launcher/presetwindow.lua'] = Drawing('menus')
        modules[ui .. 'launcher/profilewindow.lua'] = Drawing('menus')
        modules[ui .. 'room/restrictglass.lua'] = Drawing('menus')
        function Original() table.insert(shown, 'original') return {} end
        over = { ApplyFunction = function() end }
      )");
      Give("lookSource", LuaFile(kUi + "/windowlook.lua"));
      Run("WindowLook = Load(lookSource) modules['/scfa/modules/lua/ui/windowlook.lua'] = WindowLook hooks = {}");
      const std::string hooks = SCFA_HOOK_LUA_DIR "/ui/";
      Hook(
        "saves",
        "local CreateDialog = Original function Open() CreateDialog(over, true) end",
        hooks + "dialogs/saveload.lua"
      );
      Hook(
        "replays", "CreateDialog = Original function Open() CreateDialog(over, true) end", hooks + "dialogs/replay.lua"
      );
      Hook(
        "restrictions",
        "CreateDialog = Original function Open() CreateDialog(over) end",
        hooks + "lobby/UnitsManager.lua"
      );
      Hook(
        "presets",
        "CreateUI, SaveLastGamePreset = Original, Original GUI = { GetParent = Original } "
        "function Open() CreateUI(over) end",
        hooks + "lobby/presets.lua"
      );
      Hook(
        "profiles", "CreateDialog = Original function Open() CreateDialog(nil, over) end", hooks + "dialogs/profile.lua"
      );
      // What `screen` shows for `window`.
      Run(R"(
        function Shows(window, screen, updatedVisuals)
          shown, inMenu, updated = {}, screen == 'menus' or screen == 'classic', updatedVisuals
          -- the launcher's page of options stands over a battle too, and asks as in the menus
          if screen == 'menus' or screen == 'page over a battle' then
            WindowLook.Open(window, hooks[window].Open)
          else
            hooks[window].Open()
          end
          return shown[1]
        end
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

    /**
     * Loads the original window `window`, whose file is `original` here, with our hook behind it in the same chunk.
     */
    void Hook(
      const std::string& window,
      const std::string& original,
      const std::string& file
    )
    {
      Give("hookSource", original + "\n" + LuaFile(file));
      Run("hooks['" + window + "'] = Load(hookSource)");
    }
  };

  TEST_F(
    LuaWindowLook,
    AWindowHasTheLookOfTheScreenThatOpensIt
  )
  {
    Run(R"(
      -- by window: what a battle with the updated visuals shows for it
      local battle = { saves = 'battle', replays = 'battle', restrictions = 'original', presets = 'original',
        profiles = 'original' }
      for window, own in WindowLook.Windows do
        assert(not own == not battle[window], window .. ' has no row here')
        for _, on in own and { false, true } or {} do
          local function Check(screen, wanted)
            local got = Shows(window, screen, on)
            assert(got == wanted, window .. ' from ' .. screen .. ', updated visuals ' .. tostring(on) .. ': ' .. tostring(got))
          end
          Check('menus', 'menus')
          Check('classic', 'original')
          Check('battle', on and battle[window] or 'original')
          Check('page over a battle', on and battle[window] or 'original')
        end
      end
    )");
  }

  TEST_F(
    LuaWindowLook,
    TheOriginalWindowOpensWhenTheMenusOwnFails
  )
  {
    Run(R"(
      broken = true
      local windows = 0
      for window, own in WindowLook.Windows do
        if own then
          windows = windows + 1
          assert(Shows(window, 'menus', false) == 'original', window)
          assert(table.getn(warned) == windows, window .. ' says nothing in the log')
        end
      end
      assert(windows == 5)
    )");
  }

  /**
   * A window opened later by a click in the first one is asked for by nobody, and one that failed leaves nothing
   * behind.
   */
  TEST_F(
    LuaWindowLook,
    OnlyTheWindowBeingOpenedIsTheMenus
  )
  {
    Run(R"(
      inMenu = true
      local inside
      WindowLook.Open('saves', function() inside = { WindowLook.Now('saves'), WindowLook.Now('replays') } end)
      assert(inside[1] == 'menus' and inside[2] == 'original')
      assert(WindowLook.Now('saves') == 'original')
      assert(not pcall(WindowLook.Open, 'saves', function() error('broken', 0) end))
      assert(WindowLook.Now('saves') == 'original')
      assert(WindowLook.Open('mods', function(a, b) return a .. b .. WindowLook.Now('mods') end, 1, 2) == '12original')
    )");
    EXPECT_TRUE(scfa_lua_tests::Contains(ErrorOf("WindowLook.Open('save', function() end)"), "no window \"save\""));
  }

  TEST_F(
    LuaWindowLook,
    TheMenusOpenTheOriginalWindowsNowhereElse
  )
  {
    std::vector<std::filesystem::path> files{SCFA_HOOK_LUA_DIR "/ui/lobby/lobby.lua"};
    for (const char* const folder : {"/launcher", "/room"}) {
      for (const auto& entry : std::filesystem::recursive_directory_iterator(kUi + folder)) {
        if (entry.path().extension() == ".lua") {
          files.push_back(entry.path());
        }
      }
    }
    ASSERT_GT(files.size(), 50u);
    std::map<std::string, int> opened;
    for (const auto& file : files) {
      for (const std::string& line : PastWindowLook(LuaFile(file.string()), opened)) {
        ADD_FAILURE() << file.filename() << " opens an original window without WindowLook.Open (windowlook.lua):\n"
                      << line;
      }
    }
    // Every window of the table is opened from somewhere.
    lua_newtable(L());
    for (const auto& [window, count] : opened) {
      lua_pushlstring(L(), window.data(), window.size());
      lua_pushnumber(L(), static_cast<lua_Number>(count));
      lua_settable(L(), -3);
    }
    lua_setglobal(L(), "opened");
    Run("for window in WindowLook.Windows do assert(opened[window], window .. ' is opened nowhere') end");
  }

  TEST_F(
    LuaWindowLook,
    _FindsAnOriginalWindowOpenedPastTheDecision
  )
  {
    std::map<std::string, int> opened;
    const auto Found = [&](const char* const text) {
      return PastWindowLook(text, opened).size();
    };
    EXPECT_EQ(Found("import('/lua/ui/dialogs/saveload.lua').CreateLoadDialog(host, back)"), 1u);
    EXPECT_EQ(Found("local Open = import('/lua/ui/lobby/UnitsManager.lua').CreateDialog\nOpen(GUI)"), 1u);
    EXPECT_EQ(Found("GUI.loadButton.OnClick(GUI.loadButton)"), 1u);
    EXPECT_EQ(Found("WindowLook.Open('saves', import('/lua/ui/dialogs/replay.lua').CreateDialog, host)"), 1u);
    EXPECT_TRUE(opened.empty());
    EXPECT_EQ(Found("WindowLook.Open('replays', import('/lua/ui/dialogs/replay.lua').CreateDialog, host)"), 0u);
    EXPECT_EQ(Found("-- as import('/lua/ui/dialogs/replay.lua') did"), 0u);
    EXPECT_EQ(opened["replays"], 1);
  }

  class LuaWindowLists : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        modules = {}
        function LOG() end
        function LOC(text) return (string.gsub(text or '', '^<LOC [^>]*>', '')) end
        function import(path) return modules[path] or {} end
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

    void Import(
      const char* const path
    )
    {
      LoadModule("loaded", kUi + "/" + path);
    }
  };

  TEST_F(
    LuaWindowLists,
    AThousandSavesAreListedOnceAndNoFileIsAskedForItsDate
  )
  {
    Import("savelist.lua");
    Run(R"(
      function GetSpecialFileInfo() error('a file of its own') end
      local listings = 0
      local function At(stamp)
        return { TimeStamp = string.format('%016x', stamp), WriteTime = { year = 2026, month = 1, mday = 2, hour = 3, minute = 4 } }
      end
      local data = { files = { me = {}, Other = { 'theirs' } }, info = { me = {}, Other = { At(1) } }, directory = 'saves/',
        extension = 'SCFASave' }
      for i = 1, 1000 do
        table.insert(data.files.me, 'save ' .. i)
        table.insert(data.info.me, At(100 + i))
      end
      model = loaded.Model('SaveGame', 'Me', {
        files = function(kind) asked, listings = kind, listings + 1 return data end,
      })
      assert(asked == 'SaveGame' and table.getn(model.list) == 1000)
      assert(model.list[1].name == 'save 1000') -- the newest first
      -- the order it has already is not made again: the window's list asks for it as it shows
      local sort, sorts = table.sort, 0
      table.sort = function(...) sorts = sorts + 1 return sort(unpack(arg)) end
      model.SortBy('stamp', false)
      assert(sorts == 0)
      model.SortBy('name', true)
      table.sort = sort
      assert(sorts == 1 and model.list[1].name == 'save 1')
      model.Mine(false)
      assert(table.getn(model.list) == 1001 and model.list[1001].name == 'theirs' and listings == 1)
    )");
  }

  /**
   * The field holds at most 30 letters, a file's name can be longer; a typed name is the player's own file.
   */
  TEST_F(
    LuaWindowLists,
    AChosenFileIsTheOneThatIsLoadedAndDeleted
  )
  {
    Import("savelist.lua");
    Run(R"(
      local long = string.rep('n', 30)
      local folder = { me = { long, long .. ' - Copy', 'last' }, Other = { 'last', 'theirs' } }
      local refuse = false
      local function Files()
        local data = { files = {}, info = {}, directory = 'saves/', extension = 'SCFASave' }
        for owner, names in folder do
          data.files[owner], data.info[owner] = {}, {}
          for i, name in names do
            data.files[owner][i] = name
            data.info[owner][i] = { TimeStamp = owner .. name, WriteTime = { year = 2026, month = 1, mday = 2, hour = 3, minute = 4 } }
          end
        end
        return data
      end
      local function Remove(owner, name)
        for i, one in folder[owner] do
          if one == name and not refuse then table.remove(folder[owner], i) return end
        end
      end
      local model = loaded.Model('SaveGame', 'Me', { files = Files, remove = Remove })
      local field
      local function Show(name) -- as the edit does: cut, and told at once
        field = string.sub(name, 1, 30)
        model.Typed(field)
      end
      local function Row(owner, name)
        for _, entry in model.list do
          if entry.owner == owner and entry.name == name then return entry end
        end
      end
      model.Mine(false)
      model.Pick(Row('me', long .. ' - Copy'), Show)
      assert(model.picked.name == long .. ' - Copy' and field == long)
      assert(model.Chosen(field).fspec == 'saves/me/' .. long .. ' - Copy.SCFASave')
      model.Pick(Row('Other', 'last'), Show)
      assert(model.Chosen(field).fspec == 'saves/Other/last.SCFASave' and model.Chosen(field).profile == 'Other')
      -- typed, the same name is the player's own; another player's file only a click chooses
      assert(model.Typed('last') and model.picked.owner == 'me')
      assert(model.Typed('theirs') and not model.picked)
      local new = model.Chosen('new')
      assert(new.fspec == 'saves/Me/new.SCFASave' and new.profile == 'Me' and new.type == 'SaveGame')

      -- a file the system keeps stays on the list
      refuse = true
      model.Remove(Row('Other', 'theirs'))
      assert(Row('Other', 'theirs') and not model.picked)
      refuse = false
      model.Remove(Row('Other', 'theirs'))
      assert(not Row('Other', 'theirs') and table.getn(model.list) == 4)
    )");
  }

  /**
   * A window's root destroyed past `win` keeps the keyboard from the chat for good.
   */
  TEST_F(
    LuaWindowLists,
    ADrawnWindowGoesThroughItsOwnCloseOrAbandon
  )
  {
    int windows = 0;
    for (const char* const folder : {"/game", "/room"}) {
      for (const auto& entry : std::filesystem::directory_iterator(kUi + folder)) {
        if (entry.path().extension() != ".lua" || entry.path().filename() == "glasswin.lua") {
          continue;
        }
        const std::string text = LuaFile(entry.path().string());
        if (text.find("GlassWin.Open(") != std::string::npos) {
          ++windows;
          EXPECT_EQ(text.find("root:Destroy()"), std::string::npos) << entry.path();
        }
      }
    }
    EXPECT_GE(windows, 7);
  }

  /**
   * The lobby's chat line takes every key while it has the keyboard, and has it back once the window is gone.
   */
  TEST_F(
    LuaWindowLists,
    AWindowTakesTheKeysFromTheLobbysChatAndGivesThemBack
  )
  {
    Run(R"(
      local function Noop() end
      function IsDestroyed(control) return control.gone == true end
      function RemoveInputCapture() end
      function GetFrame() return { GetTopmostDepth = function() return 1 end } end
      focus = false
      local function Control()
        return setmetatable({ GetCurrentFocusControl = function() return focus or nil end, HandleEvent = function() end },
          { __index = function() return setmetatable({ Set = Noop }, { __call = function() return 0 end }) end })
      end
      chat = Control()
      chat.AcquireFocus = function() focus = chat end
      chat.AbandonFocus = function() if focus == chat then focus = false end end
      modules['/lua/maui/group.lua'] = { Group = function() root = Control() root.Destroy = Noop return root end }
      modules['/lua/maui/layouthelpers.lua'] = { FillParent = Noop }
      modules['/lua/ui/uiutil.lua'] = { VK_UP = 38, VK_DOWN = 40, MakeInputModal = Noop }
      modules['/scfa/modules/lua/ui/launcher/anim.lua'] = { Ensure = Noop, Leave = Noop }
      modules['/scfa/modules/lua/ui/launcher/theme.lua'] = { Colors = {}, Scale = function(n) return n end }
      modules['/scfa/modules/lua/ui/room/roomactions.lua'] = { Share = Noop }
      modules['/scfa/modules/lua/ui/core/ui.lua'] = { Dialog = function()
        return { panel = {} }, { nodes = { cross = {} } }
      end }
      over = Control()
      over.GetRootFrame = function() return { GetTargetHead = function() return 0 end } end
    )");
    Import("typing.lua");
    Run("modules['/scfa/modules/lua/ui/typing.lua'] = loaded");
    Import("launcher/menuwindow.lua");
    Run(R"(
      chat.AcquireFocus()
      pressed = {}
      local win = loaded.Open(over, { name = 'w', title = 'W', children = {}, fill = function() end,
        onKey = function(code) table.insert(pressed, code) return true end })
      assert(focus == false)
      -- the code of the key itself: the other one names the arrows differently
      root:HandleEvent({ Type = 'KeyDown', KeyCode = 317, RawKeyCode = 40 })
      assert(pressed[1] == 40)
      win.Close()
      assert(focus == chat)
      -- the game's message over it (uiutil.lua) is its own question, and any other control's stays the game's
      QuickDialog = function() return 'the original' end
      answers = {}
    )");
    Give("hookSource", LuaFile(SCFA_HOOK_LUA_DIR "/ui/uiutil.lua"));
    Run(R"(
      SetCurrentSkin, SetCurrentLayout = function() end, function() end
      assert(loadstring(hookSource))()
      modules['/scfa/modules/lua/ui/remaster/remaster.lua'] = { Enabled = function() return false end }
      local win = loaded.Open(over, { name = 'w', title = 'W', children = {}, fill = function() end })
      win.Tell = function(text, done) table.insert(answers, 'tell ' .. text) end
      win.Ask = function(text, yes, no, labels)
        table.insert(answers, 'ask ' .. text .. labels.yes .. labels.no)
        yes()
      end
      local function Yes() table.insert(answers, 'yes') end
      assert(QuickDialog(root, '<LOC x>broken', 'Ok') == nil)
      assert(QuickDialog(root, 'sure?', 'Y', Yes, 'N') == nil)
      assert(table.concat(answers, '|') == 'tell broken|ask sure?YN|yes', table.concat(answers, '|'))
      assert(QuickDialog(root, 'a', '1', nil, '2', nil, '3') == 'the original')
      assert(QuickDialog({}, 'a', '1') == 'the original')
      win.Close()
      -- a window that can't be built leaves the keys where they were, and so does a chat that is gone
      assert(not pcall(loaded.Open, over, { name = 'w', title = 'W', children = {}, fill = function() error('no', 0) end }))
      assert(focus == chat)
      -- the restrictions and the battle's windows
      modules['/scfa/modules/lua/ui/remaster/vector.lua'] = { Parts = {} }
      modules['/scfa/modules/lua/ui/uiscale.lua'] = { Fitted = function() if broken then error('no', 0) end end }
    )");
    Import("game/glasswin.lua");
    Run(R"(
      local Open = function() return loaded.Open(over, 10, 10, 'W', {}) end
      local win = Open()
      assert(focus == false)
      win.Close()
      assert(focus == chat)
      broken = true
      assert(not pcall(Open))
      assert(focus == chat)
      broken = false
      -- a window that failed while it was filled
      win = Open()
      assert(focus == false)
      win.Abandon()
      assert(focus == chat and win.closed)
      -- a line that hid meanwhile does not take the keys in secret
      win = Open()
      chat.IsHidden = function() return true end
      win.Close()
      assert(focus == false)
      chat.IsHidden = function() return false end
      chat.AcquireFocus()
      win = Open()
      chat.gone = true
      win.Close()
      assert(focus == false)
    )");
  }

  /**
   * The preset the game keeps of the last lobby is found by its name, which is not what the window calls it.
   */
  TEST_F(
    LuaWindowLists,
    TheLastGamesPresetKeepsItsNameUnlessAnotherIsTyped
  )
  {
    LoadLauncherLang();
    Run(R"(
      local function Any()
        return setmetatable({}, { __index = function() return function() end end })
      end
      modules['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang
      modules['/scfa/modules/lua/ui/launcher/theme.lua'] = { Colors = {} }
      modules['/scfa/modules/lua/ui/launcher/widgets.lua'] = { DialogHeight = function(n) return n end }
      modules['/scfa/modules/lua/ui/launcher/presetlist.lua'] = { Lines = function() return {} end }
      modules['/lua/ui/lobby/lobbyoptions.lua'] = {}
      modules['/lua/mods.lua'] = { AllMods = function() return {} end }
      clicks, kept = {}, 0
      modules['/scfa/modules/lua/ui/launcher/menuwindow.lua'] = { Edge = 24, Open = function(over, o)
        win = { root = Any(), nodes = setmetatable({}, { __index = function(t, id) t[id] = Any() return t[id] end }),
          AskText = function(title, asked) offered = asked.text asked.take(answer or asked.text) end,
          Buttons = function(left, right) for _, side in { left, right } do for _, b in side do clicks[b[1]] = b[4] end end end }
        o.fill(win)
        for _, child in o.children do if child.id == 'list' then pick = child.onPick end end
      end }
      presets = { { Name = 'lastGame' } }
    )");
    Import("launcher/presetwindow.lua");
    Run(R"(
      loaded.Open({}, { List = function() return presets end, Keep = function() kept = kept + 1 end })
      pick({ key = 1 })
      clicks.rename()
      assert(offered == 'Last game' and presets[1].Name == 'lastGame' and kept == 0)
      answer = 'Setons'
      clicks.rename()
      assert(presets[1].Name == 'Setons' and kept == 1)
    )");
  }

  TEST_F(
    LuaWindowLists,
    APresetsLinesNameWhatItHolds
  )
  {
    LoadLauncherLang();
    Run("modules['/scfa/modules/lua/ui/launcher/lang.lua'] = launcherLang");
    Import("launcher/presetlist.lua");
    Run(R"(
      local lists = { { { key = 'Share', label = 'Share conditions', values = { { text = 'Full share', key = 'Full' } } },
        { key = 'UnitCap', label = 'Unit cap', value_text = '%s units', values = { '500', '1000' } },
        { key = 'Fog', label = 'Fog', values = { { text = 'Off', key = false } } } } }
      local preset = { Name = 'x', MapName = 'Setons', MapPath = '/maps/s', GameMods = { a = true, b = true, c = false },
        GameOptions = { Share = 'Full', UnitCap = '1000', Fog = false, Gone = 7, ScenarioFile = '/maps/s',
          RestrictedCategories = { 'T3', 'AIR' } } }
      local function Lines(here)
        local out = {}
        for _, line in loaded.Lines(preset, lists, { a = { name = 'BlackOps' } }, function() return here end) do
          table.insert(out, line[1] .. '=' .. line[2])
        end
        return table.concat(out, '|')
      end
      text, gone = Lines(true), Lines(false)
    )");
    EXPECT_EQ(
      Str("return text"),
      "Map=Setons|Mods=BlackOps|=b (not installed)|Restrictions=2|Fog=Off|Gone=7|Share conditions=Full share|Unit "
      "cap=1000 units"
    );
    EXPECT_TRUE(Str("return gone").starts_with("Map=Setons (not installed)|"));
    // A preset of an older version, with nothing in it, still has its line.
    EXPECT_EQ(Num("return table.getn(loaded.Lines({}, {}, {}, function() return false end))"), 1.0);
  }

  TEST_F(
    LuaWindowLists,
    ProfilesAreChosenMadeAndPutBackAsTheOriginalDialogDoes
  )
  {
    Run(R"(
      prefs = { ['profile.profiles'] = { { Name = 'Ann', options = 'hers' }, { Name = 'Bob' } }, ['profile.current'] = 1 }
      local function Copy(v)
        if type(v) ~= 'table' then return v end
        local c = {}
        for k, x in v do c[k] = Copy(x) end
        return c
      end
      function GetPreference(name) return Copy(prefs[name]) end
      function SetPreference(name, value) prefs[name] = Copy(value) end
      function SavePreferences() end
      modules['/lua/ui/controls/filepicker.lua'] = {
        IsFilenameInvalid = function(name) return string.find(name, '/', 1, true) and 'invalidchars' or nil end }
      modules['/lua/options/optionslogic.lua'] = { Repopulate = function() end, GetCurrent = function() return 'now' end,
        SetSummonRestartDialogCallback = function() end, SetCurrent = function(new, old) applied = new .. ' over ' .. old end }
      modules['/lua/user/prefs.lua'] = {
        ProfilesExist = function() return prefs['profile.profiles'] and table.getn(prefs['profile.profiles']) > 0 end,
        CreateProfile = function(name)
          table.insert(prefs['profile.profiles'], { Name = name })
          prefs['profile.current'] = table.getn(prefs['profile.profiles'])
          return true
        end }
      used = {} -- the profiles whose sizes were looked at
      modules['/scfa/modules/lua/ui/uiscale.lua'] = {
        OnProfileUsed = function() table.insert(used, prefs['profile.profiles'][prefs['profile.current']].Name) end }
    )");
    Import("launcher/profilelist.lua");
    Run(R"(
      local model = loaded.Model()
      local function State() return table.concat(model.list, ',') .. ' ' .. tostring(model.current) end
      assert(State() == 'Ann,Bob 1', State())
      model.Use(2)
      assert(State() == 'Ann,Bob 2')
      assert(model.Create('') and model.Create('a/b') and model.Create('ann'))
      assert(State() == 'Ann,Bob 2')
      assert(model.Create('Cid') == nil and State() == 'Ann,Bob,Cid 3')
      assert(model.Delete() == 'Cid' and State() == 'Ann,Bob 1')
      assert(model.Delete() == 'Ann' and State() == 'Bob 1')
      assert(model.Delete() == nil and State() == 'Bob 1') -- the last one stays
      assert(table.concat(used, ',') == 'Bob,Ann,Bob')
      assert(model.Cancel())
      assert(table.getn(prefs['profile.profiles']) == 2 and prefs['profile.current'] == 1)
      assert(model.Finish(function() end) and applied == 'now over hers')

      -- on a new computer there is none yet
      prefs = {}
      model = loaded.Model()
      assert(State() == ' false' and not model.Cancel() and not model.Finish(function() end))
    )");
  }
} // namespace
