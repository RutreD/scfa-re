// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The way back to a match on our servers, read from the control services' lists (src/online/ServerReturn.h).

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

#include "online/Json.h"
#include "online/ServerReturn.h"

namespace
{
  using namespace std::chrono_literals;
  using scfa::online::ReadServerLobby;
  using scfa::online::ServerListing;
  using scfa::online::ServerReturnWatch;
  using scfa::online::ServerRoom;
  using Stage = scfa::online::ServerReturn::Stage;

  const ServerReturnWatch::Clock::time_point kStart{100s};

  scfa::online::RunningMatch Match(
    const std::string& key = "eu-1/l3"
  )
  {
    scfa::online::RunningMatch match;
    match.key = key;
    return match;
  }

  ServerRoom Room(
    const std::string& state,
    const std::string& join = "/connectserver 203.0.113.5:27200 /servertoken t /serveruid 10"
  )
  {
    ServerRoom room;
    room.key = "eu-1/l3";
    room.host = "eu-1";
    room.state = state;
    room.join = join;
    return room;
  }

  ServerListing Listing(
    std::vector<ServerRoom> lobbies,
    const bool reachable = true
  )
  {
    ServerListing listing;
    listing.known = true;
    listing.lobbies = std::move(lobbies);
    scfa::online::ServerHost host;
    host.name = "eu-1";
    host.reachable = reachable;
    listing.hosts.push_back(host);
    return listing;
  }

  Stage StageOf(
    const ServerRoom& room
  )
  {
    return ServerReturnWatch().Look(Match(), {Listing({room})}, kStart).stage;
  }
} // namespace

TEST(
  ServerReturn,
  ARunningGameWithTheSeatWaits
)
{
  const auto view = ServerReturnWatch().Look(Match(), {ServerListing{}, Listing({Room("game")})}, kStart);
  EXPECT_EQ(view.stage, Stage::Waiting);
  EXPECT_TRUE(view.why.empty());
  ASSERT_TRUE(view.room);
  EXPECT_EQ(view.room->key, "eu-1/l3");
}

TEST(
  ServerReturn,
  AGameThatIsOverHasEnded
)
{
  for (const char* const state : {"ended", "failed", "stopped"}) {
    EXPECT_EQ(StageOf(Room(state)), Stage::Ended) << state;
  }
  EXPECT_EQ(StageOf(Room("starting")), Stage::Unknown); // its server starts again after a fault
}

TEST(
  ServerReturn,
  AnotherGameUnderTheSameKeyIsNotTheMatch
)
{
  EXPECT_EQ(StageOf(Room("lobby")), Stage::Ended);
  EXPECT_EQ(StageOf(Room("game", "")), Stage::Ended);
}

TEST(
  ServerReturn,
  ASeatThatWasGivenUpIsRefused
)
{
  ServerRoom room = Room("game");
  room.seatLost = true;
  EXPECT_EQ(StageOf(room), Stage::Waiting);
  room.seatGone = true;
  EXPECT_EQ(StageOf(room), Stage::Refused);
  EXPECT_NE(
    ServerReturnWatch().Look(Match(), {Listing({room})}, kStart).why.find("gave your seat up"), std::string::npos
  );
  // Its time is up, says the server: no other reason.
  room.seatUntil = kStart;
  const auto view = ServerReturnWatch().Look(Match(), {Listing({room})}, kStart);
  EXPECT_EQ(view.stage, Stage::Refused);
  EXPECT_EQ(view.why, "You were away for longer than this match allows.");
}

TEST(
  ServerReturn,
  NothingIsSaidBeforeTheListIsThere
)
{
  ServerReturnWatch watch;
  ServerListing connecting = Listing({Room("ended")});
  connecting.known = false; // from a connection that dropped
  EXPECT_EQ(watch.Look(Match(), {}, kStart).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match(), {connecting}, kStart + 60s).stage, Stage::Unknown);
  connecting.lobbies.clear();
  EXPECT_EQ(watch.Look(Match(), {connecting}, kStart + 120s).stage, Stage::Unknown);
}

TEST(
  ServerReturn,
  AMissingGameHasEndedOnceItsHostAnsweredWithoutItForAWhile
)
{
  ServerReturnWatch watch;
  EXPECT_EQ(watch.Look(Match(), {Listing({})}, kStart).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match(), {Listing({})}, kStart + 3s).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match(), {Listing({})}, kStart + 4s).stage, Stage::Ended);
  // Another match starts its own wait.
  EXPECT_EQ(watch.Look(Match("eu-1/l9"), {Listing({})}, kStart + 5s).stage, Stage::Unknown);
}

TEST(
  ServerReturn,
  AHostThatDoesNotAnswerMayStillRunTheGame
)
{
  ServerReturnWatch watch;
  EXPECT_EQ(watch.Look(Match(), {Listing({}, false)}, kStart).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match(), {Listing({}, false)}, kStart + 60s).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match("us-1/l3"), {Listing({})}, kStart + 60s).stage, Stage::Unknown); // nobody knows the host
  // It answers again: the wait starts from there.
  EXPECT_EQ(watch.Look(Match(), {Listing({})}, kStart + 61s).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match(), {Listing({})}, kStart + 66s).stage, Stage::Ended);
}

TEST(
  ServerReturn,
  AGameOnAnotherPlayersPcTakesItsPlayersBackWhileItIsListed
)
{
  ServerListing listing = Listing({});
  scfa::online::PlayerGame game;
  game.id = "g7";
  game.state = "lobby";
  listing.games.push_back(game);
  ServerReturnWatch watch;
  EXPECT_EQ(watch.Look(Match("player/g7"), {listing}, kStart).stage, Stage::Unknown); // the list is behind
  listing.games.front().state = "playing";
  EXPECT_EQ(watch.Look(Match("player/g7"), {listing}, kStart).stage, Stage::Waiting);
  EXPECT_EQ(watch.Look(Match("eu-1/g7"), {listing}, kStart).stage, Stage::Unknown); // another kind of match
  // Its host's PC is gone: over, once every service has told its list for a while.
  EXPECT_EQ(watch.Look(Match("player/g7"), {Listing({}), ServerListing{}}, kStart + 9s).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match("player/g7"), {Listing({})}, kStart + 10s).stage, Stage::Unknown);
  EXPECT_EQ(watch.Look(Match("player/g7"), {Listing({})}, kStart + 14s).stage, Stage::Ended);
}

TEST(
  ServerReturn,
  TheListSaysHowLongTheSeatIsKept
)
{
  const auto text = [](const std::string& you) {
    return "{\"key\":\"eu-1/l3\",\"state\":\"game\",\"tick\":7025,\"you\":{\"seat\":1,\"join\":\"j\"" + you +
      "},\"status\":{\"seats\":[{\"name\":\"Ann\",\"lost\":true},{\"name\":\"Bob\",\"gone\":true}]}}";
  };
  const auto lost = scfa::online::ParseJson(text(",\"lost\":true,\"return_seconds\":120"));
  ASSERT_TRUE(lost);
  const ServerRoom room = ReadServerLobby(*lost);
  EXPECT_TRUE(room.seatLost);
  EXPECT_FALSE(room.seatGone);
  EXPECT_EQ(room.gameSeconds, 702);
  const auto now = std::chrono::steady_clock::now();
  EXPECT_NEAR(scfa::online::SeatSecondsLeft(room, now), 120.0, 5.0);
  EXPECT_NEAR(scfa::online::SeatSecondsLeft(room, now + 100s), 20.0, 5.0);
  EXPECT_EQ(scfa::online::SeatSecondsLeft(room, now + 500s), 0.0);
  ASSERT_EQ(room.players.size(), 2u);
  EXPECT_EQ(room.players[0].name, "Ann");
  EXPECT_TRUE(room.players[0].lost);
  EXPECT_TRUE(room.players[1].gone);

  // An older service says nothing about the seat, and one that is taken has no end.
  const auto older = scfa::online::ParseJson(text(""));
  ASSERT_TRUE(older);
  EXPECT_FALSE(ReadServerLobby(*older).seatLost);
  EXPECT_EQ(scfa::online::SeatSecondsLeft(ReadServerLobby(*older), now), -1.0);
  const auto lostOnly = scfa::online::ParseJson(text(",\"lost\":true"));
  ASSERT_TRUE(lostOnly);
  EXPECT_EQ(scfa::online::SeatSecondsLeft(ReadServerLobby(*lostOnly), now), -1.0);
}
