// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's notices (data/scfa/modules/lua/ui/launcher/notify.lua) without the launcher: a match found in FAF's
// matchmaker plays its alert and shows its notice once, also when the game started before the next look (issue #556).

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherNotify : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/notify.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      LoadLauncherLang();
      std::ifstream serversIn(std::string(SCFA_LAUNCHER_LUA_DIR) + "/servers.lua", std::ios::binary);
      ASSERT_TRUE(serversIn.good());
      const std::string servers{std::istreambuf_iterator<char>(serversIn), std::istreambuf_iterator<char>()};
      Run(
        R"(
        function LOG() end
        function WARN() end
        function GetSystemTimeSeconds() return 0 end
        prefs = {}
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/lua/user/prefs.lua' then return prefs end
          if path == '/scfa/modules/lua/ui/launcher/theme.lua' then
            return { Colors = {}, Scale = function(n) return n end }
          end
          if path == '/scfa/modules/lua/ui/launcher/servers.lua' then return serversModule end
          return {}
        end
        sounds = {}
        function Sound(spec) return spec end
        function PlaySound(spec) table.insert(sounds, spec.Bank .. '/' .. spec.Cue) end
        queues = { state = 'idle', foundCount = 0 }
        function FafOnline_Queues() return queues end)"
      );
      Run(servers + "\nserversModule = { Base = Base }");
      Run(source);
      Run("notifier = Create({}) notifier:PollMatch()");
    }
  };

  TEST_F(
    LuaLauncherNotify,
    SignInWaitsForTheRosterAndOnlyReportsLaterChanges
  )
  {
    Run(R"(
      local total, online, count = 0, false, 0
      function FafOnline_Players() return {}, total end
      function FafOnline_Contacts() return { friends = {{id = 1, login = 'Friend', online = online}} } end
      function notifier:Add() count = count + 1 end
      function notifier:PollChat() end
      function notifier:PollMatch() end
      function notifier:PollParty() end
      notifier.launcher.lastStatus = {signIn = 'signedin', lobby = 'signedin', login = 'First'}
      notifier:Poll()
      assert(not notifier.friends)
      total, online = 1, true
      notifier:Poll()
      assert(count == 0 and notifier.friends[1] == 'Friend')
      online = false
      notifier:Poll()
      assert(count == 1)
      notifier.launcher.lastStatus.login, online = 'Second', true
      notifier:Poll()
      assert(count == 1 and not notifier.failed)
    )");
  }

  /**
   * An account's notices: a lobby that retries keeps them and goes on reading chat, another account starts without
   * them; those of no account (updates) and those from before the first sign-in stay.
   */
  TEST_F(
    LuaLauncherNotify,
    AnotherAccountStartsWithoutThePreviousNoticesAndALobbyRetryKeepsThem
  )
  {
    Run(R"(
      friendsPolls, chatPolls = 0, 0
      function notifier:PollFriends() friendsPolls = friendsPolls + 1 self.friends = {} end
      function notifier:PollChat() chatPolls = chatPolls + 1 end
      function notifier:PollMatch() end
      function notifier:PollParty() end
      table.insert(notifier.notices, { kind = 'update', title = 'Before sign-in' })
      notifier.unseen = 1
      notifier:Poll()
      -- Signed in from the FAF client's token: no login until the lobby's welcome, so no account yet.
      notifier.launcher.lastStatus = { signIn = 'signedin', lobby = 'connecting', login = '' }
      notifier:Poll()
      notifier.launcher.lastStatus = { signIn = 'signedin', lobby = 'signedin', login = 'First' }
      notifier:Poll()
      assert(table.getn(notifier.notices) == 1 and friendsPolls == 1 and chatPolls == 1)
      table.insert(notifier.notices, 1, { kind = 'message', title = 'A message' })
      notifier.unseen = 2
      notifier.launcher.lastStatus.lobby = 'connecting'
      notifier:Poll()
      assert(table.getn(notifier.notices) == 2 and notifier.friends and friendsPolls == 1 and chatPolls == 2)
      notifier.launcher.lastStatus = { signIn = 'signedin', lobby = 'signedin', login = 'Second' }
      notifier:Poll()
      -- The message was the first account's; the update notice belongs to no account and stays.
      assert(table.getn(notifier.notices) == 1 and notifier.notices[1].kind == 'update')
      assert(notifier.unseen == 1 and not notifier.failed)
    )");
  }

  /**
   * The bell counts only the unseen notices an account switch keeps: an update seen before stays seen.
   */
  TEST_F(
    LuaLauncherNotify,
    AnAccountSwitchCountsOnlyTheUnseenNoticesItKeeps
  )
  {
    Run(R"(
      function notifier:PollFriends() self.friends = {} end
      function notifier:PollChat() end
      function notifier:PollMatch() end
      function notifier:PollParty() end
      notifier.launcher.lastStatus = { signIn = 'signedin', lobby = 'signedin', login = 'First' }
      notifier:Poll()
      -- The newest first: a message not seen yet, then an update the player has seen.
      notifier.notices = { { kind = 'message', title = 'A message' }, { kind = 'update', title = 'An update' } }
      notifier.unseen = 1
      notifier.launcher.lastStatus = { signIn = 'signedin', lobby = 'signedin', login = 'Second' }
      notifier:Poll()
      assert(table.getn(notifier.notices) == 1 and notifier.notices[1].kind == 'update')
      assert(notifier.unseen == 0, 'unseen ' .. notifier.unseen)
      -- The same login on FAF's other server is another account: its notices start empty too.
      table.insert(notifier.notices, 1, { kind = 'message', title = 'On the main server' })
      notifier.unseen = 1
      notifier.launcher.lastStatus = { signIn = 'signedin', lobby = 'signedin', login = 'Second', server = 'test' }
      notifier:Poll()
      assert(table.getn(notifier.notices) == 1 and notifier.notices[1].kind == 'update' and notifier.unseen == 0)
      -- The same server through the relay in Russia is the same account: its notices stay.
      table.insert(notifier.notices, 1, { kind = 'message', title = 'On the test server' })
      notifier.launcher.lastStatus = { signIn = 'signedin', lobby = 'signedin', login = 'Second', server = 'test-ru' }
      notifier:Poll()
      assert(table.getn(notifier.notices) == 2, 'notices ' .. table.getn(notifier.notices))
    )");
  }

  TEST_F(
    LuaLauncherNotify,
    AMatchFoundRingsAFewTimesAndBringsTheGameUpOnce
  )
  {
    Run(R"(
      now, raised = 0, 0
      function GetSystemTimeSeconds() return now end
      function FafOnline_BringToFront() raised = raised + 1 end
      notifier:PollMatch()
      assert(raised == 0)
      queues = { state = 'found', matched = 'ladder1v1', foundCount = 1 }
      for tick = 0, 40 do
        now = tick / 2
        notifier:PollMatch()
      end
    )");
    EXPECT_EQ(Num("return raised"), 1.0);
    EXPECT_EQ(Num("return table.getn(sounds)"), 3.0);
  }

  TEST_F(
    LuaLauncherNotify,
    AMatchFoundPlaysTheAlertAndShowsTheNoticeOnce
  )
  {
    Run(
      "queues = { state = 'found', matched = 'ladder1v1', foundCount = 1 } notifier:PollMatch() notifier:PollMatch()"
    );
    EXPECT_EQ(Num("return table.getn(sounds)"), 1.0);
    EXPECT_EQ(Str("return sounds[1]"), "Interface/UI_Announcement_Open");
    EXPECT_EQ(Num("return table.getn(notifier.notices)"), 1.0);
    EXPECT_EQ(Str("return notifier.notices[1].title"), "Match found");
  }

  TEST_F(
    LuaLauncherNotify,
    MenuSettingsControlToastsAndSoundWithoutLosingBellHistory
  )
  {
    Run(R"(
      options = { scfa_menu_toasts = false, scfa_menu_match_sound = false }
      function prefs.GetOption(key) return options[key] end
      toasts = 0
      function notifier:Toast() toasts = toasts + 1 end
      queues.foundCount = 1
      notifier:PollMatch()
    )");
    EXPECT_EQ(Num("return toasts"), 0.0);
    EXPECT_EQ(Num("return table.getn(sounds)"), 0.0);
    Run("options = {} queues.foundCount = 2 notifier:PollMatch()");
    EXPECT_EQ(Num("return toasts"), 1.0);
    EXPECT_EQ(Num("return table.getn(sounds)"), 1.0);
    EXPECT_EQ(Num("return notifier.unseen"), 2.0);
    EXPECT_EQ(Num("return table.getn(notifier.notices)"), 2.0);
  }

  TEST_F(
    LuaLauncherNotify,
    MutedCategoriesSkipTheBellAndBothPopups
  )
  {
    Run(R"(
      options = { scfa_menu_friend_notices = false, scfa_menu_message_notices = false, scfa_menu_party_notices = false }
      function prefs.GetOption(key) return options[key] end
      function FafOnline_DesktopNotice() error('Unexpected desktop notice') end
      function notifier:Toast() error('Unexpected toast') end
      notifier:Add('friend', 'Online')
      notifier:Add('message', 'Message')
      notifier:Add('mention', 'Mention')
      notifier:Add('party', 'Invite')
    )");
    EXPECT_EQ(Num("return notifier.unseen"), 0.0);
    EXPECT_EQ(Num("return table.getn(notifier.notices)"), 0.0);
  }

  /**
   * match_found and game_launch between two looks: the state is idle again, the count tells.
   */
  TEST_F(
    LuaLauncherNotify,
    AMatchWhoseGameStartedBeforeTheNextLookStillAlerts
  )
  {
    Run("queues = { state = 'idle', matched = 'tmm2v2', foundCount = 1 } notifier:PollMatch()");
    EXPECT_EQ(Num("return table.getn(sounds)"), 1.0);
    EXPECT_EQ(Num("return table.getn(notifier.notices)"), 1.0);
  }

  /**
   * A launcher made again after a game sees the count of the matches before it: no alert for those.
   */
  TEST_F(
    LuaLauncherNotify,
    ANewLauncherDoesNotAlertForEarlierMatches
  )
  {
    Run("queues = { state = 'idle', foundCount = 3 } fresh = Create({}) fresh:PollMatch() fresh:PollMatch()");
    EXPECT_EQ(Num("return table.getn(sounds)"), 0.0);
    EXPECT_EQ(Num("return table.getn(fresh.notices)"), 0.0);
    Run("queues = { state = 'found', matched = 'ladder1v1', foundCount = 4 } fresh:PollMatch()");
    EXPECT_EQ(Num("return table.getn(sounds)"), 1.0);
  }

  TEST_F(
    LuaLauncherNotify,
    DesktopNoticesKeepChatBodiesInTheLauncher
  )
  {
    Run(R"(
      desktop = {}
      function FafOnline_DesktopNotice(title, body)
        table.insert(desktop, { title = title, body = body })
      end
      notifier:Add('message', 'Message from Ada', 'private text')
      notifier:Add('mention', 'Mention in chat', 'channel text')
      notifier:Add('party', 'Party invite', 'Join Ada')
      function prefs.GetOption(key) return key ~= 'scfa_menu_desktop' end
      notifier:Add('friend', 'Bob', 'Online')
    )");
    EXPECT_EQ(Num("return table.getn(desktop)"), 3.0);
    EXPECT_EQ(Str("return desktop[1].title"), "scfa-re - Message from Ada");
    EXPECT_EQ(Str("return desktop[1].body"), "Open the game to read the message.");
    EXPECT_EQ(Str("return desktop[2].body"), "Open the game to read the message.");
    EXPECT_EQ(Str("return desktop[3].body"), "Join Ada");
    EXPECT_EQ(Str("return notifier.notices[4].text"), "private text");
  }

  TEST_F(
    LuaLauncherNotify,
    UpdateAndDiscordNoticesStayInTheLauncher
  )
  {
    Run(R"(
      desktop = {}
      function FafOnline_DesktopNotice(title, body)
        table.insert(desktop, title)
      end
      notifier:Add('update', 'Game not started', 'C:/Users/someone/game.log')
      notifier:Add('discord', 'Discord', 'Ada wants to join')
      notifier:Add('match', 'Match found', 'In ladder')
    )");
    EXPECT_EQ(Num("return table.getn(desktop)"), 1.0);
    EXPECT_EQ(Str("return desktop[1]"), "scfa-re - Match found");
    EXPECT_EQ(Num("return table.getn(notifier.notices)"), 3.0);
  }

  TEST_F(
    LuaLauncherNotify,
    ALobbyNoticeUnderTheMainMenuAlsoGoesToTheDesktop
  )
  {
    Run(R"(
      desktop = {}
      function FafOnline_DesktopNotice(title, body)
        table.insert(desktop, title .. ': ' .. body)
      end
      notifier:Add('room', 'Ada joined', '2 of 8 players in the lobby')
    )");
    EXPECT_EQ(Num("return table.getn(desktop)"), 1.0);
    EXPECT_EQ(Str("return desktop[1]"), "scfa-re - Ada joined: 2 of 8 players in the lobby");
    EXPECT_EQ(Str("return notifier.notices[1].kind"), "room");
  }
} // namespace
