// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The classic lobby's invitations in the game's title (data/scfa/lua/ui/lobby/lobby.lua): off unless the host turns
// the option on; then once a minute the next invitation after the host's title, within FAF's 128 characters, and the
// host's own title back when the option goes off, the room view shows, or a launch is tried.

#include <gtest/gtest.h>

#include "LuaLobbyHookSupport.h"

namespace
{
  class LuaLobbyInvitations : public scfa_lua_tests::LuaLobbyHookFixture
  {
  protected:
    const char* BeforeHook() const override
    {
      return R"(
        isHost = true
        room = {}
        function room:IsHost() return isHost end
        broadcasts = {}
        function room:BroadcastData(data) table.insert(broadcasts, data.Options.Title) end
        hosted = 0
        function HostGame(name, scenario, single) hosted = hosted + 1 lobbyComm = room end
        launchedWith = nil
        function TryLaunch() launchedWith = gameInfo.GameOptions.Title end
        sent = {}
        function GpgNetSend(command, key, value) table.insert(sent, command .. ' ' .. key .. ' ' .. value) end
        shown = nil
        function SetGameTitleText(title) shown = title end
        function GetGameSettings() return gameInfo end
      )";
    }

    void SetUp() override
    {
      LuaLobbyHookFixture::SetUp();
      Run("GUI.titleText = {} gameInfo.GameOptions.Title = 'Setons 4v4'");
    }

    /**
     * Hosts a multiplayer game with the option `on`; the rotation's thread then waits for its first minute.
     */
    void Host(
      bool on
    )
    {
      Run(
        std::string("lobbyPrefs.scfa_lobby_rotate_invitations = ") + (on ? "true" : "false") +
        " HostGame('game', '/maps/x/x_scenario.lua', false)"
      );
    }
  };

  TEST_F(
    LuaLobbyInvitations,
    TheTitleIsTheHostsThenAnInvitationAndFitsFafsLength
  )
  {
    EXPECT_EQ(Str("return ScfaInvitationTitle('Setons 4v4', 1)"), "Setons 4v4 - Come and join");
    EXPECT_EQ(Str("return ScfaInvitationTitle('Setons 4v4', 3)"), "Setons 4v4 - All welcome");
    Run("long = ScfaInvitationTitle(string.rep('x', 200), 2)");
    EXPECT_EQ(Num("return string.len(long)"), 128.0);
    EXPECT_EQ(Str("return string.sub(long, -14)"), " - Join us now");
    for (int index = 1; index <= 3; ++index) {
      const std::string text = Str("return ScfaInvitations[" + std::to_string(index) + "]");
      for (const char c : text) {
        EXPECT_TRUE(static_cast<unsigned char>(c) < 0x80) << text; // FAF's server refuses a title that isn't ASCII
      }
    }
  }

  TEST_F(
    LuaLobbyInvitations,
    OffByDefaultNothingIsSent
  )
  {
    Run("HostGame('game', '/maps/x/x_scenario.lua', false)");
    EXPECT_EQ(Num("return hosted"), 1.0);
    Run("RunThreads() RunThreads()");
    EXPECT_EQ(Num("return table.getn(sent)"), 0.0);
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Setons 4v4");
  }

  TEST_F(
    LuaLobbyInvitations,
    OnEachMinuteSendsTheNextInvitationToTheServerAndThePlayers
  )
  {
    Host(true);
    EXPECT_EQ(Num("return table.getn(sent)"), 0.0); // nothing before the first minute
    Run("RunThreads()");
    EXPECT_EQ(Str("return sent[1]"), "GameOption Title Setons 4v4 - Come and join");
    EXPECT_EQ(Str("return broadcasts[1]"), "Setons 4v4 - Come and join");
    EXPECT_EQ(Str("return shown"), "Setons 4v4 - Come and join");
    Run("RunThreads() RunThreads() RunThreads()");
    EXPECT_EQ(Str("return sent[2]"), "GameOption Title Setons 4v4 - Join us now");
    EXPECT_EQ(Str("return sent[3]"), "GameOption Title Setons 4v4 - All welcome");
    EXPECT_EQ(Str("return sent[4]"), "GameOption Title Setons 4v4 - Come and join");
    // The invitation never reaches the profile's saved lobby options.
    EXPECT_TRUE(Bool(
      "for key in lobbyPrefs do if key ~= 'scfa_lobby_rotate_invitations' then return false end end "
      "return true"
    ));
  }

  TEST_F(
    LuaLobbyInvitations,
    ATitleTheHostSetsMeanwhileBecomesTheBase
  )
  {
    Host(true);
    Run("RunThreads() gameInfo.GameOptions.Title = 'No rush' RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "No rush - Join us now");
  }

  TEST_F(
    LuaLobbyInvitations,
    TurningItOffInTheLobbyBringsTheHostsTitleBack
  )
  {
    Host(true);
    Run("RunThreads() lobbyPrefs.scfa_lobby_rotate_invitations = false RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Setons 4v4");
    EXPECT_EQ(Str("return sent[2]"), "GameOption Title Setons 4v4");
    EXPECT_EQ(Str("return shown"), "Setons 4v4");
    Run("RunThreads()");
    EXPECT_EQ(Num("return table.getn(sent)"), 2.0);
    // Turned on in an open lobby, it starts on the next minute.
    Run("lobbyPrefs.scfa_lobby_rotate_invitations = true RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Setons 4v4 - Join us now");
  }

  TEST_F(
    LuaLobbyInvitations,
    ALaunchGoesOutUnderTheHostsTitle
  )
  {
    Host(true);
    Run("RunThreads() TryLaunch(false)");
    EXPECT_EQ(Str("return launchedWith"), "Setons 4v4");
    EXPECT_EQ(Str("return sent[2]"), "GameOption Title Setons 4v4");
    // A launch FAF refused (a player not ready): one quiet minute, then the invitations go on.
    Run("RunThreads()");
    EXPECT_EQ(Num("return table.getn(sent)"), 2.0);
    Run("RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Setons 4v4 - Join us now");
  }

  TEST_F(
    LuaLobbyInvitations,
    TheRoomViewShowsTheHostsTitle
  )
  {
    Run(
      "view = { classic = true } lobbyImports['/scfa/modules/lua/ui/room/roomview.lua'] = "
      "{ Current = function() return view end }"
    );
    Host(true);
    Run("RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Setons 4v4 - Come and join");
    Run("view.classic = false RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Setons 4v4");
  }

  TEST_F(
    LuaLobbyInvitations,
    WithoutATitleFafsGameNameIsTheBaseButNotItsPlaceholder
  )
  {
    Run("gameInfo.GameOptions.Title = nil gameName = 'Fun game'");
    Host(true);
    Run("RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Fun game - Come and join");
    Run("lobbyPrefs.scfa_lobby_rotate_invitations = false RunThreads()");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Fun game");

    Run(
      "gameInfo.GameOptions.Title = '' gameName = 'GPGNetGame' sent = {} "
      "lobbyPrefs.scfa_lobby_rotate_invitations = true HostGame('game', '/maps/x/x_scenario.lua', false) "
      "RunThreads()"
    );
    EXPECT_EQ(Num("return table.getn(sent)"), 0.0);
  }

  TEST_F(
    LuaLobbyInvitations,
    TheThreadEndsWithTheLobbyAndASinglePlayerGameHasNone
  )
  {
    for (const char* teardown : {"lobbyComm = false", "isHost = false", "GUI.titleText.destroyed = true"}) {
      Run("isHost = true GUI.titleText = {} lobbyComm = nil");
      Host(true);
      ASSERT_EQ(Num("return ThreadCount()"), 1.0) << teardown;
      Run(std::string("sent = {} ") + teardown + " RunThreads()");
      EXPECT_EQ(Num("return table.getn(sent)"), 0.0) << teardown;
      if (std::string(teardown) == "GUI.titleText.destroyed = true") {
        Run("lobbyComm = false RunThreads()"); // the screen went with the game's launch; the lobby follows
      }
      EXPECT_EQ(Num("return ThreadCount()"), 0.0) << teardown;
    }
    Run(
      "lobbyComm = nil lobbyPrefs.scfa_lobby_rotate_invitations = true "
      "HostGame('game', '/maps/x/x_scenario.lua', true)"
    );
    EXPECT_EQ(Num("return ThreadCount()"), 0.0);
  }

  TEST_F(
    LuaLobbyInvitations,
    ATitleTheServerRefusesGetsItThePreviousTitleNotTheInvitation
  )
  {
    Host(true);
    Run("RunThreads() gameInfo.GameOptions.Title = 'Сетонс' sent = {} RunThreads()");
    EXPECT_EQ(Str("return sent[1]"), "GameOption Title Setons 4v4");
    // Invitations after a title that isn't ASCII would be refused too: none is sent.
    Run("RunThreads()");
    EXPECT_EQ(Num("return table.getn(sent)"), 1.0);
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Сетонс");
  }

  TEST_F(
    LuaLobbyInvitations,
    ALobbyOnAGameServerKeepsTheOrganisersTitle
  )
  {
    Run("ServerLobbySession = true");
    Host(true);
    EXPECT_EQ(Num("return ThreadCount()"), 0.0);
  }

  TEST_F(
    LuaLobbyInvitations,
    APresetSavedDuringAnInvitationKeepsTheHostsTitle
  )
  {
    Host(true);
    EXPECT_TRUE(Bool("return GetGameSettings() == gameInfo")); // nothing sent yet: FAF's own table
    Run("RunThreads() settings = GetGameSettings()");
    EXPECT_EQ(Str("return settings.GameOptions.Title"), "Setons 4v4");
    EXPECT_EQ(Str("return gameInfo.GameOptions.Title"), "Setons 4v4 - Come and join");
    EXPECT_TRUE(Bool("return settings.PlayerOptions == gameInfo.PlayerOptions"));
  }
} // namespace
