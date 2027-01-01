// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// How a player comes back to a FAF match whose games link to each other directly: the decisions, the restarted game's
// switches and what its link is told (src/online/ReturnPlan.h, GameLink's return, the lobby's answers).

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "online/FafServerSession.h"
#include "online/GameLink.h"
#include "online/Json.h"
#include "online/LaunchArgs.h"
#include "online/ReturnPlan.h"

namespace
{
  using namespace scfa::online;
  using scfa::online::link::LinkArg;
  using scfa::online::link::LinkMessage;

  /**
   * Player 2 of a 3-player match hosted by player 1.
   */
  RunningMatch GuestsMatch()
  {
    RunningMatch match;
    match.kind = RunningMatch::Kind::Peers;
    match.key = "51";
    match.account = "2";
    match.login = "Bo";
    match.featuredMod = "faf";
    match.source = 1;
    match.keyFile = "C:/keys/seat_51_2.key";
    match.args = {
      "/numgames",
      "12",
      "/savereplay",
      "gpgnet://127.0.0.1:4000/51/Bo.SCFAreplay",
      "/nativenet",
      "/nativenetrelay",
      "/rejoinoffer",
      "/rejoinkeyfile",
      "C:/keys/seat_51_2.key"
    };
    match.peers = {{3, "Cy", 2, true, false}, {1, "Al", 0, false, true}};
    return match;
  }

  ReturnFacts OpenFacts()
  {
    ReturnFacts facts;
    facts.account = "2";
    facts.gamesKnown = true;
    facts.playing = true;
    facts.keyThere = true;
    return facts;
  }

  /**
   * A command and its arguments, numbers marked with '#'.
   */
  std::string Text(
    const LinkMessage& message
  )
  {
    std::string out = message.command;
    for (const LinkArg& arg : message.args) {
      out += arg.kind == LinkArg::Kind::Int ? " #" + std::to_string(arg.number) : " " + arg.text;
    }
    return out;
  }

  /**
   * A link whose two ends are lists.
   */
  struct Ends
  {
    std::vector<std::string> lobby;
    std::vector<std::string> game;

    GameLink::ToLobby ToLobby()
    {
      return [this](const JsonNode& message) {
        const std::vector<JsonNode>& args = message.Get("args")->items;
        lobby.push_back(message.String("command") + (args.empty() ? "" : " " + args.front().text));
      };
    }

    GameLink::ToGame ToGame()
    {
      return [this](const LinkMessage& message) {
        game.push_back(Text(message));
      };
    }
  };

  JsonNode Json(
    const char* const text
  )
  {
    return *ParseJson(text);
  }

  std::filesystem::path EmptyFolder(
    const char* const name
  )
  {
    const auto folder = std::filesystem::temp_directory_path() / "scfa-return-plan-test" / name;
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    return folder;
  }
} // namespace

TEST(
  ReturnPlan,
  TheSeatWaitsWhileFafRunsTheMatchAndTheKeyIsHere
)
{
  EXPECT_EQ(DecideReturn(GuestsMatch(), OpenFacts()).stage, ReturnStage::Waiting);

  ReturnFacts signingIn; // nothing is known yet: that isn't a match that is over
  signingIn.keyThere = true;
  EXPECT_EQ(DecideReturn(GuestsMatch(), signingIn).stage, ReturnStage::Waiting);

  ReturnFacts retry = OpenFacts();
  retry.failed = "Not every player answered.";
  EXPECT_EQ(DecideReturn(GuestsMatch(), retry).stage, ReturnStage::Waiting);
  EXPECT_EQ(DecideReturn(GuestsMatch(), retry).why, "Not every player answered.");
}

TEST(
  ReturnPlan,
  TheOptionSaysHowLongAMatchWaits
)
{
  EXPECT_EQ(RejoinWaitSeconds("60"), 60);
  EXPECT_EQ(RejoinWaitSeconds("0"), 0);
  EXPECT_EQ(RejoinWaitSeconds(""), 300); // a match without the option
  EXPECT_EQ(RejoinWaitSeconds("-5"), 300);
  EXPECT_EQ(RejoinWaitSeconds("5 minutes"), 300);
  EXPECT_EQ(RejoinWaitSeconds("99999999"), 24 * 3600);
}

TEST(
  ReturnPlan,
  EveryAbsenceTakesFromTheSameTime
)
{
  RunningMatch match = GuestsMatch();
  EXPECT_EQ(SeatSecondsLeft(match, 5000), -1.0); // it isn't known since when
  match.waitLimit = 180;
  match.aliveUnix = 1000;
  EXPECT_EQ(SeatSecondsLeft(match, 1000), 180.0);
  EXPECT_EQ(SeatSecondsLeft(match, 1100), 80.0);
  EXPECT_EQ(SeatSecondsLeft(match, 900), 180.0); // the clock was set back

  EndAbsence(match, 1100); // back after 100 seconds
  EXPECT_EQ(match.awayUsed, 100);
  EXPECT_EQ(match.aliveUnix, 1100);
  match.aliveUnix = 1500; // played on, then away again
  EXPECT_EQ(SeatSecondsLeft(match, 1500), 80.0);
  EXPECT_EQ(SeatSecondsLeft(match, 1570), 10.0);
  EXPECT_EQ(SeatSecondsLeft(match, 1600), 0.0);
  EndAbsence(match, 1550);
  EXPECT_EQ(match.awayUsed, 150);

  match.waitLimit = 0; // the option is off
  EXPECT_EQ(SeatSecondsLeft(match, 9000), -1.0);
}

TEST(
  ReturnPlan,
  AUsedUpTimeClosesTheWayBackWithItsOwnReason
)
{
  RunningMatch match = GuestsMatch();
  match.waitLimit = 180;
  match.awayUsed = 100;
  match.aliveUnix = 1000;
  ReturnFacts facts = OpenFacts();
  facts.now = 1079;
  EXPECT_EQ(DecideReturn(match, facts).stage, ReturnStage::Waiting);
  facts.now = 1085; // the others may have begun to count a little later
  EXPECT_EQ(DecideReturn(match, facts).stage, ReturnStage::Waiting);
  facts.now = 1095;
  EXPECT_EQ(DecideReturn(match, facts).stage, ReturnStage::Refused);
  EXPECT_NE(DecideReturn(match, facts).why.find("3 minutes"), std::string::npos);

  facts.now = 1081; // the others say no already: the time is why
  facts.refused = "A player voted to eject you.";
  EXPECT_NE(DecideReturn(match, facts).why.find("3 minutes"), std::string::npos);
  facts.now = 1010;
  EXPECT_EQ(DecideReturn(match, facts).why, facts.refused);
  facts.now = 9000;
  match.waitLimit = 150;
  EXPECT_NE(DecideReturn(match, facts).why.find("than the 150 seconds it"), std::string::npos);
  match.waitLimit = 60;
  EXPECT_NE(DecideReturn(match, facts).why.find("than the minute it"), std::string::npos);

  facts.refused.clear();
  facts.now = 9000;
  match.waitLimit = 0;
  EXPECT_EQ(DecideReturn(match, facts).stage, ReturnStage::Waiting);
  match.waitLimit = 180;
  facts.returning = true; // on the way back when it ran out: the others give some more
  EXPECT_EQ(DecideReturn(match, facts).stage, ReturnStage::Returning);
  facts.returning = false;
  facts.playing = false;
  EXPECT_EQ(DecideReturn(match, facts).stage, ReturnStage::Ended);
}

TEST(
  ReturnPlan,
  AMatchFafNoLongerRunsIsOver
)
{
  ReturnFacts facts = OpenFacts();
  facts.playing = false;
  EXPECT_EQ(DecideReturn(GuestsMatch(), facts).stage, ReturnStage::Ended);
  facts.refused = "A player voted to eject you."; // of no interest any more
  EXPECT_EQ(DecideReturn(GuestsMatch(), facts).stage, ReturnStage::Ended);
  facts.gamesKnown = false;
  facts.refused.clear();
  EXPECT_EQ(DecideReturn(GuestsMatch(), facts).stage, ReturnStage::Waiting);
}

TEST(
  ReturnPlan,
  AClosedWayBackSaysWhy
)
{
  auto old = GuestsMatch(); // a player's engine doesn't take anyone back: the game never named the seats
  old.source = -1;
  EXPECT_EQ(DecideReturn(old, OpenFacts()).stage, ReturnStage::Refused);
  EXPECT_NE(DecideReturn(old, OpenFacts()).why.find("original game"), std::string::npos);

  ReturnFacts noKey = OpenFacts();
  noKey.keyThere = false;
  EXPECT_EQ(DecideReturn(GuestsMatch(), noKey).stage, ReturnStage::Refused);

  ReturnFacts voted = OpenFacts();
  voted.refused = "A player voted to eject you.";
  EXPECT_EQ(DecideReturn(GuestsMatch(), voted).stage, ReturnStage::Refused);
  EXPECT_EQ(DecideReturn(GuestsMatch(), voted).why, voted.refused);
}

TEST(
  ReturnPlan,
  AnotherPlayersMatchAndAServersMatchAreNone
)
{
  ReturnFacts other = OpenFacts();
  other.account = "7";
  EXPECT_EQ(DecideReturn(GuestsMatch(), other).stage, ReturnStage::None);

  auto server = GuestsMatch();
  server.kind = RunningMatch::Kind::Server;
  EXPECT_EQ(DecideReturn(server, OpenFacts()).stage, ReturnStage::None);
}

TEST(
  ReturnPlan,
  OnTheWayBackNothingElseCounts
)
{
  ReturnFacts facts = OpenFacts();
  facts.returning = true;
  facts.playing = false;
  EXPECT_EQ(DecideReturn(GuestsMatch(), facts).stage, ReturnStage::Returning);
}

TEST(
  ReturnPlan,
  TheRestartedGameKeepsTheMatchsSwitchesAndAsksForItsSeat
)
{
  ReturnLocal local;
  local.replayPort = 5123;
  const std::vector<std::string> first = {
    "/numgames",
    "12",
    "/nativenet",
    "/rejoinoffer",
    "/rejoinkeyfile",
    "C:/keys/seat_51_2.key",
    "/savereplay",
    "gpgnet://127.0.0.1:5123/51/Bo.SCFAreplay",
    "/rejoin",
    "3=2,1=0",
    "1",
    "0",
  };
  EXPECT_EQ(BuildReturnArgs(GuestsMatch(), local), first);

  // A second crash: the file holds the switches of the return, and the next one is made of those.
  auto again = GuestsMatch();
  again.args = first;
  EXPECT_EQ(BuildReturnArgs(again, local), first);

  local.replayPort = 0;
  local.forceRelay = true;
  const auto relayed = BuildReturnArgs(GuestsMatch(), local);
  EXPECT_EQ(std::ranges::count(relayed, "/savereplay"), 0);
  EXPECT_EQ(std::ranges::count(relayed, "/nativenetrelay"), 1);
}

TEST(
  ReturnPlan,
  TheLinksAreMadeAgainInTheRolesTheyHadHostFirst
)
{
  std::vector<std::string> guest;
  for (const LinkMessage& message : ReturnLinkMessages(GuestsMatch(), "[\"ice\"]")) {
    guest.push_back(Text(message));
  }
  EXPECT_EQ(
    guest,
    (std::vector<std::string>{
      "IceServers [\"ice\"]", "CreateLobby #0 #0 Bo #2 #1", "JoinGame Al #1", "ConnectToPeer Cy #3 #1"
    })
  );

  // The host had no JoinGame: it offered every link.
  auto host = GuestsMatch();
  host.account = "1";
  host.login = "Al";
  host.source = 0;
  host.peers = {{2, "Bo", 1, true, false}, {3, "Cy", 2, true, false}};
  std::vector<std::string> links;
  for (const LinkMessage& message : ReturnLinkMessages(host, "[]")) {
    links.push_back(Text(message));
  }
  EXPECT_EQ(
    links,
    (std::vector<std::string>{
      "IceServers []", "CreateLobby #0 #0 Al #1 #1", "ConnectToPeer Bo #2 #1", "ConnectToPeer Cy #3 #1"
    })
  );
}

TEST(
  ReturnPlan,
  OnlyAWholeRejoinOfferIsRead
)
{
  const auto read = [](const char* const own, const char* const players) {
    return ReadRejoinOffer({"RejoinOffer", {LinkArg::Str(own), LinkArg::Str(players)}});
  };
  const auto places = read("1", "1=0,2=1,9223372036854775807=2");
  ASSERT_TRUE(places);
  EXPECT_EQ(places->own, 1);
  ASSERT_EQ(places->players.size(), 3u);
  EXPECT_EQ(places->players[2], (std::pair<std::int64_t, int>{9223372036854775807, 2}));

  EXPECT_FALSE(read("", "1=0"));
  EXPECT_FALSE(read("-1", "1=0"));
  EXPECT_FALSE(read("1", "1=0,2"));
  EXPECT_FALSE(read("1", "1=-1"));
  EXPECT_FALSE(read("1", "Al=0"));
  EXPECT_FALSE(ReadRejoinOffer({"RejoinOffer", {LinkArg::Str("1")}}));
  // The wait the lobby chose comes along, for a launcher that isn't part of the game.
  const auto waits = ReadRejoinOffer({"RejoinOffer", {LinkArg::Str("1"), LinkArg::Str("2=0"), LinkArg::Str("300")}});
  ASSERT_TRUE(waits);
  EXPECT_EQ(waits->own, 1);
  EXPECT_EQ(waits->players.size(), 1u);
  EXPECT_FALSE(
    ReadRejoinOffer({"RejoinOffer", {LinkArg::Str("1"), LinkArg::Str("2=0"), LinkArg::Str("300"), LinkArg::Str("4")}})
  );
  EXPECT_FALSE(ReadRejoinOffer({"GameState", {LinkArg::Str("1"), LinkArg::Str("1=0")}}));
}

TEST(
  ReturnPlan,
  EachMatchHasItsOwnKeyAndOldOnesGo
)
{
  const auto folder = EmptyFolder("keys");
  const auto key = SeatKeyFile(folder, "51", "2");
  EXPECT_EQ(key.filename(), "seat_51_2.key");
  EXPECT_NE(key, SeatKeyFile(folder, "52", "2"));
  EXPECT_NE(key, SeatKeyFile(folder, "51", "3"));
  EXPECT_EQ(SeatKeyFile(folder, "../51", "2"), key); // never out of the folder

  const auto write = [&folder](const char* const name, const int hoursOld) {
    std::ofstream(folder / name) << "x";
    std::filesystem::last_write_time(
      folder / name, std::filesystem::file_time_type::clock::now() - std::chrono::hours(hoursOld)
    );
  };
  write("seat_51_2.key", 48);
  write("seat_40_2.key", 48);
  write("seat_50_2.key", 1);
  write("other.key", 48);
  write("seat_40_2.txt", 48);
  DropOldSeatKeys(folder, key);
  EXPECT_TRUE(std::filesystem::exists(key)); // this match's
  EXPECT_FALSE(std::filesystem::exists(folder / "seat_40_2.key"));
  EXPECT_TRUE(std::filesystem::exists(folder / "seat_50_2.key")); // may still run in another window
  EXPECT_TRUE(std::filesystem::exists(folder / "other.key"));
  EXPECT_TRUE(std::filesystem::exists(folder / "seat_40_2.txt"));
  DropOldSeatKeys(folder / "none", key); // a folder that isn't there is no error
}

TEST(
  ReturnPlan,
  AMatchsSwitchesNameTheSeatKeyOnlyWhenThereIsOne
)
{
  GameLaunch launch;
  launch.uid = "51";
  LaunchLocal local;
  const auto without = BuildLaunchArgs(launch, nullptr, local);
  EXPECT_EQ(std::ranges::count(without, "/rejoinoffer"), 0);
  EXPECT_EQ(std::ranges::count(without, "/rejoinkeyfile"), 0);

  local.seatKeyFile = "C:/keys/seat_51_2.key";
  const auto with = BuildLaunchArgs(launch, nullptr, local);
  EXPECT_EQ(std::ranges::count(with, "/rejoinoffer"), 1);
  const auto key = std::ranges::find(with, "/rejoinkeyfile");
  ASSERT_NE(key, with.end());
  ASSERT_NE(key + 1, with.end());
  EXPECT_EQ(*(key + 1), local.seatKeyFile);

  local.nativeNet = false; // the way back needs the game's own links
  EXPECT_EQ(std::ranges::count(BuildLaunchArgs(launch, nullptr, local), "/rejoinoffer"), 0);
}

TEST(
  OnlineGameLink,
  NotesTheMatchsPlayersAndTheirSeats
)
{
  Ends ends;
  GameLink link;
  link.Start({}, ends.ToLobby(), ends.ToGame());
  const std::uint64_t start = link.NotesRevision();
  link.FromLobby(Json(R"({"command":"JoinGame","target":"game","args":["Al",1]})"));
  link.FromLobby(Json(R"({"command":"ConnectToPeer","target":"game","args":["Cy",3,true]})"));
  link.FromLobby(Json(R"({"command":"ConnectToPeer","target":"game","args":["Dee",4,false]})"));
  link.FromLobby(Json(R"({"command":"DisconnectFromPeer","target":"game","args":[4]})"));
  GameLinkNotes notes = link.Notes();
  EXPECT_GT(notes.revision, start);
  EXPECT_FALSE(notes.launched);
  EXPECT_EQ(notes.source, -1);
  ASSERT_EQ(notes.peers.size(), 2u);
  EXPECT_EQ(notes.peers[0], (RunningMatchPeer{1, "Al", -1, false, true}));
  EXPECT_EQ(notes.peers[1], (RunningMatchPeer{3, "Cy", -1, true, false}));

  link.FromGame({"GameState", {LinkArg::Str("Launching")}});
  EXPECT_TRUE(link.Notes().launched);
  link.FromGame({"RejoinOffer", {LinkArg::Str("1"), LinkArg::Str("1=0,2=1,3=2")}});
  notes = link.Notes();
  EXPECT_EQ(notes.source, 1);
  EXPECT_EQ(notes.peers[0].source, 0);
  EXPECT_EQ(notes.peers[1].source, 2);
  // FAF has no such message.
  EXPECT_TRUE(std::ranges::none_of(ends.lobby, [](const std::string& sent) {
    return sent.starts_with("RejoinOffer");
  }));

  // Al left the running match: only the game tells. A return doesn't wait for an answer from that player.
  link.FromGame({"RejoinOffer", {LinkArg::Str("1"), LinkArg::Str("2=1,3=2"), LinkArg::Str("300")}});
  notes = link.Notes();
  ASSERT_EQ(notes.peers.size(), 1u);
  EXPECT_EQ(notes.peers[0], (RunningMatchPeer{3, "Cy", 2, true, false}));

  // Connected again by the lobby: the seat is still known.
  link.FromLobby(Json(R"({"command":"ConnectToPeer","target":"game","args":["Cy",3,true]})"));
  EXPECT_EQ(link.Notes().peers.back(), (RunningMatchPeer{3, "Cy", 2, true, false}));

  const std::uint64_t before = link.NotesRevision();
  link.FromLobby(Json(R"({"command":"IceMsg","target":"game","args":[3,"x"]})"));
  link.FromLobby(Json(R"({"command":"DisconnectFromPeer","target":"game","args":[99]})"));
  EXPECT_EQ(link.NotesRevision(), before); // nothing for the file
  EXPECT_FALSE(link.Notes().over);

  // An offer of the player's own seat alone: nobody in the match can give the game back any more.
  link.FromGame({"RejoinOffer", {LinkArg::Str("1"), LinkArg::Str("2=1"), LinkArg::Str("300")}});
  EXPECT_GT(link.NotesRevision(), before);
  EXPECT_TRUE(link.Notes().peers.empty());
  RunningMatch match = GuestsMatch();
  EXPECT_TRUE(match.CanReturn());
  match.peers = link.Notes().peers;
  EXPECT_FALSE(match.CanReturn());
  link.FromGame({"GameEnded", {}});
  EXPECT_TRUE(link.Notes().over);
}

TEST(
  OnlineGameLink,
  AReturningGameGetsItsLinksFirstAndNeverTellsFafOfALobby
)
{
  Ends ends;
  GameLink link;
  link.StartReturn({}, GuestsMatch(), ends.ToLobby(), ends.ToGame());
  // The host's game asks for a link again before this one is ready for it.
  link.FromLobby(Json(R"({"command":"IceMsg","target":"game","args":[1,"offer"]})"));
  link.FromGame({"GameState", {LinkArg::Str("Idle")}});
  link.FromGame({"GameState", {LinkArg::Str("Lobby")}});
  EXPECT_TRUE(ends.game.empty());
  EXPECT_TRUE(ends.lobby.empty());

  link.SendReturn(GuestsMatch(), "[]");
  EXPECT_EQ(
    ends.game,
    (std::vector<std::string>{
      "IceServers []", "CreateLobby #0 #0 Bo #2 #1", "JoinGame Al #1", "ConnectToPeer Cy #3 #1", "IceMsg #1 offer"
    })
  );
  link.FromLobby(Json(R"({"command":"IceMsg","target":"game","args":[3,"answer"]})"));
  EXPECT_EQ(ends.game.back(), "IceMsg #3 answer");

  link.FromGame({"GameState", {LinkArg::Str("Launching")}});
  EXPECT_TRUE(ends.lobby.empty());
  link.FromGame({"GameState", {LinkArg::Str("Ended")}}); // the match's proper end is FAF's business
  EXPECT_EQ(ends.lobby, (std::vector<std::string>{"GameState Ended"}));

  // The file of a match one came back to names the same seats.
  const GameLinkNotes notes = link.Notes();
  EXPECT_TRUE(notes.launched);
  EXPECT_EQ(notes.source, 1);
  EXPECT_EQ(notes.peers, GuestsMatch().peers);
}

TEST(
  ReturnPlan,
  AMatchsGameIsGoneOnlyOnceItHasRun
)
{
  bool ran = false;
  EXPECT_FALSE(GameIsGone(ran, false)); // still in the lobby
  EXPECT_FALSE(GameIsGone(ran, true));
  EXPECT_FALSE(GameIsGone(ran, true));
  EXPECT_TRUE(GameIsGone(ran, false));
}

/**
 * The first list can be the one without the match: that must not end the way back.
 */
TEST(
  ReturnPlan,
  OneListOfGamesDoesNotSayAMatchIsOver
)
{
  using scfa::online::GamesKnown;
  EXPECT_FALSE(GamesKnown(false, -1.0)); // no list yet
  EXPECT_FALSE(GamesKnown(true, -1.0));
  EXPECT_FALSE(GamesKnown(false, 0.1));
  EXPECT_TRUE(GamesKnown(true, 0.1));
  EXPECT_TRUE(GamesKnown(false, 6.0));
}

TEST(
  OnlineFafLobby,
  ARefusedReturnIsToldFromEverythingElse
)
{
  const auto refusal = [](const char* const text) {
    return FafServerSession::RestoreRefusal(Json(text));
  };
  EXPECT_NE(
    refusal(R"({"command":"game_restore_failed","reason":"game_not_found"})").find("no longer runs"), std::string::npos
  );
  EXPECT_EQ(
    refusal(R"({"command":"game_restore_failed","reason":"player_not_ready"})"), FafServerSession::kRestoreNotReady
  );
  EXPECT_EQ(
    refusal(R"({"command":"notice","style":"error","text":"Can't reconnect to a game while in state PLAYING"})"),
    FafServerSession::kRestoreNotReady
  );
  EXPECT_NE(
    refusal(R"({"command":"game_restore_failed","reason":"new_reason"})").find("new_reason"), std::string::npos
  );
  EXPECT_FALSE(refusal(R"({"command":"game_restore_failed"})").empty());
  EXPECT_FALSE(
    refusal(R"({"command":"notice","style":"info","text":"The game you were connected to no longer exists"})").empty()
  );
  EXPECT_EQ(refusal(R"({"command":"failed_message","request_id":"scfa-restore","message":"bad"})"), "bad");

  EXPECT_TRUE(refusal(R"({"command":"failed_message","request_id":"scfa-game","message":"bad"})").empty());
  EXPECT_TRUE(refusal(R"({"command":"notice","style":"info","text":"The server restarts soon"})").empty());
  EXPECT_TRUE(refusal(R"({"command":"game_info","uid":51,"state":"playing"})").empty());
}
