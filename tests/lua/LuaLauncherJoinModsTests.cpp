// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Joining a game with sim mods this computer lacks (data/scfa/modules/lua/ui/launcher/launcher.lua, AskForMods): the
// player is asked first, nothing downloads without a yes, the join goes on once every mod is here, and one that FAF
// doesn't have is named.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherJoinMods : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string dir = SCFA_LAUNCHER_LUA_DIR;
      LoadLauncherLang();
      Run(R"LUA(
        function LOG() end
        function WARN() end
        function GetSystemTimeSeconds() return 0 end
        function SetFrontEndData() end
        installed = { here = {} }
        mods = { AllMods = function() return installed end, ClearCache = function() cleared = true end }
        local files = {
          ['/lua/mods.lua'] = mods,
          ['/scfa/modules/lua/ui/launcher/joinobserve.lua'] = {
            Uid = function() return wish end, Pending = function() return wish ~= nil end,
            Request = function(uid) wish = uid end, Clear = function() wish = nil end },
          ['/scfa/modules/lua/ui/core/ui.lua'] = {
            -- A dialog's buttons by their labels, its text and its list as they stand.
            Dialog = function(root, spec)
              cover = {}
              dialog = { nodes = {}, Close = function() cover.gone = true end }
              buttons, dialogs = {}, (dialogs or 0) + 1
              for _, child in spec.children do
                local node = { text = child.text, on = true, SetText = function(self, text) self.text = text end,
                               SetEnabled = function(self, on) self.on = on end, Paint = function() end }
                if child.id then dialog.nodes[child.id] = node end
                if child[1] == 'button' then buttons[child.label] = child.onClick end
                if child[1] == 'list' then list = child elseif child[1] == 'paragraph' then question = child end
              end
              return cover, dialog
            end },
        }
        fallback = setmetatable({ Colors = {}, RowHeight = function() return 28 end, Leave = function() return false end }, { __index = function()
          return function() end end })
        function import(path)
          return path == '/scfa/modules/lua/ui/launcher/lang.lua' and launcherLang or files[path] or fallback
        end
        function Give(path, module) files['/scfa/modules/lua/ui/launcher/' .. path] = module end
        --- What the dialog's list shows, a row after the other.
        function Rows()
          local rows = {}
          for _, item in list.items do
            table.insert(rows, list.columns[1][3](item) .. ': ' .. list.columns[2][3](item))
          end
          return table.concat(rows, ', ')
        end
        function IsDestroyed(control) return control.gone == true end
        function FafOnline_Status() return { loadedMod = 'faf' } end
        joined = ''
        function FafOnline_Join(uid, password) joined = joined .. uid .. '/' .. tostring(password) .. ' ' return true end
        function FafOnline_Games() return { { uid = '7', mods = { { uid = 'gone', name = 'Lost Mod' } } } } end
        -- FAF's vault: a lookup by uid, then the download; `mode` says how it goes for each uid.
        vault, asked, got = { a = true, b = true }, '', ''
        local job
        function FafLibrary_Api(path, query)
          local _, _, uid = string.find(query.filter, '"(.*)"')
          asked = asked .. uid .. ' '
          job = { state = 'done', data = { data = vault[uid] and { { attributes = { downloadUrl = 'zip' } } } or {} } }
          return 1
        end
        function FafLibrary_InstallMod(args)
          assert(not args.forGame, 'the player keeps it')
          got = got .. args.uid .. ' '
          job = { state = 'done' }
          installed[args.uid] = {}
          return 2
        end
        function FafLibrary_Job() return job end
        function FafLibrary_StopJob(id) stopped = id end
        function ForkThread(work) thread = coroutine.create(work) assert(coroutine.resume(thread)) end
        function WaitSeconds() coroutine.yield() end
      )LUA");
      LoadModule("downloads", dir + "/downloads.lua");
      LoadModule("gamecards", dir + "/gamecards.lua");
      Run("Give('downloads.lua', downloads) Give('gamecards.lua', gamecards)");
      LoadModule("mapfetch", dir + "/mapfetch.lua");
      Run("Give('mapfetch.lua', mapfetch)");
      std::ifstream in(dir + "/launcher.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run(
        std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()} +
        "\nlauncher = setmetatable({ Refresh = function() end }, Launcher) current = launcher"
      );
      Run(R"(
        function Game(...)
          local mods = {}
          for _, uid in ipairs(arg) do table.insert(mods, { uid = uid, name = 'Mod ' .. uid }) end
          return { uid = '1', source = 'faf', mods = mods }
        end
      )");
    }
  };

  TEST_F(
    LuaLauncherJoinMods,
    AGameWithoutModsOrWithModsThatAreHereIsJoinedAtOnce
  )
  {
    Run("launcher:Join(Game(), 'pw') launcher:Join(Game('here')) launcher:Join({ uid = '3' })");
    EXPECT_EQ(Str("return joined"), "1/pw 1/nil 3/nil ");
    EXPECT_TRUE(Bool("return dialogs == nil"));
  }

  TEST_F(
    LuaLauncherJoinMods,
    TheMissingOnesAreNamedAndNothingDownloadsWithoutAYes
  )
  {
    Run("wish = '1' launcher:Join(Game('here', 'b', 'a'), 'pw')");
    EXPECT_EQ(Str("return Rows()"), "Mod a: not installed, Mod b: not installed");
    Run("buttons.Cancel()");
    EXPECT_EQ(Str("return joined .. asked .. got"), "");
    EXPECT_TRUE(Bool("return cover.gone and wish == nil"));
    Run("wish = '1' launcher:Join(Game('a')) cover.Close()");
    EXPECT_TRUE(Bool("return cover.gone and wish == nil")) << "Esc";
    // The answer is for that time only, and a join without them goes on as it always did.
    Run("launcher:Join(Game('a'), 'pw') buttons['Join without them']()");
    EXPECT_EQ(Str("return joined .. asked .. got"), "1/pw ");
    EXPECT_EQ(Num("return dialogs"), 3);
  }

  TEST_F(
    LuaLauncherJoinMods,
    AfterAYesTheyComeAndTheJoinGoesOn
  )
  {
    Run("launcher:Join(Game('b', 'a'), 'pw') buttons['Get them and join']()");
    EXPECT_EQ(Str("return got"), "a b ");
    EXPECT_EQ(Str("return joined"), "1/pw ");
    EXPECT_TRUE(Bool("return cover.gone and cleared")) << "FAF's list of the mods here is read again";
  }

  TEST_F(
    LuaLauncherJoinMods,
    AModFafDoesNotHaveIsNamedAndTheJoinWaits
  )
  {
    // A game joined after a restart comes by its uid alone: its mods are those FAF lists.
    Run("launcher:Join({ uid = '7' }) buttons['Get them and join']()");
    EXPECT_EQ(Str("return dialog.nodes.text.text"), "Not all of this game's sim mods could be had.");
    EXPECT_EQ(Str("return Rows()"), "Lost Mod: not in FAF's mod vault");
    EXPECT_EQ(Str("return joined .. got"), "");
    EXPECT_FALSE(Bool("return dialog.nodes.get.on or cover.gone or false"));
    // FAF's server has no name for such a mod either: its uid is.
    Run("local game = Game('x1') game.mods[1].name = 'Unknown sim mod' launcher:Join(game)");
    EXPECT_EQ(Str("return Rows()"), "x1: not installed");
  }

  TEST_F(
    LuaLauncherJoinMods,
    HoweverManyTheyAreTheQuestionStaysWhole
  )
  {
    // The host decides how many and how they are called: they scroll in a list, apart from the question.
    Run(R"(
      launcher:Join(Game('a')) short, one = question.text, question.maxLines
      local uids = {}
      for i = 1, 200 do uids[i] = 'ffffffff-1111-2222-3333-' .. i end
      launcher:Join(Game(unpack(uids)))
    )");
    EXPECT_EQ(Num("return table.getn(list.items)"), 200);
    EXPECT_TRUE(Bool("return question.text == short and question.maxLines == nil and one == nil"));
    EXPECT_NE(Str("return question.text").find("A mod is code that runs in your game."), std::string::npos);
  }

  TEST_F(
    LuaLauncherJoinMods,
    LeavingWhileAModComesStopsItAndJoinsNothing
  )
  {
    Run(R"(
      local install = FafLibrary_InstallMod
      working = { state = 'working', received = 40, total = 100 }
      function FafLibrary_InstallMod(args)
        install(args)
        local job = FafLibrary_Job
        FafLibrary_Job = function() if working then return working end FafLibrary_Job = job return job() end
        return 2
      end
      launcher:Join(Game('a', 'b')) buttons['Get them and join']()
    )");
    EXPECT_EQ(Str("return dialog.nodes.text.text"), "Getting the sim mods from FAF (1 of 2)...");
    EXPECT_EQ(Str("return Rows()"), "Mod a: 40 %, Mod b: not installed");
    EXPECT_TRUE(Bool("return stopped == nil"));
    Run("buttons.Cancel() assert(coroutine.resume(thread))");
    EXPECT_EQ(Num("return stopped"), 2) << "a mod is code: one the player no longer wants isn't installed";
    Run("working = nil assert(coroutine.resume(thread))");
    EXPECT_EQ(Str("return got .. joined"), "a ");
    EXPECT_EQ(Str("return asked"), "a ");
    EXPECT_EQ(Str("return coroutine.status(thread)"), "dead");
  }

  TEST_F(
    LuaLauncherJoinMods,
    AnObserverStaysOneHoweverLongTheModsTake
  )
  {
    // The wish to observe runs out after a while (joinobserve.lua): the join after the mods asks for it again.
    Run("wish = '1' launcher:Join(Game('a')) wish = nil buttons['Get them and join']()");
    EXPECT_EQ(Str("return joined"), "1/nil ");
    EXPECT_EQ(Str("return tostring(wish)"), "1");
    Run("wish = nil launcher:Join(Game('b')) buttons['Get them and join']()");
    EXPECT_TRUE(Bool("return wish == nil")) << "a player stays a player";
  }

  TEST_F(
    LuaLauncherJoinMods,
    AJoinAfterARestartWaitsForFafsListOfGames
  )
  {
    Run(R"(
      function GetSystemTimeSeconds() return 0 end
      ready = false
      function FafOnline_GameListReady() return ready end
      launcher.resume, launcher.resumeSince = { kind = 'join', uid = '7', mod = 'faf' }, 0
      status = { signIn = 'signedin', lobby = 'signedin' }
      launcher:Resume(status)
    )");
    EXPECT_TRUE(Bool("return launcher.resume and joined == '' and dialogs == nil"));
    Run("ready = true launcher:Resume(status)");
    EXPECT_EQ(Str("return Rows()"), "Lost Mod: not installed") << "asked, as the game's mods are known now";
    EXPECT_FALSE(Bool("return launcher.resume"));
  }
} // namespace
