// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Options > Interface > Language without the game (data/scfa/modules/lua/ui/language.lua, issue #729): a language
// chosen in the menus or over the launcher's battle applies at once; in a match it waits for the restart it asks for,
// and the menus after the match take it up.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLanguageOption : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/../language.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      // Stand-ins: a session runs or not, uiscale.lua says whether the menus show and can be built again, the profile's
      // saved options, FAF's
      // language() records what it read (in lower case, as it keeps the folder's name), and a forked thread runs when
      // the test says (the options screen's next frame).
      Run(R"(
        function LOG() end
        session, menus, rebuildable, loaded, rebuilt, threads, options = false, true, true, {}, 0, {}, {}
        __language = 'us'
        function SessionIsActive() return session end
        local UiScale = { InMenu = function() return menus end, CanRebuildMenus = function() return rebuildable end,
                          RebuildMenus = function() rebuilt = rebuilt + 1 return true end }
        local Prefs = { GetFromCurrentProfile = function(key) return key == 'options' and options or nil end }
        function import(path)
          if path == '/scfa/modules/lua/ui/uiscale.lua' then
            return UiScale
          elseif path == '/lua/user/prefs.lua' then
            return Prefs
          end
          return {}
        end
        function ForkThread(f) table.insert(threads, f) end
        function WaitSeconds() end
        function NextFrame()
          local now = threads
          threads = {}
          for _, f in now do f() end
        end
        function language(la)
          table.insert(loaded, la)
          __language = (string.lower(la) == missing) and 'us' or string.lower(la) -- FAF reads 'us' for one not installed
        end
        function Result()
          return __language .. ' | loaded ' .. table.concat(loaded, ',') .. ' | rebuilt ' .. rebuilt
        end)");
      Run(source);
    }
  };

  TEST_F(
    LuaLanguageOption,
    InTheMenusTheChosenLanguageIsReadAndTheMenusAreBuiltAgain
  )
  {
    EXPECT_FALSE(Bool("return InMatch()"));
    Run("OnChosen('selectedlanguage', 'ru', false)");
    EXPECT_EQ(Str("return Result()"), "us | loaded  | rebuilt 0"); // not before the options screen has saved
    Run("NextFrame()");
    EXPECT_EQ(Str("return Result()"), "ru | loaded ru | rebuilt 1");
  }

  TEST_F(
    LuaLanguageOption,
    OverTheLaunchersBattleTheLanguageAppliesToo
  )
  {
    Run("session, menus = true, true");
    EXPECT_FALSE(Bool("return InMatch()"));
    Run("OnChosen('selectedlanguage', 'de', false) NextFrame()");
    EXPECT_EQ(Str("return Result()"), "de | loaded de | rebuilt 1");
  }

  TEST_F(
    LuaLanguageOption,
    OnAScreenOverFafsMainMenuTheLanguageWaitsForTheRestart
  )
  {
    Run("rebuildable = false"); // a lobby or the replays over FAF's main menu
    EXPECT_TRUE(Bool("return NeedsRestart()"));
    Run("OnChosen('selectedlanguage', 'pl', false) NextFrame()");
    EXPECT_EQ(Str("return Result()"), "us | loaded  | rebuilt 0");
  }

  TEST_F(
    LuaLanguageOption,
    InAMatchTheLanguageWaitsForTheRestart
  )
  {
    Run("session, menus = true, false");
    EXPECT_TRUE(Bool("return InMatch()"));
    Run("OnChosen('selectedlanguage', 'fr', false) NextFrame()");
    EXPECT_EQ(Str("return Result()"), "us | loaded  | rebuilt 0");
  }

  TEST_F(
    LuaLanguageOption,
    TwoChoicesInOneApplyReadOnlyTheLastOne
  )
  {
    Run("OnChosen('selectedlanguage', 'ru', false) OnChosen('selectedlanguage', 'pl', false) NextFrame()");
    EXPECT_EQ(Str("return Result()"), "pl | loaded pl | rebuilt 1");
    EXPECT_EQ(Num("return table.getn(threads)"), 0.0);
  }

  TEST_F(
    LuaLanguageOption,
    TheStartTheSameLanguageAndNoLanguageChangeNothing
  )
  {
    Run("OnChosen('selectedlanguage', 'ru', true) NextFrame()");  // the options applied at the start
    Run("OnChosen('selectedlanguage', 'us', false) NextFrame()"); // the language in use
    Run("OnChosen('selectedlanguage', '', false) OnChosen('selectedlanguage', nil, false) NextFrame()");
    EXPECT_EQ(Str("return Result()"), "us | loaded  | rebuilt 0");
  }
  TEST_F(
    LuaLanguageOption,
    AfterAMatchTheMenusTakeUpTheLanguageChosenInIt
  )
  {
    Run("session, menus = true, false");
    Run("OnChosen('selectedlanguage', 'FR', false) NextFrame()");
    Run("options.selectedlanguage = 'FR'"); // the options screen saved it
    EXPECT_EQ(Str("return Result()"), "us | loaded  | rebuilt 0");
    Run("session, menus = false, true CatchUp()");
    EXPECT_EQ(Str("return Result()"), "fr | loaded FR | rebuilt 0"); // the menus are being built
    Run("CatchUp()");
    EXPECT_EQ(Str("return Result()"), "fr | loaded FR | rebuilt 0");
  }

  TEST_F(
    LuaLanguageOption,
    TheMenusWithTheLanguageInUseOrNoneSavedReadNothing
  )
  {
    Run("CatchUp()");
    Run("options = nil CatchUp()");
    Run("options = { selectedlanguage = 'US' } CatchUp()");
    Run("OnChosen('selectedlanguage', 'US', false) NextFrame()");
    EXPECT_EQ(Str("return Result()"), "us | loaded  | rebuilt 0");
  }
  TEST_F(
    LuaLanguageOption,
    ASavedLanguageThatIsNotInstalledIsReadOnce
  )
  {
    Run("missing = 'xx' options.selectedlanguage = 'XX' CatchUp() CatchUp() CatchUp()");
    EXPECT_EQ(Str("return Result()"), "us | loaded XX | rebuilt 0");
    Run("options.selectedlanguage = 'de' CatchUp()"); // another saved choice is read again
    EXPECT_EQ(Str("return Result()"), "de | loaded XX,de | rebuilt 0");
  }

  /**
   * On Android the app follows the game, except to the English the game shows for a language its files lack.
   */
  TEST_F(
    LuaLanguageOption,
    TheAndroidAppFollowsAnInstalledLanguageOnly
  )
  {
    Run("app = 'ko' function ScfaAndroid_SetAppLanguage(code) app = code return true end");
    Run("missing = 'ko' options.selectedlanguage = 'KO' CatchUp()");
    EXPECT_EQ(Str("return Result() .. ' | app ' .. app"), "us | loaded KO | rebuilt 0 | app ko");
    Run("options.selectedlanguage = 'de' CatchUp()");
    EXPECT_EQ(Str("return app"), "de");
    Run("OnChosen('selectedlanguage', 'ru', false) NextFrame()");
    EXPECT_EQ(Str("return app"), "ru");
    Run("session, menus = true, false OnChosen('selectedlanguage', 'us', false) NextFrame()"); // waits for a restart
    EXPECT_EQ(Str("return app"), "us");
  }

  /**
   * FAF's options dialog with the engine's hook (data/scfa/lua/ui/dialogs/options.lua): work for after it closes.
   */
  class LuaOptionsDialogHook : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/dialogs/options.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string hook{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      // FAF's dialog: it makes itself modal through UIUtil; Close() stands for OK, Cancel or Reset (destroyed, then
      // exitBehavior), TearDown() for the screen under it going. A forked thread runs at NextFrame().
      Run(R"(
        events = {}
        local function BaseModal(control) table.insert(events, 'modal') end
        UIUtil = { MakeInputModal = BaseModal,
                   QuickDialog = function(parent, text, label) table.insert(events, 'asked: ' .. label) end }
        function BaseModalStill() return UIUtil.MakeInputModal == BaseModal end
        local function BaseSetRestart(question) restartQuestion = question end
        allOptions, listedOptions = { 'all' }, { 'listed' }
        local Options = { options = allOptions }
        function ShownOptions() return Options.options end
        OptionsLogic = { SetSummonRestartDialogCallback = BaseSetRestart,
                         GetOptionsData = function() logicRead = Options.options end }
        function BaseSetRestartStill() return OptionsLogic.SetSummonRestartDialogCallback == BaseSetRestart end
        offered = false
        local Restart = { Offered = function() return offered end,
                          Listed = function(data) return data == allOptions and listedOptions end,
                          Button = function(proceed) return 'Restart now', proceed end }
        function GetFrame() return {} end
        function import(path)
          if path == '/lua/ui/uiutil.lua' then return UIUtil end
          if path == '/lua/options/optionslogic.lua' then return OptionsLogic end
          if path == '/scfa/modules/lua/ui/restart.lua' then return Restart end
          if path == '/lua/options/options.lua' then return Options end
          return {}
        end
        function CreateDialog(over, exitBehavior)
          shown = ShownOptions()
          if fails then error('broken dialog') end
          table.insert(events, 'open')
          local dialog = { OnDestroy = function() table.insert(events, 'destroyed') end }
          if not noModal then UIUtil.MakeInputModal(dialog) end
          import('/lua/options/optionslogic.lua').SetSummonRestartDialogCallback(function()
            table.insert(events, 'FAF asked')
          end)
          function TearDown() dialog:OnDestroy() end
          function Close()
            table.insert(events, 'closed')
            dialog:OnDestroy()
            if exitBehavior then exitBehavior() end
          end
        end
        function Work() table.insert(events, 'work') end
        threads = {}
        function ForkThread(f) table.insert(threads, f) end
        function WaitSeconds() end
        function NextFrame()
          local now = threads
          threads = {}
          for _, f in now do f() end
        end
        function Events() return table.concat(events, ' ') end)");
      Run(hook);
    }
  };

  TEST_F(
    LuaOptionsDialogHook,
    WorkWaitsForTheOpenDialogToCloseAndRunsOnce
  )
  {
    EXPECT_FALSE(Bool("return ScfaWhenClosed(Work)"));
    Run("CreateDialog(nil, function() table.insert(events, 'exit') end)");
    EXPECT_TRUE(Bool("return BaseModalStill()"));
    EXPECT_TRUE(Bool("return ScfaWhenClosed(Work)"));
    EXPECT_EQ(Str("return Events()"), "open modal");
    Run("Close()");
    EXPECT_EQ(Str("return Events()"), "open modal closed destroyed exit"); // not within the click that closed it
    Run("NextFrame()");
    EXPECT_EQ(Str("return Events()"), "open modal closed destroyed exit work");
    EXPECT_FALSE(Bool("return ScfaWhenClosed(Work)"));
  }

  TEST_F(
    LuaOptionsDialogHook,
    ADialogGoneWithTheScreenUnderItEndsTheWaitToo
  )
  {
    Run("CreateDialog(GetFrame0) ScfaWhenClosed(Work) TearDown() NextFrame()");
    EXPECT_EQ(Str("return Events()"), "open modal destroyed work");
    EXPECT_FALSE(Bool("return ScfaWhenClosed(Work)"));
  }

  TEST_F(
    LuaOptionsDialogHook,
    WithoutAModalDialogOrWhenItFailsNothingWaits
  )
  {
    Run("noModal = true CreateDialog()");
    EXPECT_FALSE(Bool("return ScfaWhenClosed(Work)"));
    Run("noModal, fails = false, true");
    EXPECT_FALSE(Bool("return (pcall(CreateDialog))"));
    EXPECT_TRUE(Bool("return BaseModalStill()"));
    EXPECT_FALSE(Bool("return ScfaWhenClosed(Work)"));
  }
  TEST_F(
    LuaOptionsDialogHook,
    ItsRestartQuestionOffersTheRestartWhereTheGameCanStartAgain
  )
  {
    Run("CreateDialog()");
    EXPECT_TRUE(Bool("return BaseSetRestartStill() and BaseModalStill()"));
    Run("restartQuestion(function() end, function() end)"); // in a match, or a game FAF's client started
    EXPECT_EQ(Str("return Events()"), "open modal FAF asked");
    Run("offered = true restartQuestion(function() end, function() end)");
    EXPECT_EQ(Str("return Events()"), "open modal FAF asked asked: Restart now");
  }
  TEST_F(
    LuaOptionsDialogHook,
    ItShowsTheListedOptionsOnlyWhileItIsBuilt
  )
  {
    Run("CreateDialog()");
    EXPECT_TRUE(Bool("return shown == listedOptions and ShownOptions() == allOptions"));
    EXPECT_TRUE(Bool("return logicRead == allOptions")); // which it keeps
    Run("shown, fails = nil, true");
    EXPECT_FALSE(Bool("return (pcall(CreateDialog))"));
    EXPECT_TRUE(Bool("return shown == listedOptions and ShownOptions() == allOptions"));
  }

  /**
   * The restart offered by the options screens (data/scfa/modules/lua/ui/restart.lua) for options taken at a start.
   */
  class LuaRestartOffer : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/../restart.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      // Stand-ins: the engine's FafOnline_RestartGame (with check only answering), the command line, whether a match
      // runs, and the options screen's proceed (save, then quit).
      Run(R"(
        events, inMatch, gpgnet, canStart, starts = {}, false, false, true, true
        function FafOnline_RestartGame(check)
          if check then return canStart, 'no program' end
          table.insert(events, 'start')
          return starts, 'start failed'
        end
        function HasCommandLineArg(arg) return arg == '/gpgnet' and gpgnet end
        function import(path) return { InMatch = function() return inMatch end } end
        function WARN(text) table.insert(events, 'warned') end
        function Proceed() table.insert(events, 'saved and quitting') end
        function Pressed()
          local label, button = Button(Proceed)
          button()
          return label .. ': ' .. table.concat(events, ', ')
        end)");
      Run(source);
    }
  };

  TEST_F(
    LuaRestartOffer,
    OutsideAMatchTheGameSavesThenStartsAgain
  )
  {
    EXPECT_TRUE(Bool("return Offered()"));
    EXPECT_EQ(Str("return Pressed()"), "Restart now: saved and quitting, start");
  }

  TEST_F(
    LuaRestartOffer,
    InAMatchAFafClientsGameOrWithoutTheEngineItOnlyQuits
  )
  {
    Run("inMatch = true");
    EXPECT_FALSE(Bool("return Offered()"));
    Run("inMatch, gpgnet = false, true");
    EXPECT_FALSE(Bool("return Offered()"));
    Run("gpgnet, canStart = false, false");
    EXPECT_FALSE(Bool("return Offered()"));
    Run("canStart, FafOnline_RestartGame = true, nil");
    EXPECT_FALSE(Bool("return Offered()"));
    EXPECT_EQ(Str("return Pressed()"), "Quit now: saved and quitting");
  }

  TEST_F(
    LuaRestartOffer,
    OutsideAMatchEveryOptionIsListed
  )
  {
    Run("data = { video = { items = { { key = 'graphics_api', restart = true } } } }");
    EXPECT_TRUE(Bool("return Listed(data) == data"));
  }

  TEST_F(
    LuaRestartOffer,
    AMatchListsNoOptionThatNeedsARestartNorAnEmptiedHeader
  )
  {
    Run(R"(
      inMatch = true
      items = {
        { type = 'header', title = 'Screen' }, { key = 'vsync' }, { key = 'graphics_api', restart = true },
        { type = 'header', title = 'Cards' }, { key = 'graphics_adapter', restart = true },
        { type = 'header', title = 'Effects' }, { key = 'bloom' },
      }
      data = { video = { title = 'Video', items = items } }
      listed = Listed(data)
      shown = ''
      for _, item in ipairs(listed.video.items) do shown = shown .. (item.key or item.title) .. ' ' end
    )");
    EXPECT_EQ(Str("return shown"), "Screen vsync Effects bloom ");
    EXPECT_EQ(Str("return listed.video.title"), "Video");
    EXPECT_TRUE(Bool("return listed.video.items[2] == items[2]"));
    EXPECT_TRUE(Bool("return data.video.items == items and table.getn(items) == 7"));
  }

  TEST_F(
    LuaRestartOffer,
    AStartThatFailsLeavesTheQuit
  )
  {
    Run("starts = false");
    EXPECT_EQ(Str("return Pressed()"), "Restart now: saved and quitting, start, warned");
  }
} // namespace
