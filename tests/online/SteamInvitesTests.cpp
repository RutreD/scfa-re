// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// online/SteamInvites.h: the text of an invite to a lobby, what a changed one may do, the friends an invite can go to,
// and the Join click of the friend, against the stand-in steamclient (FakeSteamClient.cpp).

#include "FakeSteamClient.h"
#include "online/SteamInterfaces.h"
#include "online/SteamInvites.h"
#include "online/SteamLink.h"
#include "platform/PlatformDefines.h"

#include <cstring>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <dlfcn.h>
#endif

namespace
{
  using scfa::online::InviteInArgs;
  using scfa::online::ReadSteamInvite;
  using scfa::online::SteamInvite;
  using scfa::online::SteamInviteText;
  using scfa::online::SteamLink;
  using scfa::online::WithoutInvite;
  namespace steamapi = scfa::online::steamapi;

  std::string Back(
    const SteamInvite& invite
  )
  {
    const auto read = ReadSteamInvite(SteamInviteText(invite));
    return read ? std::string(read->server ? "server " : "faf ") + read->game + " [" + read->password + "]" : "refused";
  }

  TEST(
    SteamInvites,
    ABareTextNamesTheGameAndItsPassword
  )
  {
    EXPECT_EQ(SteamInviteText({false, "28340974", ""}), "+scfa_join faf:28340974");
    EXPECT_EQ(SteamInviteText({false, "28340974", "abc"}), "+scfa_join faf:28340974:YWJj");
    EXPECT_EQ(Back({false, "28340974", ""}), "faf 28340974 []");
    // What would end or change a command line comes back whole.
    EXPECT_EQ(Back({false, "1", "a b\"c:d/e\\f %s +x"}), "faf 1 [a b\"c:d/e\\f %s +x]");
    EXPECT_EQ(
      Back({false, "1", "\xD0\xBF\xD0\xB0\xD1\x80\xD0\xBE\xD0\xBB\xD1\x8C"}),
      "faf 1 [\xD0\xBF\xD0\xB0\xD1\x80\xD0\xBE\xD0\xBB\xD1\x8C]"
    );
    EXPECT_EQ(Back({true, "player/3f2a-9c", "x"}), "server player/3f2a-9c [x]");
    for (int length = 1; length <= 160; ++length) {
      const std::string password(static_cast<std::size_t>(length), '\xFF');
      EXPECT_EQ(Back({false, "28340974", password}), "faf 28340974 [" + password + "]");
    }
  }

  TEST(
    SteamInvites,
    ATextFitsSteamsLimitOrLeavesThePasswordOut
  )
  {
    const std::string key(100, 'k');
    const std::string text = SteamInviteText({true, key, std::string(160, 'p')});
    EXPECT_LT(text.size(), 256u);
    ASSERT_TRUE(ReadSteamInvite(text).has_value());
    EXPECT_EQ(ReadSteamInvite(text)->game, key);
    EXPECT_EQ(ReadSteamInvite(text)->password, ""); // asked for then
    EXPECT_EQ(SteamInviteText({true, std::string(101, 'k'), ""}), "");
    EXPECT_EQ(SteamInviteText({false, "", ""}), "");
    EXPECT_EQ(SteamInviteText({false, "12 /log x", ""}), "");
  }

  TEST(
    SteamInvites,
    WhatAFriendMadeUpIsRefused
  )
  {
    for (const char* const text :
         {"",
          "+scfa_join",
          "+scfa_join ",
          "+connect 192.0.2.1",
          "+scfa_join faf:",
          "+scfa_join faf:12a",
          "+scfa_join faf:-1",
          "+scfa_join faf:1 /init evil.lua",
          "+scfa_join server:a b",
          "+scfa_join server:a;b",
          "+scfa_join other:1",
          "+scfa_join faf:1:",
          "+scfa_join faf:1:Y*Jj",
          "+scfa_join faf:1:YWJj\n",
          "+scfa_join faf:1:YWJj:x",
          "+scfa_join faf:1:YQpi", // a line break inside
          " +scfa_join faf:1",
          "+scfa_joinfaf:1"}) {
      EXPECT_FALSE(ReadSteamInvite(text).has_value()) << text;
    }
    EXPECT_FALSE(ReadSteamInvite("+scfa_join faf:" + std::string(101, '1')).has_value());
  }

  TEST(
    SteamInvites,
    TheCommandLinesInviteIsForOneStart
  )
  {
    const std::vector<std::string> args{"/init", "init_faf.lua", "+scfa_join", "faf:7:YWJj", "/log", "a.log"};
    ASSERT_TRUE(InviteInArgs(args).has_value());
    EXPECT_EQ(InviteInArgs(args)->game, "7");
    EXPECT_EQ(InviteInArgs(args)->password, "abc");
    EXPECT_EQ(WithoutInvite(args), (std::vector<std::string>{"/init", "init_faf.lua", "/log", "a.log"}));
    EXPECT_FALSE(InviteInArgs(WithoutInvite(args)).has_value());
    EXPECT_FALSE(InviteInArgs({"+scfa_join"}).has_value());
    // The whole text as one argument, as a start through quotes brings it.
    const std::vector<std::string> quoted{"/init", "init_faf.lua", "+scfa_join faf:7:YWJj", "faf:9"};
    EXPECT_TRUE(scfa::online::HasInvite(quoted));
    ASSERT_TRUE(InviteInArgs(quoted).has_value());
    EXPECT_EQ(InviteInArgs(quoted)->password, "abc");
    EXPECT_EQ(WithoutInvite(quoted), (std::vector<std::string>{"/init", "init_faf.lua", "faf:9"}));
    EXPECT_FALSE(scfa::online::HasInvite({"+scfa_joined", "faf:7"}));
    // A switch after a bare one isn't its value.
    EXPECT_EQ(WithoutInvite({"+scfa_join", "/log", "a.log"}), (std::vector<std::string>{"/log", "a.log"}));
    EXPECT_EQ(WithoutInvite({"/log", "a.log"}), (std::vector<std::string>{"/log", "a.log"}));
  }

  class SteamInvitesTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
#if SCFA_PLATFORM_WINDOWS
      const auto control = reinterpret_cast<FakeSteamControlFn>(
        reinterpret_cast<void*>(::GetProcAddress(::LoadLibraryA(SCFA_FAKE_STEAMCLIENT), "FakeSteam_Control"))
      );
#else
      const auto control = reinterpret_cast<FakeSteamControlFn>(
        ::dlsym(::dlopen(SCFA_FAKE_STEAMCLIENT, RTLD_NOW | RTLD_LOCAL), "FakeSteam_Control")
      );
#endif
      ASSERT_NE(control, nullptr);
      fake = control();
      *fake = FakeSteamControl{};
      link.SetOnJoin([this](const std::uint64_t person, std::string text) {
        joins.emplace_back(person, std::move(text));
      });
      ASSERT_EQ(link.Connect({SCFA_FAKE_STEAMCLIENT, {}}), SteamLink::State::Connected);
      friends = static_cast<steamapi::ISteamFriends*>(link.Interface(steamapi::kFriendsVersion));
      ASSERT_NE(friends, nullptr);
    }

    std::string Shown(
      const char* const key
    ) const
    {
      for (const auto& entry : fake->presence) {
        if (std::strcmp(entry[0], key) == 0) {
          return entry[1];
        }
      }
      return "(none)";
    }

    FakeSteamControl* fake = nullptr;
    SteamLink link{scfa::online::kForgedAllianceSteamAppId};
    steamapi::ISteamFriends* friends = nullptr;
    std::vector<std::pair<std::uint64_t, std::string>> joins;
  };

  TEST_F(
    SteamInvitesTest,
    TheListHoldsFriendsWhoAreOnlineThoseInTheGameFirst
  )
  {
    const auto add = [this](const std::uint64_t id, const char* const name, const int state, const std::uint64_t game) {
      fake->friends[fake->friendCount] = id;
      fake->friendNames[fake->friendCount] = name;
      fake->friendStates[fake->friendCount] = state;
      fake->friendGames[fake->friendCount++] = game;
    };
    add(76561190000000005ull, "Zoe", 1, 0);
    add(76561190000000006ull, "Offline", 0, 0);
    add(76561190000000007ull, "Adam", 3, 440); // away, in another game
    add(76561190000000008ull, "Hidden", 7, 0);
    add(76561190000000009ull, "Mia", 1, 9420);
    const auto online = scfa::online::OnlineSteamFriends(*friends, 9420);
    ASSERT_EQ(online.size(), 3u);
    EXPECT_EQ(online[0].name, "Mia");
    EXPECT_EQ(online[0].id, 76561190000000009ull);
    EXPECT_TRUE(online[0].playing);
    EXPECT_EQ(online[1].name, "Adam");
    EXPECT_FALSE(online[1].playing);
    EXPECT_EQ(online[2].name, "Zoe");
    fake->friendCount = -1; // Steam's answer with nobody signed in
    EXPECT_TRUE(scfa::online::OnlineSteamFriends(*friends, 9420).empty());
  }

  TEST_F(
    SteamInvitesTest,
    TheFriendsJoinClickGivesTheInviteBack
  )
  {
    const std::string text = SteamInviteText({false, "28340974", "se cret"});
    ASSERT_TRUE(friends->InviteUserToGame(steamapi::SteamId(76561190000000002ull), text.c_str()));
    EXPECT_EQ(fake->invited, 76561190000000002ull);
    std::strcpy(fake->joinText, fake->inviteText);
    fake->joinFriend = 76561190000000001ull;
    fake->queued[0] = 12345; // something else Steam sends
    fake->queued[1] = steamapi::kGameJoinRequested;
    fake->queuedCount = 2;
    link.Poll();
    ASSERT_EQ(joins.size(), 1u);
    EXPECT_EQ(joins[0].first, 76561190000000001ull);
    ASSERT_TRUE(ReadSteamInvite(joins[0].second).has_value());
    EXPECT_EQ(ReadSteamInvite(joins[0].second)->password, "se cret");
    EXPECT_EQ(fake->callbacksFreed, 2);
  }

  TEST_F(
    SteamInvitesTest,
    AJoinMessageCutShortOrWithoutItsEndIsHarmless
  )
  {
    fake->queued[0] = steamapi::kGameJoinRequested;
    fake->queuedCount = 1;
    fake->joinSize = 8;
    link.Poll();
    EXPECT_TRUE(joins.empty());
    std::memset(fake->joinText, 'x', sizeof(fake->joinText));
    fake->queued[0] = steamapi::kGameJoinRequested;
    fake->queuedCount = 1;
    fake->joinSize = 264;
    link.Poll();
    ASSERT_EQ(joins.size(), 1u);
    EXPECT_EQ(joins[0].second, std::string(255, 'x'));
  }

  TEST_F(
    SteamInvitesTest,
    ThePresenceIsSentWhenItChangesAndTakenAwayAfter
  )
  {
    scfa::online::SteamPresence presence;
    presence.Show(*friends, {});
    EXPECT_EQ(fake->presenceCalls, 0);
    presence.Show(*friends, {{"connect", "+scfa_join faf:1"}, {"status", "In a lobby"}});
    EXPECT_EQ(Shown("connect"), "+scfa_join faf:1");
    EXPECT_EQ(fake->presenceCalls, 2);
    presence.Show(*friends, {{"connect", "+scfa_join faf:1"}, {"status", "In a lobby"}});
    EXPECT_EQ(fake->presenceCalls, 2);
    presence.Show(*friends, {{"connect", "+scfa_join faf:2"}, {"status", "In a lobby"}});
    EXPECT_EQ(Shown("connect"), "+scfa_join faf:2");
    EXPECT_EQ(fake->presenceCalls, 3);
    presence.Show(*friends, {}); // the game started: nobody can join any more
    EXPECT_EQ(Shown("connect"), "(none)");
    EXPECT_EQ(Shown("status"), "(none)");
    presence.Show(*friends, {{"connect", "+scfa_join faf:2"}});
    presence.Forget();
    presence.Show(*friends, {{"connect", "+scfa_join faf:2"}}); // a new connection hears it again
    EXPECT_EQ(fake->presenceCalls, 7);
  }
} // namespace
