// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/HostedGame.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <utility>

#include "online/ControlService.h"
#include "online/Json.h"
#include "online/SeatMeeting.h"
#include "online/SimulatingProgram.h"
#include "online/SteamInvites.h"
#include "update/Utf8Path.h"

// Added in our engine implementation: see HostedGame.h.

namespace scfa::online
{
  namespace
  {
    constexpr std::int32_t kFirstOpenUid = 1001; // as tools/cmd/server-host numbers open seats
    constexpr std::uint32_t kFactions = 4;       // UEF, Aeon, Cybran, Seraphim: Faction 1..4
    constexpr int kMostSeats = 16;
#if SCFA_PLATFORM_WINDOWS && SCFA_ARCH_X64
    constexpr const char* kServerProgram = "server_x64.exe";
#elif SCFA_PLATFORM_WINDOWS
    constexpr const char* kServerProgram = "server.exe";
#else
    constexpr const char* kServerProgram = "server";
#endif

    [[nodiscard]] std::string RandomHex(
      const std::size_t bytes
    )
    {
      std::random_device source; // the system's random source (Windows: rand_s; libc++: /dev/urandom)
      static constexpr char kDigits[] = "0123456789abcdef";
      std::string out;
      out.reserve(bytes * 2u);
      for (std::size_t i = 0; i < bytes; ++i) {
        const auto byte = static_cast<unsigned>(source() & 0xFFu);
        out.push_back(kDigits[byte >> 4u]);
        out.push_back(kDigits[byte & 0xFu]);
      }
      return out;
    }

    /**
     * A Lua string literal: single quotes, with backslashes, quotes and control characters escaped.
     */
    [[nodiscard]] std::string LuaString(
      const std::string& text
    )
    {
      std::string out = "'";
      for (const char c : text) {
        if (c == '\\' || c == '\'') {
          out.push_back('\\');
          out.push_back(c);
        } else if (static_cast<unsigned char>(c) < 0x20u) {
          char escaped[8];
          std::snprintf(escaped, sizeof(escaped), "\\%03u", static_cast<unsigned>(static_cast<unsigned char>(c)));
          out += escaped;
        } else {
          out.push_back(c);
        }
      }
      out.push_back('\'');
      return out;
    }

    [[nodiscard]] std::string WindowStartFile(
      const HostedGameSpec& spec
    )
    {
      return moho::PathToUtf8(moho::PathFromUtf8(spec.folder) / "window.txt");
    }
  } // namespace

  std::string PublicAddress(
    const HostedGameSpec& spec
  )
  {
    return JoinHostPort(spec.publicHost, spec.port);
  }

  std::vector<HostedSeat> MakeHostedSeats(
    const HostedGameSpec& spec
  )
  {
    std::vector<HostedSeat> seats;
    const int count = spec.ownTry ? 1 : std::clamp(spec.seats, 2, kMostSeats);
    std::int32_t next = kFirstOpenUid;
    for (int seat = 1; seat <= count; ++seat) {
      HostedSeat made;
      made.seat = seat;
      if (seat == 1) {
        made.uid = spec.hostUid;
      } else {
        if (next == spec.hostUid) {
          ++next;
        }
        made.uid = next++;
      }
      made.token = RandomHex(24);
      seats.push_back(std::move(made));
    }
    return seats;
  }

  std::string HostedMatchFile(
    const HostedGameSpec& spec,
    const std::vector<HostedSeat>& seats,
    const std::uint32_t seed
  )
  {
    std::string b;
    b += "-- Written by the game for a server game its player hosts (" + spec.name + ").\n";
    b += "MatchSeed = " + std::to_string(1u + seed % (1u << 30u)) + "\n";
    if (!spec.ownTry) {
      // The host's lobby.lua runs the lobby with a host's powers (options, ejects), as in an ordinary game.
      b += "MatchLobbyControl = 'player'\n";
      b += "MatchRules = { MinPlayers = 2 }\n";
    }
    b += "MatchTokens = {";
    for (const HostedSeat& seat : seats) {
      b += " ['" + std::to_string(seat.uid) + "'] = " + LuaString(seat.token) + ",";
    }
    b += " }\nMatchConfig = {\n  GameMods = {},\n  Observers = {},\n  GameOptions = {\n";
    b += "    ScenarioFile = " + LuaString(spec.scenarioFile) +
      ",\n    TeamLock = 'locked',\n    AllowObservers = true,\n";
    if (spec.ownTry) {
      // What a lobby would have filled in: FAF's defaults, and nothing that keeps the player from looking around.
      // Without a computer player nobody could win, and the match would end at its first beat.
      b += std::string("    Victory = ") + (spec.ais > 0 ? "'demoralization'" : "'sandbox'") + ",\n";
      b += "    Share = 'FullShare',\n    UnitCap = '1000',\n    GameSpeed = 'normal',\n"
           "    FogOfWar = 'explored',\n    CheatsEnabled = 'false',\n    CivilianAlliance = 'enemy',\n"
           "    RevealCivilians = 'Yes',\n    PrebuiltUnits = 'Off',\n    NoRushOption = 'Off',\n    Timeouts = '3',\n"
           "    TeamSpawn = 'fixed',\n    Score = 'no',\n";
    }
    b += "  },\n  PlayerOptions = {\n";
    // Each seat's faction is drawn here, as tools/cmd/server-host draws a random one: a player-hosted lobby takes the
    // host's game options at launch but keeps the seats as written (ServerMain's TakeHostOptions), and the sim can't
    // create a commander for Faction 5 ("random"), so every army was defeated at the first beat.
    std::mt19937 factions(seed);
    for (const HostedSeat& seat : seats) {
      // An open seat is named as tools/cmd/server-host names one ("Player <seat>"): FAF's lobby.lua ejects a player
      // whose name is shorter than 2 characters (AddPlayer's Accept), and the joining player's lobby takes this name.
      const std::string name = seat.seat == 1 ? spec.hostName : "Player " + std::to_string(seat.seat);
      b += "    [" + std::to_string(seat.seat) + "] = {\n      PlayerName = " + LuaString(name) +
        ", Human = true, OwnerID = '" + std::to_string(seat.uid) + "', Ready = false, Civilian = false,\n";
      b += "      Faction = " + std::to_string(1u + factions() % kFactions) +
        ", Team = 1, StartSpot = " + std::to_string(seat.seat) + ", MEAN = 1500, DEV = 500, PL = 1000,\n";
      b +=
        "      NG = 0, DIV = '', Country = '', Clan = '', BadMap = false, PlayerColor = " + std::to_string(seat.seat) +
        ", ArmyColor = " + std::to_string(seat.seat) + ",\n    },\n";
    }
    if (spec.ownTry) {
      const int last = 1 + std::clamp(spec.ais, 0, kMostSeats - 1);
      for (int seat = 2; seat <= last; ++seat) {
        const std::string number = std::to_string(seat);
        // Team 2 is the first real team (1 is none): the computer players stand together against the player.
        b += "    [" + number + "] = {\n      PlayerName = 'AI " + std::to_string(seat - 1) +
          "', Human = false, AIPersonality = 'adaptive', Ready = true, Civilian = false,\n";
        b += "      Faction = " + std::to_string(1u + factions() % kFactions) + ", Team = 2, StartSpot = " + number +
          ", MEAN = 1500, DEV = 500, PL = 1000,\n";
        b += "      NG = 0, DIV = '', Country = '', Clan = '', BadMap = false, PlayerColor = " + number +
          ", ArmyColor = " + number + ",\n    },\n";
      }
    }
    b += "  },\n}\n";
    return b;
  }

  std::string HostedJoinLine(
    const std::string& address,
    const HostedSeat& seat
  )
  {
    return "/connectserver " + address + " /servertoken " + seat.token + " /serveruid " + std::to_string(seat.uid);
  }

  std::vector<std::string> HostedServerArgs(
    const HostedGameSpec& spec,
    const std::string& matchPath
  )
  {
    const std::filesystem::path out = moho::PathFromUtf8(spec.folder) / "out";
    std::vector<std::string> args{
      "--match",
      matchPath,
      "--out",
      moho::PathToUtf8(out),
      "--listen",
      // Both IPv4 and IPv6 (a dual-stack socket, UdpSocket.h): the listing is at an IPv4 address when the STUN check or
      // the router names one, at the master's view of the listing's sender (IPv6 too) otherwise.
      spec.ownTry ? std::string("127.0.0.1:0") : "[::]:" + std::to_string(spec.port),
      "--lobby-seconds",
      std::to_string(spec.ownTry ? 0 : std::max(1, spec.lobbyMinutes) * 60),
    };
#if SCFA_PLATFORM_MACOS // Windows and Linux end the server with the game (Process.h, Child)
    args.push_back("--parent");
    args.push_back(std::to_string(platform::process::CurrentProcessId()));
#endif
    if (spec.meeting && !spec.stunServers.empty()) {
      args.push_back("--meeting-folder");
      args.push_back(spec.folder);
    }
    if (!spec.saveFolder.empty()) {
      args.push_back("--restore-folder");
      args.push_back(spec.saveFolder);
    }
    if (!spec.mapsFolder.empty()) {
      args.push_back("--host-maps");
      args.push_back(spec.mapsFolder);
    }
    if (spec.window != 0) {
      args.push_back("--window");
      args.push_back(std::to_string(spec.window));
      args.push_back("--window-start");
      args.push_back(WindowStartFile(spec));
    }
    args.insert(args.end(), spec.engineArgs.begin(), spec.engineArgs.end());
    return args;
  }

  void OutliveThisWindow(
    HostedGameSpec& spec,
    const std::string& init
  )
  {
    const auto own = platform::process::CurrentProgram();
    if (!own || !platform::process::Child::kMayOutlive) {
      return;
    }
    spec.window = platform::process::CurrentProcessId();
    spec.windowProgram = *own;
    spec.windowArgs = WithoutInvite(platform::process::CurrentArgs());
    if (!init.empty()) {
      spec.windowArgs = WithInitFile(std::move(spec.windowArgs), init);
    }
  }

  std::string ListeningAt(
    const std::string_view line
  )
  {
    constexpr std::string_view kSays = "Listening on ";
    const std::size_t at = line.find(kSays);
    if (at == std::string_view::npos) {
      return {};
    }
    const std::string_view rest = line.substr(at + kSays.size());
    const std::size_t end = rest.find(','); // absent while the line is still being written
    return end == std::string_view::npos ? std::string() : std::string(rest.substr(0, end));
  }

  std::expected<std::string, std::string> ServerProgramPath()
  {
    const auto program = platform::process::CurrentProgram();
    if (!program) {
      return std::unexpected(program.error());
    }
    return moho::PathToUtf8(moho::PathFromUtf8(*program).parent_path() / kServerProgram);
  }

  std::string WhyNoServer(
    const std::string& program
  )
  {
    std::error_code error;
    if (program.empty() || !std::filesystem::is_regular_file(moho::PathFromUtf8(program), error)) {
      return "no server program at " + program;
    }
    if (!platform::process::CanStart(program)) {
      return "this system doesn't let the game start " + program;
    }
    return {};
  }

  std::expected<std::unique_ptr<HostedGame>, std::string> HostedGame::Start(
    const HostedGameSpec& spec,
    ControlServiceClient* const control
  )
  {
    if (std::string why = WhyNoServer(spec.serverProgram); !why.empty()) {
      return std::unexpected(std::move(why));
    }
    const std::filesystem::path program = moho::PathFromUtf8(spec.serverProgram);
    std::error_code error;
    if (spec.scenarioFile.empty() || spec.hostUid <= 0 || (spec.port == 0u && !spec.ownTry)) {
      return std::unexpected(std::string("a hosted game needs a map, the player's FAF id and a port"));
    }
    const std::filesystem::path folder = moho::PathFromUtf8(spec.folder);
    std::filesystem::create_directories(folder / "out", error);
    if (error) {
      return std::unexpected("can't make " + spec.folder + ": " + error.message());
    }
    // The addresses of an earlier game's server say nothing about this one's.
    std::filesystem::remove(folder / remote::net::kMeetingAskFile, error);
    std::filesystem::remove(folder / remote::net::kMeetingOutsideFile, error);
    std::unique_ptr<HostedGame> game(new HostedGame());
    game->mSpec = spec;
    game->mControl = control;
    game->mMeets = spec.meeting && !spec.stunServers.empty();
    game->mSeats = MakeHostedSeats(spec);
    const std::filesystem::path matchFile = folder / "match.lua";
    const std::string matchPath = moho::PathToUtf8(matchFile);
    {
      std::ofstream file(matchFile, std::ios::binary | std::ios::trunc);
      file << HostedMatchFile(spec, game->mSeats, static_cast<std::uint32_t>(std::random_device{}()));
      if (!file) {
        return std::unexpected("unwritable: " + matchPath);
      }
    }
    // An own try's port is known later (LobbyOpen); the server reads now whose window it is.
    if (!game->WriteWindowStart("127.0.0.1:" + std::to_string(spec.port))) {
      return std::unexpected("unwritable: " + WindowStartFile(spec));
    }
    if (spec.portMapping) {
      // Asked before the server starts: the router answers within seconds, and the first listing waits for it.
      game->mMapping = PortMapping::Start(spec.port);
    }
    auto server = platform::process::Child::Spawn(
      spec.serverProgram,
      HostedServerArgs(spec, matchPath),
      moho::PathToUtf8(program.parent_path()),
      game->LogFile(),
      spec.window != 0
    );
    if (!server) {
      return std::unexpected(server.error());
    }
    game->mServer = std::move(*server);
    if (!spec.ownTry) { // LobbyOpen reads the port of an own try
      game->mHostJoin = HostedJoinLine("127.0.0.1:" + std::to_string(spec.port), game->mSeats.front());
    }
    game->mListedAddress = PublicAddress(spec);
    game->mListedMap = spec.mapId;
    for (std::size_t i = 1; i < game->mSeats.size(); ++i) {
      game->mOpenLines.push_back(HostedJoinLine(game->mListedAddress, game->mSeats[i]));
    }
    game->SetStatus(spec.ownTry ? "the server starts" : "the server starts on port " + std::to_string(spec.port));
    if (control == nullptr) {
      game->mReachDecidedAt = std::chrono::steady_clock::now(); // not listed: nothing to decide
    } else {
      game->mThread = std::thread([raw = game.get()] {
        raw->Heartbeats();
      });
    }
    return game;
  }

  HostedGame::~HostedGame()
  {
    Stop();
  }

  std::vector<std::string> HostedGame::OpenJoinLines() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mOpenLines;
  }

  SHostReach HostedGame::Reach() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mReach;
  }

  std::optional<std::chrono::steady_clock::time_point> HostedGame::ReachDecidedAt() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mReachDecidedAt;
  }

  void HostedGame::Log(
    const std::string& line
  ) const
  {
    if (mSpec.log != nullptr) {
      mSpec.log(line.c_str());
    }
  }

  void HostedGame::DecideAddress()
  {
    using Clock = std::chrono::steady_clock;
    // PCP, then UPnP: each up to 3 s to find the router and 3 s to answer (PortMapping.cpp), so a UPnP-only router may
    // need 9 s.
    const auto deadline = Clock::now() + std::chrono::seconds(10);
    // The STUN check runs from a port of its own while the router answers: the server's port is the server's.
    std::vector<std::string> servers = mSpec.stunServers;
    if (!servers.empty() && !mSpec.spareStun.empty()) {
      servers.push_back(mSpec.spareStun);
    }
    mStun = RunStunCheck(servers, std::chrono::milliseconds(2500), &mStop);
    for (const SStunAnswer& answer : mStun) {
      Log(
        "STUN " + answer.server + ": " +
        (answer.answered ? "outside address " + answer.mapped.host + ":" + std::to_string(answer.mapped.port)
                         : answer.error)
      );
    }
    mStun = WithoutUnneededSpare(std::move(mStun), mSpec.spareStun);
    SPortMappingResult mapping;
    if (mMapping) {
      while (!mStop.load() && Clock::now() < deadline) {
        mapping = mMapping->WaitAnswer(std::chrono::milliseconds(250));
        if (mapping.state != EPortMapping::Pending) {
          break;
        }
      }
      mapping = mMapping->Result();
      Log(
        mapping.state == EPortMapping::Mapped ? "the router forwards UDP " + mapping.externalHost + ":" +
            std::to_string(mapping.externalPort) + " (" + mapping.protocol + ")"
          : mapping.state == EPortMapping::Direct  ? std::string("this computer has a public address")
          : mapping.state == EPortMapping::Pending ? std::string("the router hasn't answered the forward request yet")
                                                   : std::string("no router forwarded the port")
      );
    }
    SHostReach reach = DecideHostReach(mSpec.port, mSpec.publicHost, mSpec.portMapping, mapping, mStun);
    if (mMeets) {
      reach = WithMeeting(std::move(reach), mStun);
    }
    std::lock_guard<std::mutex> lock(mLock);
    mListedAddress = JoinHostPort(reach.host, reach.port);
    mOpenLines.clear();
    for (std::size_t i = 1; i < mSeats.size(); ++i) {
      mOpenLines.push_back(HostedJoinLine(mListedAddress, mSeats[i]));
    }
    Log("listed at " + mListedAddress + ": " + reach.text);
    mReach = std::move(reach);
    mReachDecidedAt = Clock::now();
  }

  void HostedGame::PrepareMeeting()
  {
    if (!mMeets) {
      return;
    }
    // Looked up here, not by the server: its network thread has players to serve.
    for (const auto& found : LookUpAll(mSpec.stunServers, std::chrono::milliseconds(2500), &mStop)) {
      if (found && *found) {
        mMeetingAsk.stunServers.insert(mMeetingAsk.stunServers.end(), (*found)->begin(), (*found)->end());
      }
    }
    WriteMeeting();
  }

  void HostedGame::WriteMeeting() const
  {
    std::ofstream file(
      moho::PathFromUtf8(mSpec.folder) / remote::net::kMeetingAskFile, std::ios::binary | std::ios::trunc
    );
    file << remote::net::WriteMeetingAsk(mMeetingAsk);
  }

  void HostedGame::AddMeeting(
    PlayerGame& listing
  ) const
  {
    std::ifstream file(moho::PathFromUtf8(mSpec.folder) / remote::net::kMeetingOutsideFile, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const auto answers = remote::net::ReadMeetingOutside(text);
    if (!answers) {
      return;
    }
    for (const remote::net::CStunProbe::SAnswer& answer : *answers) {
      if (std::string at = answer.outside.Text(); std::ranges::find(listing.punch, at) == listing.punch.end()) {
        listing.punch.push_back(std::move(at));
      }
      // This computer's address on the way out is the one a player in the same network reaches it at.
      if (const auto own = remote::net::LocalAddressTowards(answer.server); listing.lan.empty() && own) {
        if (ClassifyAddress(remote::net::AddressText(*own)) == EAddressKind::Private) {
          listing.lan.push_back(remote::net::SEndpoint(*own, mSpec.port).Text());
        }
      }
    }
  }

  void HostedGame::TakePlayers(
    const JsonNode& answer
  )
  {
    if (!mSpec.meeting || mSpec.stunServers.empty()) {
      return;
    }
    const JsonNode* const peers = answer.Get("peers");
    mMeets = peers != nullptr;
    remote::net::SMeetingAsk ask;
    ask.stunServers = mMeetingAsk.stunServers;
    if (peers != nullptr) {
      for (const auto& [uid, at] : peers->members) {
        std::vector<std::string> texts;
        for (const JsonNode& text : at.items) {
          texts.push_back(text.text);
        }
        const auto players = MeetingEndpoints(texts, false);
        ask.players.insert(ask.players.end(), players.begin(), players.end());
      }
    }
    if (ask != mMeetingAsk) {
      if (ask.players.size() > mMeetingAsk.players.size()) {
        Log("a player on the way: the server opens the way for " + std::to_string(ask.players.size()) + " address(es)");
      }
      mMeetingAsk = std::move(ask);
      WriteMeeting();
    }
  }

  std::string HostedGame::ListingId() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mListingId;
  }

  bool HostedGame::Running()
  {
    std::lock_guard<std::mutex> lock(mServerLock);
    return mServer && mServer->Running();
  }

  unsigned long HostedGame::ServerThatGoesOn()
  {
    std::lock_guard<std::mutex> lock(mServerLock);
    return mSpec.window != 0 && mServer ? static_cast<unsigned long>(mServer->Id()) : 0;
  }

  bool HostedGame::WriteWindowStart(
    const std::string& address
  ) const
  {
    if (mSpec.window == 0) {
      return true;
    }
    const HostedSeat& host = mSeats.front();
    std::ofstream file(moho::PathFromUtf8(WindowStartFile(mSpec)), std::ios::binary | std::ios::trunc);
    file << WindowStartText(mSpec.windowProgram, mSpec.windowArgs, {address, host.token, host.uid, {}});
    return static_cast<bool>(file.flush());
  }

  bool HostedGame::LobbyOpen()
  {
    // Read at most 4 times a second: the launcher asks every frame while the server loads.
    const auto now = std::chrono::steady_clock::now();
    if (!mLobbyOpen && now - mLogReadAt >= std::chrono::milliseconds(250)) {
      mLogReadAt = now;
      // The server says "Lobby open for <n> s, hosted by uid <uid>" once its port takes players (ServerMain.cpp).
      std::ifstream log(moho::PathFromUtf8(LogFile()), std::ios::binary);
      for (std::string line; !mLobbyOpen && std::getline(log, line);) {
        if (!mSpec.ownTry) {
          mLobbyOpen = line.find("Lobby open for") != std::string::npos;
        } else if (const std::string address = ListeningAt(line); !address.empty()) {
          mHostJoin = HostedJoinLine(address, mSeats.front());
          (void)WriteWindowStart(address);
          mLobbyOpen = true;
        }
      }
    }
    return mLobbyOpen;
  }

  std::string HostedGame::LastOutputLine() const
  {
    std::ifstream log(moho::PathFromUtf8(LogFile()), std::ios::binary);
    std::string last;
    for (std::string line; std::getline(log, line);) {
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
      }
      if (!line.empty()) {
        last = std::move(line);
      }
    }
    return last;
  }

  std::string HostedGame::LogFile() const
  {
    return moho::PathToUtf8(moho::PathFromUtf8(mSpec.folder) / "server.out");
  }

  std::string HostedGame::Status() const
  {
    std::lock_guard<std::mutex> lock(mLock);
    return mStatus;
  }

  void HostedGame::SetStatus(
    std::string text
  )
  {
    std::lock_guard<std::mutex> lock(mLock);
    mStatus = std::move(text);
  }

  void HostedGame::SetMap(
    std::string mapId
  )
  {
    std::lock_guard<std::mutex> lock(mLock);
    mListedMap = std::move(mapId);
  }

  int HostedGame::ExitCode() const
  {
    std::lock_guard<std::mutex> lock(mServerLock);
    return mServer ? mServer->ExitCode() : -1;
  }

  void HostedGame::Heartbeats()
  {
    PrepareMeeting();
    DecideAddress();
    int beatSeconds = 15;
    while (!mStop.load()) {
      if (!Running()) {
        SetStatus("the server ended (exit code " + std::to_string(ExitCode()) + ")");
        break;
      }
      PlayerGame listing;
      listing.id = ListingId();
      listing.name = mSpec.name;
      SPortMappingResult mapping;
      if (mMapping) {
        mapping = mMapping->Result();
      }
      // The address and port stay as first listed (claims are matched by their join line); what the player is told
      // follows the router, which may drop or renew the forward meanwhile.
      std::uint16_t listedPort = mSpec.port;
      {
        std::lock_guard<std::mutex> lock(mLock);
        listedPort = mReach.port;
      }
      if (
        mapping.state == EPortMapping::Mapped && mapping.externalPort != 0u && mapping.externalPort != listedPort &&
        ClassifyAddress(mapping.externalHost) != EAddressKind::CarrierGrade
      ) {
        // Another port than the listing's: none for it. Behind a shared address the listing never has the router's.
        mapping = SPortMappingResult{EPortMapping::Failed, {}, {}, 0};
      }
      SHostReach reach = DecideHostReach(listedPort, mSpec.publicHost, mSpec.portMapping, mapping, mStun);
      if (mMeets) {
        reach = WithMeeting(std::move(reach), mStun);
      }
      const bool open = reach.reach == EHostReach::Open;
      if (mMeets) {
        AddMeeting(listing);
      }
      listing.region = mSpec.region;
      listing.version = mSpec.version;
      listing.maxPlayers = static_cast<int>(mSeats.size());
      listing.state = mPlaying.load() ? "playing" : "lobby";
      listing.code = mSpec.code;
      {
        std::lock_guard<std::mutex> lock(mLock);
        if (reach.text != mReach.text) {
          Log(reach.text);
        }
        mReach.reach = reach.reach;
        mReach.cause = reach.cause;
        mReach.protocol = std::move(reach.protocol);
        mReach.text = std::move(reach.text);
        listing.address = mListedAddress;
        listing.map = mListedMap;
        listing.seats = mOpenLines;
        listing.players = 1 + mClaimed;
      }
      const auto answer = mControl->ListPlayerGame(listing);
      if (!answer) {
        SetStatus("not listed: " + answer.error());
      } else {
        int claimed = 0;
        if (const JsonNode* const claims = answer->Get("claims"); claims != nullptr) {
          claimed = static_cast<int>(claims->members.size());
        }
        std::string id;
        if (const JsonNode* const game = answer->Get("game"); game != nullptr) {
          id = game->String("id");
        }
        TakePlayers(*answer);
        beatSeconds = std::clamp(static_cast<int>(answer->Number("heartbeat_seconds", 15.0)), 2, 60);
        {
          std::lock_guard<std::mutex> lock(mLock);
          if (!id.empty()) {
            mListingId = id;
          }
          mClaimed = claimed;
          mStatus = "listed on the master server, " + std::to_string(claimed) + " of " +
            std::to_string(mOpenLines.size()) + " open seats taken";
        }
      }
      // A lobby fills faster than a heartbeat: renew more often while it waits for players, and more often still when
      // each of them needs the server to send first (issue #802): a joining game waits 15 s at most.
      const int wait = mPlaying.load() ? beatSeconds : std::min(beatSeconds, open || !mMeets ? 5 : 2);
      for (int i = 0; i < wait * 10 && !mStop.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
    }
    if (const std::string id = ListingId(); !id.empty()) {
      (void)mControl->UnlistPlayerGame(id);
      std::lock_guard<std::mutex> lock(mLock);
      mListingId.clear();
    }
  }

  void HostedGame::Stop()
  {
    mStop.store(true);
    if (mThread.joinable()) {
      mThread.join();
    }
    {
      std::lock_guard<std::mutex> lock(mServerLock);
      if (mServer) {
        mServer->Stop(std::chrono::milliseconds(3000));
      }
    }
    mMapping.reset(); // the router removes the forward
  }
} // namespace scfa::online
