// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// A server game the player's own game hosts (src/online/HostedGame.h): its seats, match file, join lines and the
// server's arguments, and the child program it runs (platform::process::Child).

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "online/ControlService.h"
#include "online/HostedGame.h"
#include "online/Json.h"
#include "online/link/LinkSocket.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"
#include "remote/net/MeetingFiles.h"
#include "update/Utf8Path.h"

namespace
{
  using scfa::online::HostedGameSpec;

  HostedGameSpec Spec()
  {
    HostedGameSpec spec;
    spec.name = "Evening 2v2";
    spec.mapId = "scmp_009";
    spec.scenarioFile = "/maps/scmp_009/scmp_009_scenario.lua";
    spec.seats = 4;
    spec.port = 27311;
    spec.publicHost = "203.0.113.7";
    spec.hostUid = 4242;
    spec.hostName = "Host'Name";
    spec.folder = (std::filesystem::temp_directory_path() / "scfa-hosted-test").string();
    spec.engineArgs = {"/init", "init_faf.lua"};
    spec.lobbyMinutes = 20;
    return spec;
  }

  /**
   * A server's options with their values. The server looks each one up by its name, so no test may ask where one
   * stands. An option without a value, or one that stands twice, fails the test, and so does asking for a missing one.
   */
  class ServerOptions
  {
  public:
    explicit ServerOptions(
      const HostedGameSpec& spec
    )
    {
      const std::vector<std::string> words = scfa::online::HostedServerArgs(spec, "m.lua");
      for (const std::string& word : words) {
        mLine += (mLine.empty() ? "" : " ") + word;
      }
      const auto option = [&](const std::size_t at) {
        return at < words.size() && (words[at].starts_with("--") || words[at] == "/init");
      };
      for (std::size_t at = 0; at < words.size(); at += 2) {
        if (!option(at) || at + 1 == words.size() || option(at + 1)) {
          ADD_FAILURE() << "word " << at << " is no option with a value: " << mLine;
          return;
        }
        EXPECT_TRUE(mValues.emplace(words[at], words[at + 1]).second) << words[at] << " stands twice: " << mLine;
      }
    }

    [[nodiscard]] std::string Of(
      const std::string& option
    ) const
    {
      const auto found = mValues.find(option);
      EXPECT_NE(found, mValues.end()) << option << " is missing: " << mLine;
      return found == mValues.end() ? std::string() : found->second;
    }

    /**
     * The options that are here and not in `other`.
     */
    [[nodiscard]] std::set<std::string> Beside(
      const ServerOptions& other
    ) const
    {
      std::set<std::string> more;
      for (const auto& [option, value] : mValues) {
        if (!other.mValues.contains(option)) {
          more.insert(option);
        }
      }
      return more;
    }

    [[nodiscard]] bool Has(
      const std::string& option
    ) const
    {
      return mValues.contains(option);
    }

  private:
    std::map<std::string, std::string> mValues;
    std::string mLine;
  };
} // namespace

TEST(
  HostedGame,
  SeatsPutTheHostFirstAndNumberOpenSeatsFrom1001
)
{
  HostedGameSpec spec = Spec();
  const auto seats = scfa::online::MakeHostedSeats(spec);
  ASSERT_EQ(seats.size(), 4u);
  EXPECT_EQ(seats[0].seat, 1);
  EXPECT_EQ(seats[0].uid, 4242);
  EXPECT_EQ(seats[1].uid, 1001);
  EXPECT_EQ(seats[3].uid, 1003);
  std::set<std::string> tokens;
  for (const auto& seat : seats) {
    EXPECT_EQ(seat.token.size(), 48u);
    tokens.insert(seat.token);
  }
  EXPECT_EQ(tokens.size(), seats.size()) << "every seat gets its own token";

  spec.hostUid = 1002; // a host whose FAF id is one of the open seats' numbers
  const auto skipped = scfa::online::MakeHostedSeats(spec);
  EXPECT_EQ(skipped[1].uid, 1001);
  EXPECT_EQ(skipped[2].uid, 1003);
  EXPECT_EQ(skipped[3].uid, 1004);

  spec.seats = 40;
  EXPECT_EQ(scfa::online::MakeHostedSeats(spec).size(), 16u);
  spec.seats = 1;
  EXPECT_EQ(scfa::online::MakeHostedSeats(spec).size(), 2u);
}

TEST(
  HostedGame,
  MatchFileHoldsEverySeatsTokenAndAPlayerRunLobby
)
{
  const HostedGameSpec spec = Spec();
  const auto seats = scfa::online::MakeHostedSeats(spec);
  const std::string match = scfa::online::HostedMatchFile(spec, seats, 77u);
  EXPECT_NE(match.find("MatchLobbyControl = 'player'"), std::string::npos);
  EXPECT_NE(match.find("MatchSeed = 78"), std::string::npos);
  EXPECT_NE(match.find("ScenarioFile = '/maps/scmp_009/scmp_009_scenario.lua'"), std::string::npos);
  for (const auto& seat : seats) {
    EXPECT_NE(match.find("['" + std::to_string(seat.uid) + "'] = '" + seat.token + "'"), std::string::npos);
    EXPECT_NE(match.find("OwnerID = '" + std::to_string(seat.uid) + "'"), std::string::npos);
  }
  EXPECT_NE(match.find("PlayerName = 'Host\\'Name'"), std::string::npos) << "a quote in a name can't end the string";
  // FAF's lobby.lua ejects a joining player whose name is shorter than 2 characters: an open seat has a name.
  EXPECT_EQ(match.find("PlayerName = ''"), std::string::npos);
  EXPECT_NE(match.find("PlayerName = 'Player 2'"), std::string::npos);
  // The seats keep their faction through a player-hosted launch, and the sim has no commander for 5 ("random").
  EXPECT_EQ(match.find("Faction = 5"), std::string::npos);
  for (std::uint32_t seed = 0; seed < 64; ++seed) {
    const std::string drawn = scfa::online::HostedMatchFile(spec, seats, seed);
    for (std::size_t at = drawn.find("Faction = "); at != std::string::npos; at = drawn.find("Faction = ", at + 1)) {
      const char faction = drawn[at + std::strlen("Faction = ")];
      EXPECT_TRUE(faction >= '1' && faction <= '4') << "seed " << seed << ": Faction = " << faction;
    }
  }
}

TEST(
  HostedGame,
  JoinLinesAndServerArgs
)
{
  const HostedGameSpec spec = Spec();
  scfa::online::HostedSeat seat;
  seat.uid = 1001;
  seat.token = "abc";
  EXPECT_EQ(
    scfa::online::HostedJoinLine("203.0.113.7:27311", seat),
    "/connectserver 203.0.113.7:27311 /servertoken abc /serveruid 1001"
  );
  EXPECT_EQ(scfa::online::PublicAddress(spec), "203.0.113.7:27311");
  HostedGameSpec behindRouter = spec;
  behindRouter.publicHost.clear();
  EXPECT_EQ(scfa::online::PublicAddress(behindRouter), ":27311") << "the master fills in the address";
  HostedGameSpec ipv6 = spec;
  ipv6.publicHost = "2001:db8::1";
  EXPECT_EQ(scfa::online::PublicAddress(ipv6), "[2001:db8::1]:27311");
  using Options = std::set<std::string>;
  const ServerOptions args(spec);
  EXPECT_EQ(args.Of("--match"), "m.lua");
  EXPECT_EQ(args.Of("--listen"), "[::]:27311") << "IPv4 and IPv6 players";
  EXPECT_EQ(args.Of("--lobby-seconds"), "1200");
  EXPECT_EQ(args.Of("/init"), "init_faf.lua");
  // Issue #577: the host's save folder, for a lobby that restores one of the host's saves.
  HostedGameSpec withSaves = spec;
  withSaves.saveFolder = "C:/saves";
  const ServerOptions saveArgs(withSaves);
  EXPECT_EQ(saveArgs.Of("--restore-folder"), "C:/saves");
  EXPECT_EQ(saveArgs.Beside(args), (Options{"--restore-folder"}));
  // The host's maps, for a lobby whose host changes the map.
  HostedGameSpec withMaps = spec;
  withMaps.mapsFolder = "C:/maps";
  const ServerOptions mapArgs(withMaps);
  EXPECT_EQ(mapArgs.Of("--host-maps"), "C:/maps");
  EXPECT_EQ(mapArgs.Beside(args), (Options{"--host-maps"}));
  // Issue #802: the folder where game and server leave each other's addresses, when there are STUN servers to ask.
  HostedGameSpec meeting = spec;
  meeting.meeting = true;
  EXPECT_EQ(ServerOptions(meeting).Beside(args), Options{});
  meeting.stunServers = {"stun.example:3478"};
  const ServerOptions meetingArgs(meeting);
  EXPECT_EQ(meetingArgs.Of("--meeting-folder"), spec.folder);
  EXPECT_EQ(meetingArgs.Beside(args), (Options{"--meeting-folder"}));
  // net_KeepSimulating: the server outlives a crash of the host's window.
  HostedGameSpec kept = spec;
  kept.window = 4321;
  const ServerOptions keptArgs(kept);
  EXPECT_EQ(keptArgs.Of("--window"), "4321");
  EXPECT_EQ(keptArgs.Beside(args), (Options{"--window", "--window-start"}));
}

/**
 * macOS alone doesn't end a child with its parent, so there the server is told whom to watch.
 */
TEST(
  HostedGame,
  OnlyAMacNamesTheProcessThatTheServerEndsWith
)
{
  const ServerOptions args(Spec());
#if SCFA_PLATFORM_MACOS
  EXPECT_EQ(args.Of("--parent"), std::to_string(platform::process::CurrentProcessId()));
#else
  EXPECT_FALSE(args.Has("--parent"));
#endif
}

/**
 * Issue #977: `/ownserver`, a match of the player alone on a server that no other computer reaches.
 */
TEST(
  HostedGame,
  AnOwnTryHasOneSeatComputerPlayersAndNoLobby
)
{
  HostedGameSpec spec = Spec();
  spec.ownTry = true;
  spec.ais = 3;
  const auto seats = scfa::online::MakeHostedSeats(spec);
  ASSERT_EQ(seats.size(), 1u);
  EXPECT_EQ(seats[0].uid, 4242);

  const auto count = [](const std::string& text, const std::string& part) {
    int found = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
      ++found;
    }
    return found;
  };
  const std::string match = scfa::online::HostedMatchFile(spec, seats, 77u);
  EXPECT_EQ(match.find("MatchLobbyControl"), std::string::npos) << "nobody waits in a lobby";
  EXPECT_EQ(match.find("MinPlayers"), std::string::npos);
  EXPECT_EQ(count(match, "Human = true"), 1);
  EXPECT_EQ(count(match, "Human = false, AIPersonality = "), 3);
  EXPECT_EQ(count(match, "Team = 2,"), 3) << "the computer players stand together";
  for (const char* const spot : {"StartSpot = 1,", "StartSpot = 2,", "StartSpot = 3,", "StartSpot = 4,"}) {
    EXPECT_EQ(count(match, spot), 1) << spot;
  }
  EXPECT_EQ(count(match, "Victory = 'demoralization'"), 1);
  spec.ais = 0;
  const std::string alone = scfa::online::HostedMatchFile(spec, seats, 77u);
  EXPECT_EQ(count(alone, "Human = false"), 0);
  EXPECT_EQ(count(alone, "Victory = 'sandbox'"), 1) << "else it ends at once: nobody is left to beat";
  spec.ais = 40;
  EXPECT_EQ(count(scfa::online::HostedMatchFile(spec, seats, 77u), "Human = false"), 15);

  const ServerOptions args(spec);
  EXPECT_EQ(args.Of("--listen"), "127.0.0.1:0") << "this computer alone, at a port that the system chooses";
  EXPECT_EQ(args.Of("--lobby-seconds"), "0") << "no lobby";
}

TEST(
  HostedGame,
  TheAddressIsReadFromTheServersOwnLine
)
{
  EXPECT_EQ(
    scfa::online::ListeningAt("[12:00:01] Listening on 127.0.0.1:49731, 1 seats, waiting 120 s"), "127.0.0.1:49731"
  );
  EXPECT_EQ(scfa::online::ListeningAt("Listening on 127.0.0.1:49"), "") << "the line is still being written";
  EXPECT_EQ(scfa::online::ListeningAt("Lobby open for 60 s"), "");
}

#if SCFA_PLATFORM_POSIX // the stand-in for the server is a shell script
/**
 * net_KeepSimulating: the server of an own try chooses its port, and a new window has to find it there.
 */
TEST(
  HostedGame,
  TheNewWindowJoinsAnOwnTryAtThePortItsServerChose
)
{
  HostedGameSpec spec = Spec();
  spec.ownTry = true;
  spec.port = 0;
  spec.folder = (std::filesystem::temp_directory_path() / "scfa-own-try-window").string();
  spec.window = 4321;
  spec.windowProgram = "game.exe";
  spec.windowArgs = {"/ownserver", "scmp_009", "1", "/nosound"};
  std::filesystem::create_directories(spec.folder);
  spec.serverProgram = spec.folder + "/server.sh";
  std::ofstream(spec.serverProgram) << "#!/bin/sh\necho 'Listening on 127.0.0.1:49731, 1 seats'\nexec sleep 30\n";
  std::filesystem::permissions(spec.serverProgram, std::filesystem::perms::owner_all);
  const auto start = [&spec] {
    std::ifstream file(spec.folder + "/window.txt", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };

  auto game = scfa::online::HostedGame::Start(spec, nullptr);
  ASSERT_TRUE(game.has_value()) << game.error();
  EXPECT_NE(start().find("\n/serveruid\n4242"), std::string::npos)
    << "the server reads at its start whose window it is";
  const auto giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (!(*game)->LobbyOpen() && std::chrono::steady_clock::now() < giveUp) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  const std::string text = start();
  EXPECT_EQ(text.find("game.exe\n/nosound\n/connectserver\n127.0.0.1:49731\n/servertoken\n"), 0u) << text;
  game->reset();
  std::filesystem::remove_all(spec.folder);
}
#endif

TEST(
  HostedGame,
  StartRefusesWithoutAServerProgram
)
{
  HostedGameSpec spec = Spec();
  spec.serverProgram = (std::filesystem::path(spec.folder) / "no-such-server.exe").string();
  const auto started = scfa::online::HostedGame::Start(spec, nullptr);
  ASSERT_FALSE(started.has_value());
  EXPECT_NE(started.error().find("no server program"), std::string::npos);
}

/**
 * Issue #830: the launcher offers "On my PC" only where the server program is there and can be started.
 */
TEST(
  HostedGame,
  AServerIsAFileThatThisSystemStarts
)
{
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "scfa-hosted-can-start";
  std::error_code error;
  std::filesystem::remove_all(folder, error);
  std::filesystem::create_directories(folder / "server");
  const auto why = [](const std::filesystem::path& program) {
    return scfa::online::WhyNoServer(moho::PathToUtf8(program));
  };
  EXPECT_NE(scfa::online::WhyNoServer(""), "");
  EXPECT_NE(why(folder / "none").find("no server program"), std::string::npos);
  EXPECT_NE(why(folder / "server").find("no server program"), std::string::npos) << "a folder of that name";
  const std::filesystem::path program = folder / "program";
  std::ofstream(program, std::ios::binary) << "#!/bin/sh\n";
#if !SCFA_PLATFORM_WINDOWS // it has no right to run a file
  std::filesystem::permissions(program, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
  EXPECT_NE(why(program).find("doesn't let the game start"), std::string::npos);
  std::filesystem::permissions(program, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
#endif
  EXPECT_EQ(why(program), "");
  std::filesystem::remove_all(folder, error);
}

/**
 * Issue #833: the game's folder and the data folder named with letters outside ASCII, "ü" and "я" together, so that
 * any single-byte code page lacks one. A stand-in server opens its match file and output folder and says its lobby is
 * open only when both arrived as written.
 */
TEST(
  HostedGame,
  StartsFromFoldersNamedOutsideAscii
)
{
  const std::filesystem::path root = std::filesystem::temp_directory_path() /
    moho::PathFromUtf8("scfa-hosted-J\xC3\xBCrgen-\xD0\x90\xD0\xBB\xD0\xB5\xD0\xBA\xD1\x81\xD0\xB5\xD0\xB9-\xD1\x8F");
  std::error_code error;
  std::filesystem::remove_all(root, error);
  const std::filesystem::path gameFolder = root / "game";
  std::filesystem::create_directories(gameFolder);
#if SCFA_PLATFORM_WINDOWS
  const std::filesystem::path program = gameFolder / "server.cmd";
  {
    std::ofstream script(program, std::ios::binary | std::ios::trunc);
    script << "@echo off\r\nif exist \"%~2\" if exist \"%~4\\\" echo Lobby open for 1 s\r\n";
  }
#else
  const std::filesystem::path program = gameFolder / "server";
  {
    std::ofstream script(program, std::ios::binary | std::ios::trunc);
    script << "#!/bin/sh\n[ -f \"$2\" ] && [ -d \"$4\" ] && echo 'Lobby open for 1 s'\n";
  }
  std::filesystem::permissions(program, std::filesystem::perms::owner_all, std::filesystem::perm_options::add);
#endif
  HostedGameSpec spec = Spec();
  spec.serverProgram = moho::PathToUtf8(program);
  spec.folder = moho::PathToUtf8(root / "data" / "hosted");
  const auto started = scfa::online::HostedGame::Start(spec, nullptr);
  ASSERT_TRUE(started.has_value()) << started.error();
  auto& game = **started;
  EXPECT_TRUE(std::filesystem::is_regular_file(root / "data" / "hosted" / "match.lua"));
  // Usually a quarter of a second; a cold first start on a busy Windows server took 9 s.
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (!game.LobbyOpen() && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_TRUE(game.LobbyOpen()) << "the stand-in didn't find its match file and output folder; " << game.LogFile();
  EXPECT_EQ(moho::PathFromUtf8(game.LogFile()), root / "data" / "hosted" / "server.out");
  game.Stop();
  std::filesystem::remove_all(root, error);
}

namespace
{
  namespace net = scfa::online::link;

  /**
   * A stand-in for the master server on 127.0.0.1: takes every listing and keeps the map the last one names.
   */
  class StandInMaster
  {
  public:
    StandInMaster()
    {
      (void)net::SocketsInit();
      mListener = net::ListenTcp("127.0.0.1", 0);
      mPort = net::LocalPort(mListener);
      net::SetNonBlocking(mListener);
      mThread = std::thread([this] {
        while (!mStop.load()) {
          if (net::SocketHandle client = ::accept(mListener, nullptr, nullptr); client != net::kInvalidSocket) {
            net::NoSigPipe(client);
            Answer(client);
            net::CloseSocket(client);
          } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
        }
      });
    }

    ~StandInMaster()
    {
      mStop.store(true);
      mThread.join();
      net::CloseSocket(mListener);
    }

    [[nodiscard]] std::string Url() const
    {
      return "http://127.0.0.1:" + std::to_string(mPort);
    }

    /**
     * Waits up to 20 s for a listing on `map`.
     */
    [[nodiscard]] bool Listed(
      const std::string& map
    )
    {
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (std::chrono::steady_clock::now() < until) {
        {
          std::lock_guard<std::mutex> guard(mLock);
          if (mMap == map) {
            return true;
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      return false;
    }

    /**
     * Every answer from now on names these players on their way (issue #802), as JSON; empty: no such member.
     */
    void SetPeers(
      std::string json
    )
    {
      std::lock_guard<std::mutex> guard(mLock);
      mPeers = std::move(json);
    }

    /**
     * The server's outside addresses in the last listing.
     */
    [[nodiscard]] std::vector<std::string> Punch()
    {
      std::lock_guard<std::mutex> guard(mLock);
      return mPunch;
    }

  private:
    void Answer(
      const net::SocketHandle client
    )
    {
      std::string request;
      std::size_t whole = std::string::npos;
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (request.size() < whole && std::chrono::steady_clock::now() < until) {
        char buffer[2048];
        const auto got = ::recv(client, buffer, sizeof(buffer), 0);
        if (got > 0) {
          request.append(buffer, static_cast<std::size_t>(got));
        } else if (got == 0 || !net::WouldBlock(net::LastSocketError())) {
          return;
        } else {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (
          const std::size_t head = request.find("\r\n\r\n"); whole == std::string::npos && head != std::string::npos
        ) {
          const std::size_t length = request.find("Content-Length: ");
          whole = head + 4u + (length < head ? std::strtoul(request.c_str() + length + 16u, nullptr, 10) : 0u);
        }
      }
      if (const auto listing = scfa::online::ParseJson(request.substr(request.find("\r\n\r\n") + 4u)); listing) {
        std::lock_guard<std::mutex> guard(mLock);
        mMap = listing->String("map");
        mPunch.clear();
        if (const auto* const punch = listing->Get("punch"); punch != nullptr) {
          for (const auto& at : punch->items) {
            mPunch.push_back(at.text);
          }
        }
      }
      std::string body = R"({"ok":true,"game":{"id":"ga1"},"heartbeat_seconds":2,"claims":{})";
      {
        std::lock_guard<std::mutex> guard(mLock);
        body += (mPeers.empty() ? "" : ",\"peers\":" + mPeers) + "}";
      }
      const std::string answer = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n"
                                 "Content-Length: " +
        std::to_string(body.size()) + "\r\n\r\n" + body;
      (void)net::SendAll(client, answer.data(), answer.size());
    }

    net::SocketHandle mListener = net::kInvalidSocket;
    std::uint16_t mPort = 0;
    std::atomic<bool> mStop{false};
    std::mutex mLock;
    std::string mMap;
    std::string mPeers;
    std::vector<std::string> mPunch;
    std::thread mThread;
  };
} // namespace

// The host changed the map in the lobby: the listing goes on under its id with the new map.
TEST(
  HostedGame,
  TheListingFollowsTheMap
)
{
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "scfa-hosted-map";
  std::filesystem::create_directories(root);
#if SCFA_PLATFORM_WINDOWS
  const std::filesystem::path program = root / "server.cmd";
  {
    std::ofstream script(program, std::ios::binary | std::ios::trunc);
    script << "@ping -n 40 127.0.0.1 > nul\r\n";
  }
#else
  const std::filesystem::path program = root / "server";
  {
    std::ofstream script(program, std::ios::binary | std::ios::trunc);
    script << "#!/bin/sh\nexec sleep 40\n";
  }
  std::filesystem::permissions(program, std::filesystem::perms::owner_all, std::filesystem::perm_options::add);
#endif
  StandInMaster master;
  scfa::online::ControlServiceClient control(master.Url(), "scfa-test");
  control.SetTokens([] {
    return std::expected<std::string, std::string>("token");
  });
  HostedGameSpec spec = Spec();
  spec.serverProgram = moho::PathToUtf8(program);
  spec.folder = moho::PathToUtf8(root / "hosted");
  auto started = scfa::online::HostedGame::Start(spec, &control);
  ASSERT_TRUE(started.has_value()) << started.error();
  auto& game = **started;
  ASSERT_TRUE(master.Listed("scmp_009")) << game.Status();
  game.SetMap("open_palms.v0002");
  EXPECT_TRUE(master.Listed("open_palms.v0002")) << game.Status();
  EXPECT_EQ(game.ListingId(), "ga1");
  game.Stop();
}

/**
 * Issue #802: the server's outside address goes to the master with the listing, and the players on their way from the
 * master's answer to the server, both through the hosted game's folder.
 */
TEST(
  HostedGame,
  PassesAddressesBetweenItsServerAndTheMaster
)
{
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "scfa-hosted-meeting";
  const std::filesystem::path folder = root / "hosted";
  std::filesystem::create_directories(folder);
#if SCFA_PLATFORM_WINDOWS
  const std::filesystem::path program = root / "server.cmd";
  {
    std::ofstream script(program, std::ios::binary | std::ios::trunc);
    script << "@ping -n 40 127.0.0.1 > nul\r\n";
  }
#else
  const std::filesystem::path program = root / "server";
  {
    std::ofstream script(program, std::ios::binary | std::ios::trunc);
    script << "#!/bin/sh\nexec sleep 40\n";
  }
  std::filesystem::permissions(program, std::filesystem::perms::owner_all, std::filesystem::perm_options::add);
#endif
  const std::filesystem::path outside = folder / scfa::remote::net::kMeetingOutsideFile;
  std::ofstream(outside, std::ios::binary) << "127.0.0.1:3478 203.0.113.99:1111\nend\n"; // an earlier game's
  StandInMaster master;
  scfa::online::ControlServiceClient control(master.Url(), "scfa-test");
  control.SetTokens([] {
    return std::expected<std::string, std::string>("token");
  });
  HostedGameSpec spec = Spec();
  spec.serverProgram = moho::PathToUtf8(program);
  spec.folder = moho::PathToUtf8(folder);
  spec.stunServers = {"127.0.0.1:9"}; // nobody answers there: the check takes its whole time
  spec.spareStun = "127.0.0.1:10";
  static std::atomic<bool> askedSpare;
  askedSpare = false;
  spec.log = [](const char* const line) {
    askedSpare = askedSpare || std::string_view(line).starts_with("STUN 127.0.0.1:10:");
  };
  spec.meeting = true;
  master.SetPeers(R"({"11":["198.51.100.2:51000","[fd00::8]:51000"],"12":["198.51.100.3:52000"]})");
  auto started = scfa::online::HostedGame::Start(spec, &control);
  ASSERT_TRUE(started.has_value()) << started.error();
  auto& game = **started;
  EXPECT_FALSE(std::filesystem::exists(outside)) << "an earlier server's addresses are gone before this one starts";
  ASSERT_TRUE(master.Listed("scmp_009")) << game.Status();
  std::ofstream(outside, std::ios::binary) << "127.0.0.1:9 203.0.113.7:40001\n[2001:db8::1]:9 203.0.113.7:40001\nend\n";
  const auto asked = [&]() -> std::optional<scfa::remote::net::SMeetingAsk> {
    std::ifstream file(folder / scfa::remote::net::kMeetingAskFile, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    return scfa::remote::net::ReadMeetingAsk(text);
  };
  const auto within = [](const std::function<bool()>& done) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!done() && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return done();
  };
  EXPECT_TRUE(within([&] {
    return master.Punch() == std::vector<std::string>{"203.0.113.7:40001"};
  }));
  EXPECT_TRUE(
    within([&] {
    const auto ask = asked();
    return ask && ask->players.size() == 2u;
  })
  ) << "the private address is not one to send to";
  const auto ask = asked();
  ASSERT_TRUE(ask.has_value());
  EXPECT_TRUE(askedSpare);
  ASSERT_EQ(ask->stunServers.size(), 1u) << "what the spare one saw is told to nobody";
  EXPECT_EQ(ask->stunServers[0].Text(), "127.0.0.1:9");
  EXPECT_EQ(ask->players[0].Text(), "198.51.100.2:51000");
  master.SetPeers("{}"); // they are in, or gave up
  EXPECT_TRUE(within([&] {
    const auto now = asked();
    return now && now->players.empty();
  }));
  game.Stop();
}

TEST(
  ChildProcess,
  RunsLogsAndReportsItsExitCode
)
{
  const auto folder = std::filesystem::temp_directory_path() / "scfa-child-test";
  std::filesystem::create_directories(folder);
  const std::string log = (folder / "child.out").string();
#if SCFA_PLATFORM_WINDOWS
  const std::string shell = "C:\\Windows\\System32\\cmd.exe";
  const std::vector<std::string> args{"/c", "echo hosted&& exit 7"};
#else
  const std::string shell = "/bin/sh";
  const std::vector<std::string> args{"-c", "echo hosted; exit 7"};
#endif
  auto child = platform::process::Child::Spawn(shell, args, folder.string(), log);
  ASSERT_TRUE(child.has_value()) << child.error();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while ((*child)->Running() && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_FALSE((*child)->Running());
  EXPECT_EQ((*child)->ExitCode(), 7);
  std::ifstream in(log);
  std::string first;
  std::getline(in, first);
  EXPECT_EQ(first.substr(0, 6), "hosted");
}

TEST(
  ChildProcess,
  StopEndsALongRunningChild
)
{
  const auto folder = std::filesystem::temp_directory_path() / "scfa-child-test";
  std::filesystem::create_directories(folder);
#if SCFA_PLATFORM_WINDOWS
  const std::string shell = "C:\\Windows\\System32\\cmd.exe";
  const std::vector<std::string> args{"/c", "ping -n 60 127.0.0.1 > nul"};
#else
  const std::string shell = "/bin/sh";
  const std::vector<std::string> args{"-c", "sleep 60"};
#endif
  auto child = platform::process::Child::Spawn(shell, args, folder.string(), (folder / "long.out").string());
  ASSERT_TRUE(child.has_value()) << child.error();
  EXPECT_TRUE((*child)->Running());
  const auto before = std::chrono::steady_clock::now();
  (*child)->Stop(std::chrono::milliseconds(2000));
  EXPECT_FALSE((*child)->Running());
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(8));
}

/**
 * The real server program through HostedGame, for a run that has one (the CI's test run doesn't): SCFA_HOSTED_SERVER
 * (the program), SCFA_HOSTED_INIT (the game's init file), SCFA_HOSTED_SCENARIO, SCFA_HOSTED_FOLDER, SCFA_HOSTED_PORT,
 * SCFA_HOSTED_SECONDS (how long the server may run), SCFA_HOSTED_OWN_TRY=1 for the server of `/ownserver` (#977).
 * It waits for the lobby, writes the host's and the open seat's join lines to <folder>/joins.txt for players to take
 * (tools/server-probe), then waits for the server's end.
 */
TEST(
  HostedGame,
  RealServerOpensItsLobbyAndEnds
)
{
  const char* const program = std::getenv("SCFA_HOSTED_SERVER");
  if (program == nullptr || *program == 0) {
    GTEST_SKIP() << "SCFA_HOSTED_SERVER isn't set";
  }
  const auto setting = [](const char* name, const char* fallback) {
    const char* const value = std::getenv(name);
    return std::string(value != nullptr && *value != 0 ? value : fallback);
  };
  // The paths as UTF-8 text, also from folders the code page has no letters for (issue #833).
  const auto pathSetting = [](const char* name, const std::string& fallback) {
    const std::filesystem::path value = moho::PathFromEnv(name);
    return value.empty() ? fallback : moho::PathToUtf8(value);
  };
  HostedGameSpec spec = Spec();
  spec.seats = 2;
  spec.serverProgram = pathSetting("SCFA_HOSTED_SERVER", program);
  spec.engineArgs = {"/init", pathSetting("SCFA_HOSTED_INIT", ""), "/nosound", "/nobugreport"};
  spec.scenarioFile = setting("SCFA_HOSTED_SCENARIO", "/maps/scmp_012/scmp_012_scenario.lua");
  spec.folder = pathSetting("SCFA_HOSTED_FOLDER", spec.folder);
  spec.port = static_cast<std::uint16_t>(std::atoi(setting("SCFA_HOSTED_PORT", "27311").c_str()));
  spec.publicHost = "127.0.0.1";
  spec.lobbyMinutes = 2;
  spec.ownTry = setting("SCFA_HOSTED_OWN_TRY", "0") == "1";
  const int seconds = std::atoi(setting("SCFA_HOSTED_SECONDS", "120").c_str());
  auto started = scfa::online::HostedGame::Start(spec, nullptr);
  ASSERT_TRUE(started.has_value()) << started.error();
  auto& game = **started;
  const auto opened = std::chrono::steady_clock::now();
  while (!game.LobbyOpen() && game.Running() && std::chrono::steady_clock::now() - opened < std::chrono::seconds(120)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  ASSERT_TRUE(game.LobbyOpen()) << "the lobby didn't open; " << game.LogFile();
  {
    std::ofstream joins(moho::PathFromUtf8(spec.folder) / "joins.txt", std::ios::trunc);
    joins << game.HostJoinLine() << '\n';
    for (const std::string& line : game.OpenJoinLines()) {
      joins << line << '\n';
    }
  }
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (game.Running() && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  const bool ended = !game.Running();
  game.Stop();
  EXPECT_TRUE(ended) << "the server still ran after " << seconds << " s";
}
