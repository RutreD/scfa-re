// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The file that remembers the match the player is in (src/online/RunningMatch.h).

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

#include "online/RunningMatch.h"
#include "platform/FileLock.h"

namespace
{
  using scfa::online::RunningMatch;

  RunningMatch PeerMatch()
  {
    RunningMatch match;
    match.kind = RunningMatch::Kind::Peers;
    match.key = "25512345";
    match.account = "4242";
    match.title = "2v2 \"Seton's\"";
    match.map = "scmp_009";
    match.startedUnix = 1798500000;
    match.featuredMod = "faf";
    match.login = "Player";
    match.source = 1;
    match.keyFile = "C:/Users/\xD0\x98\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA/seat.key";
    match.args = {"/numgames", "12", "/nativenet"};
    match.aliveUnix = 1798500900;
    match.waitLimit = 120;
    match.awayUsed = 45;
    match.peers = {{4243, "Host", 0, false, true}, {9223372036854775807, "Third", 2, true, false}};
    return match;
  }

  std::filesystem::path TestFile(
    const char* const name
  )
  {
    const auto folder = std::filesystem::temp_directory_path() / "scfa-running-match-test" / name;
    std::filesystem::remove_all(folder);
    return folder / "running_match.json";
  }
} // namespace

TEST(
  RunningMatch,
  AFileKeepsEverythingOfAMatch
)
{
  const auto file = TestFile("round");
  EXPECT_FALSE(scfa::online::LoadRunningMatch(file));
  ASSERT_TRUE(scfa::online::SaveRunningMatch(file, PeerMatch()));
  const auto back = scfa::online::LoadRunningMatch(file);
  ASSERT_TRUE(back);
  EXPECT_EQ(*back, PeerMatch());

  auto put = PeerMatch();
  put.put = true;
  ASSERT_TRUE(scfa::online::SaveRunningMatch(file, put)); // over the first one
  const auto second = scfa::online::LoadRunningMatch(file);
  ASSERT_TRUE(second);
  EXPECT_TRUE(second->put);
  EXPECT_FALSE(std::filesystem::exists(file.string() + ".part"));

  scfa::online::ForgetRunningMatch(file);
  EXPECT_FALSE(scfa::online::LoadRunningMatch(file));
}

TEST(
  RunningMatch,
  ABrokenOrForeignFileIsNoMatch
)
{
  EXPECT_FALSE(scfa::online::ReadRunningMatchText(""));
  EXPECT_FALSE(scfa::online::ReadRunningMatchText("{\"format\":1,\"kind\":\"server\""));
  EXPECT_FALSE(scfa::online::ReadRunningMatchText("{\"format\":2,\"kind\":\"server\",\"key\":\"a\"}"));
  EXPECT_FALSE(scfa::online::ReadRunningMatchText("{\"format\":1,\"kind\":\"other\",\"key\":\"a\"}"));
  EXPECT_FALSE(scfa::online::ReadRunningMatchText("{\"format\":1,\"kind\":\"server\"}"));
  EXPECT_TRUE(scfa::online::ReadRunningMatchText("{\"format\":1,\"kind\":\"server\",\"key\":\"a\"}"));
}

TEST(
  RunningMatch,
  AMatchWithoutTheOptionWaitsFiveMinutes
)
{
  const auto match = scfa::online::ReadRunningMatchText("{\"format\":1,\"kind\":\"peers\",\"key\":\"a\"}");
  ASSERT_TRUE(match);
  EXPECT_EQ(match->waitLimit, 300);
  EXPECT_EQ(match->awayUsed, 0);
  EXPECT_EQ(match->aliveUnix, 0);
}

TEST(
  RunningMatch,
  APeerMatchCanBeReturnedToOnceTheGameNamedEverySeat
)
{
  EXPECT_TRUE(PeerMatch().CanReturn());

  auto match = PeerMatch();
  match.peers[1].source = -1;
  EXPECT_FALSE(match.CanReturn());

  match = PeerMatch();
  match.source = -1;
  EXPECT_FALSE(match.CanReturn());

  match = PeerMatch();
  match.keyFile.clear();
  EXPECT_FALSE(match.CanReturn());

  scfa::online::RunningMatch server;
  server.key = "abc";
  EXPECT_TRUE(server.CanReturn());
}

TEST(
  RunningMatch,
  AnotherWindowsMatchIsLeftAlone
)
{
  const auto file = TestFile("window");
  ASSERT_TRUE(scfa::online::SaveRunningMatch(file, PeerMatch()));
  scfa::online::LetRunningMatchGo(file);
  {
    // The lock as another window of the game holds it while it plays.
    const auto other = platform::FileLock::Take(scfa::online::RunningMatchLockFile(file));
    ASSERT_TRUE(other);
    EXPECT_FALSE(scfa::online::LoadRunningMatch(file));
    EXPECT_FALSE(scfa::online::SaveRunningMatch(file, PeerMatch()));
    scfa::online::PutRunningMatch(file);
    scfa::online::ForgetRunningMatch(file);
    EXPECT_TRUE(std::filesystem::exists(file));
  }
  // The other window is gone without forgetting its match: it crashed.
  const auto left = scfa::online::LoadRunningMatch(file);
  ASSERT_TRUE(left);
  EXPECT_FALSE(left->put);
}

TEST(
  RunningMatch,
  AMatchIsHeldUntilItIsLetGo
)
{
  const auto file = TestFile("held");
  const auto lock = scfa::online::RunningMatchLockFile(file);
  ASSERT_TRUE(scfa::online::SaveRunningMatch(file, PeerMatch()));
  EXPECT_FALSE(platform::FileLock::Take(lock));
  EXPECT_TRUE(scfa::online::LoadRunningMatch(file)); // this window's own
  ASSERT_TRUE(scfa::online::SaveRunningMatch(file, PeerMatch()));
  scfa::online::LetRunningMatchGo(file);
  EXPECT_TRUE(platform::FileLock::Take(lock));
  EXPECT_TRUE(std::filesystem::exists(file));

  ASSERT_TRUE(scfa::online::SaveRunningMatch(file, PeerMatch()));
  scfa::online::ForgetRunningMatch(file);
  EXPECT_TRUE(platform::FileLock::Take(lock));
  EXPECT_FALSE(std::filesystem::exists(file));
}

TEST(
  RunningMatch,
  NotNowIsRemembered
)
{
  const auto file = TestFile("put");
  scfa::online::PutRunningMatch(file); // nothing there
  EXPECT_FALSE(std::filesystem::exists(file));
  ASSERT_TRUE(scfa::online::SaveRunningMatch(file, PeerMatch()));
  scfa::online::LetRunningMatchGo(file);
  scfa::online::PutRunningMatch(file);
  auto expected = PeerMatch();
  expected.put = true;
  const auto match = scfa::online::LoadRunningMatch(file);
  ASSERT_TRUE(match);
  EXPECT_EQ(*match, expected);
  EXPECT_TRUE(platform::FileLock::Take(scfa::online::RunningMatchLockFile(file))); // putting it off holds nothing
}
