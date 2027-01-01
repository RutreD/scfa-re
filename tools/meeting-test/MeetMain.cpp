// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (issue #802): the three programs of a game hosted "On my PC", without the game:
// the hosting game (`host`: HostedGame, as the launcher starts it), its server (`server`: the server's links and its
// meeting folder, no sim) and a joining game (`join`: the claim, SeatMeeting and the client's link). run.sh puts them
// behind simulated routers with the real control service between them.
//
//   meet host <master url> <token file> <server program> <folder> <stun,stun> <meeting 0|1>
//   meet join <master url> <token file> <stun,stun> <meeting 0|1> <seconds>
//   meet --match <file> ... (the server, started by `host`)

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "online/ControlService.h"
#include "online/HostedGame.h"
#include "online/Json.h"
#include "online/SeatMeeting.h"
#include "remote/net/GameLinks.h"
#include "remote/net/MeetingFiles.h"
#include "update/Utf8Path.h"

namespace
{
  using scfa::online::ControlServiceClient;
  using Clock = std::chrono::steady_clock;
  namespace net = scfa::remote::net;

  [[nodiscard]] std::uint64_t NowUs()
  {
    static const auto start = Clock::now();
    return 1'000'000u +
      static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
  }

  [[nodiscard]] std::string ReadAll(
    const std::string& path
  )
  {
    std::ifstream file(moho::PathFromUtf8(path), std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
      text.pop_back();
    }
    return text;
  }

  [[nodiscard]] std::vector<std::string> Split(
    const std::string& text,
    const char at
  )
  {
    std::vector<std::string> parts;
    std::string part;
    for (const char c : text + at) {
      if (c != at) {
        part += c;
      } else if (!part.empty()) {
        parts.push_back(std::move(part));
        part.clear();
      }
    }
    return parts;
  }

  void Log(
    const char* const line
  )
  {
    std::printf("%s\n", line);
    std::fflush(stdout);
  }

  class CServer final : public net::CServerLinks::IEvents
  {
  public:
    void OnJoined(
      const std::int32_t uid,
      const net::SEndpoint& from,
      bool
    ) override
    {
      Log(("joined: " + std::to_string(uid) + " from " + from.Text()).c_str());
    }
    void OnMessage(
      std::int32_t,
      const std::vector<std::uint8_t>&
    ) override
    {}
    void OnLost(
      std::int32_t
    ) override
    {}
  };

  int Server(
    const std::vector<std::string>& args
  )
  {
    std::string match;
    std::string listen;
    std::string folder;
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
      if (args[i] == "--match") {
        match = ReadAll(args[i + 1]);
      } else if (args[i] == "--listen") {
        listen = args[i + 1];
      } else if (args[i] == "--meeting-folder") {
        folder = args[i + 1];
      }
    }
    net::SEndpoint at;
    net::CServerLinks links;
    if (!net::ParseEndpoint(listen, at) || !links.Open(at)) {
      Log("can't listen");
      return 1;
    }
    // MatchTokens = { ['4242'] = 'token', ... }
    const std::size_t end = match.find('}', match.find("MatchTokens"));
    for (std::size_t from = match.find("['", match.find("MatchTokens")); from < end;
         from = match.find("['", from + 1)) {
      const std::size_t uidEnd = match.find("'] = '", from);
      const std::size_t tokenEnd = match.find('\'', uidEnd + 6u);
      links.AddPlayer(
        std::atoi(match.c_str() + from + 2u), net::MakeToken(match.substr(uidEnd + 6u, tokenEnd - uidEnd - 6u))
      );
    }
    std::unique_ptr<net::CMeetingFolder> meeting;
    if (!folder.empty()) {
      meeting = std::make_unique<net::CMeetingFolder>(moho::PathFromUtf8(folder));
    }
    Log("Lobby open for 600 s");
    CServer events;
    for (;;) {
      if (meeting) {
        meeting->Tick(NowUs(), links);
      }
      links.Pump(NowUs(), events);
      links.Wait(5);
    }
  }

  int Host(
    const std::vector<std::string>& args
  )
  {
    ControlServiceClient control(args[0], "scfa-meeting-test");
    control.SetTokens([token = ReadAll(args[1])] {
      return std::expected<std::string, std::string>(token);
    });
    scfa::online::HostedGameSpec spec;
    spec.name = "Meeting";
    spec.mapId = "scmp_009";
    spec.scenarioFile = "/maps/scmp_009/scmp_009_scenario.lua";
    spec.hostUid = 1001;
    spec.hostName = "Ann";
    spec.seats = 4;
    spec.serverProgram = args[2];
    spec.folder = args[3];
    spec.stunServers = Split(args[4], ',');
    spec.meeting = args[5] == "1";
    spec.log = &Log;
    const auto game = scfa::online::HostedGame::Start(spec, &control);
    if (!game) {
      Log(game.error().c_str());
      return 1;
    }
    std::string said;
    for (;;) {
      if (std::string now = (*game)->Status(); now != said) {
        said = std::move(now);
        Log(said.c_str());
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
  }

  int Join(
    const std::vector<std::string>& args
  )
  {
    ControlServiceClient control(args[0], "scfa-meeting-test");
    control.SetTokens([token = ReadAll(args[1])] {
      return std::expected<std::string, std::string>(token);
    });
    control.Start();
    std::string id;
    for (const auto end = Clock::now() + std::chrono::seconds(20); id.empty() && Clock::now() < end;) {
      if (const auto games = control.PlayerGames(); !games.empty()) {
        id = games.front().id;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    const auto seat = control.ClaimSeat(id, "");
    if (!seat) {
      Log(("no seat: " + seat.error()).c_str());
      return 2;
    }
    const std::vector<std::string> words = Split(seat->join, ' ');
    net::SEndpoint listed;
    if (words.size() != 6u || !net::ParseEndpoint(words[1], listed)) {
      Log(("the join line doesn't read: " + seat->join).c_str());
      return 2;
    }
    const auto began = Clock::now();
    net::CClientLink link(std::atoi(words[5].c_str()), net::MakeToken(words[3]), listed);
    if (!link.Open()) {
      Log("no socket");
      return 2;
    }
    std::unique_ptr<scfa::online::SeatMeeting> meeting;
    if (args[3] == "1") {
      meeting = scfa::online::SeatMeeting::Start(
        Split(args[2], ','),
        seat->punch,
        [&control,
         id](const std::vector<std::string>& outside) -> std::expected<std::vector<std::string>, std::string> {
        auto again = control.ClaimSeat(id, "", outside);
        if (!again) {
          return std::unexpected(again.error());
        }
        return std::move(again->punch);
      }
      );
    }
    const auto end = began + std::chrono::seconds(std::atoi(args[4].c_str()));
    while (link.State() == net::CClientLink::EState::Connecting && Clock::now() < end) {
      if (meeting) {
        link.SetStunServers(meeting->StunServers());
        link.AddServerAddresses(meeting->Host());
        std::vector<net::SEndpoint> outside;
        for (const auto& answer : link.OutsideAddresses()) {
          if (std::ranges::find(outside, answer.outside) == outside.end()) {
            outside.push_back(answer.outside);
          }
        }
        meeting->SetOutside(outside);
      }
      link.Pump(NowUs());
      link.Wait(5);
    }
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count();
    if (link.State() != net::CClientLink::EState::Connected) {
      Log(("UNREACHED after " + std::to_string(took) + " ms").c_str());
      return 3;
    }
    // The way stays open: the channel lives on past what a router keeps for one datagram.
    const auto stay = Clock::now() + std::chrono::seconds(3);
    while (Clock::now() < stay) {
      link.Pump(NowUs());
      link.Wait(5);
    }
    if (link.State() != net::CClientLink::EState::Connected || link.SinceLastReceivedUs(NowUs()) > 1'000'000u) {
      Log("LOST after it connected");
      return 4;
    }
    Log((std::string("CONNECTED ") + (link.Server() == listed ? "listed " : "met ") + link.Server().Text() + " in " +
         std::to_string(took) + " ms")
          .c_str());
    return 0;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  const std::vector<std::string> args(argv + 1, argv + argc);
  if (args.empty()) {
    return 64;
  }
  // `host` starts this same program as its server, whose first argument is the server's first option.
  if (args[0].starts_with("--")) {
    return Server(args);
  }
  const std::vector<std::string> rest(args.begin() + 1, args.end());
  if (args[0] == "host" && rest.size() == 6u) {
    return Host(rest);
  }
  if (args[0] == "join" && rest.size() == 5u) {
    return Join(rest);
  }
  std::fprintf(stderr, "see the top of MeetMain.cpp for the arguments\n");
  return 64;
}
