// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, .plans/ingame-launcher, WP4-WP5): the in-game
// launcher's online service (src/moho/app/OnlineLauncher.h).

#include "moho/app/OnlineLauncher.h"
#include "platform/EnvNames.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/app/AppRuntimeTypes.h"
#include "moho/app/KeptReplays.h"
#include "moho/app/LanShare.h"
#include "moho/app/LauncherPaths.h"
#include "moho/app/NetworkTray.h"
#include "moho/app/PeerReturn.h"
#include "moho/app/SimulateStart.h"
#include "moho/app/SteamStatus.h"
#include "moho/audio/AudioEngine.h"
#include "moho/audio/IUserSoundManager.h"
#include "moho/console/CConCommand.h"
#include "moho/net/SessionSave.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/SessionStartup.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/CRejoinFeed.h"
#include "moho/net/LauncherLink.h"
#include "moho/net/NetConVars.h"
#include "moho/net/NetlinkPeers.h"
#include "moho/net/Common.h"
#include "moho/net/NetConVars.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/SimDriver.h"
#include "moho/ui/IUIManager.h"
#if SCFA_SERVER_MODE
#include "moho/app/ServerRoomUi.h"
#include "remote/client/NetworkSimDriver.h"
#include "remote/client/ServerConnect.h"
#include "remote/net/RoomSignals.h"
#endif
#include "online/ControlService.h"
#include "online/DiscordPresence.h"
#include "online/FafAuth.h"
#include "online/FafChat.h"
#include "online/FafServerSession.h"
#include "online/FafSocial.h"
#include "online/FafUid.h"
#include "online/GameLink.h"
#include "online/HostedGame.h"
#include "online/SeatMeeting.h"
#include "online/LaunchArgs.h"
#include "online/LauncherHandoff.h"
#include "online/MasterRooms.h"
#include "online/ReplayRelay.h"
#include "online/RunningMatch.h"
#include "online/ServerReturn.h"
#include "online/SteamInvites.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"
#include "platform/SecretStore.h"
#include "platform/Window.h"
#include "platform/NumberText.h"
#include "update/FafServers.h"
#include "update/UpdateRules.h"

namespace
{
  using namespace scfa::online;

  void LogLine(
    const char* const line
  )
  {
    scfa::Logf("ONLINE: %s", line);
  }

  /**
   * Where the launcher keeps its sign-in (scfa::update::GameDataFolder, where scfa-re-setup hands one over too).
   */
  std::filesystem::path DataFolder()
  {
    return scfa::update::GameDataFolder();
  }

  /**
   * FAF's faf-uid program, for a build without FAF's key (the game makes the unique_id itself otherwise, FafUid.h) or
   * when SCFA_UID names one: SCFA_UID, else in the working folder or next to the exe.
   */
  std::string UidProgram()
  {
    if (const std::filesystem::path set = moho::PathFromEnv(SCFA_ENV("UID")); !set.empty()) {
      return moho::PathToUtf8(set);
    }
#if SCFA_PLATFORM_WINDOWS
    const char* const name = "faf-uid.exe";
#else
    const char* const name = "faf-uid";
#endif
    std::error_code ignored;
    if (const auto here = std::filesystem::current_path(ignored) / name; std::filesystem::exists(here, ignored)) {
      return moho::PathToUtf8(here);
    }
    // Next to the exe, where setup puts FAF's release of it, also when the game was started from another folder.
    if (const auto program = platform::process::CurrentProgram()) {
      const auto beside = moho::PathFromUtf8(*program).parent_path() / name;
      if (std::filesystem::exists(beside, ignored)) {
        return moho::PathToUtf8(beside);
      }
    }
#if SCFA_PLATFORM_WINDOWS
    if (const std::filesystem::path programs = moho::PathFromEnv("ProgramFiles"); !programs.empty()) {
      const auto client = programs / "FAF Client" / "natives" / name;
      if (std::filesystem::exists(client, ignored)) {
        return moho::PathToUtf8(client);
      }
    }
#endif
    return {};
  }

  /**
   * The addresses in `file` in DataFolder(), one per line ('#' starts a comment), else `builtIn`; and those of the
   * environment variable `test`, separated by commas.
   */
  std::vector<std::string> ServiceAddresses(
    const char* const file,
    const char* const testVariable,
    const std::string& builtIn
  )
  {
    std::vector<std::string> out;
    const auto add = [&out](std::string line) {
      if (const std::size_t hash = line.find('#'); hash != std::string::npos) {
        line.erase(hash);
      }
      while (!line.empty() &&
             (line.back() == '\r' || line.back() == ' ' || line.back() == '\t' || line.back() == '/')) {
        line.pop_back();
      }
      std::size_t first = 0;
      while (first < line.size() && (line[first] == ' ' || line[first] == '\t')) {
        ++first;
      }
      line.erase(0, first);
      if (
        (line.starts_with("http://") || line.starts_with("https://")) &&
        std::find(out.begin(), out.end(), line) == out.end()
      ) {
        out.push_back(line);
      }
    };
    std::ifstream in(DataFolder() / file);
    if (in.is_open()) {
      for (std::string line; std::getline(in, line);) {
        add(line);
      }
    } else {
      add(builtIn);
    }
    if (const char* const test = std::getenv(testVariable); test != nullptr) {
      std::string all = test;
      for (std::size_t start = 0; start <= all.size();) {
        const std::size_t comma = all.find(',', start);
        add(all.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        if (comma == std::string::npos) {
          break;
        }
        start = comma + 1;
      }
    }
    return out;
  }

  /**
   * Our control services (docs/servers/CONTROL_SERVICE.md) whose lobbies the launcher lists beside FAF's games.
   */
  std::vector<std::string> ControlServiceAddresses(
    const std::string& builtIn
  )
  {
    return ServiceAddresses("control-services.txt", SCFA_ENV("ONLINE_CONTROL"), builtIn);
  }

  /**
   * The master server whose rooms the launcher shows (docs/servers/CLIENT_SERVER.md, "Rooms"), or empty. The build
   * names none yet, as no room server is open to everyone.
   */
  [[maybe_unused]] std::string RoomServerAddress()
  {
    const std::vector<std::string> set = ServiceAddresses("room-server.txt", SCFA_ENV("ONLINE_ROOMS"), "");
    return set.empty() ? std::string() : set.front();
  }

  std::string Lower(
    std::string text
  )
  {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
      return std::tolower(c);
    });
    return text;
  }

  enum class MatchState
  {
    Idle,
    Preparing, ///< game_launch came; the ICE session is being fetched
    Running,   ///< the launcher link lobby or the game runs in this process
    Ending,    ///< the player quit; back to the launcher once the session is gone
    Failed,
  };

  const char* MatchStateName(
    const MatchState state
  )
  {
    switch (state) {
    case MatchState::Idle:
      return "idle";
    case MatchState::Preparing:
      return "preparing";
    case MatchState::Running:
      return "running";
    case MatchState::Ending:
      return "ending";
    case MatchState::Failed:
      return "failed";
    }
    return "idle";
  }

  /**
   * Test hooks, unset for players: SCFA_ONLINE_OAUTH, SCFA_ONLINE_API, SCFA_ONLINE_USER_SERVICE and SCFA_ONLINE_WS
   * point the launcher at another FAF stack (a local one).
   */
  std::string TestSetting(
    const char* const name
  )
  {
    const char* const value = std::getenv(name);
    return value != nullptr ? value : "";
  }

  /**
   * FAF's servers (scfa::update::FafServers, shared with scfa-re-setup).
   */
  using scfa::update::FafServer;

  std::string gServerName; ///< the chosen server's name, read from server.txt on first use (main thread)

  /**
   * The server the player chose (server.txt in the data folder; the main one when there is none).
   */
  const FafServer& CurrentServer()
  {
    if (gServerName.empty()) {
      gServerName = scfa::update::ReadServerChoice(DataFolder());
    }
    return scfa::update::FafServerNamed(gServerName);
  }

  /**
   * Whether the lobby is FAF's main one, whose games the player keeps a copy of. FAF's test server and a test's
   * stand-in number their games on their own: the Replays page would show another game's players and result beside such
   * a copy.
   */
  bool OnFafMainLobby()
  {
    return std::string_view(CurrentServer().base) == "main" && TestSetting(SCFA_ENV("ONLINE_WS")).empty() &&
      TestSetting(SCFA_ENV("ONLINE_USER_SERVICE")).empty();
  }

  /**
   * The account a server's kept sign-in is for; empty when it keeps none (never signed in, signed out, refused).
   */
  std::string KeptAccount(
    const FafServer& server
  )
  {
    std::ifstream token(DataFolder() / server.tokenFile, std::ios::binary);
    const std::string sealed((std::istreambuf_iterator<char>(token)), std::istreambuf_iterator<char>());
    if (sealed.empty()) {
      return {};
    }
    if (const auto opened = platform::secret::Open(sealed); !opened || opened->empty()) {
      return {};
    }
    std::ifstream in(DataFolder() / server.accountFile, std::ios::binary);
    std::string name;
    std::getline(in, name);
    while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) {
      name.pop_back();
    }
    return name.empty() ? std::string("?") : name; // a sign-in kept before account files: its name is unknown
  }

  FafEndpoints GameEndpoints()
  {
    return scfa::update::GameEndpoints(CurrentServer());
  }

  FafServerSessionSettings GameLobbySettings()
  {
    FafServerSessionSettings settings;
    settings.userAgent = "scfa-re-client";
    settings.version = scfa::diag::BuildVersion();
    // The unique_id is the game's own (FafUid.h) when this build holds FAF's key; SCFA_UID still names a faf-uid
    // program to run instead, and a build without the key looks for one (UidProgram).
    if (scfa::online::FafUid_KeyBuiltIn() && moho::PathFromEnv(SCFA_ENV("UID")).empty()) {
      settings.makeUniqueId = [](const std::string& session) {
        return scfa::online::FafUid_Make(session);
      };
    } else {
      settings.uidProgram = UidProgram();
      if (settings.uidProgram.empty()) {
        settings.makeUniqueId = [](const std::string&) -> std::expected<std::string, std::string> {
          return std::unexpected(
            std::string(
              "this build has no FAF key (its configure couldn't download FAF's faf-uid) and found no faf-uid program; "
              "build it again with a network connection, or put FAF's faf-uid next to the game or name it in SCFA_UID"
            )
          );
        };
      }
    }
    settings.userServiceUrl = CurrentServer().user;
    if (const std::string service = TestSetting(SCFA_ENV("ONLINE_USER_SERVICE")); !service.empty()) {
      settings.userServiceUrl = service;
    }
    settings.webSocketUrl = TestSetting(SCFA_ENV("ONLINE_WS"));
    settings.reachAt = [server = &CurrentServer()](const std::string& url) {
      return scfa::update::ServiceUrlOn(*server, url);
    };
    settings.testUniqueId = TestSetting(SCFA_ENV("ONLINE_TEST_UNIQUE_ID"));
    return settings;
  }

  /**
   * FAF's chat on the chosen server (SCFA_ONLINE_CHAT, a test hook, points it at another one).
   */
  FafChatSettings GameChatSettings()
  {
    FafChatSettings settings;
    settings.webSocketUrl = CurrentServer().chat;
    if (const std::string chat = TestSetting(SCFA_ENV("ONLINE_CHAT")); !chat.empty()) {
      settings.webSocketUrl = chat;
    }
    settings.userAgent = "scfa-re-client/" + std::string(scfa::diag::BuildVersion());
    return settings;
  }

  /**
   * The switch a game started on a replay's own game files carries (FafOnline_PlayReplayOn): the init file it was
   * started from, which it goes back to once the replay is over.
   */
  constexpr const char* kReturnInitArg = "/scfa_return_init";
  /**
   * Its name before 2026-12-08: a game an older build restarts into this one after an update still carries it.
   */
  constexpr const char* kLegacyReturnInitArg = "/fafre_return_init";

  /**
   * How long a match found lifts the minimized window's mute (SND_LiftMute): the launcher looks every half second
   * and plays its short alert (UI_Announcement_Open) then, a few times (notify.lua, kMatchChimes).
   */
  constexpr float kMatchFoundSoundSeconds = 8.0f;

  /**
   * The init file this game goes back to after a replay on its own game files, or empty (kReturnInitArg).
   */
  const std::string& ReturnInit()
  {
    // Not CFG_GetArgOption: on Windows it reads the switches in the system's code page, and this is UTF-8 text.
    static const std::string init = [] {
      const std::vector<std::string> args = platform::process::CurrentArgs();
      for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (const std::string name = Lower(args[i]); name == kReturnInitArg || name == kLegacyReturnInitArg) {
          return args[i + 1];
        }
      }
      return std::string();
    }();
    return init;
  }

  /**
   * The FAF init file a start without /init ran. The game then runs its default data-path script, SupComDataPath.lua;
   * FAF's copy of it only runs init_faf.lua from its own folder.
   */
  std::string InitFromDataPathScript()
  {
    const std::filesystem::path script = moho::DISK_GetDataPathScriptFile();
    if (script.empty()) {
      return {};
    }
    const std::string name = Lower(moho::PathToUtf8(script.filename()));
    if (name.starts_with("init_") && name.ends_with(".lua")) {
      return moho::PathToUtf8(script);
    }
    std::ifstream in(script, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    text = Lower(text);
    for (std::size_t at = text.find("init_"); at != std::string::npos; at = text.find("init_", at + 1)) {
      std::size_t end = at + 5;
      while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) != 0 || text[end] == '_')) {
        ++end;
      }
      if (end == at + 5 || text.compare(end, 4, ".lua") != 0) {
        continue;
      }
      const std::filesystem::path named = script.parent_path() / text.substr(at, end + 4 - at);
      std::error_code missing;
      if (std::filesystem::exists(named, missing)) {
        return moho::PathToUtf8(named);
      }
    }
    return {};
  }

  /**
   * Added in our engine implementation: the game the player asked one of our control services to make
   * (FafOnline_RequestServerGame), as a thread of its own follows it: sent, then its host's state every 2 s until
   * its lobby has the player's join line (which stays here) or it is over.
   */
  struct ServerRequestJob
  {
    std::mutex lock;
    /**
     * sending, downloading, queued, starting, lobby, game, ended, refused, cancelled, failed
     */
    std::string state = "sending";
    std::string message;    ///< the service's or host's reason, or why the job failed
    int position = 0;       ///< in the host's queue, 1 is next
    std::string waitingFor; ///< while queued: games, cores, memory, network or ports; empty: it starts next
    /**
     * While downloading: the host fetches the map from FAF's vault, this many bytes of the archive's (0: not known).
     */
    double downloadDone = 0.0;
    double downloadTotal = 0.0;
    std::string ref;      ///< <host>/<id>
    std::string lobbyKey; ///< <host>/<lobby id> once it has one
    std::string join;     ///< the player's join line
    std::string service;
    std::atomic<bool> stop{false};
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    /**
     * The launcher joined its lobby once: it isn't joined by itself again (a player who left stays out), only from
     * the games list.
     */
    std::atomic<bool> joined{false};
    /**
     * The player left its game (the launcher's way out): the server takes them out of that match for good.
     */
    std::atomic<bool> left{false};
    std::thread worker;
  };
  /**
   * Stopped before the end by `ONLINE_Shutdown`.
   */
  std::shared_ptr<ServerRequestJob> gServerRequest;

  /**
   * Added in our engine implementation (docs/servers/CLIENT_SERVER.md "The master server"): the server game this
   * player's game hosts (FafOnline_HostServerGame), its server a child of this process; and whether the host still
   * waits to join it (the server loads the game's files first).
   */
#if SCFA_SERVER_MODE
  /**
   * Stopped before the end by `ONLINE_Shutdown`.
   */
  std::unique_ptr<scfa::online::HostedGame> gHostedGame;
  bool gHostedJoinPending = false;
  bool gHostedLaunched = false; ///< its server launched the game here

  // Issue #802: how other players reach a game hosted here.
  bool net_PortMapping = true;
  moho::TConVar<bool> gTConVar_net_PortMapping(
    "net_PortMapping",
    "1 (default): a server game hosted on this computer asks the router to forward its UDP port (UPnP, NAT-PMP or "
    "PCP) and removes the forward when it ends; 0: the forward is made by hand. Read when hosting starts.",
    &net_PortMapping
  );
  bool net_StunCheck = true;
  moho::TConVar<bool> gTConVar_net_StunCheck(
    "net_StunCheck",
    "1 (default): a server game hosted on this computer asks public STUN servers (Google's, Cloudflare's and "
    "ours) which outside address it has, to list that address and to tell a second router or the provider's shared "
    "address from a forwarded port; 0: not asked, the master server fills in the address. Read when hosting starts.",
    &net_StunCheck
  );
  bool net_ServerPunch = true;
  moho::TConVar<bool> gTConVar_net_ServerPunch(
    "net_ServerPunch",
    "1 (default): a server game a player hosts on their computer is also reached when no port is forwarded: the "
    "host's server and the joining game learn their outside addresses from two public STUN servers (Google's and "
    "Cloudflare's), the master server passes them on, and both send at once; 0: only the listed address is tried. "
    "Hosting needs net_StunCheck 1 for it. Read when hosting or joining starts.",
    &net_ServerPunch
  );
  /**
   * Google's doesn't answer in Russia, and one answer alone can't tell whether players get through: ours is the spare.
   */
  constexpr const char* kSpareStunServer = "faf-ru1.draiget.dev:3478";
  constexpr const char* kStunServers[] = {"stun.l.google.com:19302", "stun.cloudflare.com:3478"};
  std::chrono::steady_clock::time_point gHostedJoinSince;

  /**
   * Issue #802: the meeting with the server of a player's game this one is joining. Its thread calls the control
   * service, so it goes before that one does (`DropSeatMeeting`). Stopped before the end by `ONLINE_Shutdown`.
   */
  std::unique_ptr<scfa::online::SeatMeeting> gSeatMeeting;
  std::string gSeatMeetingSaid; // the last line about it in the log

  void DropSeatMeeting()
  {
    gSeatMeeting.reset();
    gSeatMeetingSaid.clear();
  }

  /**
   * What a join that fails can be judged by: where this game is seen from outside and where the host is asked for.
   */
  void LogSeatMeeting(
    const std::size_t stunServers,
    const std::vector<scfa::remote::net::SEndpoint>& outside,
    const std::vector<scfa::remote::net::SEndpoint>& host
  )
  {
    const auto list = [](const std::vector<scfa::remote::net::SEndpoint>& addresses) {
      std::string text;
      for (const auto& at : addresses) {
        text += (text.empty() ? "" : ", ") + at.Text();
      }
      return text.empty() ? std::string("not known yet") : text;
    };
    std::string line = "server game: seen from outside at " + list(outside) + " (" + std::to_string(stunServers) +
      " STUN addresses asked); the host's other addresses: " + list(host);
    if (line != gSeatMeetingSaid) {
      LogLine(line.c_str());
      gSeatMeetingSaid = std::move(line);
    }
  }

  /**
   * Takes the hosted game off the list and ends its server. Before its control service goes (sign-out, the end of
   * the launcher): its heartbeat thread calls that service.
   */
  void StopHostedGame()
  {
    if (gHostedGame) {
      gHostedGame->Stop();
      gHostedGame.reset();
    }
    gHostedJoinPending = false;
    if (std::exchange(gHostedLaunched, false)) {
      scfa::diag::LeaveCrashDialogOut(0);
    }
  }
#endif
  /**
   * A player-hosted game's lobby key in the games list: this, then the master server's id for it.
   */
  using scfa::online::kPlayerGameKey;
  /**
   * A room of the master server in the lists of server games: this and the room's id.
   */
  [[maybe_unused]] constexpr const char* kRoomKey = "room/";
  /**
   * The game this player hosts, joined over the loopback address.
   */
  [[maybe_unused]] constexpr const char* kOwnGameKey = "player/own";

  /**
   * A closing socket can outlive the account that opened it. Keep the one-viewer limit
   * across sign-out and server changes without joining its HTTP or WebSocket work here.
   * Stopped before the end by `ONLINE_JoinThreads`.
   */
  std::future<void> gClosingViewer;

  struct Service
  {
    FafAuth auth{GameEndpoints()};
    FafServerSession lobby{GameLobbySettings()};
    FafChat chat{GameChatSettings()};
    /**
     * FAF's matchmaker queues as `matchmaker_info` gives them (ladder1v1, tmm2v2, ...), by name.
     */
    struct MatchQueue
    {
      std::string name;
      int teamSize = 0;
      int players = 0;                             ///< searching in it now
      std::chrono::steady_clock::time_point popAt; ///< when the queue next makes matches
    };
    std::map<std::string, MatchQueue> queues;
    std::set<std::string> searching;  ///< the queues this player searches in (`search_info`)
    std::string matchmaking = "idle"; ///< idle, searching, found (a match is being made), cancelled
    std::string matchedQueue;
    /**
     * Every match_found since start: the launcher's notices compare it with the last count they saw, as "found"
     * can last less than their half-second poll when game_launch follows at once.
     */
    int matchesFound = 0;
    bool askedQueues = false; ///< matchmaker_info asked for on this lobby connection
    /**
     * The matchmaker party this player is in (FAF lobby server party_service.py): its owner's FAF id ("" when the
     * player is in none, which the lobby counts as a party of one) and its members with the factions each may get.
     */
    struct PartyMember
    {
      std::string id;
      std::vector<std::string> factions;
    };
    std::string partyOwner;
    std::vector<PartyMember> partyMembers;
    /**
     * Invitations to other players' parties: the inviter's FAF id and when it came (the lobby keeps one for a day).
     */
    std::map<std::string, std::chrono::steady_clock::time_point> partyInvites;
    std::string partyNote;     ///< the last thing that happened to the party, for the player ("You were removed ...")
    bool battleEnding = false; ///< a match waits for the launcher's background battle to end (asked once)
    bool lobbyStarted = false;
    bool lobbyPaused = false; ///< disconnected from FAF's lobby by the player, keeping the sign-in token
    /**
     * A failed lobby connection is tried again at this time (unset: no try planned).
     */
    std::chrono::steady_clock::time_point lobbyRetryAt{};
    /**
     * Failed tries in a row; the wait before the next doubles with each, from 5 s to 80 s.
     */
    int lobbyFailures = 0;
    LaunchPlayer me;
    bool haveMe = false;
    /**
     * Every player the lobby told us about (player_info), by login: ratings, country and clan for the game list.
     */
    std::map<std::string, LaunchPlayer> players;
    /**
     * Map nodes keep their address across other inserts and erases. Drop the ID before erasing its player.
     */
    std::map<std::string, const LaunchPlayer*> playersById;

    void ClearPlayers()
    {
      openPlayers.clear();
      ++openPlayerRevision;
      playersById.clear();
      players.clear();
    }

    void UpdatePlayer(
      LaunchPlayer record,
      bool offline
    )
    {
      if (offline) {
        auto found = players.find(record.login);
        if (record.login.empty()) {
          if (const auto byId = playersById.find(record.id); byId != playersById.end()) {
            found = players.find(byId->second->login);
          }
        }
        // A delayed departure may name a login that another account has already taken.
        if (
          found != players.end() && (record.id.empty() || found->second.id.empty() || found->second.id == record.id)
        ) {
          InvalidatePlayer(found->first);
          playersById.erase(found->second.id);
          players.erase(found);
        }
        return;
      }
      if (record.login.empty()) {
        return;
      }
      if (haveMe && (me.id.empty() || record.id.empty() ? record.login == me.login : record.id == me.id)) {
        me = record; // the ratings after a game
      }
      InvalidatePlayer(record.login);
      auto& current = players[record.login];
      if (current.id != record.id) {
        playersById.erase(current.id);
        if (!record.id.empty()) {
          auto& previous = playersById[record.id];
          if (previous) {
            // The same account arrived under a new nickname.
            InvalidatePlayer(previous->login);
            players.erase(previous->login);
          }
          previous = &current;
        }
      }
      current = std::move(record);
    }

    std::set<std::string> openPlayers;
    std::uint64_t openPlayerRevision = 0;

    void InvalidatePlayer(
      const std::string& login
    )
    {
      if (openPlayers.contains(login)) {
        ++openPlayerRevision;
      }
    }

    std::string notice;
    std::string refusal; // why FAF refused the last request to host or join; empty with each new one
    FafSocial social;
    /**
     * The last hand-off of the sign-in page to the browser: "" (none yet), "opening", "opened", or why it failed. A
     * thread of its own writes it, as the shell can take a moment.
     */
    struct PageOpen
    {
      std::mutex lock;
      std::string state;
    };
    std::shared_ptr<PageOpen> pageOpen = std::make_shared<PageOpen>();
    std::string realInit;   ///< the init file the game loaded (/init's, resolved): the game files it has mounted
    std::string returnInit; ///< on a replay's own game files, the init file the game goes back to (kReturnInitArg)

    MatchState match = MatchState::Idle;
    std::string matchMessage;
    GameLaunch launch;
    std::thread iceThread;
    std::atomic<bool> iceReady{false};
    std::string iceJson = "[]";
    bool forceRelay = false;
    /**
     * The match's map, its folder (empty: not known), and the library job getting it while it isn't on this computer
     * (0: none). The game starts once it is here, as FAF's client starts it (GameRunner.startOnlineGame).
     */
    std::string matchMap;
    int mapJob = 0;
    /**
     * The map of the game this player last asked FAF to host, for its game_launch, which may name no map while FAF's
     * game list doesn't have the new game yet. Cleared by a join and once a launch takes it.
     */
    std::string hostedMap;
    /**
     * Map jobs of earlier matches still running when the next match began: polled until they end, so a map that
     * comes is mounted for the games after (and the library forgets the job).
     */
    std::vector<int> oldMapJobs;
    /**
     * Why the match's game couldn't start, as its lobby said it (FafOnline_MatchProblem): the launcher shows it once
     * the match is over, as a failed match.
     */
    std::string matchProblem;
    /**
     * Shared: the game's launcher link holds it weakly, from the native links' thread too
     * (LAUNCHLINK_AttachInProcess).
     */
    std::shared_ptr<GameLink> link;
    std::unique_ptr<ReplayRelay> relay;

    /**
     * The match in the file the way back is found by (PeerReturn.h): written once the game runs, gone at its proper
     * end. In a match the player came back to, the one they came back with.
     */
    std::optional<scfa::online::RunningMatch> remembered;
    std::uint64_t notesSeen = 0;        ///< the link's notes the file holds
    std::vector<std::string> matchArgs; ///< the match's switches, for the file
    std::string seatKeyFile;            ///< /rejoinkeyfile of this match; empty: no way back (net_LauncherRejoin 0)
    bool returning = false;             ///< this match is one the player comes back to, or has come back to
    bool playing = false;               ///< false on the way back, until the player plays the match again
    bool waitRead = false;              ///< `remembered` has the match's kRejoinWaitOption
    bool gameRan = false;               ///< this match's game has loaded or run (GameIsGone)
    std::chrono::steady_clock::time_point aliveNoted;
    std::future<void> matchWrite; ///< the file's last write by KeepMatchAlive, off the game's thread
    /**
     * Why the last try to come back to a match (FAF's number) failed, and whether another one can't help.
     */
    std::string returnFailedUid;
    std::string returnFailedWhy;
    bool returnRefused = false;
    /**
     * The console variables a match with a way back changes, as they were before it.
     */
    std::vector<std::pair<std::int32_t*, std::int32_t>> varsBefore;
    bool autotestReturn = false; ///< SCFA_ONLINE_AUTOTEST=return: comes back to the remembered match by itself
    std::string autotestReturnSaid;

    std::unique_ptr<LiveReplayViewer> liveViewer;
    std::future<void> viewerTokenRead;
    std::chrono::steady_clock::time_point liveDeadline;
    bool liveSessionSeen = false;
    std::vector<std::unique_ptr<ReplayRelay>> finishingRelays; ///< earlier matches', sending their last bytes
    bool endedFromLobby = false;
    /**
     * The match is a game on one of our servers (FafOnline_JoinServer), not a FAF one: no launcher link, nothing to
     * FAF.
     */
    bool serverGame = false;
    std::string serverGameKey; ///< its lobby, <host>/<id>
    /**
     * The match the player is in, or fell out of (online/RunningMatch.h).
     */
    struct MatchMemory
    {
      /**
       * The server game that runs.
       */
      bool seen = false;     ///< its session began, and it was written down when the servers' list can give it back
      bool over = false;     ///< its session said that the game is over
      bool linkLost = false; ///< nothing came from its server lately: the seat waits there, however the session ends
      // The match left behind.
      std::optional<RunningMatch> left; ///< the file's, as read last
      std::chrono::steady_clock::time_point readAt{};
      scfa::online::ServerReturnWatch watch;
      bool returning = false;        ///< the player goes back to it now
      bool answered = false;         ///< the player answered: not asked again while this game runs
      std::set<std::string> givenUp; ///< the keys of the games whose seat the player gave up
    };
    MatchMemory memory;
    std::string fixedToken; ///< SCFA_ONLINE_ACCESS_TOKEN_FILE's, a test hook
    /**
     * A launcher's handoff (`/scfahandoff`, online/LauncherHandoff.h): the player's FAF sign-in comes from it, and the
     * game it asked for runs once (RunHandoff). Null when the game wasn't handed over.
     */
    std::unique_ptr<LauncherHandoff> handoff;
    HandoffIntent handoffIntent;
    /**
     * 0: wait for FAF's lobby; 1: the queues or the game list; 2: asked; 3: a match runs; 4: the game runs; 5: done
     */
    int handoffStep = 0;
    std::chrono::steady_clock::time_point handoffSince;
    /**
     * When the launcher's last token came, in steady-clock seconds: a token lasts an hour, a fresh one is asked
     * for after 45 minutes (Tokens, on any thread).
     */
    std::atomic<std::int64_t> handoffTokenAt{0};
    std::string accountWritten; ///< the name last written to this server's account file
    /**
     * Our control services (ControlServiceAddresses), followed while the player is signed in to FAF.
     */
    std::vector<std::unique_ptr<ControlServiceClient>> controls;
    /**
     * The master server's rooms (RoomServerAddress), followed as long; null without a room server.
     */
    std::unique_ptr<scfa::online::MasterRooms> rooms;
    std::string roomJoined; ///< the room whose lobby or game this player was sent to
    std::string roomLeft;   ///< the open room whose lobby this player left: they aren't sent there again
    /**
     * The player's Discord status (issue #561, UpdateDiscord): null while the player turned it off.
     */
    std::unique_ptr<DiscordPresence> discord;
    std::chrono::steady_clock::time_point discordCheckAt{};
    bool discordShow = true;  ///< options key scfa_discord_status
    bool discordJoins = true; ///< options key scfa_discord_join
    /**
     * The game the player plays (FAF's uid) and since when, in seconds since 1970: Discord counts the time from it.
     */
    std::string discordPlayingUid;
    std::int64_t discordPlayingSince = 0;
    /**
     * FAF games a friend's Join click in Discord asked for, with when, for the launcher's Lua to join through its own
     * Join (FafOnline_TakeDiscordJoin): it asks for a password, puts newer game files in place, restarts on another
     * featured mod.
     */
    std::vector<std::pair<std::string, std::chrono::steady_clock::time_point>> discordJoinGames;

    /**
     * Invites through Steam (UpdateSteam): once a second.
     */
    std::chrono::steady_clock::time_point steamCheckAt{};
    bool steamArgsRead = false; ///< the invite Steam may have started the game with
    /**
     * The password of the game this player last asked to host or join, for the invites to it; for FAF's games and for
     * server games by themselves, as one can be asked for while the other still ends.
     */
    std::string fafPassword;
    std::string serverPassword;
    /**
     * The invite the player accepted in Steam last, for the launcher's Lua to join (FafOnline_TakeSteamJoin).
     */
    struct SteamJoinAsked
    {
      scfa::online::SteamInvite invite;
      std::string friendName;
      std::chrono::steady_clock::time_point came;
      bool late = false; ///< waited too long: the player is told, and joins nothing
    };
    std::optional<SteamJoinAsked> steamJoin;
    bool steamCanInvite = false; ///< friends can be invited to the lobby now, as of the last look

    // SCFA_ONLINE_AUTOTEST (a test hook): host on <map> (host:<map>:<seconds>[:game]), or join the first open game the
    // launcher lists through its Join (join:<seconds>); leave after <seconds> in the lobby or the game, quit after.
    std::string autotestMap;       ///< the map to host; "join" for the join test, "map" for the map test
    std::string autotestMapFolder; ///< map:<folder>: the map a match would get first
    bool autotestMapShown = false; ///< map:<folder>:shown: as a match being prepared
    std::string autotestShown;     ///< the last match message it logged
    bool autotestJoin = false;
    bool autotestServer = false; ///< server:<map>:<seconds>[:game]: Host game on our server, through the dialog
    /**
     * The dialog's place for it: "server" (Client-Server), or "own" (pc:<map>:<seconds>[:game], On my PC)
     */
    std::string autotestPlace = "server";
    bool autotestThenPreview = false; ///< ...:then-preview: a single-player session (the unit preview) after it
    int autotestSeconds = 0;
    bool autotestGame = false; ///< launch the game from FAF's lobby, leave that
    /**
     * 0: host once in the lobby; 1: wait for the match; 2: in FAF's lobby; 5: launched, waiting for the session;
     * 6: in the game; 3: left, waiting to be back; 4: done
     */
    int autotestStep = 0;
    std::chrono::steady_clock::time_point autotestSince;

    Service()
    {
      auth.SetLog(LogLine);
      lobby.SetLog(LogLine);
      chat.SetLog(LogLine);
      std::error_code ignored;
      std::filesystem::create_directories(DataFolder(), ignored);
      auth.SetTokenFile(DataFolder() / CurrentServer().tokenFile);
      LogLine((std::string("server: ") + CurrentServer().title + ", sign-in at " + auth.Endpoints().oauthUrl +
               ", API " + auth.Endpoints().apiUrl + ", lobby through " + GameLobbySettings().userServiceUrl +
               ", token file " + CurrentServer().tokenFile)
                .c_str());
      returnInit = ReturnInit();
      fa::vector<fa::string> init;
      realInit = moho::ONLINE_LoadedInitFile();
      if (!moho::CFG_GetArgOption("/init", 1, &init) || init.empty()) {
        LogLine(
          realInit.empty() ? "no /init, and the data-path script runs no FAF init file"
                           : ("no /init; the data-path script runs " + realInit).c_str()
        );
      }
      if (const std::string file = TestSetting(SCFA_ENV("ONLINE_ACCESS_TOKEN_FILE")); !file.empty()) {
        std::ifstream in(file, std::ios::binary);
        std::getline(in, fixedToken);
        while (!fixedToken.empty() && (fixedToken.back() == '\r' || fixedToken.back() == ' ')) {
          fixedToken.pop_back();
        }
        LogLine(fixedToken.empty() ? "test: SCFA_ONLINE_ACCESS_TOKEN_FILE is empty" : "test: a fixed access token");
      }
      if (
        const std::string test = TestSetting(SCFA_ENV("ONLINE_AUTOTEST"));
        test.starts_with("host:") || test.starts_with("server:") || test.starts_with("pc:")
      ) {
        autotestServer = !test.starts_with("host:");
        autotestPlace = test.starts_with("pc:") ? "own" : "server";
        const std::size_t from = test.find(':') + 1;
        const std::size_t colon = test.find(':', from);
        autotestMap = test.substr(from, colon == std::string::npos ? std::string::npos : colon - from);
        autotestSeconds = colon == std::string::npos ? 30 : std::atoi(test.c_str() + colon + 1);
        autotestThenPreview = test.ends_with(":then-preview");
        autotestGame = test.ends_with(":game") || test.contains(":game:");
        LogLine(("autotest: host on " + autotestMap + (autotestServer ? " (" + autotestPlace + ")" : std::string()) +
                 ", leave the " + (autotestGame ? "game" : "lobby") + " after " + std::to_string(autotestSeconds) +
                 " s")
                  .c_str());
      } else if (test.starts_with("map:")) {
        // map:<folder>[:shown]: what a match does with its map before the game starts (BeginMatchMap), then quit;
        // with :shown as a match being prepared, logging what the launcher shows meanwhile (a map that comes only: a
        // failure would end that match and tell FAF's lobby).
        autotestMap = "map";
        autotestMapFolder = test.substr(4);
        autotestMapShown = autotestMapFolder.ends_with(":shown");
        if (autotestMapShown) {
          autotestMapFolder.resize(autotestMapFolder.size() - 6);
        }
        LogLine(("autotest: get the map " + autotestMapFolder + " as a match does, then quit").c_str());
      } else if (test == "return") {
        autotestReturn = true;
        LogLine("autotest: come back to the remembered match");
      } else if (test.starts_with("join:")) {
        autotestMap = "join";
        autotestJoin = true;
        autotestSeconds = std::atoi(test.c_str() + 5);
        LogLine(("autotest: join the first open game, leave the lobby after " + std::to_string(autotestSeconds) + " s")
                  .c_str());
      }
      StartHandoff();
      if (fixedToken.empty() && !handoff) {
        if (moho::CFG_FafClientMayBeSignedIn()) {
          // FAF's client keeps its own lobby session on this account, and FAF ends the older of two sessions.
          LogLine("started by FAF's client: no automatic sign-in");
        } else {
          auth.Resume(); // a kept sign-in signs in again; without one, nothing goes out
        }
      }
    }

    /**
     * A launcher's handoff from the command line (allowed by the startup check), once.
     */
    void StartHandoff()
    {
      fa::vector<fa::string> args;
      if (!moho::CFG_GetArgOption("/scfahandoff", 2, &args) || args.size() < 2) {
        return;
      }
      const auto port = ParseHandoffAddress(args[0].c_str());
      if (!port) {
        LogLine(("handoff: " + port.error()).c_str());
        return;
      }
      auto taken = std::make_unique<LauncherHandoff>();
      const auto intent = taken->Start(*port, args[1].c_str(), scfa::diag::BuildVersion(), std::chrono::seconds(15));
      if (!intent) {
        LogLine(("handoff: " + intent.error()).c_str());
        handoffStep = 5;
        return;
      }
      handoffIntent = *intent;
      handoffTokenAt = NowSeconds();
      handoff = std::move(taken);
      const char* const kinds[] = {"join", "host", "queue"};
      LogLine((std::string("handoff: the launcher handed over its sign-in, to ") +
               kinds[static_cast<int>(handoffIntent.kind)] + " a game")
                .c_str());
    }

    [[nodiscard]] static std::int64_t NowSeconds()
    {
      return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
    }

    /**
     * The token comes from outside the game's own sign-in: a test hook's file or a launcher's handoff.
     */
    [[nodiscard]] bool OutsideToken() const
    {
      return !fixedToken.empty() || handoff != nullptr;
    }

    [[nodiscard]] bool SignedIn() const
    {
      return OutsideToken() || auth.GetState() == FafAuth::State::LoggedIn;
    }

    [[nodiscard]] std::string CurrentToken() const
    {
      if (!fixedToken.empty()) {
        return fixedToken;
      }
      return handoff ? handoff->Token() : auth.AccessToken();
    }

    /**
     * Token refresh and the initial HTTP handshake can still be running when the user clicks Cancel.
     */
    void CancelLiveViewer()
    {
      if (liveViewer) {
        gClosingViewer = std::async(std::launch::async, [viewer = std::move(liveViewer)]() mutable {
          viewer.reset();
        });
      }
    }

    ~Service()
    {
      // First, as their threads ask Tokens(), which needs members that are gone before these.
      relay.reset();
      finishingRelays.clear();
      CancelLiveViewer();
      if (viewerTokenRead.valid()) {
        viewerTokenRead.wait(); // only Tokens() needs this service, not the subsequent network handshake
      }
#if SCFA_SERVER_MODE
      StopHostedGame();
      DropSeatMeeting();
#endif
      if (gServerRequest) {
        gServerRequest->stop = true;
        if (gServerRequest->worker.joinable()) {
          gServerRequest->worker.join();
        }
        gServerRequest.reset();
      }
      rooms.reset(); // leaves the player's open room
      for (const auto& control : controls) {
        control->Stop();
      }
      if (iceThread.joinable()) {
        iceThread.join();
      }
      chat.Disconnect();
      lobby.SetGameHandler({});
      lobby.Disconnect();
      if (link) {
        if (moho::LAUNCHLINK_GetPtr()) {
          moho::LAUNCHLINK_Shutdown(); // its other end is `link`
        }
        link->Stop();
      }
    }

    /**
     * The access token for a request on a worker thread: refreshed when it is near its end, as the lobby, the
     * control services and the replay relay reconnect long after the sign-in (a token lasts an hour).
     */
    FafServerSession::TokenSource Tokens()
    {
      return [this]() -> std::expected<std::string, std::string> {
        if (!fixedToken.empty()) {
          return fixedToken;
        }
        if (handoff) {
          if (NowSeconds() - handoffTokenAt.load() < 45 * 60) {
            return handoff->Token();
          }
          auto fresh = handoff->FreshToken(std::chrono::seconds(15));
          if (fresh) {
            handoffTokenAt = NowSeconds();
          }
          return fresh ? fresh : std::expected<std::string, std::string>(handoff->Token()); // the old one, at worst
        }
        return auth.FreshAccessToken();
      };
    }
  };

  /**
   * Stopped before the end by `ONLINE_Shutdown`.
   */
  std::unique_ptr<Service> gService;

  Service& TheService()
  {
    if (!gService) {
      gService = std::make_unique<Service>();
    }
    return *gService;
  }

  void Fail(
    Service& s,
    std::string why
  )
  {
    LogLine(why.c_str());
    s.match = MatchState::Failed;
    s.matchMessage = std::move(why);
  }

  void SendGameEnded(
    Service& s
  )
  {
    s.lobby.EndGame();
  }

  /**
   * FAF's lobby reads its switches when it loads (lobby.lua's argv), so each game loads it and what holds it again.
   */
  void ForgetLobbyModules(
    LuaPlus::LuaState* const state
  )
  {
    (void)moho::SCR_LuaDoString("import('/scfa/modules/lua/ui/lobby/reload.lua').ForgetLobby()", state);
  }

  /**
   * The match lets a player who fell out of it come back, when every player's game does. Announcing what a game
   * supports also turns the shared saves on (net_SessionSave): those stay as the player has them without this.
   */
  void OpenWayBack(
    Service& s
  )
  {
    if (!s.varsBefore.empty()) {
      return;
    }
    const auto set = [&s](std::int32_t& variable, const std::int32_t value) {
      s.varsBefore.emplace_back(&variable, variable);
      variable = value;
    };
    if (moho::net_PeerFeatures == 0) {
      set(moho::net_SessionSave, 0);
    }
    set(moho::net_PeerFeatures, 1);
    set(moho::net_RejoinAccept, 1);
  }

  /**
   * The PC's speed test doesn't run while the player comes back: the match waits, and counts the seconds.
   */
  void HoldSpeedTest(
    const bool hold
  )
  {
    if (moho::gHoldBackgroundSim != nullptr) {
      moho::gHoldBackgroundSim(hold);
    }
  }

  void CloseWayBack(
    Service& s
  )
  {
    if (s.returning) {
      HoldSpeedTest(false);
    }
    for (const auto& [variable, before] : s.varsBefore) {
      *variable = before;
    }
    s.varsBefore.clear();
    s.seatKeyFile.clear();
    s.matchArgs.clear();
    s.returning = false;
    s.playing = false;
    s.waitRead = false;
    s.gameRan = false;
    s.remembered.reset();
  }

  /**
   * Seconds since 1970.
   */
  std::int64_t UnixNow()
  {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
  }

  /**
   * The file is not being written any more: a write that ends later would undo what comes next.
   */
  void WaitForMatchWrite(
    Service& s
  )
  {
    if (s.matchWrite.valid()) {
      s.matchWrite.wait();
    }
  }

  /**
   * The match ended as matches do: nothing is left to come back to.
   */
  void ForgetMatch(
    Service& s
  )
  {
    WaitForMatchWrite(s);
    if (s.remembered) {
      scfa::online::ForgetRunningMatch(moho::PEERRETURN_MatchFile());
      s.remembered.reset();
      LogLine(("match " + s.launch.uid + ": over, no way back is kept").c_str());
    }
    if (!s.seatKeyFile.empty()) {
      std::error_code ignored;
      std::filesystem::remove(moho::PathFromUtf8(s.seatKeyFile), ignored);
    }
  }

  /**
   * Each frame of a remembered match: the file says that the player still plays, every few seconds, so that a start
   * after a crash knows how long the player is away. On the way back that begins once the player has caught up.
   */
  void KeepMatchAlive(
    Service& s
  )
  {
    constexpr std::chrono::seconds kAliveEvery{5};
    if (!s.remembered) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    bool write = now - s.aliveNoted >= kAliveEvery;
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (!s.playing) {
      moho::ISTIDriver* const driver = moho::WLD_GetDriver();
      moho::CClientManagerImpl* const clients = driver != nullptr ? driver->GetClientManager() : nullptr;
      if (session == nullptr || clients == nullptr || clients->RejoinCatchingUp()) {
        return;
      }
      scfa::online::EndAbsence(*s.remembered, UnixNow());
      s.playing = true;
      write = true;
      LogLine(("match " + s.launch.uid + ": playing again, away for " + std::to_string(s.remembered->awayUsed) +
               " of " + std::to_string(s.remembered->waitLimit) + " s in all")
                .c_str());
    }
    if (!s.waitRead && session != nullptr) {
      s.remembered->waitLimit = moho::SESSION_RejoinWaitSeconds(*session);
      s.waitRead = true;
      write = true;
    }
    if (
      !write || (s.matchWrite.valid() && s.matchWrite.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    ) {
      return;
    }
    s.aliveNoted = now;
    s.remembered->aliveUnix = UnixNow();
    s.matchWrite = std::async(std::launch::async, [file = moho::PEERRETURN_MatchFile(), match = *s.remembered]() {
      (void)scfa::online::SaveRunningMatch(file, match); // the next one follows in seconds
    });
  }

  /**
   * Each frame of a match: the file for the way back follows what the game's link has heard, from the start on.
   */
  void RememberMatch(
    Service& s
  )
  {
    if (s.match != MatchState::Running || s.serverGame || !s.link || s.seatKeyFile.empty()) {
      return;
    }
    const std::uint64_t revision = s.link->NotesRevision();
    if (moho::SIMULATE_PlaysMatch()) {
      // The program takes nobody back the way a player's own game does, and starts a crashed window again itself.
      s.notesSeen = revision;
      if (s.remembered) {
        ForgetMatch(s);
      }
      return;
    }
    if (revision == s.notesSeen) {
      KeepMatchAlive(s);
      return;
    }
    s.notesSeen = revision;
    const scfa::online::GameLinkNotes notes = s.link->Notes();
    if (notes.over) {
      ForgetMatch(s);
      return;
    }
    if (!notes.launched) {
      return;
    }
    if (!s.remembered) {
      scfa::online::RunningMatch match;
      match.kind = scfa::online::RunningMatch::Kind::Peers;
      match.key = s.launch.uid;
      match.account = s.haveMe ? s.me.id : s.lobby.PlayerId();
      match.login = s.haveMe ? s.me.login : s.auth.UserName();
      match.map = s.matchMap;
      for (const FafGame& game : s.lobby.Games()) {
        if (game.uid == s.launch.uid) {
          match.title = game.title;
          match.map = game.mapname; // the host may have changed it in the lobby
        }
      }
      match.startedUnix = UnixNow();
      match.aliveUnix = match.startedUnix;
      match.featuredMod = s.launch.featuredMod;
      match.keyFile = s.seatKeyFile;
      match.args = s.matchArgs;
      s.remembered = std::move(match);
    }
    s.remembered->source = notes.source;
    s.remembered->peers = notes.peers;
    WaitForMatchWrite(s);
    if (const auto saved = scfa::online::SaveRunningMatch(moho::PEERRETURN_MatchFile(), *s.remembered); !saved) {
      LogLine(("match " + s.launch.uid + ": the way back isn't kept: " + saved.error()).c_str());
      return;
    }
    LogLine(("match " + s.launch.uid + ": the way back is kept" +
             (s.remembered->CanReturn() ? " (seat " + std::to_string(s.remembered->source) + ", players " +
                  scfa::online::ReturnPeers(*s.remembered) + ")"
                                        : std::string(", not open yet")))
              .c_str());
  }

  /**
   * The way back ended before the player was in the match again. FAF hears of it only when it is `forGood`: told that
   * the game ended, it takes the player out of the match, and until then it lets them into no other one.
   */
  void AbortReturn(
    Service& s,
    std::string why,
    const bool forGood
  )
  {
    s.lobby.SetGameHandler({});
    moho::REJOIN_CancelSetup();
    const bool screenUp = moho::LAUNCHLINK_GetPtr() != nullptr;
    if (screenUp) {
      moho::LAUNCHLINK_Shutdown();
    }
    moho::CFG_ClearLaunchArgs();
    if (s.link) {
      s.link->Stop();
      s.link.reset();
    }
    if (s.relay) {
      s.relay->Stop();
      s.relay.reset();
    }
    WaitForMatchWrite(s);
    scfa::online::LetRunningMatchGo(moho::PEERRETURN_MatchFile()); // the way back stays open
    CloseWayBack(s);
    if (forGood && s.lobby.RestoredGame() == s.launch.uid) {
      SendGameEnded(s);
    }
    s.returnFailedUid = s.launch.uid;
    s.returnFailedWhy = why;
    s.returnRefused = forGood;
    Fail(s, "You couldn't get back into the match: " + why);
    if (screenUp) {
      (void)moho::UI_StartFrontEnd();
    }
  }

  /**
   * A start that failed half way: everything it began goes, and FAF hears the game is over for this player.
   */
  void AbortMatch(
    Service& s,
    std::string why
  )
  {
    if (s.returning) {
      AbortReturn(s, std::move(why), false);
      return;
    }
    ForgetMatch(s);
    CloseWayBack(s);
    s.lobby.SetGameHandler({});
    if (moho::LAUNCHLINK_GetPtr()) {
      moho::LAUNCHLINK_Shutdown();
    }
    moho::CFG_ClearLaunchArgs();
    if (s.link) {
      s.link->Stop();
      s.link.reset();
    }
    if (s.relay) {
      s.relay->Stop();
      s.relay.reset();
    }
    SendGameEnded(s);
    Fail(s, std::move(why));
  }

  /**
   * A size for the player: 820 KB, 12.4 MB.
   */
  std::string MapBytes(
    const std::uint64_t bytes
  )
  {
    char text[32];
    if (bytes >= 1024u * 1024u) {
      (void)std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
      (void)std::snprintf(text, sizeof(text), "%llu KB", static_cast<unsigned long long>(bytes / 1024u));
    }
    return text;
  }

  /**
   * The match's map couldn't be had (`why`). A matchmaker game ends with the reason: it can't start without the map,
   * and its other players wait for this one.
   */
  bool MapNotHad(
    Service& s,
    const std::string& why
  )
  {
    if (s.match != MatchState::Preparing || s.serverGame) {
      LogLine(why.c_str()); // the match is over already (or none: the map test)
      return false;
    }
    if (s.launch.gameType == "matchmaker" || s.returning) {
      AbortMatch(s, why);
      return false;
    }
    LogLine((why + " The game starts without it; its lobby shows the map as missing.").c_str());
    s.matchMessage = "Preparing the game";
    return true;
  }

  /**
   * What the last game or refusal left is over once FAF is asked again: the next refusal is about this request.
   */
  void ForgetLastAnswer(
    Service& s
  )
  {
    s.refusal.clear();
    if (s.match == MatchState::Failed) {
      s.match = MatchState::Idle;
      s.matchMessage.clear();
    }
  }

  /**
   * Asks FAF to host `request`, keeping its map for the game_launch that follows; `steam`: its links go over Steam.
   */
  std::expected<void, std::string> HostOnFaf(
    Service& s,
    const FafHostRequest& request,
    const bool steam = false
  )
  {
    ForgetLastAnswer(s);
    moho::NETLINK_HostOnSteam(steam);
    auto sent = s.lobby.HostGame(request);
    s.hostedMap = sent ? request.mapname : std::string();
    s.fafPassword = request.password;
    return sent;
  }

  /**
   * Asks FAF to join game `uid`: the launch that follows is that game's, not one this player hosted.
   */
  std::expected<void, std::string> JoinOnFaf(
    Service& s,
    const std::string& uid,
    const std::string& password
  )
  {
    ForgetLastAnswer(s);
    moho::NETLINK_HostOnSteam(false);
    s.hostedMap.clear();
    s.fafPassword = password;
    return s.lobby.JoinGame(uid, password);
  }

  /**
   * game_launch, its map: the game starts only once the map is on this computer, as FAF's client starts it
   * (GameRunner.startOnlineGame, MapService.downloadIfNecessary).
   */
  bool BeginMatchMap(
    Service& s
  )
  {
    s.matchMap = s.launch.mapName;
    if (s.matchMap.empty()) {
      for (const FafGame& game : s.lobby.Games()) {
        if (game.uid == s.launch.uid) {
          s.matchMap = game.mapname;
          break;
        }
      }
    }
    // Added in our engine implementation: a game this player just hosted is often not in FAF's list yet; its map is
    // the one the host asked for.
    if (s.matchMap.empty()) {
      s.matchMap = s.hostedMap;
    }
    s.hostedMap.clear();
    if (s.mapJob != 0) {
      s.oldMapJobs.push_back(s.mapJob); // a cancelled match's map, still coming
    }
    s.mapJob = 0;
    if (s.matchMap.empty()) {
      LogLine(("match " + s.launch.uid + ": its map isn't named; the game's lobby gets it from the host").c_str());
      return true;
    }
    if (moho::LIBRARY_HasMap(s.matchMap)) {
      LogLine(("match " + s.launch.uid + ": the map " + s.matchMap + " is on this computer").c_str());
      return true;
    }
    const auto job = moho::LIBRARY_FetchMap(s.matchMap);
    if (!job) {
      return MapNotHad(
        s, "The map " + s.matchMap + " isn't on this computer and can't be downloaded: " + job.error() + "."
      );
    }
    s.mapJob = *job;
    s.matchMessage = "Getting the map " + s.matchMap;
    LogLine(
      ("match " + s.launch.uid + ": the map " + s.matchMap + " isn't on this computer; getting it first").c_str()
    );
    return true;
  }

  /**
   * On the main thread, each frame: the match map's download or making. True once the map is here (or nothing waits for
   * it). While the match prepares its message says how far it is; a map that doesn't come goes to MapNotHad.
   */
  bool PollMatchMap(
    Service& s
  )
  {
    std::erase_if(s.oldMapJobs, [](const int id) {
      const moho::LibraryJobState old = moho::LIBRARY_PollJob(id);
      return old.done || old.failed;
    });
    if (s.mapJob == 0) {
      return true;
    }
    const moho::LibraryJobState job = moho::LIBRARY_PollJob(s.mapJob);
    const bool preparing = s.match == MatchState::Preparing && !s.serverGame;
    const bool generated = Lower(s.matchMap).rfind("neroxis_map_generator_", 0) == 0;
    if (job.failed) {
      s.mapJob = 0;
      return MapNotHad(
        s,
        "The map " + s.matchMap + " was not " + (generated ? "made" : "downloaded") + ": " +
          (job.message.empty() ? std::string("no reason given") : job.message) + "."
      );
    }
    if (!job.done) {
      if (preparing) {
        std::string text;
        // A generated map's job says its step: the generator's download, Java's (once, when the computer has none),
        // then the making.
        if (
          generated && (job.step == "making" || (job.step.empty() && (job.total == 0 || job.received >= job.total)))
        ) {
          text = "Making the generated map " + s.matchMap + " with FAF's map generator (up to a few minutes)";
        } else if (generated && job.step == "java") {
          text = "Downloading Java for FAF's map generator (once)";
          if (job.total > 0) {
            text += ": " + std::to_string(std::min<std::uint64_t>(99u, job.received * 100u / job.total)) + " % (" +
              MapBytes(job.received) + " of " + MapBytes(job.total) + ")";
          }
        } else {
          text = (generated ? "Downloading FAF's map generator for " : "Downloading the map ") + s.matchMap;
          if (job.total > 0) {
            text += ": " + std::to_string(std::min<std::uint64_t>(99u, job.received * 100u / job.total)) + " % (" +
              MapBytes(job.received) + " of " + MapBytes(job.total) + ")";
          } else if (job.received > 0) {
            text += ": " + MapBytes(job.received);
          }
        }
        if (!job.waiting.empty()) {
          text += "; waiting: " + job.waiting;
        }
        s.matchMessage = std::move(text);
      }
      return false;
    }
    s.mapJob = 0;
    if (!moho::LIBRARY_HasMap(s.matchMap)) {
      // The vault's archive held another folder than the one the game asks for: the game would still miss it.
      return MapNotHad(
        s,
        "The map " + s.matchMap + " was " + (generated ? "made" : "downloaded") + " as " + job.message +
          ", and the game still has no " + s.matchMap + "."
      );
    }
    LogLine(("the map " + s.matchMap + " is here").c_str());
    if (preparing) {
      s.matchMessage = "Preparing the game";
    }
    return true;
  }

  /**
   * Gets the match's ICE servers, off this thread: iceReady says when.
   */
  void AskIceServers(
    Service& s
  )
  {
    s.iceReady = false;
    if (s.iceThread.joinable()) {
      s.iceThread.join();
    }
    // Each match asks for its own session; a failed ask must not hand over the last match's TURN servers.
    s.iceJson = "[]";
    s.forceRelay = false;
    s.iceThread = std::thread([&s, uid = s.launch.uid] {
      // A fresh access token for the API (it lasts an hour), then the game's ICE session (CoturnService.java).
      const auto token = s.Tokens()();
      platform::http::Call call;
      call.url = s.auth.Endpoints().apiUrl + "/ice/session/game/" + uid;
      call.headers = "Accept: application/json\r\nAuthorization: Bearer " + (token ? *token : std::string()) + "\r\n";
      long status = 0;
      std::string body;
      if (const auto sent = platform::http::Request(call, status, body); sent && status == 200) {
        if (const auto session = ParseJson(body)) {
          s.iceJson = body; // the game takes the session object as it is (docs/network/LAUNCHER_NATIVE_NETWORK.md)
          s.forceRelay = session->Bool("forceRelay");
        }
      } else {
        LogLine(
          ("no ICE session for game " + uid + " (" + std::to_string(status) + "); the game links without TURN").c_str()
        );
      }
      s.iceReady = true;
    });
  }

  /**
   * game_launch: the game's files must be the ones this process has mounted; then its ICE servers, off this thread.
   */
  void BeginLaunch(
    Service& s,
    const JsonNode& message
  )
  {
    if (s.match == MatchState::Preparing || s.match == MatchState::Running || s.match == MatchState::Ending) {
      LogLine("a game_launch while a match runs; ignored");
      return;
    }
    s.launch = ReadGameLaunch(message);
    if (s.launch.initMode != 0) {
      moho::NETLINK_HostOnSteam(false); // a match: not the game this player asked FAF to host, if FAF refused that one
    }
    const std::string wanted = "init_" + s.launch.featuredMod + ".lua";
    if (!s.realInit.empty() && Lower(moho::PathToUtf8(moho::PathFromUtf8(s.realInit).filename())) != Lower(wanted)) {
      // Swapping the mounted game files inside a running game is WP8; until then the game starts again on them.
      Fail(
        s,
        "This game uses FAF's " + s.launch.featuredMod + " files. Start the game with /init " + wanted + " to join it."
      );
      SendGameEnded(s);
      return;
    }
    s.match = MatchState::Preparing;
    s.matchMessage = "Preparing the game";
    s.matchProblem.clear();
    if (!BeginMatchMap(s)) {
      return;
    }
    AskIceServers(s);
  }

  /**
   * Where the game's messages go: FAF's lobby.
   */
  GameLink::ToLobby MessagesToLobby(
    Service& s
  )
  {
    return [&s](const JsonNode& message) {
      (void)s.lobby.Send(message);
    };
  }

  GameLink::ToGame MessagesToGame()
  {
    return [](const scfa::online::link::LinkMessage& message) {
      fa::vector<moho::SNetCommandArg> args;
      for (const scfa::online::link::LinkArg& arg : message.args) {
        if (arg.kind == scfa::online::link::LinkArg::Kind::Int) {
          args.push_back(moho::SNetCommandArg(arg.number));
        } else {
          args.push_back(moho::SNetCommandArg(fa::string(arg.text.c_str(), arg.text.size())));
        }
      }
      moho::LAUNCHLINK_FromLauncher(message.command.c_str(), args);
    };
  }

  /**
   * The lobby's messages for the game go to the match's link from now on.
   */
  void TakeLobbyGameMessages(
    Service& s
  )
  {
    s.lobby.SetGameHandler([weak = std::weak_ptr<GameLink>(s.link)](const JsonNode& message) {
      if (const std::shared_ptr<GameLink> game = weak.lock()) {
        game->FromLobby(message); // the lobby's thread: the match may have ended meanwhile
      }
    });
  }

  /**
   * The relay of the match's replay to FAF; its port for the game's /savereplay, 0 without one.
   */
  std::uint16_t StartReplayRelay(
    Service& s
  )
  {
    ReplayRelaySettings relaySettings;
    const FafServerSessionSettings lobbySettings = GameLobbySettings(); // the chosen server's
    relaySettings.userServiceUrl = lobbySettings.userServiceUrl;
    relaySettings.reachAt = lobbySettings.reachAt;
    s.relay = std::make_unique<ReplayRelay>(relaySettings);
    s.relay->SetLog(LogLine);
    if (OnFafMainLobby()) {
      moho::kept::Game match;
      match.uid = s.launch.uid;
      match.login = s.haveMe ? s.me.login : s.auth.UserName();
      match.featuredMod = s.launch.featuredMod;
      s.relay->SetKeep([watched = s.lobby.Watch(s.launch.uid),
                        folder = moho::NativeFolder(moho::USER_GetReplayDir().c_str()) / "FAF",
                        match](const std::string_view recording, const bool whole) {
        moho::kept::Game game = match;
        game.whole = whole;
        game.listed = watched->Get();
        const auto file = moho::kept::Keep(folder, game, recording);
        const std::string what = file ? ": its replay is " + moho::PathToUtf8(*file)
                                      : ": its replay wasn't kept on this computer: " + file.error();
        LogLine(("match " + game.uid + what).c_str());
      });
    }
    const auto replayPort = s.relay->Listen();
    if (replayPort) {
      s.relay->Start(s.Tokens());
    }
    return replayPort ? *replayPort : std::uint16_t{0};
  }

  /**
   * The game's launcher link, with this launcher as its other end in this process (no socket).
   */
  std::expected<void, std::string> AttachGameLink(
    Service& s
  )
  {
    try {
      moho::LAUNCHLINK_AttachInProcess(
        [weak = std::weak_ptr<GameLink>(s.link)](const char* const name, const fa::vector<moho::SNetCommandArg>& args) {
        scfa::online::link::LinkMessage message;
        message.command = name != nullptr ? name : "";
        for (const moho::SNetCommandArg& arg : args) {
          if (arg.mType == moho::SNetCommandArg::NETARG_Num) {
            message.args.push_back(scfa::online::link::LinkArg::Int(arg.mNum));
          } else {
            message.args.push_back(scfa::online::link::LinkArg::Str(std::string(arg.mStr.c_str(), arg.mStr.size())));
          }
        }
        if (const std::shared_ptr<GameLink> game = weak.lock()) {
          game->FromGame(message); // gone: the match ended while this message was on its way
        }
      }
      );
    } catch (const std::exception& exception) {
      return std::unexpected(std::string("the game's launcher link: ") + exception.what());
    }
    return {};
  }

  /**
   * On the main thread: the match's switches, its launcher link side and replay relay, then FAF's launcher link lobby.
   */
  void StartMatch(
    Service& s
  )
  {
    s.link = std::make_shared<GameLink>();
    s.link->SetLog(LogLine);
    GameLinkSettings link;
    link.login = s.haveMe ? s.me.login : s.auth.UserName();
    link.playerId = s.haveMe ? platform::ReadInt(s.me.id.c_str()) : 0;
    link.initMode = s.launch.initMode;
    link.iceServersJson = s.iceJson;
    s.link->Start(link, MessagesToLobby(s), MessagesToGame());
    TakeLobbyGameMessages(s);

    CloseWayBack(s);
    s.notesSeen = 0;
    if (moho::net_LauncherRejoin != 0) {
      const std::filesystem::path folder = DataFolder();
      const std::filesystem::path key = scfa::online::SeatKeyFile(folder, s.launch.uid, std::to_string(link.playerId));
      scfa::online::DropOldSeatKeys(folder, key);
      s.seatKeyFile = moho::PathToUtf8(key);
      OpenWayBack(s);
    }

    LaunchLocal local;
    local.replayPort = StartReplayRelay(s);
    local.initFile = s.realInit;
    local.forceRelay = s.forceRelay;
    local.seatKeyFile = s.seatKeyFile;
    s.matchArgs = BuildLaunchArgs(s.launch, s.haveMe ? &s.me : nullptr, local);
    s.playing = true;
    moho::CFG_SetLaunchArgs(s.matchArgs);

    if (const auto attached = AttachGameLink(s); !attached) {
      AbortMatch(s, attached.error());
      return;
    }
    LuaPlus::LuaState* const state = moho::USER_GetLuaState();
    moho::IUIManager* const ui = moho::UI_GetManager();
    if (state == nullptr || ui == nullptr || !ui->SetNewLuaState(state)) {
      AbortMatch(s, "the UI couldn't take the lobby");
      return;
    }
    ForgetLobbyModules(state);
    if (!moho::SCR_LuaDoString("import('/lua/multiplayer/gpgnet.lua').CreateUI()", state)) {
      AbortMatch(s, "FAF's lobby didn't start");
      return;
    }
    s.match = MatchState::Running;
    s.matchMessage = "In the game";
    LogLine(("match " + s.launch.uid + " started in this process").c_str());
  }

  /**
   * On the main thread: into the running match again. The game asks the other players' games for its seat
   * (REJOIN_BeginSetup); the program's frame starts the session once they have sent it (REJOIN_PollSetup).
   */
  void StartReturn(
    Service& s
  )
  {
    const scfa::online::RunningMatch match = *s.remembered;
    scfa::online::ReturnLocal local;
    local.replayPort = StartReplayRelay(s);
    local.forceRelay = s.forceRelay;
    s.matchArgs = scfa::online::BuildReturnArgs(match, local);
    moho::CFG_SetLaunchArgs(s.matchArgs);
    OpenWayBack(s);
    if (const auto attached = AttachGameLink(s); !attached) {
      AbortReturn(s, attached.error(), false);
      return;
    }
    s.link->SendReturn(match, s.iceJson);
    const auto begun = moho::REJOIN_BeginSetup(scfa::online::ReturnPeers(match).c_str(), match.source, 0);
    if (!begun) {
      AbortReturn(s, begun.error().c_str(), false);
      return;
    }
    (void)moho::UI_StartRejoinScreen();
    s.match = MatchState::Running;
    s.matchMessage = "Coming back to the match";
    LogLine(("match " + match.key + ": asking the other players for seat " + std::to_string(match.source)).c_str());
  }

  /**
   * The server game's session is gone. A player who left it, or saw its end, has no seat to come back to; one whose
   * link was cut has, so that match stays on file: shown, not asked about.
   */
  void CloseServerMatch(
    Service& s
  )
  {
    if (s.memory.seen && !s.memory.over) {
      const std::filesystem::path file = moho::PEERRETURN_MatchFile();
      if (s.memory.linkLost) {
        PutRunningMatch(file);
        LetRunningMatchGo(file);
      } else {
        ForgetRunningMatch(file);
      }
    }
    s.memory.seen = false;
    s.memory.left.reset();
    s.memory.readAt = {};
  }

  /**
   * On the main thread, once no session runs: the match's pieces go, and the launcher opens again.
   */
  void FinishMatch(
    Service& s
  )
  {
    if (s.serverGame) {
      // A game on our server: its lobby task and channel go; FAF never heard of it.
#if SCFA_SERVER_MODE
      moho::SERVERROOM_End();
#endif
      moho::CFG_ClearLaunchArgs();
      s.serverGame = false;
      s.match = MatchState::Idle;
      s.matchMessage.clear();
      if (const bool cut = s.memory.seen && s.memory.linkLost; gServerRequest && !cut) {
        const std::lock_guard<std::mutex> lock(gServerRequest->lock);
        if (gServerRequest->lobbyKey == s.serverGameKey) {
          gServerRequest->left = true;
        }
      }
      CloseServerMatch(s);
      LogLine(("server game " + s.serverGameKey + " ended; back to the launcher").c_str());
      if (s.endedFromLobby) {
        (void)moho::UI_StartFrontEnd();
      } else {
        moho::CON_Execute("ren_Oblivion false");
        moho::CON_Execute("ren_Ui true");
      }
      return;
    }
    ForgetMatch(s);
    CloseWayBack(s);
    s.lobby.SetGameHandler({});
    SendGameEnded(s);
    moho::LAUNCHLINK_Shutdown();
    moho::CFG_ClearLaunchArgs();
    if (s.link) {
      s.link->Stop();
      s.link.reset();
    }
    if (s.relay) {
      s.relay->GameEnded();
      s.finishingRelays.push_back(std::move(s.relay)); // its last bytes go out while the launcher runs
    }
    s.match = MatchState::Idle;
    s.matchMessage.clear();
    if (!s.matchProblem.empty()) {
      // The game didn't start (its lobby said why): the launcher says so instead of nothing.
      s.match = MatchState::Failed;
      s.matchMessage = std::move(s.matchProblem);
      s.matchProblem.clear();
    }
    LogLine(("match " + s.launch.uid + " ended; back to the launcher").c_str());
    if (s.endedFromLobby) {
      (void)moho::UI_StartFrontEnd(); // after a game the session's end opened the front end already
    } else {
      // FAF's way out of a game (EscapeHandler.SafeQuit: the score screen, the game menu) stops drawing the world and
      // the UI before it quits, as the process ends there; here the launcher comes next, so both draw again (their
      // defaults).
      moho::CON_Execute("ren_Oblivion false");
      moho::CON_Execute("ren_Ui true");
    }
  }

  /**
   * The player leaves the lobby of a match before its game: it closes, and the next poll ends the match (FinishMatch).
   */
  void LeaveMatchLobby(
    Service& s
  )
  {
    s.match = MatchState::Ending;
    s.endedFromLobby = true;
    if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
      (void)moho::SCR_LuaDoString("import('/scfa/modules/lua/ui/lobby/reload.lua').LeaveLobby()", state);
    }
  }

  /**
   * FAF gave up on the match: it gives the host a minute to open the game's lobby and every player a minute and some to
   * join it (ladder_service.py launch_match), and the other players' clients leave at once. So does this one, unless
   * its game has begun.
   */
  void CancelMatch(
    Service& s,
    const JsonNode& message
  )
  {
    if (s.serverGame || s.returning || !scfa::online::CancelsLaunch(message, s.launch)) {
      return;
    }
    if (s.match == MatchState::Preparing) {
      AbortMatch(s, "FAF cancelled the match before this game was ready (a player didn't get into it in time).");
    } else if (s.match == MatchState::Running) {
      if (moho::WLD_GetActiveSession() != nullptr || moho::WLD_GetFrameAction() != moho::EWldFrameAction::Inactive) {
        LogLine(("match " + s.launch.uid + ": cancelled by FAF, but its game has begun; it goes on").c_str());
        return;
      }
      LogLine(("match " + s.launch.uid + ": cancelled by FAF; leaving its lobby").c_str());
      s.matchProblem = "FAF cancelled the match: not every player got into it.";
      LeaveMatchLobby(s);
    }
  }

  /**
   * A FAF match whose game ended by another way than the launcher's exit (the console's quit, a load that failed) ends
   * here too: its switches and its file must not reach the next game of this process.
   */
  void NoticeGameGone(
    Service& s
  )
  {
    if (s.match != MatchState::Running || s.serverGame) {
      return;
    }
    const bool runs =
      moho::WLD_GetActiveSession() != nullptr || moho::WLD_GetFrameAction() != moho::EWldFrameAction::Inactive;
    if (!scfa::online::GameIsGone(s.gameRan, runs)) {
      return;
    }
    LogLine(("match " + s.launch.uid + ": its game is gone without the launcher's exit").c_str());
    if (s.returning && !s.playing) {
      AbortReturn(s, "your game ended before you had caught up.", false);
      return;
    }
    s.endedFromLobby = false;
    FinishMatch(s);
  }

  /**
   * SCFA_ONLINE_AUTOTEST=return (a test hook): takes the way back as the launcher's button does, once it is open.
   */
  void PollReturnTest(
    Service& s
  )
  {
    if (!s.autotestReturn || s.lobby.GetState() != FafServerSession::State::SignedIn || !s.lobby.AllGamesKnown()) {
      return;
    }
    const auto match = scfa::online::LoadRunningMatch(moho::PEERRETURN_MatchFile());
    if (!match) {
      return;
    }
    const moho::SReturnState state = moho::PEERRETURN_State(*match);
    const char* const names[] = {"none", "waiting", "returning", "ended", "refused"};
    std::string text = std::string(names[static_cast<int>(state.stage)]) + (state.why.empty() ? "" : ": " + state.why);
    if (text != s.autotestReturnSaid) {
      LogLine(("autotest: " + std::to_string(static_cast<int>(state.secondsLeft)) + " s left").c_str());
      LogLine(("autotest: match " + match->key + " " + text).c_str());
      s.autotestReturnSaid = std::move(text);
    }
    if (
      state.stage == moho::SReturnState::EStage::Waiting && s.returnFailedUid.empty() && s.match == MatchState::Idle
    ) {
      const auto begun = moho::PEERRETURN_Begin(*match);
      LogLine(begun ? "autotest: coming back" : ("autotest: can't come back: " + begun.error()).c_str());
      s.autotestReturn = begun.has_value();
    }
  }

  // --- Lua ---------------------------------------------------------------------------------------------------------

  void SetField(
    lua_State* const L,
    const char* const key,
    const std::string& value
  )
  {
    lua_pushstring(L, key);
    lua_pushstring(L, value.c_str());
    lua_rawset(L, -3);
  }

  void SetField(
    lua_State* const L,
    const char* const key,
    const double value
  )
  {
    lua_pushstring(L, key);
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_rawset(L, -3);
  }

  void SetBool(
    lua_State* const L,
    const char* const key,
    const bool value
  )
  {
    lua_pushstring(L, key);
    lua_pushboolean(L, value ? 1 : 0);
    lua_rawset(L, -3);
  }

  std::string TableString(
    lua_State* const L,
    const int table,
    const char* const key
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    const char* const text = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
    std::string out = text != nullptr ? text : "";
    lua_pop(L, 1);
    return out;
  }

  std::optional<double> TableNumber(
    lua_State* const L,
    const int table,
    const char* const key
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    std::optional<double> out;
    if (lua_isnumber(L, -1)) {
      out = static_cast<double>(lua_tonumber(L, -1));
    }
    lua_pop(L, 1);
    return out;
  }

  bool TableBool(
    lua_State* const L,
    const int table,
    const char* const key
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    const bool out = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return out;
  }

  /**
   * The featured mod whose files this process has mounted (`/init init_<mod>.lua`); empty when it wasn't started on
   * one of FAF's init files.
   */
  std::string LoadedFeaturedMod(
    const Service& s
  )
  {
    const std::string name = Lower(moho::PathToUtf8(moho::PathFromUtf8(s.realInit).filename()));
    if (!name.starts_with("init_") || !name.ends_with(".lua") || name.size() <= 9) {
      // A launcher's handoff says whose files it readied when the init file's name doesn't (FAF's client: init.lua).
      return s.handoff ? Lower(s.handoffIntent.files) : std::string();
    }
    return name.substr(5, name.size() - 9);
  }

  /**
   * Host and join only on the featured mod already loaded: another one needs the game's files swapped (WP8), and
   * until then a game on it would start on the wrong files.
   */
  std::expected<void, std::string> CheckFeaturedMod(
    const Service& s,
    const std::string& featuredMod
  )
  {
    const std::string loaded = LoadedFeaturedMod(s);
    if (loaded.empty()) {
      return std::unexpected(std::string("this game wasn't started on FAF's game files (/init init_faf.lua)"));
    }
    if (!featuredMod.empty() && Lower(featuredMod) != loaded) {
      return std::unexpected(
        "this needs FAF's " + featuredMod + " files; the game runs " + loaded +
        " (the launcher starts the game again on them)"
      );
    }
    return {};
  }

  const char* AuthStateName(
    const FafAuth::State state
  )
  {
    switch (state) {
    case FafAuth::State::LoggedOut:
      return "signedout";
    case FafAuth::State::Working:
      return "working";
    case FafAuth::State::WaitingForApproval:
      return "waiting";
    case FafAuth::State::LoggedIn:
      return "signedin";
    }
    return "signedout";
  }

  const char* LobbyStateName(
    const FafServerSession::State state
  )
  {
    switch (state) {
    case FafServerSession::State::Disconnected:
      return "off";
    case FafServerSession::State::Connecting:
      return "connecting";
    case FafServerSession::State::SignedIn:
      return "signedin";
    case FafServerSession::State::Failed:
      return "failed";
    }
    return "off";
  }

  const char* ControlStateName(ControlServiceClient::State state);

  /**
   * The master server's rooms as FafOnline_Status names them: none (no room server), connecting, failed, live.
   */
  const char* RoomsStateName(
    const Service& s
  )
  {
    if (!s.rooms) {
      return "none";
    }
    switch (s.rooms->Look().state) {
    case scfa::online::MasterRooms::State::Connecting:
      return "connecting";
    case scfa::online::MasterRooms::State::Failed:
      return "failed";
    case scfa::online::MasterRooms::State::Live:
      return "live";
    }
    return "none";
  }

  /**
   * The control services the player is shown: all but a quiet one that hasn't answered yet.
   */
  [[nodiscard]] std::vector<ControlServiceClient*> ShownControls(
    const Service& s
  )
  {
    std::vector<ControlServiceClient*> shown;
    for (const auto& control : s.controls) {
      if (control->GetState() != ControlServiceClient::State::Unavailable) {
        shown.push_back(control.get());
      }
    }
    return shown;
  }

  /**
   * The one a request for a game goes to: the first that is live, else the first shown; null when none is.
   */
  [[nodiscard]] ControlServiceClient* RequestControl(
    const Service& s
  )
  {
    const std::vector<ControlServiceClient*> shown = ShownControls(s);
    for (ControlServiceClient* const control : shown) {
      if (control->GetState() == ControlServiceClient::State::Live) {
        return control;
      }
    }
    return shown.empty() ? nullptr : shown.front();
  }

  /**
   * Hands the sign-in page to the browser on a thread of its own and logs how that went (the page holds the code).
   */
  void OpenSignInPage(
    Service& s
  )
  {
    const std::string url = s.auth.VerifyUrl();
    if (url.empty()) {
      return;
    }
    const std::shared_ptr<Service::PageOpen> shared = s.pageOpen;
    {
      std::lock_guard<std::mutex> lock(shared->lock);
      shared->state = "opening";
    }
    LogLine("opening FAF's sign-in page in the browser");
    std::thread([shared, url] {
      const auto opened = platform::process::OpenInBrowser(url);
      const std::string state = opened ? std::string("opened") : opened.error();
      LogLine(opened ? "the browser took FAF's sign-in page" : ("the sign-in page didn't open: " + state).c_str());
      std::lock_guard<std::mutex> lock(shared->lock);
      shared->state = state;
    }).detach();
  }

  /**
   * table FafOnline_Status(): signIn, message, code, url, pageOpen, secondsLeft, login; lobby, lobbyMessage, notice,
   * refusal; match, matchMessage; matchmaking; loadedMod; servers, serversMessage, serverCount (our control services);
   * serviceList.
   */
  int StatusBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    lua_newtable(L);
    SetField(L, "signIn", s.SignedIn() ? "signedin" : AuthStateName(s.auth.GetState()));
    SetField(L, "message", s.auth.Message());
    SetField(L, "code", s.auth.UserCode());
    SetField(L, "url", s.auth.VerifyUrl());
    {
      std::lock_guard<std::mutex> lock(s.pageOpen->lock);
      SetField(L, "pageOpen", s.pageOpen->state);
    }
    SetField(L, "secondsLeft", static_cast<double>(s.auth.SecondsLeft()));
    SetField(L, "login", s.haveMe ? s.me.login : s.auth.UserName());
    // Beside a signed-in FAF client the game never opens FAF's lobby (ONLINE_Frame): a sign-in by hand says why, not
    // "connecting".
    const bool lobbyKeptByFafClient = s.SignedIn() && !s.lobbyStarted && moho::CFG_FafClientMayBeSignedIn();
    SetField(
      L, "lobby", s.lobbyPaused ? "off" : (lobbyKeptByFafClient ? "failed" : LobbyStateName(s.lobby.GetState()))
    );
    SetBool(L, "lobbyPaused", s.lobbyPaused);
    SetField(
      L,
      "lobbyMessage",
      s.lobbyPaused ? std::string()
                    : (lobbyKeptByFafClient ? std::string("FAF's client started this game and keeps its lobby session")
                                            : s.lobby.Message())
    );
    SetField(L, "server", CurrentServer().name);
    SetField(L, "serverTitle", CurrentServer().title);
    SetBool(L, "lobbyKicked", !s.lobbyPaused && s.lobby.Kicked());
    double retryIn = 0;
    if (s.lobbyRetryAt != std::chrono::steady_clock::time_point{}) {
      retryIn = std::max(0.0, std::chrono::duration<double>(s.lobbyRetryAt - std::chrono::steady_clock::now()).count());
    }
    SetField(L, "lobbyRetryIn", std::ceil(retryIn)); // seconds to the next try after a failure; 0: none planned
    SetField(L, "notice", s.notice);
    SetField(L, "refusal", s.refusal);
    SetField(L, "match", MatchStateName(s.match));
    // The FAF game the match is (its uid in FafOnline_Games), for the lobby screen's title and rules.
    SetField(L, "matchGame", s.match == MatchState::Idle ? std::string() : s.launch.uid);
    SetField(L, "matchMessage", s.matchMessage);
    SetBool(L, "serverGame", s.serverGame && s.match != MatchState::Idle);
    SetField(L, "matchmaking", s.matchmaking); // the state in FafOnline_Queues
    SetField(L, "loadedMod", LoadedFeaturedMod(s));
    // Our control services: how many, and the worst state among them (off, connecting, failed, live).
    // A quiet one not reached yet counts as none (ShownControls).
    const std::vector<ControlServiceClient*> shown = ShownControls(s);
    std::string servers = shown.empty() ? "none" : "live";
    std::string serversMessage;
    for (const ControlServiceClient* const control : shown) {
      const auto state = control->GetState();
      if (state != ControlServiceClient::State::Live) {
        servers = ControlStateName(state);
        serversMessage = control->Address() + ": " + control->Message();
      }
    }
    SetField(L, "servers", servers);
    SetField(L, "serversMessage", serversMessage);
    SetField(L, "serverCount", static_cast<double>(shown.size()));
    SetField(L, "rooms", RoomsStateName(s)); // the room server: none, connecting, failed, live
    // For the status bar: every control service followed, a quiet one not reached yet too (as "connecting", so the
    // player sees our servers are being reached), each with the game hosts its stream told of: serviceList = {
    // {address, state, message, hosts = {{name, region, reachable, lobbies, playerHosting}, ...}}, ...}.
    int reachableHosts = 0;
    int knownHosts = 0;
    lua_pushstring(L, "serviceList");
    lua_newtable(L);
    int serviceIndex = 0;
    for (const auto& control : s.controls) {
      lua_newtable(L);
      SetField(L, "address", control->Address());
      const auto state = control->GetState();
      SetField(L, "state", state == ControlServiceClient::State::Unavailable ? "connecting" : ControlStateName(state));
      SetField(L, "message", control->Message());
      lua_pushstring(L, "hosts");
      lua_newtable(L);
      int hostIndex = 0;
      for (const scfa::online::ServerHost& host : control->Hosts()) {
        lua_newtable(L);
        SetField(L, "name", host.name);
        SetField(L, "region", host.region);
        SetBool(L, "reachable", host.reachable);
        SetField(L, "lobbies", static_cast<double>(host.lobbies));
        SetBool(L, "playerHosting", host.playerHosting);
        lua_rawseti(L, -2, ++hostIndex);
        ++knownHosts;
        reachableHosts += host.reachable ? 1 : 0;
      }
      lua_rawset(L, -3);
      lua_rawseti(L, -2, ++serviceIndex);
    }
    lua_rawset(L, -3);
    SetField(L, "serverHosts", static_cast<double>(knownHosts));
    SetField(L, "serverHostsReachable", static_cast<double>(reachableHosts));
    // The Discord status (issue #561): off (turned off, or not signed in yet), looking (no Discord app answered),
    // connected; and the Discord user it shows the game for.
    const DiscordPresence::State discord = s.discord ? s.discord->GetState() : DiscordPresence::State::Off;
    SetField(
      L,
      "discord",
      discord == DiscordPresence::State::Connected   ? "connected"
        : discord == DiscordPresence::State::Looking ? "looking"
                                                     : "off"
    );
    SetField(L, "discordUser", s.discord ? s.discord->UserName() : std::string());
    return 1;
  }

  int SignInBody(
    lua_State* const L
  )
  {
    (void)L;
    TheService().auth.StartLogin();
    return 0;
  }

  int CancelSignInBody(
    lua_State* const L
  )
  {
    (void)L;
    TheService().auth.CancelLogin();
    return 0;
  }

  /**
   * ok, why = FafOnline_SignOut([forgetBrowser]): forgets this server's kept sign-in and starts the online service
   * again.
   */
  int SignOutBody(
    lua_State* const L
  )
  {
    const bool forgetBrowser = lua_toboolean(L, 1) != 0;
    Service& s = TheService();
    if (s.match != MatchState::Idle && s.match != MatchState::Failed) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "leave the game first");
      return 2;
    }
    if (s.OutsideToken()) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "this game took its FAF sign-in from the program that started it; sign out there");
      return 2;
    }
    const std::string logoutUrl = s.auth.Endpoints().oauthUrl + "/oauth2/sessions/logout";
    s.auth.Logout(); // empties this server's token file
    std::error_code ignored;
    std::filesystem::remove(DataFolder() / CurrentServer().accountFile, ignored);
    LogLine("signed out of FAF");
    moho::LIBRARY_Shutdown(); // its searches and downloads sign in with the old account
    gService.reset();         // the next call makes it again, signed out
    if (forgetBrowser) {
      LogLine("opening FAF's sign-out page in the browser");
      std::thread([logoutUrl] {
        const auto opened = platform::process::OpenInBrowser(logoutUrl);
        const std::string line = opened ? std::string("the browser took FAF's sign-out page")
                                        : "FAF's sign-out page didn't open: " + opened.error();
        LogLine(line.c_str());
      }).detach();
    }
    lua_pushboolean(L, 1);
    lua_pushnil(L);
    return 2;
  }

  /**
   * Connects to FAF's lobby again after it failed or was paused (its last message stays until the new try reports).
   */
  void RetryLobby(
    Service& s
  )
  {
    s.lobbyPaused = false;
    s.lobbyRetryAt = {};
    LogLine("trying FAF's lobby again");
    s.lobby.Connect(s.Tokens());
  }

  /**
   * ok = FafOnline_RetryLobby(): connects to FAF's lobby again now, when it failed.
   */
  void PushResult(lua_State* L, const std::expected<void, std::string>& result);

  /**
   * url, tip = FafOnline_Avatar(login): the picture FAF gave that player and what it is for; nothing without one.
   */
  int AvatarBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string login = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const LaunchPlayer* found = nullptr;
    if (const auto it = s.players.find(login); it != s.players.end()) {
      found = &it->second;
    } else if (s.haveMe && s.me.login == login) {
      found = &s.me;
    }
    if (found == nullptr || found->avatarUrl.empty()) {
      return 0;
    }
    lua_pushstring(L, found->avatarUrl.c_str());
    lua_pushstring(L, found->avatarTip.c_str());
    return 2;
  }

  /**
   * table|nil FafOnline_Player(login): what FAF's lobby told us about that player (its player_info, or the signed-in
   * player's welcome): id, login, country (ISO code, lower case), clan (tag), avatar and avatarTip (FafOnline_Avatar),
   * ratings = {[type] = {mean, deviation.
   */
  int PlayerBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string login = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const LaunchPlayer* found = nullptr;
    if (const auto it = s.players.find(login); it != s.players.end()) {
      found = &it->second;
    } else if (s.haveMe && s.me.login == login) {
      found = &s.me;
    }
    if (found == nullptr) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    SetField(L, "id", found->id);
    SetField(L, "login", found->login);
    SetField(L, "country", Lower(found->country));
    SetField(L, "clan", found->clan);
    if (!found->avatarUrl.empty()) {
      SetField(L, "avatar", found->avatarUrl);
      SetField(L, "avatarTip", found->avatarTip);
    }
    lua_pushstring(L, "ratings");
    lua_newtable(L);
    for (const auto& [type, rating] : found->ratings) {
      lua_pushstring(L, type.c_str());
      lua_newtable(L);
      SetField(L, "mean", rating.mean);
      SetField(L, "deviation", rating.deviation);
      SetField(L, "rating", static_cast<double>(static_cast<long long>(rating.mean - 3.0 * rating.deviation)));
      SetField(L, "games", static_cast<double>(rating.games));
      lua_rawset(L, -3);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * table FafOnline_Social(): friends and foes, each a table of FAF ids (text) to true.
   */
  int SocialBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    lua_newtable(L);
    for (const auto& [key, ids] : {std::pair{"friends", &s.social.Friends()}, std::pair{"foes", &s.social.Foes()}}) {
      lua_pushstring(L, key);
      lua_newtable(L);
      for (const std::string& id : *ids) {
        SetBool(L, id.c_str(), true);
      }
      lua_rawset(L, -3);
    }
    return 1;
  }

  /**
   * One online player as the contacts and search show them: id, login, country, clan, global rating, friend, foe.
   */
  void PushContact(
    lua_State* const L,
    const Service& s,
    const LaunchPlayer& player
  )
  {
    lua_newtable(L);
    SetField(L, "id", player.id);
    SetField(L, "login", player.login);
    SetField(L, "country", Lower(player.country));
    SetField(L, "clan", player.clan);
    if (const auto global = player.ratings.find("global"); global != player.ratings.end()) {
      SetField(
        L, "rating", static_cast<double>(static_cast<long long>(global->second.mean - 3.0 * global->second.deviation))
      );
      SetField(L, "games", static_cast<double>(global->second.games));
    }
    SetBool(L, "friend", s.social.Friends().contains(player.id));
    SetBool(L, "foe", s.social.Foes().contains(player.id));
  }

  /**
   * list FafOnline_Players(text, limit): the players online in FAF's lobby whose login holds `text` (any case), by
   * login, at most `limit` (100 when not given), each as FafOnline_Contacts lists them; the total matching second.
   */
  int PlayersBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string text = Lower(lua_isstring(L, 1) ? lua_tostring(L, 1) : "");
    const int limit = lua_isnumber(L, 2) ? std::max(1, static_cast<int>(lua_tonumber(L, 2))) : 100;
    lua_newtable(L);
    int count = 0;
    std::size_t matching = 0;
    for (const auto& [login, player] : s.players) {
      if (!text.empty() && Lower(login).find(text) == std::string::npos) {
        continue;
      }
      ++matching;
      if (count < limit) {
        lua_pushnumber(L, static_cast<lua_Number>(++count));
        PushContact(L, s, player);
        lua_rawset(L, -3);
        // Notifications ask for one row and the total. The unfiltered total is already known.
        if (text.empty() && count == limit) {
          break;
        }
      }
    }
    lua_pushnumber(L, static_cast<lua_Number>(text.empty() ? s.players.size() : matching));
    return 2;
  }

  /**
   * table FafOnline_Contacts(): {friends = list, foes = list}, each player as FafOnline_Players lists them when online
   * (online = true), else only their id (FAF's lobby names only the players online).
   */
  int ContactsBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    lua_newtable(L);
    for (const auto& [key, ids] : {std::pair{"friends", &s.social.Friends()}, std::pair{"foes", &s.social.Foes()}}) {
      lua_pushstring(L, key);
      lua_newtable(L);
      int count = 0;
      for (const std::string& id : *ids) {
        lua_pushnumber(L, static_cast<lua_Number>(++count));
        if (const auto it = s.playersById.find(id); it != s.playersById.end()) {
          PushContact(L, s, *it->second);
          SetBool(L, "online", true);
        } else {
          lua_newtable(L);
          SetField(L, "id", id);
          SetBool(L, "online", false);
          SetBool(L, "friend", s.social.Friends().contains(id));
          SetBool(L, "foe", s.social.Foes().contains(id));
        }
        lua_rawset(L, -3);
      }
      lua_rawset(L, -3);
    }
    return 1;
  }

  /**
   * ok, why = FafOnline_SetFoe(id, on): adds the player with that FAF id to the foes (on) or removes them.
   */
  int SetFoeBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string id = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const bool on = lua_toboolean(L, 2) != 0;
    if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos) {
      PushResult(L, std::unexpected(std::string("FafOnline_SetFoe needs a player's FAF id")));
      return 2;
    }
    if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      PushResult(L, std::unexpected(std::string("not in FAF's lobby")));
      return 2;
    }
    const auto sent =
      s.lobby.Send(JsonObject({{"command", JsonString(on ? "social_add" : "social_remove")}, {"foe", JsonDigits(id)}}));
    if (sent) {
      s.social.SetFoe(id, on);
      LogLine(((on ? "social: added foe " : "social: removed foe ") + id).c_str());
    }
    PushResult(L, sent);
    return 2;
  }

  /**
   * ok, why = FafOnline_SetFriend(id, on): adds the player with that FAF id to the friends (on) or removes them.
   */
  int SetFriendBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string id = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const bool on = lua_toboolean(L, 2) != 0;
    if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos) {
      PushResult(L, std::unexpected(std::string("FafOnline_SetFriend needs a player's FAF id")));
      return 2;
    }
    if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      PushResult(L, std::unexpected(std::string("not in FAF's lobby")));
      return 2;
    }
    const auto sent = s.lobby.Send(
      JsonObject({{"command", JsonString(on ? "social_add" : "social_remove")}, {"friend", JsonDigits(id)}})
    );
    if (sent) {
      s.social.SetFriend(id, on);
      LogLine(((on ? "social: added friend " : "social: removed friend ") + id).c_str());
    }
    PushResult(L, sent);
    return 2;
  }

  /**
   * Takes FAF's lobby up again at once, after the player left it by hand too; false while it is there or coming.
   */
  bool ReconnectLobby(
    Service& s
  )
  {
    if (s.lobbyPaused && !s.lobbyStarted) {
      // Let ONLINE_Frame bring up the lobby and control/room services together.
      s.lobbyPaused = false;
      s.lobbyFailures = 0;
      s.lobbyRetryAt = {};
      return true;
    }
    const auto state = s.lobby.GetState();
    const bool retry = s.lobbyStarted &&
      (s.lobbyPaused || state == FafServerSession::State::Failed || state == FafServerSession::State::Disconnected);
    if (retry) {
      s.lobbyFailures = 0;
      RetryLobby(s);
    }
    return retry;
  }

  int RetryLobbyBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    // A lobby that failed during a match is only tried again when the player asks for it here.
    if (!s.SignedIn() || moho::CFG_FafClientMayBeSignedIn()) {
      lua_pushboolean(L, 0);
      return 1;
    }
    lua_pushboolean(L, ReconnectLobby(s) ? 1 : 0);
    return 1;
  }

  /**
   * ok, why = FafOnline_DisconnectLobby(): closes FAF's lobby socket while keeping the sign-in token.
   */
  int DisconnectLobbyBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    if (!s.SignedIn()) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "not signed in");
      return 2;
    }
    if (s.match != MatchState::Idle && s.match != MatchState::Failed) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "a match is running");
      return 2;
    }
    s.lobbyPaused = true;
    s.lobbyRetryAt = {};
    s.lobbyFailures = 0;
    s.lobby.DisconnectAndClear();
    s.askedQueues = false;
    s.ClearPlayers();
    s.searching.clear();
    s.matchmaking = "idle";
    s.partyOwner.clear();
    s.partyMembers.clear();
    s.partyInvites.clear();
    LogLine("disconnected from FAF's lobby by the player (token kept)");
    lua_pushboolean(L, 1);
    lua_pushnil(L);
    return 2;
  }

  /**
   * FafOnline_MatchProblem(text): the match's lobby couldn't start the game, and why (scfa/lua hook on FAF's autolobby
   * controller). Logged now; shown in the launcher once the player is back there. Nothing outside a launcher match.
   */
  int MatchProblemBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string text = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    if (text.empty() || (s.match != MatchState::Running && s.match != MatchState::Ending) || s.serverGame) {
      return 0;
    }
    LogLine(("match " + s.launch.uid + ": the game couldn't start: " + text).c_str());
    s.matchProblem = "The game couldn't start: " + text;
    return 0;
  }

  // --- FAF's chat (online/FafChat): started by the launcher's Chat page, not before
  // -----------------------------------

  const char* ChatStateName(
    const FafChat::State state
  )
  {
    switch (state) {
    case FafChat::State::Connecting:
      return "connecting";
    case FafChat::State::Joined:
      return "joined";
    case FafChat::State::Failed:
      return "failed";
    case FafChat::State::Off:
      break;
    }
    return "off";
  }

  /**
   * The chat's token from the server's user service (GET /irc/ergochat/token with the FAF sign-in).
   */
  FafChat::TokenSource ChatTokens(
    Service& s
  )
  {
    return
      [bearer = s.Tokens(),
       url = GameLobbySettings().userServiceUrl + "/irc/ergochat/token"]() -> std::expected<std::string, std::string> {
      const auto token = bearer();
      if (!token) {
        return std::unexpected(token.error());
      }
      platform::http::Call call;
      call.url = url;
      call.headers = "Accept: application/json\r\nAuthorization: Bearer " + *token + "\r\n";
      call.userAgent = "scfa-re-client";
      long status = 0;
      std::string body;
      if (const auto sent = platform::http::Request(call, status, body); !sent) {
        return std::unexpected("FAF's user service didn't answer: " + sent.error());
      }
      if (status != 200) {
        return std::unexpected("FAF's user service answered HTTP " + std::to_string(status) + " for the chat's token");
      }
      const auto answer = ParseJson(body);
      if (!answer || answer->String("value").empty()) {
        return std::unexpected(std::string("FAF's user service sent no chat token"));
      }
      return answer->String("value");
    };
  }

  /**
   * ok, why = FafChat_Start(): signs in to the FAF server's chat (once signed in to FAF); again after a failure.
   */
  int ChatStartBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    std::string nick = s.haveMe ? s.me.login : s.auth.UserName();
    if (nick.empty()) {
      nick = s.lobby.Login();
    }
    if (nick.empty() && !s.fixedToken.empty() && !s.handoff) {
      nick =
        TestSetting(SCFA_ENV("ONLINE_TEST_NICK")); // a test hook: a fixed token names nobody, and no lobby may answer
    }
    std::expected<void, std::string> result;
    if (!s.SignedIn()) {
      result = std::unexpected(std::string("sign in to FAF first"));
    } else if (nick.empty()) {
      result = std::unexpected(std::string("FAF hasn't said who you are yet"));
    } else if (s.chat.GetState() == FafChat::State::Off || s.chat.GetState() == FafChat::State::Failed) {
      s.chat.Connect(ChatTokens(s), nick);
    }
    PushResult(L, result);
    return 2;
  }

  /**
   * table FafChat_Status(): state (off, connecting, joined, failed), message, nick, channels = {name, ...}.
   */
  int ChatStatusBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    lua_newtable(L);
    SetField(L, "state", ChatStateName(s.chat.GetState()));
    SetField(L, "message", s.chat.Message());
    SetField(L, "nick", s.chat.Nick());
    lua_pushstring(L, "channels");
    lua_newtable(L);
    int index = 1;
    for (const std::string& channel : s.chat.Channels()) {
      lua_pushstring(L, channel.c_str());
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * table FafChat_Lines(channel, from): the channel's lines from number `from` on (0: from its first kept one), at
   * most 300: {total = lines it ever had, lines = {{from, text, time, self, action, event, history}, ...}}.
   */
  int ChatLinesBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string channel = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const std::size_t from =
      lua_isnumber(L, 2) ? static_cast<std::size_t>(std::max(0.0, double(lua_tonumber(L, 2)))) : 0;
    std::size_t total = 0;
    std::vector<FafChatLine> lines = s.chat.Lines(channel, from, total);
    if (lines.size() > 300) {
      lines.erase(lines.begin(), lines.end() - 300);
    }
    lua_newtable(L);
    SetField(L, "total", static_cast<double>(total));
    lua_pushstring(L, "lines");
    lua_newtable(L);
    int index = 1;
    for (const FafChatLine& line : lines) {
      lua_newtable(L);
      SetField(L, "from", line.from);
      SetField(L, "text", line.text);
      SetField(L, "time", line.time);
      SetBool(L, "self", line.self);
      SetBool(L, "action", line.action);
      SetBool(L, "event", line.event);
      SetBool(L, "history", line.history);
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * table FafChat_Channel(channel): {topic, users = {nick, ...}} (nicks with their @ or + kept).
   */
  int ChatChannelBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string channel = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    lua_newtable(L);
    SetField(L, "topic", s.chat.Topic(channel));
    lua_pushstring(L, "users");
    lua_newtable(L);
    int index = 1;
    for (const std::string& user : s.chat.Users(channel)) {
      lua_pushstring(L, user.c_str());
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * ok, why = FafChat_Say(channel, text): says it ("/me ..." as an action).
   */
  int ChatSayBody(
    lua_State* const L
  )
  {
    const std::string channel = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const std::string text = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    PushResult(L, TheService().chat.Say(channel, text));
    return 2;
  }

  /**
   * ok, why = FafChat_Join(channel) and FafChat_Leave(channel).
   */
  int ChatJoinBody(
    lua_State* const L
  )
  {
    PushResult(L, TheService().chat.Join(lua_isstring(L, 1) ? lua_tostring(L, 1) : ""));
    return 2;
  }

  int ChatLeaveBody(
    lua_State* const L
  )
  {
    PushResult(L, TheService().chat.Part(lua_isstring(L, 1) ? lua_tostring(L, 1) : ""));
    return 2;
  }

#if SCFA_PLATFORM_WINDOWS
  /**
   * Windows only, as the tray icon that shows the notice (NetworkTray.cpp). Elsewhere the binding is missing, so the
   * launcher sends no desktop notice and Options shows no "Windows notifications" switch (both check for it).
   */
  int DesktopNoticeBody(
    lua_State* const L
  )
  {
    if (lua_isstring(L, 1) && lua_isstring(L, 2)) {
      moho::NETTRAY_LauncherNotice(lua_tostring(L, 1), lua_tostring(L, 2));
    }
    return 0;
  }
#endif

  /**
   * FafOnline_BringToFront(): the game's window comes up and asks for the player, for a match found.
   */
  int BringToFrontBody(
    lua_State*
  )
  {
    if (moho::sMainWindow != nullptr) {
      platform::window::AskForAttention(moho::sMainWindow->GetPlatformWindow());
    }
    return 0;
  }

  /**
   * FafChat_Private(nick): a private conversation with that player among the chat's channels (Leave closes it).
   */
  int ChatPrivateBody(
    lua_State* const L
  )
  {
    TheService().chat.OpenPrivate(lua_isstring(L, 1) ? lua_tostring(L, 1) : "");
    return 0;
  }

  /**
   * table FafOnline_Queues(): FAF's matchmaker: state (idle, searching, found, cancelled), matched (the queue a match
   * was found in), queues = {{name, teamSize, players, popIn (seconds), searching}, ...}.
   */
  int QueuesBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    lua_newtable(L);
    SetField(L, "state", s.matchmaking);
    SetField(L, "matched", s.matchedQueue);
    SetField(L, "foundCount", static_cast<double>(s.matchesFound));
    lua_pushstring(L, "queues");
    lua_newtable(L);
    int index = 1;
    const auto now = std::chrono::steady_clock::now();
    for (const auto& [name, queue] : s.queues) {
      lua_newtable(L);
      SetField(L, "name", queue.name);
      SetField(L, "teamSize", static_cast<double>(queue.teamSize));
      SetField(L, "players", static_cast<double>(queue.players));
      const double popIn = queue.popAt == std::chrono::steady_clock::time_point{}
        ? 0.0
        : std::max(0.0, std::chrono::duration<double>(queue.popAt - now).count());
      SetField(L, "popIn", std::floor(popIn));
      SetBool(L, "searching", s.searching.contains(name));
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * ok, why = FafOnline_Search(queue, on): starts or stops searching for a match in a matchmaker queue.
   */
  int SearchBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string queue = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const bool on = lua_toboolean(L, 2) != 0;
    std::expected<void, std::string> result;
    if (queue.empty() || !s.queues.contains(queue)) {
      result = std::unexpected(std::string("no such queue"));
    } else if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      result = std::unexpected(std::string("not connected to FAF's lobby"));
    } else if (on && s.match != MatchState::Idle && s.match != MatchState::Failed) {
      result = std::unexpected(std::string("a game is under way"));
    } else {
      if (on && s.matchmaking == "cancelled") {
        s.matchmaking = "idle";
      }
      result = s.lobby.Send(JsonObject(
        {{"command", JsonString("game_matchmaking")},
         {"queue_name", JsonString(queue)},
         {"state", JsonString(on ? "start" : "stop")}}
      ));
      if (result) {
        LogLine(("matchmaker: " + std::string(on ? "searching in " : "stopped searching in ") + queue).c_str());
      }
    }
    PushResult(L, result);
    return 2;
  }

  /**
   * A login for a FAF id, from the lobby's player list ("" when the lobby hasn't told us about that player).
   */
  std::string LoginOf(
    const Service& s,
    const std::string& id
  )
  {
    if (s.haveMe && s.me.id == id) {
      return s.me.login;
    }
    if (const auto it = s.playersById.find(id); it != s.playersById.end()) {
      return it->second->login;
    }
    return {};
  }

  /**
   * table FafOnline_Party(): the matchmaker party: owner (FAF id, "" in none), mine (this player owns it or is in
   * none), members = {{id, login, factions = {...}}}, invites = {{id, login}} (parties this player may join), note.
   */
  int PartyBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    lua_newtable(L);
    SetField(L, "owner", s.partyOwner);
    SetBool(L, "mine", s.partyOwner.empty() || (s.haveMe && s.partyOwner == s.me.id));
    SetField(L, "note", s.partyNote);
    lua_pushstring(L, "members");
    lua_newtable(L);
    int index = 1;
    for (const Service::PartyMember& member : s.partyMembers) {
      lua_newtable(L);
      SetField(L, "id", member.id);
      SetField(L, "login", LoginOf(s, member.id));
      lua_pushstring(L, "factions");
      lua_newtable(L);
      int f = 1;
      for (const std::string& faction : member.factions) {
        lua_pushstring(L, faction.c_str());
        lua_rawseti(L, -2, f++);
      }
      lua_rawset(L, -3);
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    lua_pushstring(L, "invites");
    lua_newtable(L);
    index = 1;
    for (const auto& [id, at] : s.partyInvites) {
      lua_newtable(L);
      SetField(L, "id", id);
      SetField(L, "login", LoginOf(s, id));
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * The party commands' shared checks: a FAF id (when `needsId`), the lobby signed in, no search running.
   */
  std::expected<void, std::string> PartyReady(
    const Service& s,
    const std::string& id,
    const bool needsId
  )
  {
    if (needsId && (id.empty() || id.find_first_not_of("0123456789") != std::string::npos)) {
      return std::unexpected(std::string("needs a player's FAF id"));
    }
    if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      return std::unexpected(std::string("not connected to FAF's lobby"));
    }
    if (!s.searching.empty()) {
      return std::unexpected(std::string("stop searching first: a party changes only out of the queue"));
    }
    return {};
  }

  /**
   * ok, why = FafOnline_PartyInvite(id): invites that player into this player's party (making one); only its owner
   * invites. FafOnline_PartyAccept(id): joins the party of the player who invited this one.
   */
  int PartyInviteBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string id = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    auto result = PartyReady(s, id, true);
    if (result && s.haveMe && id == s.me.id) {
      result = std::unexpected(std::string("you're in your own party already"));
    } else if (result && !s.partyOwner.empty() && !(s.haveMe && s.partyOwner == s.me.id)) {
      result = std::unexpected(std::string("only the party's owner invites"));
    }
    if (result) {
      result = s.lobby.Send(JsonObject({{"command", JsonString("invite_to_party")}, {"recipient_id", JsonDigits(id)}}));
      if (result) {
        s.partyNote.clear();
        LogLine(("party: invited " + id).c_str());
      }
    }
    PushResult(L, result);
    return 2;
  }

  int PartyAcceptBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string id = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    auto result = PartyReady(s, id, true);
    if (result && !s.partyInvites.contains(id)) {
      result = std::unexpected(std::string("that player hasn't invited you"));
    }
    if (result) {
      result =
        s.lobby.Send(JsonObject({{"command", JsonString("accept_party_invite")}, {"sender_id", JsonDigits(id)}}));
      if (result) {
        s.partyInvites.erase(id);
        s.partyNote.clear();
        LogLine(("party: accepted the invite of " + id).c_str());
      }
    }
    PushResult(L, result);
    return 2;
  }

  int PartyDeclineBody(
    lua_State* const L
  )
  {
    // The lobby has no decline: the invite is forgotten here, and it lapses there after a day.
    Service& s = TheService();
    const std::string id = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    s.partyInvites.erase(id);
    PushResult(L, std::expected<void, std::string>{});
    return 2;
  }

  int PartyKickBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string id = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    auto result = PartyReady(s, id, true);
    if (result && !(s.haveMe && s.partyOwner == s.me.id)) {
      result = std::unexpected(std::string("only the party's owner removes members"));
    }
    if (result) {
      result = s.lobby.Send(
        JsonObject({{"command", JsonString("kick_player_from_party")}, {"kicked_player_id", JsonDigits(id)}})
      );
      if (result) {
        LogLine(("party: removed " + id).c_str());
      }
    }
    PushResult(L, result);
    return 2;
  }

  int PartyLeaveBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    auto result = PartyReady(s, "", false);
    if (result && s.partyOwner.empty()) {
      result = std::unexpected(std::string("you're in no party"));
    }
    if (result) {
      result = s.lobby.Send(JsonObject({{"command", JsonString("leave_party")}}));
      if (result) {
        // The lobby sends this player no update after a leave; the party is gone from here at once.
        s.partyOwner.clear();
        s.partyMembers.clear();
        s.partyNote = "You left the party.";
        LogLine("party: left");
      }
    }
    PushResult(L, result);
    return 2;
  }

  /**
   * ok, why = FafOnline_SetFactions({'uef', 'aeon', ...}): the factions the matchmaker may give this player.
   */
  int SetFactionsBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    std::vector<JsonNode> factions;
    if (lua_istable(L, 1)) {
      for (int i = 1;; ++i) {
        lua_rawgeti(L, 1, i);
        if (!lua_isstring(L, -1)) {
          lua_pop(L, 1);
          break;
        }
        factions.push_back(JsonString(Lower(lua_tostring(L, -1))));
        lua_pop(L, 1);
      }
    }
    std::expected<void, std::string> result;
    if (factions.empty()) {
      result = std::unexpected(std::string("pick a faction at least"));
    } else if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      result = std::unexpected(std::string("not connected to FAF's lobby"));
    } else {
      result = s.lobby.Send(
        JsonObject({{"command", JsonString("set_party_factions")}, {"factions", JsonArray(std::move(factions))}})
      );
    }
    PushResult(L, result);
    return 2;
  }

  /**
   * table FafOnline_Server(): the chosen server (name, title) and every server there is (servers = {{name, title,
   * account}}), account naming whose sign-in that server keeps ("" for none, "?" for one kept with no name).
   */
  int ServerBody(
    lua_State* const L
  )
  {
    lua_newtable(L);
    SetField(L, "name", CurrentServer().name);
    SetField(L, "title", CurrentServer().title);
    lua_pushstring(L, "servers");
    lua_newtable(L);
    int index = 1;
    for (const FafServer& server : scfa::update::FafServers()) {
      lua_newtable(L);
      SetField(L, "name", server.name);
      SetField(L, "title", server.title);
      SetField(L, "account", KeptAccount(server));
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * ok, why = FafOnline_SetServer(name): plays on that FAF server from now on (kept for the next start). The online
   * service starts again on it: signed out of the old one's lobby.
   */
  int SetServerBody(
    lua_State* const L
  )
  {
    const std::string name = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const FafServer* wanted = nullptr;
    for (const FafServer& server : scfa::update::FafServers()) {
      if (name == server.name) {
        wanted = &server;
      }
    }
    if (wanted == nullptr) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "no such server");
      return 2;
    }
    if (gService && gService->match != MatchState::Idle && gService->match != MatchState::Failed) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "leave the game first");
      return 2;
    }
    // The service that starts again ends a server started for the player's own game, and a request for one.
    bool hosting = gServerRequest && !gServerRequest->done.load();
#if SCFA_SERVER_MODE
    hosting = hosting || (gHostedGame && gHostedGame->Running());
#endif
    if (hosting && name != CurrentServer().name) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "stop the game you host first");
      return 2;
    }
    if (name != CurrentServer().name) {
      std::error_code ignored;
      std::filesystem::create_directories(DataFolder(), ignored);
      std::ofstream(DataFolder() / "server.txt", std::ios::binary | std::ios::trunc) << name << "\n";
      LogLine((std::string("server: ") + CurrentServer().name + " -> " + name).c_str());
      moho::LIBRARY_Shutdown(); // its searches and downloads sign in to the old server
      gService.reset();         // the next call makes it again, on the new server
      gServerName = name;
    }
    lua_pushboolean(L, 1);
    lua_pushnil(L);
    return 2;
  }

  /**
   * FafOnline_OpenSignInPage(): hands the sign-in page to the browser again (the engine opens it once by itself).
   */
  int OpenSignInPageBody(
    lua_State* const L
  )
  {
    (void)L;
    OpenSignInPage(TheService());
    return 0;
  }

  /**
   * The launcher can show the first list on the next frame without polling the entire lobby status.
   */
  int GameListReadyBody(
    lua_State* const L
  )
  {
    const auto& service = TheService();
    lua_pushboolean(L, !service.lobbyPaused && service.lobby.GameListReady() ? 1 : 0);
    return 1;
  }

  constexpr int kLiveDelaySeconds = 300;

  /**
   * table FafOnline_Games(): FAF's open and running games, each a table.
   */
  int GamesBody(
    lua_State* const L
  )
  {
    auto& service = TheService();
    const bool openOnly = lua_gettop(L) >= 1 && lua_isstring(L, 1) && std::string_view(lua_tostring(L, 1)) == "open";
    if (service.lobbyPaused) {
      if (openOnly) {
        if (lua_gettop(L) >= 2 && lua_isstring(L, 2) && std::string_view(lua_tostring(L, 2)) == "paused") {
          lua_pushnil(L);
          lua_pushstring(L, "paused");
          return 2;
        }
        lua_newtable(L);
        lua_pushstring(L, "paused");
        return 2;
      }
      lua_newtable(L);
      return 1;
    }
    std::string revision;
    if (openOnly) {
      revision = std::to_string(service.lobby.OpenGamesRevision()) + "/" + std::to_string(service.openPlayerRevision) +
        "/" + std::to_string(service.social.Revision());
      if (lua_gettop(L) >= 2 && lua_isstring(L, 2) && revision == lua_tostring(L, 2)) {
        lua_pushnil(L);
        lua_pushstring(L, revision.c_str());
        return 2;
      }
      service.openPlayers.clear();
    }
    lua_newtable(L);
    int index = 1;
    for (const FafGame& game : service.lobby.Games(openOnly)) {
      lua_newtable(L);
      SetField(L, "uid", game.uid);
      SetField(L, "title", game.title);
      SetField(L, "host", game.host);
      SetField(L, "map", game.mapname);
      SetField(L, "featuredMod", game.featuredMod);
      SetField(L, "state", game.state);
      SetField(L, "visibility", game.visibility);
      SetField(L, "ratingType", game.ratingType);
      SetField(L, "gameType", game.gameType);
      SetField(L, "players", static_cast<double>(game.numPlayers));
      if (game.playingSeconds) {
        const double elapsed = *game.playingSeconds;
        SetField(L, "playingSeconds", elapsed);
        SetField(L, "liveDelay", std::max(0.0, kLiveDelaySeconds - elapsed));
      }
      SetField(L, "maxPlayers", static_cast<double>(game.maxPlayers));
      SetField(L, "simMods", static_cast<double>(game.simMods.size()));
      // mods = { {uid, name}, ... }: the sim mods themselves.
      lua_pushstring(L, "mods");
      lua_newtable(L);
      int modIndex = 1;
      for (const auto& [uid, name] : game.simMods) {
        lua_newtable(L);
        SetField(L, "uid", uid);
        SetField(L, "name", name);
        lua_rawseti(L, -2, modIndex++);
      }
      lua_rawset(L, -3);
      // How long ago the host opened it; nil when FAF didn't say. Not below 0: this computer's clock can be behind.
      if (game.hostedAt) {
        const std::int64_t now =
          std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        SetField(L, "openSeconds", static_cast<double>(std::max<std::int64_t>(0, now - *game.hostedAt)));
      }
      SetBool(L, "password", game.passwordProtected);
      SetBool(L, "enforceRating", game.enforceRatingRange);
      // teams = { {team = "2", players = { {login, id, rating, country, clan, friend, foe}, ... }}, ... }; rating is
      // what FAF shows (mean - 3 deviations) for the game's rating type, or nil when the lobby didn't say. A player
      // whom the lobby hasn't told us about has a login alone.
      lua_pushstring(L, "teams");
      lua_newtable(L);
      int teamIndex = 1;
      for (const auto& [team, logins] : game.teams) {
        lua_newtable(L);
        SetField(L, "team", team);
        lua_pushstring(L, "players");
        lua_newtable(L);
        int playerIndex = 1;
        for (const std::string& login : logins) {
          if (openOnly) {
            service.openPlayers.insert(login);
          }
          lua_newtable(L);
          SetField(L, "login", login);
          if (const auto player = service.players.find(login); player != service.players.end()) {
            SetField(L, "id", player->second.id);
            SetField(L, "country", player->second.country);
            SetField(L, "clan", player->second.clan);
            SetBool(L, "friend", service.social.Friends().contains(player->second.id));
            SetBool(L, "foe", service.social.Foes().contains(player->second.id));
            const auto rating = player->second.ratings.find(game.ratingType.empty() ? "global" : game.ratingType);
            if (rating != player->second.ratings.end()) {
              SetField(L, "rating", rating->second.mean - 3.0 * rating->second.deviation);
              SetField(L, "games", static_cast<double>(rating->second.games));
            }
          }
          lua_rawseti(L, -2, playerIndex++);
        }
        lua_rawset(L, -3);
        lua_rawseti(L, -2, teamIndex++);
      }
      lua_rawset(L, -3);
      if (game.ratingMin) {
        SetField(L, "ratingMin", *game.ratingMin);
      }
      if (game.ratingMax) {
        SetField(L, "ratingMax", *game.ratingMax);
      }
      lua_rawseti(L, -2, index++);
    }
    if (openOnly) {
      lua_pushstring(L, revision.c_str());
      return 2;
    }
    return 1;
  }

  void PushResult(lua_State* L, const std::expected<void, std::string>& result);

  /**
   * The switch a restart on another featured mod adds, so the new start takes up what the launcher was doing.
   */
  constexpr const char* kResumeArg = "/scfa_resume";

  /**
   * What the launcher was doing when it restarted the game (DataFolder, next to the sign-in).
   */
  std::filesystem::path ResumeFile()
  {
    return DataFolder() / "resume.json";
  }

  /**
   * The init file of `featuredMod` next to the one this game runs on, where FAF's client keeps them.
   */
  std::filesystem::path FeaturedModInit(
    const Service& s,
    const std::string& featuredMod
  )
  {
    return moho::PathFromUtf8(s.realInit).parent_path() / ("init_" + Lower(featuredMod) + ".lua");
  }

  /**
   * Whether the game can play on `featuredMod`: the one it runs on now, or one whose init file sits next to it, which
   * a restart loads (FAF's client writes it the first time it starts a game on that featured mod).
   */
  std::expected<void, std::string> FeaturedModFiles(
    const Service& s,
    const std::string& featuredMod
  )
  {
    const std::string mod = Lower(featuredMod);
    if (mod.empty() || mod.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") != std::string::npos) {
      return std::unexpected("not a featured mod: " + featuredMod);
    }
    const std::string loaded = LoadedFeaturedMod(s);
    if (loaded.empty()) {
      return std::unexpected(std::string("this game wasn't started on FAF's game files (/init init_faf.lua)"));
    }
    if (mod == loaded) {
      return {};
    }
    std::error_code missing;
    if (!std::filesystem::exists(FeaturedModInit(s, mod), missing)) {
      return std::unexpected(
        std::string(
          "its game files aren't on this computer yet (FAF's client gets them the first time it starts a "
          "game on it)"
        )
      );
    }
    return {};
  }

  /**
   * Whether the game may leave its files for those of `mod` now: not while a match starts or runs, and during a search
   * for one only to FAF's usual files, which every match plays on.
   */
  std::expected<void, std::string> MayLeaveFiles(
    const Service& s,
    const std::string& mod
  )
  {
    if (s.match != MatchState::Idle && s.match != MatchState::Failed) {
      return std::unexpected(std::string("a match is starting or running"));
    }
    if (mod != "faf" && (s.matchmaking == "searching" || s.matchmaking == "found")) {
      return std::unexpected(std::string("a search for a match is running"));
    }
    return {};
  }

  /**
   * ok, why = FafOnline_FeaturedModFiles(mod): whether the game can play on that featured mod (a restart, or none).
   */
  int FeaturedModFilesBody(
    lua_State* const L
  )
  {
    const std::string mod = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    PushResult(L, FeaturedModFiles(TheService(), mod));
    return 2;
  }

  /**
   * ok, why = FafOnline_SwitchTo(mod): mounts the game files of that featured mod in place of the ones this game runs
   * on, with no new start (DISK_SwitchGameData). The caller then builds the menus' Lua anew. Refused, with nothing
   * changed, while a game or a map loads or runs, a search for a match runs (but not to FAF's usual files, which
   * every match plays on), or an update of the files waits.
   */
  int SwitchToBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string mod = lua_isstring(L, 1) ? Lower(lua_tostring(L, 1)) : std::string();
    if (const auto files = FeaturedModFiles(s, mod); !files) {
      PushResult(L, files);
      return 2;
    }
    if (!ReturnInit().empty()) {
      // This start was made for one replay on its own files and ends with a new one on the player's (kReturnInitArg).
      PushResult(L, std::unexpected(std::string("the game runs on a replay's own files")));
      return 2;
    }
    if (const auto may = MayLeaveFiles(s, mod); !may) {
      PushResult(L, may);
      return 2;
    }
    if (moho::UPDATES_GameFilesPending()) {
      // It is for the files this game runs on: the launcher would try to put it in place on the others.
      PushResult(L, std::unexpected(std::string("an update of these game files waits or is downloading")));
      return 2;
    }
    moho::CWldSessionLoaderImpl* const loader = moho::GetWldSessionLoader();
    if (
      moho::WLD_GetActiveSession() != nullptr || moho::WLD_GetFrameAction() != moho::EWldFrameAction::Inactive ||
      loader->mActiveLoadScenario != nullptr
    ) {
      PushResult(L, std::unexpected(std::string("a game is running or loading")));
      return 2;
    }
    if (moho::gStopBackgroundSim != nullptr) {
      moho::gStopBackgroundSim(); // the sim-speed probe reads the game's files too
    }
    const std::filesystem::path init = FeaturedModInit(s, mod);
    if (const std::string why = moho::DISK_SwitchGameData(init); !why.empty()) {
      PushResult(L, std::unexpected(why));
      return 2;
    }
    loader->ForgetScenarios();
    moho::USER_OpenNewSoundBanks();
    s.realInit = moho::PathToUtf8(init);
    LogLine(("on " + mod + "'s files now (" + s.realInit + "), without a new start").c_str());
    PushResult(L, {});
    return 2;
  }

  std::expected<void, std::string>
  RestartOnInit(const std::string& init, const std::string& tag, const std::vector<std::string>& extra);

  /**
   * ok, why = FafOnline_RestartOn(mod, action): starts the game again on `mod`'s files, with what the launcher does
   * next (`action`: its string, number and boolean fields, such as a host request) kept for the new start.
   */
  int RestartOnBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string mod = lua_isstring(L, 1) ? Lower(lua_tostring(L, 1)) : std::string();
    if (!lua_istable(L, 2)) {
      PushResult(L, std::unexpected(std::string("FafOnline_RestartOn takes the featured mod and a table")));
      return 2;
    }
    if (const auto files = FeaturedModFiles(s, mod); !files) {
      PushResult(L, files);
      return 2;
    }
    // Any other new start would end the search, and the party with it, without a word.
    if (const auto may = MayLeaveFiles(s, mod); !may) {
      PushResult(L, may);
      return 2;
    }
    std::vector<std::pair<std::string, JsonNode>> fields;
    lua_pushnil(L);
    while (lua_next(L, 2) != 0) {
      if (lua_type(L, -2) == LUA_TSTRING) { // a number key would be turned into a string in place and break lua_next
        const std::string key = lua_tostring(L, -2);
        switch (lua_type(L, -1)) {
        case LUA_TSTRING:
          fields.emplace_back(key, JsonString(lua_tostring(L, -1)));
          break;
        case LUA_TNUMBER:
          fields.emplace_back(key, JsonNumber(lua_tonumber(L, -1)));
          break;
        case LUA_TBOOLEAN:
          fields.emplace_back(key, JsonBool(lua_toboolean(L, -1) != 0));
          break;
        default:
          break;
        }
      }
      lua_pop(L, 1);
    }
    const double written = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::string text = ToJson(JsonObject({
      {"mod", JsonString(mod)},
      {"written", JsonNumber(written)},
      {"action", JsonObject(std::move(fields))},
    }));
    {
      std::ofstream out(ResumeFile(), std::ios::binary | std::ios::trunc);
      out << text;
      if (!out) {
        PushResult(L, std::unexpected("unwritable: " + moho::PathToUtf8(ResumeFile())));
        return 2;
      }
    }
    const std::string init = moho::PathToUtf8(FeaturedModInit(s, mod));
    LogLine(("starting the game again on " + mod + "'s files (" + init + ")").c_str());
    if (const auto started = RestartOnInit(init, mod, {kResumeArg}); !started) {
      std::error_code ignored;
      std::filesystem::remove(ResumeFile(), ignored);
      PushResult(L, started);
      return 2;
    }
    PushResult(L, {});
    return 2;
  }

  /**
   * Starts this program again with the same switches on another init file (`init`), with `extra` after them. Dropped
   * from the current ones: /init, /replay, /replayid and the switches a restart adds (/scfa_resume, /scfa_return_init).
   * A FAF client that can be signed in beside this game still is beside the next one (kBesideFafClientArg).
   */
  std::expected<void, std::string> RestartOnInit(
    const std::string& init,
    const std::string& tag,
    const std::vector<std::string>& extra
  )
  {
    const auto program = platform::process::CurrentProgram();
    if (!program) {
      return std::unexpected(program.error());
    }
    std::vector<std::string> args;
    const std::vector<std::string> current = scfa::online::WithoutInvite(platform::process::CurrentArgs());
    for (std::size_t i = 0; i < current.size(); ++i) {
      const std::string name = Lower(current[i]);
      // /scfa_watch_test: the launcher's test of a replay on its own files, once (launcher.lua).
      if (
        name == "/init" || name == "/replay" || name == "/replayid" || name == kReturnInitArg ||
        name == kLegacyReturnInitArg || name == "/scfa_watch_test"
      ) {
        ++i; // and its value
      } else if (name == "/log" && i + 1 < current.size()) {
        // game.log -> game.<tag>.log; a log an earlier restart named (game.faf-3835.log) goes back to its first part.
        std::filesystem::path log = moho::PathFromUtf8(current[++i]);
        std::string stem = moho::PathToUtf8(log.stem());
        stem = stem.substr(0, stem.find('.'));
        log.replace_filename(moho::PathFromUtf8(stem + "." + tag + moho::PathToUtf8(log.extension())));
        args.push_back(current[i - 1]);
        args.push_back(moho::PathToUtf8(log));
      } else if (name != kResumeArg && name != moho::kBesideFafClientArg) {
        args.push_back(current[i]);
      }
    }
    if (moho::CFG_FafClientMayBeSignedIn()) {
      args.push_back(moho::kBesideFafClientArg);
    }
    args.push_back("/init");
    args.push_back(init);
    args.insert(args.end(), extra.begin(), extra.end());
    moho::USER_SavePreferences();
    const auto started = platform::process::Start(*program, args);
    if (started) {
      moho::USER_SuppressPreferenceSaves(true);
    }
    return started;
  }

  /**
   * ok, why = FafOnline_PlayReplayOn(init, replay): starts the game again on the game files of `init` (a replay's own
   * FAF game version, readied by FafGameFiles_Prepare) playing `replay` at once, as FAF's client does with /replay.
   */
  int PlayReplayOnBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string init = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const std::string replay = lua_isstring(L, 2) ? lua_tostring(L, 2) : "";
    std::error_code error;
    const std::filesystem::path folder =
      std::filesystem::weakly_canonical(moho::ONLINE_CacheFolder() / "gamefiles", error);
    const std::filesystem::path wanted = std::filesystem::weakly_canonical(moho::PathFromUtf8(init), error);
    const auto [end, at] = std::mismatch(folder.begin(), folder.end(), wanted.begin(), wanted.end());
    if (init.empty() || end != folder.end() || !std::filesystem::is_regular_file(wanted, error)) {
      PushResult(L, std::unexpected("not a game files folder's init file: " + init));
      return 2;
    }
    if (replay.empty() || !std::filesystem::is_regular_file(moho::PathFromUtf8(replay), error)) {
      PushResult(L, std::unexpected("no replay at " + replay));
      return 2;
    }
    if (const auto may = MayLeaveFiles(s, {}); !may) { // a match never plays on a replay's own files
      PushResult(L, may);
      return 2;
    }
    // Back to the files the game was first started on, also after a second replay on other files.
    const std::string back = ReturnInit().empty() ? s.realInit : ReturnInit();
    const std::string tag =
      moho::PathToUtf8(wanted.parent_path().parent_path().filename()); // gamefiles/<faf-3835>/bin/init
    // The new start's launcher watches the replay (a resume of kind "watch", as RestartOn's), so it is the launcher
    // that knows the replay was played and takes the game back to `back` afterwards.
    std::string mod = Lower(moho::PathToUtf8(wanted.filename())); // init_faf.lua -> faf
    mod = mod.size() > 9 ? mod.substr(5, mod.size() - 9) : mod;
    const double written = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    {
      std::ofstream out(ResumeFile(), std::ios::binary | std::ios::trunc);
      out << ToJson(JsonObject({
        {"mod", JsonString(mod)},
        {"written", JsonNumber(written)},
        {"action", JsonObject({{"kind", JsonString("watch")}, {"path", JsonString(replay)}})},
      }));
      if (!out) {
        PushResult(L, std::unexpected("unwritable: " + moho::PathToUtf8(ResumeFile())));
        return 2;
      }
    }
    LogLine(("starting the game again on " + tag + "'s files to play " + replay).c_str());
    std::vector<std::string> extra{kResumeArg};
    if (!back.empty()) {
      extra.push_back(kReturnInitArg);
      extra.push_back(back);
    }
    const auto started = RestartOnInit(moho::PathToUtf8(wanted), tag, extra);
    if (!started) {
      std::error_code ignored;
      std::filesystem::remove(ResumeFile(), ignored);
    }
    PushResult(L, started);
    return 2;
  }

  /**
   * ok, why = FafOnline_ReturnFromReplayFiles(): in a game started on a replay's own game files, starts the game again
   * on the files it was first started on (the launcher calls it once that replay is over); false and why elsewhere.
   */
  int ReturnFromReplayFilesBody(
    lua_State* const L
  )
  {
    const std::string back = ReturnInit();
    if (back.empty()) {
      PushResult(L, std::unexpected(std::string("this game runs on its own files, not a replay's")));
      return 2;
    }
    LogLine(("starting the game again on " + back + " after the replay").c_str());
    const std::string name = Lower(moho::PathToUtf8(moho::PathFromUtf8(back).filename()));
    PushResult(L, RestartOnInit(back, name.starts_with("init_") ? name.substr(5, name.size() - 9) : "back", {}));
    return 2;
  }

  /**
   * Added in our engine implementation (issue #729). ok, why = FafOnline_RestartGame([check]): starts the game again on
   * the files it was started on, for options that take effect only at a start; quit this one after. With check true it
   * only says whether it could.
   */
  int RestartGameBody(
    lua_State* const L
  )
  {
    const Service& s = TheService();
    const std::string init = ReturnInit().empty() ? s.realInit : ReturnInit();
    if (init.empty()) {
      PushResult(L, std::unexpected(std::string("the game was started without an init file")));
      return 2;
    }
    if (lua_toboolean(L, 1) != 0) {
      if (!platform::process::CanStartPrograms()) {
        PushResult(L, std::unexpected(std::string("this system starts no programs for the game")));
      } else if (const auto program = platform::process::CurrentProgram(); !program) {
        PushResult(L, std::unexpected(program.error()));
      } else {
        PushResult(L, {});
      }
      return 2;
    }
    LogLine(("starting the game again on " + init + " for the options").c_str());
    PushResult(L, RestartOnInit(init, "restart", {}));
    return 2;
  }

  /**
   * This start took a resume of kind "watch" (a replay on its own game files, FafOnline_PlayReplayOn).
   */
  bool gWatchTaken = false;
  /**
   * A game session has run in this process (ONLINE_Frame): the replay of a "watch" start has begun.
   */
  bool gSessionSeen = false;

  /**
   * bool FafOnline_ReplayFilesDone(): on a replay's own game files, whether the game should go back to the files it was
   * first started on: the replay has been played (a session ran, none runs or loads now).
   */
  int ReplayFilesDoneBody(
    lua_State* const L
  )
  {
    const bool idle =
      moho::WLD_GetActiveSession() == nullptr && moho::WLD_GetFrameAction() == moho::EWldFrameAction::Inactive;
    lua_pushboolean(L, !ReturnInit().empty() && (!gWatchTaken || (gSessionSeen && idle)) ? 1 : 0);
    return 1;
  }

  /**
   * string|nil FafOnline_ReturnInit(): the init file a game on a replay's own files goes back to, or nil.
   */
  int ReturnInitBody(
    lua_State* const L
  )
  {
    const std::string back = ReturnInit();
    if (back.empty()) {
      lua_pushnil(L);
    } else {
      lua_pushstring(L, back.c_str());
    }
    return 1;
  }

  /**
   * table|nil FafOnline_TakeResume(): what the launcher was doing when it started this game again on its featured mod
   * (RestartOn), once: the file goes.
   */
  int TakeResumeBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    // Once per start: the launcher is made again after each match, with nothing left to resume.
    static bool taken = false;
    if (taken || !moho::CFG_GetArgOption(kResumeArg, 0, nullptr)) {
      lua_pushnil(L);
      return 1;
    }
    taken = true;
    std::string text;
    {
      std::ifstream in(ResumeFile(), std::ios::binary);
      text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::error_code ignored;
    std::filesystem::remove(ResumeFile(), ignored);
    const auto resume = ParseJson(text);
    const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    const JsonNode* const action = resume ? resume->Get("action") : nullptr;
    if (!resume || action == nullptr || action->kind != JsonNode::Kind::Object) {
      LogLine("started to resume, but there is nothing to resume");
      lua_pushnil(L);
      return 1;
    }
    if (resume->String("mod") != LoadedFeaturedMod(s) || now - resume->Number("written") > 300.0) {
      LogLine(("a resume for " + resume->String("mod") + " doesn't fit this start; dropped").c_str());
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    for (const auto& [key, value] : action->members) {
      switch (value.kind) {
      case JsonNode::Kind::String:
        SetField(L, key.c_str(), value.text);
        break;
      case JsonNode::Kind::Number:
        SetField(L, key.c_str(), value.number);
        break;
      case JsonNode::Kind::Bool:
        SetBool(L, key.c_str(), value.boolean);
        break;
      default:
        break;
      }
    }
    LogLine(("resuming on " + resume->String("mod") + ": " + action->String("kind")).c_str());
    gWatchTaken = gWatchTaken || action->String("kind") == "watch";
    return 1;
  }

  const char* ControlStateName(
    const ControlServiceClient::State state
  )
  {
    switch (state) {
    case ControlServiceClient::State::Stopped:
      return "off";
    case ControlServiceClient::State::Connecting:
      return "connecting";
    case ControlServiceClient::State::Live:
      return "live";
    case ControlServiceClient::State::Failed:
      return "failed";
    case ControlServiceClient::State::Unavailable:
      return "off";
    }
    return "off";
  }

  /**
   * Why this build can't join a game on our servers from the launcher, or empty when it can.
   */
  std::string ServerJoinUnavailable()
  {
#if SCFA_SERVER_MODE
    if (!moho::SERVERROOM_GamesOn()) {
      return "Games on our servers are turned off (net_ServerGames 0).";
    }
    return {};
#else
    return "This build of the game can't play on our servers (it was built without server mode).";
#endif
  }

  /**
   * Issue #352: a player's own lobby on our servers ("hosted") still in its lobby with a human seat nobody has: any
   * signed-in player may claim that seat as they join (ControlServiceClient::ClaimLobbySeat).
   */
  bool HasClaimableSeat(
    const ServerRoom& lobby
  )
  {
    if (lobby.origin != "hosted" || (lobby.state != "starting" && lobby.state != "lobby")) {
      return false;
    }
    for (const ServerSeat& seat : lobby.seats) {
      if (seat.kind != "ai" && seat.uid.empty()) {
        return true;
      }
    }
    return false;
  }

  /**
   * Why the player can't join `lobby` now, or empty.
   */
  std::string WhyNotJoinable(
    const ServerRoom& lobby
  )
  {
    if (std::string why = ServerJoinUnavailable(); !why.empty()) {
      return why;
    }
    if (lobby.join.empty() && HasClaimableSeat(lobby)) {
      return {};
    }
    if (lobby.join.empty()) {
      return lobby.watch.empty() ? "You have no seat in this game." : "You may only watch this game.";
    }
    if (lobby.state != "starting" && lobby.state != "lobby" && lobby.state != "game") {
      return "This game is over.";
    }
    if (lobby.seatGone) {
      return "You left this game: the server took you out of it."; // also before this start of the program
    }
    if (gServerRequest && gServerRequest->left.load()) {
      const std::lock_guard<std::mutex> lock(gServerRequest->lock);
      if (gServerRequest->lobbyKey == lobby.key) {
        return "You left this game: the server took you out of it.";
      }
    }
    if (TheService().memory.givenUp.contains(lobby.key)) {
      return "You gave up your seat in this game.";
    }
    return {};
  }

  /**
   * Why the player can't go into a room of the master server, or empty.
   */
  std::string WhyNotInRoom(
    const scfa::online::MasterRoom& room
  )
  {
    if (std::string why = ServerJoinUnavailable(); !why.empty() || room.member) {
      return why;
    }
    if (room.state != "open") {
      return "This game is starting.";
    }
    if (room.maxPlayers <= static_cast<int>(room.members.size())) {
      return "This room is full.";
    }
    if (const int mine = moho::SCFA_GetGameDataVersion(); room.gameVersion != mine) {
      return "It plays FAF's game version " + std::to_string(room.gameVersion) + "; you have " + std::to_string(mine) +
        ".";
    }
    return {};
  }

#if SCFA_SERVER_MODE
  /**
   * A join line as our servers hand it out: `/connectserver <address> /servertoken <token> /serveruid <uid>`; the
   * address, token and uid in `out`, false when one is missing.
   */
  bool ReadJoinLine(
    const std::string& line,
    std::string& address,
    std::string& token,
    long long& uid
  )
  {
    std::vector<std::string> words;
    std::string word;
    for (const char c : line) {
      if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
        if (!word.empty()) {
          words.push_back(std::move(word));
          word.clear();
        }
      } else {
        word += c;
      }
    }
    if (!word.empty()) {
      words.push_back(std::move(word));
    }
    bool haveUid = false;
    for (std::size_t i = 0; i + 1 < words.size(); ++i) {
      if (words[i] == "/connectserver") {
        address = words[i + 1];
      } else if (words[i] == "/servertoken") {
        token = words[i + 1];
      } else if (words[i] == "/serveruid") {
        char* end = nullptr;
        uid = std::strtoll(words[i + 1].c_str(), &end, 10);
        haveUid = end != nullptr && *end == 0 && uid > 0;
      }
    }
    return !address.empty() && !token.empty() && haveUid;
  }
#endif

#if SCFA_SERVER_MODE
  /**
   * Why no server game can start now (one runs or is on its way), or empty.
   */
  std::string ServerGameBusy(
    const Service& s
  )
  {
    if (s.match == MatchState::Preparing || s.match == MatchState::Running || s.match == MatchState::Ending) {
      return "a game is already running";
    }
    if (moho::WLD_GetActiveSession() != nullptr) {
      return "a game is already running";
    }
    return {};
  }

  /**
   * Connects to a server game with the player's join line (`/connectserver <address> /servertoken <token> /serveruid
   * <uid>`), as lobby `key`: the channel opens here, the server's answer comes in ONLINE_Frame (PollServerGame).
   */
  std::expected<void, std::string> BeginServerJoin(
    Service& s,
    const std::string& key,
    const std::string& joinLine
  )
  {
    std::string address;
    std::string token;
    long long uid = 0;
    if (!ReadJoinLine(joinLine, address, token, uid) || uid > 0x7FFFFFFFll) {
      return std::unexpected(std::string("the server's join line for this seat doesn't read"));
    }
    scfa::remote::SServerConnectRequest request;
    if (
      auto made = scfa::remote::MakeServerConnectRequest(address, token, static_cast<std::int32_t>(uid), request); !made
    ) {
      return std::unexpected(made.error());
    }
    request.playerName = s.haveMe ? s.me.login : s.auth.UserName();
    std::string error;
    if (!scfa::remote::BeginServerSession(request, error)) {
      return std::unexpected(error);
    }
    if (gServerRequest) {
      const std::lock_guard<std::mutex> lock(gServerRequest->lock);
      if (gServerRequest->lobbyKey == key) {
        gServerRequest->joined = true;
      }
    }
    s.serverGame = true;
    s.serverGameKey = key;
    // The player's own switches, as a FAF match gets them: FAF's lobby script puts the country (the flag), clan and
    // rating into the player's slot, which every other player's lobby shows and the server reads.
    moho::CFG_SetLaunchArgs(scfa::online::BuildPlayerArgs(s.haveMe ? &s.me : nullptr, "global"));
    s.endedFromLobby = false;
    s.match = MatchState::Preparing;
    s.matchMessage = "Connecting to the game server";
    LogLine(("server game " + key + ": connecting to " + address).c_str());
    return {};
  }

  /**
   * Goes into room `id`, or, in it and with its game on a server, to that game. The room's window tells the rest.
   */
  std::expected<void, std::string> JoinRoom(
    Service& s,
    const std::string& id,
    const std::string& code
  )
  {
    if (!s.rooms) {
      return std::unexpected(std::string("no room server is set up"));
    }
    const auto own = s.rooms->Look().own;
    if (!own || own->id != id) {
      s.roomLeft.clear();
      s.rooms->Join(id, code, moho::SCFA_GetGameDataVersion());
      return {};
    }
    if (own->join.empty()) {
      return {};
    }
    s.roomJoined = id;
    return BeginServerJoin(s, kRoomKey + id, own->join);
  }

  /**
   * Once a frame: the player goes to their room's lobby or game when it stands on a server, and leaves the room for
   * another game.
   */
  void PollRoom(
    Service& s
  )
  {
    if (!s.rooms) {
      return;
    }
    const bool inGame = s.match != MatchState::Idle && s.match != MatchState::Failed;
    const auto own = s.rooms->Look().own;
    const bool itsGame = own && s.roomJoined == own->id;
    const bool open = own && own->member && own->state == "open";
    // In the room's own lobby it goes on: the room server takes a player whose launcher is silent out of an open room.
    s.rooms->SetPaused(inGame && !(itsGame && open));
    if (!own) {
      return;
    }
    if (inGame) {
      if (!itsGame && open) {
        LogLine(("room " + own->id + ": left for another game").c_str());
        s.rooms->Leave();
        s.rooms->Forget();
      }
      return;
    }
    if (itsGame && s.match == MatchState::Idle) {
      // Back from its lobby or its game. After a failed join it stays, to be joined again.
      if (open) {
        LogLine(("room " + own->id + ": left with its lobby").c_str());
        s.rooms->Leave();
        s.roomLeft = own->id;
      }
      s.rooms->Forget();
      s.roomJoined.clear();
    } else if (!itsGame && !own->join.empty() && own->id != s.roomLeft && ServerGameBusy(s).empty()) {
      LogLine(("room " + own->id + (open ? ": its lobby is up, joining" : ": its game is ready, joining")).c_str());
      if (auto joined = JoinRoom(s, own->id, ""); !joined) {
        Fail(s, joined.error());
      }
    }
  }

  /**
   * The listing of player-hosted game `id` and the control service that lists it, or nulls.
   */
  std::pair<ControlServiceClient*, std::optional<PlayerGame>> FindPlayerGame(
    Service& s,
    const std::string& id
  )
  {
    for (const auto& control : s.controls) {
      for (PlayerGame& game : control->PlayerGames()) {
        if (game.id == id) {
          return {control.get(), std::move(game)};
        }
      }
    }
    return {nullptr, std::nullopt};
  }
#endif

  /**
   * Starts the game on our server whose lobby is `key`, with the player's own join line from its control service.
   */
  std::expected<void, std::string> JoinServerGame(
    Service& s,
    const std::string& key,
    const std::string& code
  )
  {
    if (std::string why = ServerJoinUnavailable(); !why.empty()) {
      return std::unexpected(why);
    }
#if SCFA_SERVER_MODE
    if (std::string why = ServerGameBusy(s); !why.empty()) {
      return std::unexpected(why);
    }
    if (key.starts_with(kRoomKey)) {
      return JoinRoom(s, key.substr(std::strlen(kRoomKey)), code);
    }
    if (key.starts_with(kPlayerGameKey)) {
      const std::string id = key.substr(std::strlen(kPlayerGameKey));
      auto [control, game] = FindPlayerGame(s, id);
      if (control == nullptr) {
        return std::unexpected(std::string("that game isn't listed any more"));
      }
      // The service keeps the seat for the player who claimed it, and gives them the same join line again.
      const std::optional<RunningMatch>& left = s.memory.left;
      const bool back = left && left->key == key && s.haveMe && left->account == s.me.id;
      if (game->state != "lobby" && !back) {
        return std::unexpected(std::string("that game has started"));
      }
      // One request to the master; its own time limit bounds the wait (the launcher shows "joining" meanwhile).
      auto seat = control->ClaimSeat(id, code);
      if (!seat) {
        return std::unexpected(seat.error());
      }
      auto begun = BeginServerJoin(s, key, seat->join);
      s.serverPassword = code;
      DropSeatMeeting(); // an earlier join's
      if (begun && net_ServerPunch) {
        gSeatMeeting = scfa::online::SeatMeeting::Start(
          {std::begin(kStunServers), std::end(kStunServers)},
          seat->punch,
          [raw = control,
           id,
           code](const std::vector<std::string>& outside) -> std::expected<std::vector<std::string>, std::string> {
          auto again = raw->ClaimSeat(id, code, outside);
          if (!again) {
            return std::unexpected(again.error());
          }
          return std::move(again->punch);
        }
        );
      }
      return begun;
    }
    const ServerRoom* found = nullptr;
    ControlServiceClient* foundControl = nullptr;
    std::vector<ServerRoom> lobbies;
    std::vector<ControlServiceClient*> lobbyControls;
    for (const auto& control : s.controls) {
      for (ServerRoom& lobby : control->Lobbies()) {
        lobbies.push_back(std::move(lobby));
        lobbyControls.push_back(control.get());
      }
    }
    for (std::size_t i = 0; i < lobbies.size(); ++i) {
      if (lobbies[i].key == key) {
        found = &lobbies[i];
        foundControl = lobbyControls[i];
      }
    }
    ServerRoom fromRequest;
    if (found == nullptr && gServerRequest) {
      // The player's own request: its lobby may be here before the service's event stream lists it.
      const std::lock_guard<std::mutex> lock(gServerRequest->lock);
      if (gServerRequest->lobbyKey == key && !gServerRequest->join.empty()) {
        fromRequest.key = key;
        fromRequest.state = gServerRequest->state;
        fromRequest.join = gServerRequest->join;
        found = &fromRequest;
      }
    }
    if (found == nullptr) {
      return std::unexpected(std::string("no such game on our servers"));
    }
    if (std::string why = WhyNotJoinable(*found); !why.empty()) {
      return std::unexpected(why);
    }
    if (found->join.empty() && foundControl != nullptr) {
      // Issue #352: an open seat of another player's lobby; one request to the service, as for a listed player game.
      auto join = foundControl->ClaimLobbySeat(key);
      if (!join) {
        return std::unexpected(join.error());
      }
      return BeginServerJoin(s, key, *join);
    }
    return BeginServerJoin(s, key, found->join);
#else
    (void)s;
    (void)key;
    (void)code;
    return std::unexpected(std::string("no server mode"));
#endif
  }

#if SCFA_SERVER_MODE
  /**
   * The lobby UI of a launcher's server game: FAF's lobby modules load again (their switches), then the task.
   */
  bool StartLauncherServerLobby()
  {
    if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
      ForgetLobbyModules(state);
    }
    return moho::SERVERROOM_StartForLauncher();
  }
#endif

  /**
   * Each frame while a server game starts or runs: the server's answer, and a channel lost outside the game.
   */
#if SCFA_SERVER_MODE
  /**
   * The hosted game (FafOnline_HostServerGame), once a frame: the host joins its own server once the server's lobby is
   * open (its log says "Lobby open"), and the listing says "playing" once the game runs.
   */
  void PollHostedGame(
    Service& s
  )
  {
    if (!gHostedGame) {
      return;
    }
    if (!gHostedJoinPending) {
      // From the launch on, also while the map loads, a new window comes in place of the crash dialog.
      if (const bool launched = s.serverGame && moho::SERVERROOM_Launched(); launched != gHostedLaunched) {
        gHostedLaunched = launched;
        scfa::diag::LeaveCrashDialogOut(launched ? gHostedGame->ServerThatGoesOn() : 0);
      }
      gHostedGame->SetPlaying(s.serverGame && moho::WLD_GetActiveSession() != nullptr);
      return;
    }
    if (!gHostedGame->Running()) {
      gHostedJoinPending = false;
      Fail(s, "the game server didn't start: " + gHostedGame->Status() + " (its log: " + gHostedGame->LogFile() + ")");
      return;
    }
    if (!gHostedGame->LobbyOpen()) {
      if (std::chrono::steady_clock::now() - gHostedJoinSince > std::chrono::minutes(2)) {
        gHostedJoinPending = false;
        gHostedGame->Stop();
        Fail(s, "the game server didn't open its lobby in 2 minutes (its log: " + gHostedGame->LogFile() + ")");
      }
      return;
    }
    // Issue #802: the host joins once the game knows how others reach it, so the launcher's line has said it; a warning
    // stays up 5 s. The address is decided within about 10 s of the start, so this adds nothing on most machines.
    const auto decided = gHostedGame->ReachDecidedAt();
    const auto now = std::chrono::steady_clock::now();
    if (now - gHostedJoinSince < std::chrono::seconds(20)) {
      if (!decided) {
        return;
      }
      const auto reach = gHostedGame->Reach();
      const bool warn = reach.cause == scfa::online::EReachCause::ForwardedCarrierNat ||
        reach.cause == scfa::online::EReachCause::ForwardedDoubleNat ||
        reach.cause == scfa::online::EReachCause::NotForwarded || reach.cause == scfa::online::EReachCause::NotYet;
      if (warn && now - *decided < std::chrono::seconds(5)) {
        return;
      }
    }
    gHostedJoinPending = false;
    if (auto joined = BeginServerJoin(s, kOwnGameKey, gHostedGame->HostJoinLine()); !joined) {
      Fail(s, joined.error());
    }
  }

  /**
   * Each frame of a server game's session: the match is on file from its first one, so that a start after a crash can
   * offer it, until the game is over.
   */
  void RememberServerMatch(
    Service& s,
    const moho::CWldSession& session
  )
  {
    Service::MatchMemory& memory = s.memory;
    if (!memory.seen) {
      memory.seen = true;
      memory.over = false;
      const std::string& key = s.serverGameKey;
      // Our servers' list gives the player's join line also while the game runs, and so does the list of games on
      // players' PCs. A room's gives none, and the server on this PC ends with this game.
      if (key.find('/') != std::string::npos && key != kOwnGameKey && !key.starts_with(kRoomKey)) {
        const std::filesystem::path file = moho::PEERRETURN_MatchFile();
        RunningMatch match;
        match.key = key;
        match.account = s.haveMe ? s.me.id : std::string();
        match.startedUnix =
          std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        for (const auto& control : s.controls) {
          for (const ServerRoom& lobby : control->Lobbies()) {
            if (lobby.key == key) {
              match.title = lobby.name;
              match.map = lobby.map;
            }
          }
          for (const PlayerGame& game : control->PlayerGames()) {
            if (kPlayerGameKey + game.id == key) {
              match.title = game.name;
              match.map = game.map;
            }
          }
        }
        if (const auto before = LoadRunningMatch(file); before && before->key == key) {
          match.startedUnix = before->startedUnix; // back in the same match
        }
        if (const auto saved = SaveRunningMatch(file, match); !saved) {
          LogLine(("server game " + key + ": no way back after a crash: " + saved.error()).c_str());
        }
      }
    }
    // A match that its server ended is over too: no later server takes it up again, so nobody is asked back.
    std::string words;
    const bool closed = scfa::remote::ServerSessionEnd(&words) == scfa::remote::EServerGameEnd::Closed;
    if (!memory.over && (session.IsGameOver != 0 || (closed && scfa::remote::ClosedForGood(words)))) {
      memory.over = true;
      ForgetRunningMatch(moho::PEERRETURN_MatchFile());
    }
    memory.linkLost = !scfa::remote::ServerSessionUp() || scfa::remote::ServerSessionQuietUs() > 3'000'000u;
  }
#endif

  void PollServerGame(
    Service& s
  )
  {
#if SCFA_SERVER_MODE
    if (gSeatMeeting && (!s.serverGame || s.match != MatchState::Preparing)) {
      gSeatMeeting->Finish(); // the join was given up
    }
    if (!s.serverGame) {
      return;
    }
    if (s.match == MatchState::Preparing) {
      if (gSeatMeeting) {
        const auto stun = gSeatMeeting->StunServers();
        const auto host = gSeatMeeting->Host();
        const auto outside = scfa::remote::MeetServerSession(stun, host);
        gSeatMeeting->SetOutside(outside);
        LogSeatMeeting(stun.size(), outside, host);
      }
      std::string error;
      const auto started = scfa::remote::PollServerSession(&StartLauncherServerLobby, error);
      if (gSeatMeeting && started != scfa::remote::EServerSessionStart::NotRequested) {
        gSeatMeeting->Finish(); // met, or not
      }
      switch (started) {
      case scfa::remote::EServerSessionStart::NotRequested:
        return;
      case scfa::remote::EServerSessionStart::Started:
        s.match = MatchState::Running;
        s.matchMessage = "On the game server: waiting for its lobby";
        LogLine(("server game " + s.serverGameKey + ": connected").c_str());
        return;
      case scfa::remote::EServerSessionStart::Failed:
        moho::SERVERROOM_End();
        s.serverGame = false;
        Fail(s, error);
        LogLine(("server game " + s.serverGameKey + ": " + error).c_str());
        return;
      }
    }
    if (
      const moho::CWldSession* const session = moho::WLD_GetActiveSession();
      session != nullptr && (s.match == MatchState::Running || s.match == MatchState::Ending)
    ) {
      RememberServerMatch(s, *session);
    }
    if (s.match != MatchState::Running) {
      return;
    }
    if (moho::WLD_GetActiveSession() != nullptr || moho::WLD_GetFrameAction() != moho::EWldFrameAction::Inactive) {
      return;
    }
    if (scfa::remote::client::HasServerLaunch()) {
      // The server launched the game, and it neither loads nor runs any more. `ExitGame` ends the session alone, and
      // FAF's Lua calls it wherever the game has no `/gpgnet`, as on the score screen; a map that can't be loaded ends
      // before there is a session. The other way out goes through ONLINE_ReturnToLauncherInsteadOfQuitting.
      FinishMatch(s);
      return;
    }
    if (!scfa::remote::ServerSessionUp()) {
      // The channel is gone before a game began (in the lobby or while it waited): back to the launcher, saying so.
      std::string why = scfa::remote::TakeServerMoveFailure(); // on the way from its lobby to the game server
      if (why.empty()) {
        why = "The connection to the game server was lost.";
      }
      LogLine(("server game " + s.serverGameKey + ": " + why).c_str());
      s.endedFromLobby = true;
      FinishMatch(s);
      Fail(s, why);
    }
#else
    (void)s;
#endif
  }

  /**
   * table FafOnline_ServerGames(): the lobbies of our control services, each a table: key, host, name, state, kind,
   * origin, tournament, map, service, humans, humanSeats, aiSeats, openSeats.
   */
  int ServerGamesBody(
    lua_State* const L
  )
  {
    lua_newtable(L);
    int index = 1;
    for (const auto& control : TheService().controls) {
      for (const ServerRoom& lobby : control->Lobbies()) {
        int humans = 0;
        int humanSeats = 0;
        int aiSeats = 0;
        int openSeats = 0;
        for (const ServerSeat& seat : lobby.seats) {
          if (seat.kind == "ai") {
            ++aiSeats;
          } else {
            ++humanSeats;
            if (seat.uid.empty()) {
              ++openSeats;
            } else {
              ++humans;
            }
          }
        }
        lua_newtable(L);
        SetField(L, "key", lobby.key);
        SetField(L, "host", lobby.host);
        SetField(L, "name", lobby.name);
        SetField(L, "state", lobby.state);
        SetField(L, "kind", lobby.kind);
        SetField(L, "origin", lobby.origin);
        SetField(L, "tournament", lobby.tournament);
        SetField(L, "map", lobby.map);
        SetField(L, "service", control->Address());
        SetField(L, "humans", static_cast<double>(humans));
        SetField(L, "humanSeats", static_cast<double>(humanSeats));
        SetField(L, "aiSeats", static_cast<double>(aiSeats));
        SetField(L, "openSeats", static_cast<double>(openSeats));
        SetField(L, "minConnectionKBps", static_cast<double>(lobby.minConnectionKBps));
        SetBool(L, "seated", !lobby.join.empty());
        SetBool(L, "stale", lobby.stale);
        const std::string why = WhyNotJoinable(lobby);
        SetBool(L, "joinable", why.empty());
        SetField(L, "why", why);
        lua_rawseti(L, -2, index++);
      }
#if SCFA_SERVER_MODE
      // Player-hosted games the master server lists (docs/servers/CLIENT_SERVER.md): their seats are claimed when
      // joined.
      const Service& s = TheService();
      const std::string myUid = s.haveMe ? s.me.id : std::string();
      for (const PlayerGame& game : control->PlayerGames()) {
        lua_newtable(L);
        SetField(L, "key", std::string(kPlayerGameKey) + game.id);
        SetField(L, "host", game.hostName);
        SetField(L, "name", game.name);
        SetField(L, "state", game.state);
        SetField(L, "kind", "player");
        SetField(L, "origin", "player");
        SetField(L, "tournament", "");
        SetField(L, "map", game.map);
        SetField(L, "service", control->Address());
        SetField(L, "region", game.region);
        SetField(L, "version", game.version);
        SetField(L, "humans", static_cast<double>(game.players));
        SetField(L, "humanSeats", static_cast<double>(game.maxPlayers));
        SetField(L, "aiSeats", 0.0);
        SetField(L, "openSeats", static_cast<double>(game.openSeats));
        SetField(L, "minConnectionKBps", 0.0);
        SetBool(L, "password", game.password);
        SetBool(L, "seated", false);
        SetBool(L, "stale", false);
        std::string why = ServerJoinUnavailable();
        if (why.empty() && !myUid.empty() && std::to_string(game.hostUid) == myUid) {
          why = "This is your own game.";
        } else if (why.empty() && game.state != "lobby") {
          why = "This game has started.";
        } else if (why.empty() && game.openSeats <= 0) {
          why = "This game is full.";
        } else if (why.empty() && !game.version.empty() && game.version != scfa::diag::BuildVersion()) {
          why = "Its host plays build " + game.version + "; you need the same build.";
        }
        SetBool(L, "joinable", why.empty());
        SetField(L, "why", why);
        lua_rawseti(L, -2, index++);
      }
#endif
    }
    if (const auto& rooms = TheService().rooms) {
      for (const scfa::online::MasterRoom& room : rooms->Look().rooms) {
        lua_newtable(L);
        SetField(L, "key", kRoomKey + room.id);
        const auto owner = std::find_if(room.members.begin(), room.members.end(), [](const auto& member) {
          return member.owner;
        });
        SetField(L, "host", owner == room.members.end() ? std::string() : owner->name);
        SetField(L, "name", room.name);
        SetField(L, "state", room.state == "open" ? "lobby" : room.state == "launching" ? "playing" : "ended");
        SetField(L, "kind", "room");
        SetField(L, "origin", "room");
        SetField(L, "tournament", "");
        SetField(L, "map", room.map);
        SetField(L, "region", room.region);
        SetField(L, "humans", static_cast<double>(room.members.size()));
        SetField(L, "humanSeats", static_cast<double>(room.maxPlayers));
        SetField(L, "aiSeats", 0.0);
        const int open = room.maxPlayers - static_cast<int>(room.members.size());
        SetField(L, "openSeats", static_cast<double>(std::max(open, 0)));
        SetField(L, "minConnectionKBps", 0.0);
        SetBool(L, "password", room.needsCode && !room.member);
        SetBool(L, "seated", room.member);
        SetBool(L, "stale", false);
        const std::string why = WhyNotInRoom(room);
        SetBool(L, "joinable", why.empty());
        SetField(L, "why", why);
        lua_rawseti(L, -2, index++);
      }
    }
    return 1;
  }

  /**
   * table FafOnline_Room(): the room the player is in, with id, name, map, region, gameVersion, maxPlayers, state,
   * waiting, error, yours, ready, allReady, joined and members = {{name, ready, owner}, ...}; and always busy, refusal
   * and regions. Nil without a room server.
   */
  int RoomBody(
    lua_State* const L
  )
  {
    const Service& s = TheService();
    if (!s.rooms) {
      lua_pushnil(L);
      return 1;
    }
    const scfa::online::MasterRooms::View view = s.rooms->Look();
    lua_newtable(L);
    SetBool(L, "busy", view.busy);
    SetField(L, "refusal", view.refusal);
    lua_pushstring(L, "regions");
    lua_newtable(L);
    int index = 0;
    for (const std::string& region : view.regions) {
      lua_pushstring(L, region.c_str());
      lua_rawseti(L, -2, ++index);
    }
    lua_rawset(L, -3);
    if (!view.own) {
      return 1;
    }
    const scfa::online::MasterRoom& own = *view.own;
    SetField(L, "id", own.id);
    SetField(L, "name", own.name);
    SetField(L, "map", own.map);
    SetField(L, "region", own.region);
    SetField(L, "gameVersion", static_cast<double>(own.gameVersion));
    SetField(L, "maxPlayers", static_cast<double>(own.maxPlayers));
    SetField(L, "state", own.state);
    SetField(L, "waiting", own.waiting);
    SetField(L, "error", own.error);
    SetBool(L, "lobby", own.lobby);
    SetBool(L, "yours", own.yours);
    SetBool(L, "allReady", own.AllReady());
    SetBool(L, "joined", s.roomJoined == own.id);

    bool ready = false;
    lua_pushstring(L, "members");
    lua_newtable(L);
    index = 0;
    for (const scfa::online::RoomMember& member : own.members) {
      lua_newtable(L);
      SetField(L, "name", member.name);
      SetBool(L, "ready", member.ready);
      SetBool(L, "owner", member.owner);
      SetBool(L, "you", member.you);
      ready = ready || (member.you && member.ready);
      lua_rawseti(L, -2, ++index);
    }
    lua_rawset(L, -3);
    SetBool(L, "ready", ready);
    return 1;
  }

  /**
   * ok, why = FafOnline_MakeRoom{name, map, region, players, code}: a room of the player's on the room server.
   */
  int MakeRoomBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    std::string why = ServerJoinUnavailable();
    if (why.empty() && !s.rooms) {
      why = "no room server is set up";
    }
    if (why.empty() && !lua_istable(L, 1)) {
      why = "FafOnline_MakeRoom takes a table";
    }
    if (!why.empty()) {
      PushResult(L, std::unexpected(why));
      return 2;
    }
    scfa::online::NewRoom room;
    room.name = TableString(L, 1, "name");
    room.map = TableString(L, 1, "map");
    room.region = TableString(L, 1, "region");
    room.code = TableString(L, 1, "code");
    room.maxPlayers = static_cast<int>(std::clamp(TableNumber(L, 1, "players").value_or(2.0), 2.0, 16.0));
    room.gameVersion = moho::SCFA_GetGameDataVersion();
    s.rooms->Make(room);
    PushResult(L, {});
    return 2;
  }

  /**
   * FafOnline_RoomDo(what): 'ready', 'notready', 'start', 'leave', or 'forget' a room that failed or closed.
   */
  int RoomDoBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const char* const text = lua_tostring(L, 1);
    const std::string_view what = text != nullptr ? text : "";
    if (!s.rooms) {
      return 0;
    }
    if (what == "ready" || what == "notready") {
      s.rooms->SetReady(what == "ready");
    } else if (what == "start") {
      s.rooms->StartGame();
    } else if (what == "leave") {
      s.rooms->Leave();
    } else if (what == "forget") {
      s.rooms->Forget();
    }
    return 0;
  }

  /**
   * One host request record (`request` in the service's answers) into `job`, under its lock.
   */
  void ReadRequestRecord(
    ServerRequestJob& job,
    const JsonNode& record,
    const std::string& myUid
  )
  {
    const std::lock_guard<std::mutex> lock(job.lock);
    if (const std::string ref = record.String("ref"); !ref.empty()) {
      job.ref = ref;
    }
    if (const std::string state = record.String("state"); !state.empty()) {
      job.state = state;
    }
    const JsonNode* const position = record.Get("position");
    job.position =
      position != nullptr && position->kind == JsonNode::Kind::Number ? static_cast<int>(position->number) : 0;
    job.message = record.String("reason");
    job.waitingFor = record.String("waiting_for");
    const JsonNode* const download = record.Get("download");
    const bool downloading = download != nullptr && download->kind == JsonNode::Kind::Object;
    job.downloadDone = downloading ? download->Number("done") : 0.0;
    job.downloadTotal = downloading ? download->Number("total") : 0.0;
    const JsonNode* const lobby = record.Get("lobby");
    if (lobby == nullptr || lobby->kind != JsonNode::Kind::Object) {
      return;
    }
    const std::string host = record.String("host");
    if (const std::string id = lobby->String("id"); !id.empty() && !host.empty()) {
      job.lobbyKey = host + "/" + id;
    }
    // The player's seat: their FAF id, else seat 1 (the service makes the requesting player seat 1).
    if (const JsonNode* const seats = lobby->Get("seats"); seats != nullptr && seats->kind == JsonNode::Kind::Array) {
      std::string first;
      for (const JsonNode& seat : seats->items) {
        const JsonNode* const uid = seat.Get("uid");
        const std::string join = seat.String("join");
        if (!myUid.empty() && uid != nullptr && uid->text == myUid && !join.empty()) {
          job.join = join;
          return;
        }
        if (seat.Number("seat") == 1 && !join.empty()) {
          first = join;
        }
      }
      if (!first.empty()) {
        job.join = first;
      }
    }
  }

  [[nodiscard]] bool RequestOver(
    const std::string& state
  )
  {
    return state == "ended" || state == "refused" || state == "cancelled" || state == "failed";
  }

  /**
   * ok, why = FafOnline_RequestServerGame{map, seats = {"human" | an AI's name ...} (after the player's own), options =
   * {key = value}, host, region, byPing}: asks the first of our control services for a game the player hosts.
   */
  int RequestServerGameBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const auto fail = [L](std::string why) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, why.c_str());
      return 2;
    };
    if (std::string why = ServerJoinUnavailable(); !why.empty()) {
      return fail(why);
    }
    ControlServiceClient* const target = RequestControl(s);
    if (target == nullptr) {
      return fail("no control service of ours is set up or reached (control-services.txt)");
    }
    if (gServerRequest && !gServerRequest->done.load()) {
      return fail("a request of yours is still on its way: cancel it first");
    }
    if (!lua_istable(L, 1)) {
      return fail("FafOnline_RequestServerGame takes a table");
    }
    ServerGameRequest request;
    request.map = TableString(L, 1, "map");
    if (request.map.empty()) {
      return fail("the request needs a map");
    }
    lua_pushstring(L, "seats");
    lua_gettable(L, 1);
    if (lua_istable(L, -1)) {
      const int seats = lua_gettop(L);
      for (int i = 1; i <= 16; ++i) {
        lua_rawgeti(L, seats, i);
        const bool more = lua_isstring(L, -1) != 0;
        if (more) {
          request.otherSeats.emplace_back(lua_tostring(L, -1));
        }
        lua_pop(L, 1);
        if (!more) {
          break;
        }
      }
    }
    lua_pop(L, 1);
    // Our servers host players against players: another seat must be a player's (the AI may fill the rest). The
    // control service and the host refuse it too; this says so before asking.
    if (std::find(request.otherSeats.begin(), request.otherSeats.end(), "human") == request.otherSeats.end()) {
      return fail("games on our servers are for 2 or more players: make another seat a player (AI may fill the rest)");
    }
    lua_pushstring(L, "options");
    lua_gettable(L, 1);
    if (lua_istable(L, -1)) {
      const int options = lua_gettop(L);
      lua_pushnil(L);
      while (lua_next(L, options) != 0) {
        // A number key would be turned into a string in place and break lua_next: strings only.
        if (lua_type(L, -2) == LUA_TSTRING && lua_isstring(L, -1)) {
          request.options[lua_tostring(L, -2)] = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);
    request.host = TableString(L, 1, "host");
    request.region = TableString(L, 1, "region");
    request.byPing = TableBool(L, 1, "byPing");

    if (gServerRequest && gServerRequest->worker.joinable()) {
      gServerRequest->worker.join(); // done: it has returned
    }
    auto job = std::make_shared<ServerRequestJob>();
    job->service = target->Address();
    const std::string myUid = s.haveMe ? s.me.id : std::string();
    auto client =
      std::make_shared<ControlServiceClient>(job->service, std::string("scfa-re-client/") + scfa::diag::BuildVersion());
    client->SetTokens(s.Tokens());
    job->worker = std::thread([job, client, request, myUid] {
      const auto finish = [&job](const char* state, std::string why) {
        {
          const std::lock_guard<std::mutex> lock(job->lock);
          job->state = state;
          job->message = std::move(why);
        }
        job->done = true;
      };
      auto answer = client->RequestGame(request);
      if (!answer) {
        // A host takes one request per player: one still open (the game left without its end, a restart) is the
        // player's to rejoin or cancel, so it is followed instead.
        bool adopted = false;
        if (auto mine = client->PlayerRequests(); mine) {
          if (
            const JsonNode* const list = mine->Get("requests"); list != nullptr && list->kind == JsonNode::Kind::Array
          ) {
            for (const JsonNode& record : list->items) {
              const std::string state = record.String("state");
              if (!state.empty() && state != "unknown" && !RequestOver(state)) {
                ReadRequestRecord(*job, record, myUid);
                // Not joined by itself: the player asked for a new game; this one is theirs to join from the list or
                // cancel.
                job->joined = true;
                adopted = true;
                break;
              }
            }
          }
        }
        if (!adopted) {
          LogLine(("server request for " + request.map + " failed: " + answer.error()).c_str());
          finish("failed", answer.error());
          return;
        }
        LogLine(
          ("server request: following the player's open request " + job->ref + " (" + answer.error() + ")").c_str()
        );
      } else {
        if (const JsonNode* const record = answer->Get("request")) {
          ReadRequestRecord(*job, *record, myUid);
        }
        LogLine(("server request " + job->ref + " sent: " + request.map).c_str());
      }
      auto next = std::chrono::steady_clock::now();
      while (!job->stop.load()) {
        if (job->cancel.load()) {
          std::string ref;
          {
            const std::lock_guard<std::mutex> lock(job->lock);
            ref = job->ref;
          }
          auto cancelled = client->CancelRequest(ref);
          finish(cancelled ? "cancelled" : "failed", cancelled ? std::string() : cancelled.error());
          LogLine(
            ("server request " + ref + (cancelled ? " cancelled" : " not cancelled: " + cancelled.error())).c_str()
          );
          return;
        }
        {
          const std::lock_guard<std::mutex> lock(job->lock);
          if (RequestOver(job->state)) {
            break;
          }
        }
        if (std::chrono::steady_clock::now() >= next) {
          next = std::chrono::steady_clock::now() + std::chrono::seconds(2);
          std::string ref;
          {
            const std::lock_guard<std::mutex> lock(job->lock);
            ref = job->ref;
          }
          if (auto followed = client->FollowRequest(ref); followed) {
            if (const JsonNode* const record = followed->Get("request")) {
              ReadRequestRecord(*job, *record, myUid);
            }
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      job->done = true;
    });
    gServerRequest = job;
    lua_pushboolean(L, 1);
    lua_pushnil(L);
    return 2;
  }

  /**
   * table FafOnline_ServerRequest(): the player's request (state, message, position, waitingFor, downloadDone and
   * downloadTotal in bytes while the host downloads its map, ref, lobbyKey, ready: its lobby has the player's seat to.
   */
  int ServerRequestBody(
    lua_State* const L
  )
  {
    if (!gServerRequest) {
      lua_pushnil(L);
      return 1;
    }
    ServerRequestJob& job = *gServerRequest;
    const std::lock_guard<std::mutex> lock(job.lock);
    lua_newtable(L);
    SetField(L, "state", job.state);
    SetField(L, "message", job.message);
    SetField(L, "position", static_cast<double>(job.position));
    SetField(L, "waitingFor", job.waitingFor);
    SetField(L, "downloadDone", job.downloadDone);
    SetField(L, "downloadTotal", job.downloadTotal);
    SetField(L, "ref", job.ref);
    SetField(L, "lobbyKey", job.lobbyKey);
    SetField(L, "service", job.service);
    SetBool(L, "ready", !job.join.empty() && !job.lobbyKey.empty() && !RequestOver(job.state) && !job.joined.load());
    SetBool(L, "joined", job.joined.load());
    SetBool(L, "left", job.left.load());
    SetBool(L, "cancelling", job.cancel.load() && !job.done.load());
    return 1;
  }

  /**
   * ok, why = FafOnline_CancelServerRequest(): cancels the player's request; FafOnline_ServerRequest says when.
   */
  int CancelServerRequestBody(
    lua_State* const L
  )
  {
    if (!gServerRequest || gServerRequest->done.load()) {
      PushResult(L, std::unexpected(std::string("no request of yours is on its way")));
      return 2;
    }
    gServerRequest->cancel = true;
    PushResult(L, {});
    return 2;
  }

  /**
   * FafOnline_ForgetServerRequest(): the launcher has shown a finished request's end; it goes.
   */
  int ForgetServerRequestBody(
    lua_State* const L
  )
  {
    (void)L;
    if (gServerRequest && gServerRequest->done.load()) {
      if (gServerRequest->worker.joinable()) {
        gServerRequest->worker.join();
      }
      gServerRequest.reset();
    }
    return 0;
  }

  /**
   * ok, why = FafOnline_JoinServer(key[, code]): joins the game on our server whose lobby is `key` (<host>/<id>), or
   * the player-hosted game `player/<id>` (with its join code, when it has one).
   */
  int JoinServerBody(
    lua_State* const L
  )
  {
    const char* const key = lua_tostring(L, 1);
    const char* const code = lua_gettop(L) >= 2 && lua_isstring(L, 2) ? lua_tostring(L, 2) : nullptr;
    PushResult(L, JoinServerGame(TheService(), key != nullptr ? key : "", code != nullptr ? code : ""));
    return 2;
  }

  /**
   * The match the player fell out of, as the launcher shows it.
   */
  struct LeftMatch
  {
    RunningMatch match;
    const char* stage = "checking"; ///< checking, waiting, returning, ended, refused
    std::string why;
    double secondsLeft = -1.0;
    std::optional<ServerRoom> room; ///< Server: the match in the servers' list
  };

  /**
   * A match older than this is over on every server, and its file is dropped unseen.
   */
  constexpr std::chrono::hours kMatchKept{12};

  /**
   * The file's match, read again every 2 s: another window that crashed leaves one behind too.
   */
  const std::optional<RunningMatch>& LeftOnFile(
    Service& s
  )
  {
    Service::MatchMemory& memory = s.memory;
    const auto now = std::chrono::steady_clock::now();
    if (memory.readAt == std::chrono::steady_clock::time_point{} || now - memory.readAt > std::chrono::seconds(2)) {
      memory.readAt = now;
      const std::filesystem::path file = moho::PEERRETURN_MatchFile();
      memory.left = LoadRunningMatch(file);
      if (memory.left) {
        const auto unixNow =
          std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch());
        if (unixNow.count() - memory.left->startedUnix > std::chrono::seconds(kMatchKept).count()) {
          ForgetRunningMatch(file);
          memory.left.reset();
        }
      }
    }
    return memory.left;
  }

  /**
   * The player is done with the match left behind.
   */
  void DropLeftMatch(
    Service& s
  )
  {
    ForgetRunningMatch(moho::PEERRETURN_MatchFile());
    s.memory.left.reset();
  }

  std::optional<LeftMatch> LookAtLeftMatch(
    Service& s
  )
  {
    // Not in a match, and not on the way to another one.
    const bool idle = s.match == MatchState::Idle || s.match == MatchState::Failed;
    const bool returning = s.memory.returning && s.match == MatchState::Preparing;
    if (!idle && !returning) {
      return std::nullopt;
    }
    s.memory.returning = returning;
    const FafAuth::State signIn = s.auth.GetState();
    if (!s.SignedIn() && signIn != FafAuth::State::Working) {
      return std::nullopt; // nobody to give a seat back to
    }
    const std::optional<RunningMatch>& file = LeftOnFile(s);
    if (!file || (s.haveMe && !file->account.empty() && file->account != s.me.id)) {
      return std::nullopt;
    }
    LeftMatch left;
    left.match = *file;
    if (left.match.kind == RunningMatch::Kind::Peers) {
      if (!s.haveMe) {
        return left;
      }
      moho::SReturnState state = moho::PEERRETURN_State(left.match);
      left.why = std::move(state.why);
      left.secondsLeft = state.secondsLeft;
      switch (state.stage) {
      case moho::SReturnState::EStage::None:
        return std::nullopt;
      case moho::SReturnState::EStage::Waiting:
        if (moho::ONLINE_ReturnFacts(left.match).gamesKnown) { // else still "checking"
          left.stage = "waiting";
        }
        break;
      case moho::SReturnState::EStage::Returning:
        left.stage = "returning";
        break;
      case moho::SReturnState::EStage::Ended:
        left.stage = "ended";
        break;
      case moho::SReturnState::EStage::Refused:
        left.stage = "refused";
        break;
      }
      return left;
    }
    std::vector<scfa::online::ServerListing> listings;
    for (const auto& control : s.controls) {
      listings.push_back({control->Listed(), control->Lobbies(), control->Hosts(), control->PlayerGames()});
    }
    const auto now = std::chrono::steady_clock::now();
    scfa::online::ServerReturn view = s.memory.watch.Look(left.match, listings, now);
    if (returning) {
      left.stage = "returning";
    } else if (view.stage == scfa::online::ServerReturn::Stage::Waiting) {
      left.stage = "waiting"; // the join line is this account's own, whoever the file names
      left.secondsLeft = scfa::online::SeatSecondsLeft(*view.room, now);
    } else if (!s.haveMe) {
      return left; // whose match it is comes with FAF's lobby
    } else if (view.stage == scfa::online::ServerReturn::Stage::Ended) {
      left.stage = "ended";
    } else if (view.stage == scfa::online::ServerReturn::Stage::Refused) {
      left.stage = "refused";
    }
    left.why = std::move(view.why);
    left.room = std::move(view.room);
    return left;
  }

  /**
   * table|nil FafOnline_RunningMatch(): the match the player's game crashed in: kind (server, peers), key, title, map,
   * startedUnix, featuredMod, ask (the player wasn't asked yet), stage (checking, waiting, returning, ended, refused),
   * why, secondsLeft (nil when nobody knows), gameSeconds, players = {{name, ai, lost, gone}}, host (our servers).
   */
  int RunningMatchBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    std::optional<LeftMatch> left = LookAtLeftMatch(s);
    const std::string_view stage = left ? left->stage : "";
    if (left && left->match.put && (stage == "ended" || stage == "refused")) {
      if (left->match.kind == RunningMatch::Kind::Peers) {
        moho::PEERRETURN_GiveUp(left->match);
      }
      DropLeftMatch(s); // put off, and now there is nothing to come back to
      left.reset();
    }
    if (!left) {
      lua_pushnil(L);
      return 1;
    }
    const RunningMatch& match = left->match;
    lua_newtable(L);
    SetField(L, "kind", match.kind == RunningMatch::Kind::Server ? "server" : "peers");
    SetField(L, "key", match.key);
    SetField(L, "title", match.title);
    SetField(L, "map", match.map);
    SetField(L, "startedUnix", static_cast<double>(match.startedUnix));
    SetField(L, "featuredMod", match.featuredMod);
    SetBool(L, "ask", !match.put && !s.memory.answered && stage != "checking" && stage != "returning");
    SetField(L, "stage", left->stage);
    SetField(L, "why", left->why);
    if (left->secondsLeft >= 0.0) {
      SetField(L, "secondsLeft", left->secondsLeft);
    }
    const auto player = [L](const int index, const std::string& name, const bool lost, const bool gone) {
      lua_newtable(L);
      SetField(L, "name", name);
      SetBool(L, "lost", lost);
      SetBool(L, "gone", gone);
      lua_rawseti(L, -2, index);
    };
    int index = 0;
    lua_pushstring(L, "players");
    lua_newtable(L);
    if (left->room) {
      for (const ServerSeat& seat : left->room->seats) {
        if (seat.kind == "ai") {
          continue; // only asked for: the hosting player's lobby decides which computer players there are
        }
        const auto& players = left->room->players;
        const auto state = std::find_if(players.begin(), players.end(), [&seat](const ServerRoom::Player& one) {
          return one.name == seat.name;
        });
        const bool known = state != players.end();
        player(++index, seat.name, known && state->lost, known && state->gone);
      }
    } else {
      for (const scfa::online::RunningMatchPeer& peer : match.peers) {
        player(++index, peer.login, false, false);
      }
    }
    lua_rawset(L, -3);
    // Without the server's own clock: how long ago the match began.
    double gameSeconds = std::max(0.0, static_cast<double>(std::time(nullptr) - match.startedUnix));
    if (left->room) {
      SetField(L, "host", left->room->host);
      if (left->room->gameSeconds > 0) {
        gameSeconds = static_cast<double>(left->room->gameSeconds);
      }
    }
    SetField(L, "gameSeconds", gameSeconds);
    return 1;
  }

  /**
   * ok, why = FafOnline_ReturnToMatch(): takes the player's seat in that match again.
   */
  int ReturnToMatchBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::optional<LeftMatch> left = LookAtLeftMatch(s);
    if (left && moho::gStopBackgroundSim != nullptr) {
      moho::gStopBackgroundSim(); // the sim-speed probe would take the way back's time
    }
    std::expected<void, std::string> begun;
    if (!left) {
      begun = std::unexpected(std::string("there is no game to return to"));
    } else if (left->match.kind == RunningMatch::Kind::Peers) {
      begun = moho::PEERRETURN_Begin(left->match);
    } else {
      begun = JoinServerGame(s, left->match.key, "");
    }
    s.memory.answered = true;
    s.memory.returning = begun.has_value();
    PushResult(L, begun);
    return 2;
  }

  /**
   * FafOnline_PutRunningMatch(): "Not now": the match is shown from now on, but not asked about.
   */
  int PutRunningMatchBody(
    lua_State* const L
  )
  {
    (void)L;
    Service& s = TheService();
    PutRunningMatch(moho::PEERRETURN_MatchFile());
    s.memory.answered = true;
    s.memory.readAt = {};
    return 0;
  }

  /**
   * FafOnline_GiveUpRunningMatch(): the player won't return, or has read that the match is over.
   */
  int GiveUpRunningMatchBody(
    lua_State* const L
  )
  {
    (void)L;
    Service& s = TheService();
    if (const std::optional<RunningMatch>& match = LeftOnFile(s); match) {
      if (match->kind == RunningMatch::Kind::Peers) {
        moho::PEERRETURN_GiveUp(*match);
      } else {
        s.memory.givenUp.insert(match->key);
      }
    }
    DropLeftMatch(s);
    return 0;
  }

  /**
   * ok, why = FafOnline_CanHostServerGame(): whether this game can start a server here at all: it was built with server
   * mode, the server program is beside it, and the system lets a game start programs.
   */
  int CanHostServerGameBody(
    lua_State* const L
  )
  {
#if SCFA_SERVER_MODE
    const auto program = scfa::online::ServerProgramPath();
    std::string why = program ? scfa::online::WhyNoServer(*program) : program.error();
    if (!why.empty()) {
      PushResult(L, std::unexpected(std::move(why)));
      return 2;
    }
    PushResult(L, {});
#else
    PushResult(L, std::unexpected(std::string("no server mode")));
#endif
    return 2;
  }

  /**
   * ok, why = FafOnline_HostServerGame{name, map, scenario, seats, code, port}: starts the server program beside the
   * game with a game this player hosts (seat 1, a host's powers in the lobby).
   */
  int HostServerGameBody(
    lua_State* const L
  )
  {
#if SCFA_SERVER_MODE
    Service& s = TheService();
    if (!lua_istable(L, 1)) {
      PushResult(L, std::unexpected(std::string("FafOnline_HostServerGame needs a table")));
      return 2;
    }
    if (std::string why = ServerJoinUnavailable(); !why.empty()) {
      PushResult(L, std::unexpected(why));
      return 2;
    }
    if (std::string why = ServerGameBusy(s); !why.empty()) {
      PushResult(L, std::unexpected(why));
      return 2;
    }
    if (!s.haveMe) {
      PushResult(L, std::unexpected(std::string("sign in to FAF first: the master server lists games in your name")));
      return 2;
    }
    if (gHostedGame && gHostedGame->Running()) {
      PushResult(L, std::unexpected(std::string("you host a game already")));
      return 2;
    }
    gHostedGame.reset();
    scfa::online::HostedGameSpec spec;
    spec.name = TableString(L, 1, "name");
    spec.mapId = TableString(L, 1, "map");
    spec.scenarioFile = TableString(L, 1, "scenario");
    spec.code = TableString(L, 1, "code");
    s.serverPassword = spec.code;
    spec.seats = static_cast<int>(TableNumber(L, 1, "seats").value_or(2.0));
    const double port = TableNumber(L, 1, "port").value_or(27300.0);
    if (port < 1024.0 || port > 65535.0) {
      PushResult(L, std::unexpected(std::string("the port is 1024 to 65535")));
      return 2;
    }
    spec.port = static_cast<std::uint16_t>(port);
    if (spec.name.empty()) {
      spec.name = s.me.login + "'s game";
    }
    spec.hostUid = platform::ReadInt(s.me.id.c_str());
    spec.hostName = s.me.login;
    const auto program = scfa::online::ServerProgramPath();
    if (!program) {
      PushResult(L, std::unexpected(program.error()));
      return 2;
    }
    spec.serverProgram = *program;
    if (!s.realInit.empty()) {
      spec.engineArgs = {"/init", s.realInit};
    }
    spec.folder = moho::PathToUtf8(DataFolder() / "hosted");
    if (moho::gSessionSaveFolder != nullptr) {
      spec.saveFolder = moho::gSessionSaveFolder(); // issue #577: the host's lobby may restore one of these saves
    }
    spec.mapsFolder = moho::PathToUtf8(moho::LIBRARY_MapsFolder());
    spec.version = scfa::diag::BuildVersion();
    // The address comes from the STUN check, else the master fills in the one the listing comes from.
    spec.publicHost.clear();
    spec.portMapping = net_PortMapping;
    if (net_StunCheck) {
      spec.stunServers.assign(std::begin(kStunServers), std::end(kStunServers));
      spec.spareStun = kSpareStunServer;
    }
    spec.meeting = net_ServerPunch;
    if (moho::net_KeepSimulating != 0) {
      scfa::online::OutliveThisWindow(spec, s.realInit); // on the files this game is on by now, as the server
    }
    spec.log = [](const char* const line) {
      LogLine((std::string("hosted game: ") + line).c_str());
    };
    scfa::online::SetPortMappingLog([](const char* const line) {
      LogLine((std::string("port mapping: ") + line).c_str());
    });
    ControlServiceClient* control = nullptr;
    for (const auto& candidate : s.controls) {
      if (candidate->GetState() == ControlServiceClient::State::Live) {
        control = candidate.get();
        break;
      }
    }
    if (control == nullptr) {
      PushResult(L, std::unexpected(std::string("no master server answers: others couldn't find the game")));
      return 2;
    }
    auto hosted = scfa::online::HostedGame::Start(spec, control);
    if (!hosted) {
      PushResult(L, std::unexpected(hosted.error()));
      return 2;
    }
    gHostedGame = std::move(*hosted);
    LogLine(("hosting a server game on port " + std::to_string(spec.port) + " (" + spec.scenarioFile + ")").c_str());
    // The server takes a moment to load the game's files and open its port: the join waits in ONLINE_Frame
    // (PollHostedGame) until it answers.
    gHostedJoinPending = true;
    gHostedJoinSince = std::chrono::steady_clock::now();
    PushResult(L, {});
#else
    PushResult(L, std::unexpected(std::string("no server mode")));
#endif
    return 2;
  }

  /**
   * table FafOnline_HostedGame(): the game this player hosts (running, status, listed, port), or nil without one.
   */
  int HostedGameBody(
    lua_State* const L
  )
  {
#if SCFA_SERVER_MODE
    if (!gHostedGame) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    SetBool(L, "running", gHostedGame->Running());
    SetField(L, "status", gHostedGame->Status());
    // Issue #802: whether other players can reach the server ("open", "through", "closed", "behind" or "unknown") and
    // why.
    const scfa::online::SHostReach reach = gHostedGame->Reach();
    static constexpr const char* kReach[] = {"unknown", "open", "closed", "behind", "through"};
    static constexpr const char* kCause[] = {
      "", "direct", "forwarded", "carriernat", "doublenat", "notforwarded", "notyet", "off", "meeting"
    };
    SetField(L, "reach", kReach[static_cast<int>(reach.reach)]);
    SetField(L, "reachCause", kCause[static_cast<int>(reach.cause)]);
    SetField(L, "reachPort", static_cast<double>(reach.port));
    SetField(L, "reachProtocol", reach.protocol);
    SetField(L, "reachText", reach.text);
    SetBool(L, "listed", !gHostedGame->ListingId().empty());
    SetBool(L, "joining", gHostedJoinPending);
#else
    lua_pushnil(L);
#endif
    return 1;
  }

  /**
   * FafOnline_StopHostedGame(): takes the hosted game off the list and ends its server.
   */
  int StopHostedGameBody(
    lua_State* const L
  )
  {
    (void)L;
#if SCFA_SERVER_MODE
    if (gHostedGame) {
      StopHostedGame();
      LogLine("the hosted server game stopped");
    }
#endif
    return 0;
  }

  void PushResult(
    lua_State* const L,
    const std::expected<void, std::string>& result
  )
  {
    lua_pushboolean(L, result ? 1 : 0);
    if (result) {
      lua_pushnil(L);
    } else {
      lua_pushstring(L, result.error().c_str());
    }
  }

  /**
   * Only a game in the signed-in player's public lobby feed can start a stream.
   */
  std::expected<void, std::string> StartLiveReplay(
    Service& s,
    const std::string& uid,
    const bool checkOnly
  )
  {
    if (
      s.liveViewer ||
      (gClosingViewer.valid() && gClosingViewer.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    ) {
      return std::unexpected("Another live replay is still connecting or closing. Try again in a moment.");
    }
    if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      return std::unexpected("Sign in to FAF to watch live replays.");
    }
    if ((s.match != MatchState::Idle && s.match != MatchState::Failed) || moho::WLD_GetActiveSession()) {
      return std::unexpected("Leave the current game before watching a replay.");
    }
    for (const FafGame& game : s.lobby.Games()) {
      if (game.uid != uid || game.state != "playing" || game.passwordProtected || game.visibility != "public") {
        continue;
      }
      if (game.playingSeconds && *game.playingSeconds < kLiveDelaySeconds) {
        return std::unexpected("The five-minute spectator delay is still running.");
      }
      if (const auto usable = CheckFeaturedMod(s, game.featuredMod); !usable) {
        return std::unexpected("Live playback needs the matching " + game.featuredMod + " game files.");
      }
      if (checkOnly) {
        return {};
      }
      ReplayRelaySettings settings;
      const FafServerSessionSettings lobbySettings = GameLobbySettings();
      settings.userServiceUrl = lobbySettings.userServiceUrl;
      settings.reachAt = lobbySettings.reachAt;
      scfa::Logf("ONLINE: requesting live replay for game %s", uid.c_str());
      s.liveViewer = std::make_unique<LiveReplayViewer>(settings);
      s.liveSessionSeen = false;
      s.liveDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
      auto done = std::make_shared<std::promise<void>>();
      s.viewerTokenRead = done->get_future();
      s.liveViewer->Start([read = s.Tokens(), done] {
        auto token = read();
        done->set_value();
        return token;
      }, uid, s.lobby.Login());
      return {};
    }
    return std::unexpected("This game is no longer available to watch live.");
  }

  /**
   * FafOnline_LiveReplay(uid, true) checks, (uid) starts, ("") cancels, () polls for the local viewer URI.
   */
  int LiveReplayBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    if (lua_isstring(L, 1)) {
      const std::string uid = lua_tostring(L, 1);
      if (uid.empty()) {
        s.CancelLiveViewer();
        PushResult(L, {});
      } else {
        PushResult(L, StartLiveReplay(s, uid, lua_toboolean(L, 2) != 0));
      }
      return 2;
    }
    if (!s.liveViewer) {
      PushResult(L, std::unexpected("The live replay timed out. Try again or check the vault."));
      return 2;
    }
    const auto result = s.liveViewer->Poll();
    if (!result) {
      s.CancelLiveViewer();
      PushResult(L, std::unexpected(result.error()));
    } else {
      lua_pushboolean(L, 1);
      lua_pushstring(L, result->c_str());
    }
    return 2;
  }

  /**
   * ok, why = FafOnline_Join(uid[, password])
   */
  int JoinBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const char* const uid = lua_isstring(L, 1) ? lua_tostring(L, 1) : nullptr;
    const char* const password = lua_gettop(L) >= 2 && lua_isstring(L, 2) ? lua_tostring(L, 2) : nullptr;
    if (uid == nullptr) {
      PushResult(L, std::unexpected(std::string("FafOnline_Join needs the game's uid")));
    } else if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      PushResult(L, std::unexpected(std::string("not in FAF's lobby")));
    } else if (s.match != MatchState::Idle && s.match != MatchState::Failed) {
      PushResult(L, std::unexpected(std::string("a match is already starting or running")));
    } else {
      std::string featuredMod;
      for (const FafGame& game : s.lobby.Games()) {
        if (game.uid == uid) {
          featuredMod = game.featuredMod;
        }
      }
      if (const auto usable = CheckFeaturedMod(s, featuredMod); !usable) {
        PushResult(L, usable);
      } else {
        PushResult(L, JoinOnFaf(s, uid, password != nullptr ? password : ""));
      }
    }
    return 2;
  }

  /**
   * state = FafOnline_SteamState(): 'ready', 'starting', 'failed' or 'off', for a game over Steam.
   */
  int SteamStateBody(
    lua_State* const L
  )
  {
    lua_pushstring(L, moho::STEAM_NetworkState().c_str());
    return 1;
  }

  /**
   * ok, why = FafOnline_Host{title=, map=, mod=, password=, visibility=, steam=}
   */
  int HostBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    if (!lua_istable(L, 1)) {
      PushResult(L, std::unexpected(std::string("FafOnline_Host takes a table")));
      return 2;
    }
    FafHostRequest request;
    request.title = TableString(L, 1, "title");
    request.mapname = TableString(L, 1, "map");
    if (const std::string mod = TableString(L, 1, "mod"); !mod.empty()) {
      request.featuredMod = mod;
    }
    if (const std::string visibility = TableString(L, 1, "visibility"); !visibility.empty()) {
      request.visibility = visibility;
    }
    request.password = TableString(L, 1, "password");
    request.ratingMin = TableNumber(L, 1, "ratingMin");
    request.ratingMax = TableNumber(L, 1, "ratingMax");
    request.enforceRatingRange = TableBool(L, 1, "enforceRating");
    const bool steam = TableBool(L, 1, "steam");
    const std::string steamState = steam ? moho::STEAM_NetworkState() : std::string();
    if (request.mapname.empty()) {
      PushResult(L, std::unexpected(std::string("no map")));
    } else if (steam && (steamState == "off" || steamState == "failed")) {
      PushResult(L, std::unexpected(std::string("Steam isn't connected")));
    } else if (s.lobby.GetState() != FafServerSession::State::SignedIn) {
      PushResult(L, std::unexpected(std::string("not in FAF's lobby")));
    } else if (s.match != MatchState::Idle && s.match != MatchState::Failed) {
      PushResult(L, std::unexpected(std::string("a match is already starting or running")));
    } else if (const auto usable = CheckFeaturedMod(s, request.featuredMod); !usable) {
      PushResult(L, usable);
    } else {
      PushResult(L, HostOnFaf(s, request, steam));
    }
    return 2;
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  int TakeDiscordJoinBody(lua_State* L); // with the Discord status, after ONLINE_Frame's helpers
  int CanSteamInviteBody(lua_State* L);
  int SteamFriendsBody(lua_State* L);
  int SteamInviteBody(lua_State* L);
  int TakeSteamJoinBody(lua_State* L);

  void RegisterOnlineBindings()
  {
    using moho::CScrLuaBinder;
    static CScrLuaBinder status(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Status",
      &Binding<&StatusBody>,
      nullptr,
      "<global>",
      "table FafOnline_Status() - the in-game launcher's FAF sign-in, lobby and match state. Absent on the original "
      "executable."
    );
    static CScrLuaBinder signIn(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SignIn",
      &Binding<&SignInBody>,
      nullptr,
      "<global>",
      "FafOnline_SignIn() - starts FAF's sign-in by device code."
    );
    static CScrLuaBinder cancel(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_CancelSignIn",
      &Binding<&CancelSignInBody>,
      nullptr,
      "<global>",
      "FafOnline_CancelSignIn() - stops waiting for the browser's approval."
    );
    static CScrLuaBinder signOut(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SignOut",
      &Binding<&SignOutBody>,
      nullptr,
      "<global>",
      "FafOnline_SignOut([forgetBrowser]) - forgets the kept sign-in and leaves FAF's lobby; with forgetBrowser also "
      "opens FAF's sign-out page in the browser. Returns ok, why."
    );
    static CScrLuaBinder page(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_OpenSignInPage",
      &Binding<&OpenSignInPageBody>,
      nullptr,
      "<global>",
      "FafOnline_OpenSignInPage() - hands FAF's sign-in page to the browser (again)."
    );
    static CScrLuaBinder featuredModFiles(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_FeaturedModFiles",
      &Binding<&FeaturedModFilesBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_FeaturedModFiles(mod) - whether the game can play on that featured mod (with a restart)."
    );
    static CScrLuaBinder restartOn(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_RestartOn",
      &Binding<&RestartOnBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_RestartOn(mod, action) - starts the game again on that featured mod's files, with "
      "the action for the new start; quit this one after."
    );
    static CScrLuaBinder switchTo(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SwitchTo",
      &Binding<&SwitchToBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_SwitchTo(mod) - mounts that featured mod's game files in place of the current ones, with "
      "no new start; the menus' Lua has to be built anew after."
    );
    static CScrLuaBinder playReplayOn(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_PlayReplayOn",
      &Binding<&PlayReplayOnBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_PlayReplayOn(init, replay) - starts the game again on a replay's own game files "
      "(FafGameFiles_Prepare's init file), playing the replay; quit this one after."
    );
    static CScrLuaBinder returnFromReplayFiles(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_ReturnFromReplayFiles",
      &Binding<&ReturnFromReplayFilesBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_ReturnFromReplayFiles() - on a replay's own game files: starts the game again on "
      "the files it was first started on; quit this one after."
    );
    static CScrLuaBinder restartGame(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_RestartGame",
      &Binding<&RestartGameBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_RestartGame([check]) - starts the game again on the files it was started on (options "
      "that take effect at a start), or with check only says whether it could; quit this one after."
    );
    static CScrLuaBinder replayFilesDone(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_ReplayFilesDone",
      &Binding<&ReplayFilesDoneBody>,
      nullptr,
      "<global>",
      "bool FafOnline_ReplayFilesDone() - on a replay's own game files: the replay is over (or there is none), so "
      "the game goes back."
    );
    static CScrLuaBinder returnInit(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_ReturnInit",
      &Binding<&ReturnInitBody>,
      nullptr,
      "<global>",
      "string FafOnline_ReturnInit() - on a replay's own game files, the init file the game goes back to; else nil."
    );
    static CScrLuaBinder takeResume(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_TakeResume",
      &Binding<&TakeResumeBody>,
      nullptr,
      "<global>",
      "table FafOnline_TakeResume() - what to do after a restart on another featured mod (once), or nil."
    );
    static CScrLuaBinder player(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Player",
      &Binding<&PlayerBody>,
      nullptr,
      "<global>",
      "table FafOnline_Player(login) - what FAF's lobby said about a player: id, country, clan, avatar, ratings; or "
      "nil."
    );
    static CScrLuaBinder avatar(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Avatar",
      &Binding<&AvatarBody>,
      nullptr,
      "<global>",
      "string, string FafOnline_Avatar(login) - the address of the picture FAF gave a player and its tip; nothing "
      "without."
    );
    static CScrLuaBinder players(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Players",
      &Binding<&PlayersBody>,
      nullptr,
      "<global>",
      "list, number FafOnline_Players(text, limit) - the players online in FAF's lobby whose login holds the text."
    );
    static CScrLuaBinder contacts(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Contacts",
      &Binding<&ContactsBody>,
      nullptr,
      "<global>",
      "table FafOnline_Contacts() - friends and foes: online ones with login, country, clan and rating, others by id."
    );
    static CScrLuaBinder setFoe(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SetFoe",
      &Binding<&SetFoeBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_SetFoe(id, on) - adds that FAF player to the foes, or removes them."
    );
    static CScrLuaBinder social(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Social",
      &Binding<&SocialBody>,
      nullptr,
      "<global>",
      "table FafOnline_Social() - the player's FAF friends and foes: {friends = {[id] = true}, foes = {...}}."
    );
    static CScrLuaBinder setFriend(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SetFriend",
      &Binding<&SetFriendBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_SetFriend(id, on) - adds that FAF player to the friends, or removes them."
    );
    static CScrLuaBinder chatStart(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Start",
      &Binding<&ChatStartBody>,
      nullptr,
      "<global>",
      "bool, string FafChat_Start() - signs in to the FAF server's chat."
    );
    static CScrLuaBinder chatStatus(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Status",
      &Binding<&ChatStatusBody>,
      nullptr,
      "<global>",
      "table FafChat_Status() - the chat's state, nick and channels."
    );
    static CScrLuaBinder chatLines(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Lines",
      &Binding<&ChatLinesBody>,
      nullptr,
      "<global>",
      "table FafChat_Lines(channel, from) - a channel's lines from a number on."
    );
    static CScrLuaBinder chatChannel(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Channel",
      &Binding<&ChatChannelBody>,
      nullptr,
      "<global>",
      "table FafChat_Channel(channel) - a channel's topic and users."
    );
    static CScrLuaBinder chatSay(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Say",
      &Binding<&ChatSayBody>,
      nullptr,
      "<global>",
      "bool, string FafChat_Say(channel, text) - says it in the channel."
    );
    static CScrLuaBinder chatJoin(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Join",
      &Binding<&ChatJoinBody>,
      nullptr,
      "<global>",
      "bool, string FafChat_Join(channel) - joins a channel."
    );
    static CScrLuaBinder chatLeave(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Leave",
      &Binding<&ChatLeaveBody>,
      nullptr,
      "<global>",
      "bool, string FafChat_Leave(channel) - leaves a channel."
    );
    static CScrLuaBinder chatPrivate(
      moho::SCR_UserLuaInitSet(),
      "FafChat_Private",
      &Binding<&ChatPrivateBody>,
      nullptr,
      "<global>",
      "FafChat_Private(nick) - a private conversation with that player among the channels."
    );
#if SCFA_PLATFORM_WINDOWS
    static CScrLuaBinder desktopNotice(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_DesktopNotice",
      &Binding<&DesktopNoticeBody>,
      nullptr,
      "<global>",
      "FafOnline_DesktopNotice(title, text) - show a launcher notification while another application has focus."
    );
#endif
    static CScrLuaBinder bringToFront(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_BringToFront",
      &Binding<&BringToFrontBody>,
      nullptr,
      "<global>",
      "FafOnline_BringToFront() - brings the game's window up, or has its taskbar entry flash."
    );
    static CScrLuaBinder queues(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Queues",
      &Binding<&QueuesBody>,
      nullptr,
      "<global>",
      "table FafOnline_Queues() - FAF's matchmaker queues and this player's search."
    );
    static CScrLuaBinder search(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Search",
      &Binding<&SearchBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_Search(queue, on) - starts or stops searching in a matchmaker queue."
    );
    static CScrLuaBinder setFactions(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SetFactions",
      &Binding<&SetFactionsBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_SetFactions(list) - the factions the matchmaker may give this player."
    );
    static CScrLuaBinder party(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Party",
      &Binding<&PartyBody>,
      nullptr,
      "<global>",
      "table FafOnline_Party() - this player's matchmaker party: owner, members, invites."
    );
    static CScrLuaBinder partyInvite(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_PartyInvite",
      &Binding<&PartyInviteBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_PartyInvite(id) - invites a player into this player's matchmaker party."
    );
    static CScrLuaBinder partyAccept(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_PartyAccept",
      &Binding<&PartyAcceptBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_PartyAccept(id) - joins the party of the player who invited this one."
    );
    static CScrLuaBinder partyDecline(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_PartyDecline",
      &Binding<&PartyDeclineBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_PartyDecline(id) - forgets a party invite."
    );
    static CScrLuaBinder partyKick(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_PartyKick",
      &Binding<&PartyKickBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_PartyKick(id) - the party's owner removes a member."
    );
    static CScrLuaBinder partyLeave(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_PartyLeave",
      &Binding<&PartyLeaveBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_PartyLeave() - leaves the matchmaker party."
    );
    static CScrLuaBinder server(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Server",
      &Binding<&ServerBody>,
      nullptr,
      "<global>",
      "table FafOnline_Server() - the FAF server played on (name, title) and the servers there are, each with the "
      "account its kept sign-in is for. A name with '-ru' is the same server through FAF's relay in Russia."
    );
    static CScrLuaBinder setServer(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SetServer",
      &Binding<&SetServerBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_SetServer(name) - plays on FAF's main or test server from now on ('main', 'test'), or on "
      "it through FAF's relay in Russia ('main-ru', 'test-ru')."
    );
    static CScrLuaBinder retryLobby(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_RetryLobby",
      &Binding<&RetryLobbyBody>,
      nullptr,
      "<global>",
      "bool FafOnline_RetryLobby() - connects to FAF's lobby again now, when the connection failed or was disconnected."
    );
    static CScrLuaBinder disconnectLobby(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_DisconnectLobby",
      &Binding<&DisconnectLobbyBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_DisconnectLobby() - disconnects from FAF's lobby while keeping the sign-in token."
    );
    static CScrLuaBinder matchProblem(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_MatchProblem",
      &Binding<&MatchProblemBody>,
      nullptr,
      "<global>",
      "FafOnline_MatchProblem(text) - the match's lobby couldn't start the game: logged, and the launcher shows it."
    );
    static CScrLuaBinder gameListReady(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_GameListReady",
      &Binding<&GameListReadyBody>,
      nullptr,
      "<global>",
      "bool FafOnline_GameListReady() - whether FAF's lobby has supplied the first game list, even an empty one."
    );
    static CScrLuaBinder games(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Games",
      &Binding<&GamesBody>,
      nullptr,
      "<global>",
      "table FafOnline_Games() - open and running games. With open and a revision, returns changed open games or nil "
      "and the current revision."
    );
    static CScrLuaBinder liveReplay(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_LiveReplay",
      &Binding<&LiveReplayBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_LiveReplay([uid, checkOnly]) - check, start, poll or cancel a live replay."
    );
    static CScrLuaBinder join(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Join",
      &Binding<&JoinBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_Join(uid, [password]) - asks FAF to join that game; the match starts in this game."
    );
    static CScrLuaBinder serverGames(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_ServerGames",
      &Binding<&ServerGamesBody>,
      nullptr,
      "<global>",
      "table FafOnline_ServerGames() - the games on our servers, from the control services in control-services.txt."
    );
    static CScrLuaBinder room(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Room",
      &Binding<&RoomBody>,
      nullptr,
      "<global>",
      "table FafOnline_Room() - the room server's regions and the room this player is in, or nil without a room server."
    );
    static CScrLuaBinder makeRoom(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_MakeRoom",
      &Binding<&MakeRoomBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_MakeRoom{name, map, region, players, code} - a room in which players gather for a game "
      "on "
      "our servers."
    );
    static CScrLuaBinder roomDo(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_RoomDo",
      &Binding<&RoomDoBody>,
      nullptr,
      "<global>",
      "FafOnline_RoomDo(what) - in the player's room: 'ready', 'notready', 'start', 'leave' or 'forget'."
    );
    static CScrLuaBinder joinServer(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_JoinServer",
      &Binding<&JoinServerBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_JoinServer(key, [code]) - joins a game on our servers or a player's, or says why not."
    );
    static CScrLuaBinder runningMatch(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_RunningMatch",
      &Binding<&RunningMatchBody>,
      nullptr,
      "<global>",
      "table|nil FafOnline_RunningMatch() - the match the player's game crashed in, and whether they can return to it."
    );
    static CScrLuaBinder returnToMatch(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_ReturnToMatch",
      &Binding<&ReturnToMatchBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_ReturnToMatch() - goes back to that match, or says why not."
    );
    static CScrLuaBinder putRunningMatch(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_PutRunningMatch",
      &Binding<&PutRunningMatchBody>,
      nullptr,
      "<global>",
      "FafOnline_PutRunningMatch() - not now: the match stays on screen but isn't asked about again."
    );
    static CScrLuaBinder giveUpRunningMatch(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_GiveUpRunningMatch",
      &Binding<&GiveUpRunningMatchBody>,
      nullptr,
      "<global>",
      "FafOnline_GiveUpRunningMatch() - the player won't return to that match."
    );
    static CScrLuaBinder hostServerGame(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_HostServerGame",
      &Binding<&HostServerGameBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_HostServerGame{name, map, scenario, seats, code, port} - hosts a game on a server this "
      "game starts, listed on the master server."
    );
    static CScrLuaBinder canHostServerGame(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_CanHostServerGame",
      &Binding<&CanHostServerGameBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_CanHostServerGame() - whether this game can start a server on this computer, or why not."
    );
    static CScrLuaBinder hostedGame(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_HostedGame",
      &Binding<&HostedGameBody>,
      nullptr,
      "<global>",
      "table FafOnline_HostedGame() - the game this player hosts (running, status, listed, joining), or nil."
    );
    static CScrLuaBinder stopHostedGame(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_StopHostedGame",
      &Binding<&StopHostedGameBody>,
      nullptr,
      "<global>",
      "FafOnline_StopHostedGame() - takes the hosted game off the list and ends its server."
    );
    static CScrLuaBinder requestServerGame(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_RequestServerGame",
      &Binding<&RequestServerGameBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_RequestServerGame(table) - asks our control service for a game the player hosts."
    );
    static CScrLuaBinder serverRequest(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_ServerRequest",
      &Binding<&ServerRequestBody>,
      nullptr,
      "<global>",
      "table FafOnline_ServerRequest() - the player's request for a game on our servers, or nil."
    );
    static CScrLuaBinder cancelServerRequest(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_CancelServerRequest",
      &Binding<&CancelServerRequestBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_CancelServerRequest() - cancels the player's request for a game on our servers."
    );
    static CScrLuaBinder forgetServerRequest(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_ForgetServerRequest",
      &Binding<&ForgetServerRequestBody>,
      nullptr,
      "<global>",
      "FafOnline_ForgetServerRequest() - drops a finished request once shown."
    );
    static CScrLuaBinder host(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_Host",
      &Binding<&HostBody>,
      nullptr,
      "<global>",
      "bool, string FafOnline_Host{title, map, mod, password, visibility, ratingMin, ratingMax, enforceRating, steam} "
      "- "
      "hosts a P2P game on FAF; with steam, players who have Steam too are linked over it."
    );
    static CScrLuaBinder steamState(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SteamState",
      &Binding<&SteamStateBody>,
      nullptr,
      "<global>",
      "string FafOnline_SteamState() - 'ready', 'starting', 'failed' or 'off': whether a game can run over Steam now."
    );
    static CScrLuaBinder takeDiscordJoin(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_TakeDiscordJoin",
      &Binding<&TakeDiscordJoinBody>,
      nullptr,
      "<global>",
      "string|nil FafOnline_TakeDiscordJoin() - the FAF game (uid) a friend's Join click in Discord asked for, once."
    );
    static CScrLuaBinder canSteamInvite(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_CanSteamInvite",
      &Binding<&CanSteamInviteBody>,
      nullptr,
      "<global>",
      "bool FafOnline_CanSteamInvite() - whether Steam friends can be invited to the lobby or room this player is in "
      "now."
    );
    static CScrLuaBinder steamFriends(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SteamFriends",
      &Binding<&SteamFriendsBody>,
      nullptr,
      "<global>",
      "table|nil FafOnline_SteamFriends() - the player's Steam friends who are online, {{id, name, playing}, ...}, "
      "those in the game first; nil while Steam isn't connected."
    );
    static CScrLuaBinder steamInvite(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_SteamInvite",
      &Binding<&SteamInviteBody>,
      nullptr,
      "<global>",
      "bool, string, bool, bool FafOnline_SteamInvite(id: string) - invites that Steam friend to the lobby or room "
      "this player is in, or says why not; then whether its password went along, and whether the friend is asked for "
      "it."
    );
    static CScrLuaBinder takeSteamJoin(
      moho::SCR_UserLuaInitSet(),
      "FafOnline_TakeSteamJoin",
      &Binding<&TakeSteamJoinBody>,
      nullptr,
      "<global>",
      "table|nil FafOnline_TakeSteamJoin([look: bool]) - the game of the invite the player accepted in Steam last, "
      "once "
      "(with look it stays): {uid, server, password, friend, late}, late when it waited too long to be joined."
    );
  }

  struct OnlineLuaFuncDefBootstrap
  {
    OnlineLuaFuncDefBootstrap()
    {
      RegisterOnlineBindings();
    }
  };

  OnlineLuaFuncDefBootstrap gOnlineLuaFuncDefBootstrap;

  /**
   * The handoff's end: the launcher hears why, and this game quits (the launcher signs in to FAF again).
   */
  void EndHandoff(
    Service& s,
    const char* const state,
    const std::string& detail
  )
  {
    LogLine(("handoff: " + std::string(state) + (detail.empty() ? "" : ": " + detail) + "; quitting").c_str());
    s.handoff->Report(state, detail);
    s.handoffStep = 5;
    if (LuaPlus::LuaState* const lua = moho::USER_GetLuaState()) {
      (void)moho::SCR_LuaDoString("ExitApplication()", lua);
    }
  }

  /**
   * Each frame with a launcher's handoff: once in FAF's lobby, the game it asked for (a join, a game to host, a
   * matchmaker search), as the launcher's own Join, Host game and Search do; then what happens to it.
   */
  void RunHandoff(
    Service& s
  )
  {
    if (!s.handoff || s.handoffStep >= 5) {
      return;
    }
    const auto now = std::chrono::steady_clock::now();
    const HandoffIntent& intent = s.handoffIntent;
    if (s.handoffStep == 0) {
      if (s.lobby.GetState() == FafServerSession::State::SignedIn) {
        s.handoff->Report("signed_in", s.haveMe ? s.me.login : s.lobby.Login());
        s.handoffStep = 1;
        s.handoffSince = now;
      } else if (s.lobby.GetState() == FafServerSession::State::Failed) {
        EndHandoff(s, "failed", "FAF's lobby didn't take the sign-in: " + s.lobby.Message());
      }
      return;
    }
    if (s.handoffStep == 1) {
      // The lobby's lists come just after the sign-in: the game to join (its featured mod), the queues.
      const bool waited = now - s.handoffSince > std::chrono::seconds(10);
      std::expected<void, std::string> asked;
      if (intent.kind == HandoffIntent::Kind::Join) {
        std::string featuredMod;
        bool listed = false;
        for (const FafGame& game : s.lobby.Games()) {
          if (game.uid == intent.game) {
            featuredMod = game.featuredMod;
            listed = true;
          }
        }
        if (!listed && !waited) {
          return;
        }
        asked = CheckFeaturedMod(s, featuredMod);
        if (asked) {
          asked = JoinOnFaf(s, intent.game, intent.password);
        }
      } else if (intent.kind == HandoffIntent::Kind::Host) {
        FafHostRequest request;
        request.title = intent.title;
        request.mapname = intent.map;
        request.featuredMod = intent.mod.empty() ? LoadedFeaturedMod(s) : intent.mod;
        if (!intent.visibility.empty()) {
          request.visibility = intent.visibility;
        }
        request.password = intent.password;
        request.ratingMin = intent.ratingMin;
        request.ratingMax = intent.ratingMax;
        request.enforceRatingRange = intent.enforceRating;
        asked = CheckFeaturedMod(s, request.featuredMod);
        if (asked) {
          asked = HostOnFaf(s, request);
        }
      } else {
        const auto known = [&s](const std::string& queue) {
          return s.queues.contains(queue);
        };
        const bool all = std::all_of(intent.queues.begin(), intent.queues.end(), known);
        if (!all && !waited) {
          return;
        }
        for (const std::string& queue : intent.queues) {
          if (!known(queue)) {
            asked = std::unexpected("FAF has no matchmaker queue " + queue);
            break;
          }
          asked = s.lobby.Send(JsonObject(
            {{"command", JsonString("game_matchmaking")},
             {"queue_name", JsonString(queue)},
             {"state", JsonString("start")}}
          ));
          if (!asked) {
            break;
          }
        }
      }
      if (!asked) {
        EndHandoff(s, "failed", asked.error());
        return;
      }
      LogLine("handoff: asked FAF's lobby for the game");
      s.handoff->Report(intent.kind == HandoffIntent::Kind::Queue ? "searching" : "asked");
      s.handoffStep = 2;
      s.handoffSince = now;
      return;
    }
    if (s.handoffStep == 2) {
      if (s.match == MatchState::Running) {
        s.handoff->Report("lobby", s.launch.uid); // the game's uid, as FAF's lobby server lists it
        s.handoffStep = 3;
      } else if (s.match == MatchState::Failed) {
        EndHandoff(s, "failed", s.matchMessage);
      } else if (intent.kind != HandoffIntent::Kind::Queue && s.match == MatchState::Idle && !s.refusal.empty()) {
        EndHandoff(s, "failed", "FAF refused the game: " + s.refusal);
      } else if (
        intent.kind != HandoffIntent::Kind::Queue && s.match == MatchState::Idle &&
        now - s.handoffSince > std::chrono::seconds(60)
      ) {
        EndHandoff(s, "failed", "FAF's lobby started no game in 60 s");
      }
      return;
    }
    if (s.handoffStep == 3 && moho::WLD_GetActiveSession() != nullptr) {
      s.handoff->Report("game");
      s.handoffStep = 4;
      return;
    }
    if ((s.handoffStep == 3 || s.handoffStep == 4) && (s.match == MatchState::Idle || s.match == MatchState::Failed)) {
      // The match is over (FinishMatch): back in this game's front end, which the handoff doesn't keep.
      EndHandoff(s, s.match == MatchState::Failed ? "failed" : "ended", s.matchMessage);
    }
  }
  /**
   * An on/off launcher option (Options, /lua/user/prefs.lua GetOption), `fallback` when the profile never set it: a
   * toggle the player never touched reads nil, and these default to on.
   */
  bool OptionOn(
    const char* const key,
    const bool fallback
  )
  {
    LuaPlus::LuaState* const state = moho::USER_GetLuaState();
    if (state == nullptr) {
      return fallback;
    }
    try {
      LuaPlus::LuaObject prefs = moho::SCR_Import(state, "/lua/user/prefs.lua");
      LuaPlus::LuaObject getOption = prefs["GetOption"];
      if (getOption.IsNil()) {
        return fallback;
      }
      LuaPlus::LuaFunction<LuaPlus::LuaObject> call(getOption);
      const LuaPlus::LuaObject value = call(key);
      if (value.IsBoolean()) {
        return value.GetBoolean();
      }
      if (value.IsNumber()) {
        return value.GetNumber() != 0.0;
      }
    } catch (const std::exception& exception) {
      LogLine((std::string("reading option ") + key + " failed: " + exception.what()).c_str());
    }
    return fallback;
  }

  /**
   * What Discord shows for the player now (issue #561), as FAF's Java client shows it under the same Discord
   * application (DiscordRichPresenceService): "Hosting" or "Waiting" in a game's lobby, "Playing" once it runs.
   */
  std::optional<DiscordActivity> DiscordActivityNow(
    Service& s
  )
  {
    if (s.match == MatchState::Idle || s.match == MatchState::Failed) {
      s.discordPlayingUid.clear();
      return std::nullopt;
    }
    DiscordActivity activity;
    activity.largeImage = "faf_logo_big";
    activity.smallImage = "faf_logo_small";
    const auto now =
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto startedAt = [&](const std::string& uid) {
      if (s.discordPlayingUid != uid) {
        s.discordPlayingUid = uid;
        s.discordPlayingSince = now;
      }
      return s.discordPlayingSince;
    };
    if (s.serverGame) {
      // A game on one of our servers: FAF doesn't list it, so there is no title, seat count or join to show.
      activity.state = "Playing";
      activity.startTime = moho::WLD_GetActiveSession() != nullptr ? startedAt(s.serverGameKey) : 0;
      return activity;
    }
    std::optional<FafGame> game;
    for (FafGame& listed : s.lobby.Games()) {
      if (listed.uid == s.launch.uid) {
        game = std::move(listed);
        break;
      }
    }
    // FAF's game list says "playing" a moment after the game started here: the session decides first.
    const bool playing = moho::WLD_GetActiveSession() != nullptr || (game && game->state == "playing");
    // A lobby FAF doesn't list (not yet, or no longer: its host left) has nothing to show but the featured mod.
    if (!game && !playing) {
      s.discordPlayingUid.clear();
      return std::nullopt;
    }
    if (playing) {
      activity.state = "Playing";
      activity.startTime = startedAt(s.launch.uid);
    } else {
      s.discordPlayingUid.clear();
      activity.state = game && s.haveMe && game->host == s.me.login ? "Hosting" : "Waiting";
    }
    const std::string mod = game && !game->featuredMod.empty() ? game->featuredMod : s.launch.featuredMod;
    activity.details = game && !game->title.empty() ? mod + " | " + game->title : mod;
    activity.partyId = s.launch.uid;
    if (game) {
      // Players without observers (team -1), as the Java client counts them; FAF's num_players when teams are missing.
      int players = 0;
      for (const auto& [team, logins] : game->teams) {
        if (team != "-1") {
          players += static_cast<int>(logins.size());
        }
      }
      activity.partySize = game->teams.empty() ? game->numPlayers : players;
      activity.partyMax = game->maxPlayers;
    }
    // A Join button while the lobby is open, as the Java client offers it: joining asks for a password the lobby has,
    // and the server turns down a friend a friends-only lobby doesn't let in. Never for a matchmaker game.
    const bool matchmaker = s.launch.gameType == "matchmaker" || (game && game->gameType == "matchmaker");
    if (!playing && s.discordJoins && game && game->state == "open" && !matchmaker) {
      activity.joinSecret = DiscordJoinSecret(s.launch.uid);
    }
    return activity;
  }

  /**
   * The Discord status's step, once a second from ONLINE_Frame: the player's options (scfa_discord_status,
   * scfa_discord_join, both on unless turned off), the activity, and friends' Join clicks into discordJoinGames.
   */
  void UpdateDiscord(
    Service& s
  )
  {
    const auto now = std::chrono::steady_clock::now();
    if (now < s.discordCheckAt) {
      return;
    }
    s.discordCheckAt = now + std::chrono::seconds(1);
    static const std::string testAddress = TestSetting(SCFA_ENV("ONLINE_DISCORD_ADDRESS"));
    static const bool testRun = !TestSetting(SCFA_ENV("ONLINE_AUTOTEST")).empty() || !s.fixedToken.empty();
    s.discordShow = OptionOn("scfa_discord_status", true) && (testAddress.empty() ? !testRun : true);
    s.discordJoins = s.discordShow && OptionOn("scfa_discord_join", true);
    // Also in a game FAF's Java client handed over (/scfahandoff): that client signs out of the lobby server for the
    // game, so it can't show the game in Discord, and this is the only status there is.
    const bool wanted = s.discordShow && (s.SignedIn() || s.match != MatchState::Idle);
    if (!wanted) {
      if (s.discord) {
        LogLine("discord: status off");
        s.discord.reset(); // clears what the player shows
        s.discordJoinGames.clear();
      }
      return;
    }
    if (!s.discord) {
      static const std::string app = TestSetting(SCFA_ENV("ONLINE_DISCORD_APP"));
      s.discord = std::make_unique<DiscordPresence>(
        app.empty() ? std::string(kFafDiscordApplicationId) : app,
        testAddress.empty() ? std::vector<std::string>{} : std::vector<std::string>{testAddress}
      );
      s.discord->SetLog(LogLine);
      s.discord->Start();
    }
    s.discord->SetAcceptJoins(s.discordJoins);
    s.discord->SetActivity(DiscordActivityNow(s));
    for (const std::string& secret : s.discord->TakeJoinSecrets()) {
      if (const auto uid = DiscordJoinGame(secret)) {
        LogLine(("discord: a Join click for FAF game " + *uid).c_str());
        if (s.discordJoinGames.size() < 8) {
          s.discordJoinGames.emplace_back(*uid, now);
        }
        // The game is one of FAF's lobby, which the player may have left by hand.
        if (s.lobbyPaused && s.SignedIn() && !moho::CFG_FafClientMayBeSignedIn()) {
          ReconnectLobby(s);
        }
      } else {
        LogLine(("discord: a Join click with a secret of another form: " + secret).c_str());
      }
    }
    // A click the launcher hasn't taken within a minute (no launcher screen, or a match running) is dropped.
    std::erase_if(s.discordJoinGames, [&](const auto& entry) {
      return now - entry.second > std::chrono::seconds(60);
    });
  }

  /**
   * string|nil FafOnline_TakeDiscordJoin(): the FAF game a friend's Join click in Discord asked for, oldest first.
   */
  int TakeDiscordJoinBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    if (s.discordJoinGames.empty()) {
      lua_pushnil(L);
    } else {
      lua_pushstring(L, s.discordJoinGames.front().first.c_str());
      s.discordJoinGames.erase(s.discordJoinGames.begin());
    }
    return 1;
  }

#if SCFA_SERVER_MODE
  /**
   * The room this player is in, with its join code, while it has a free place.
   */
  std::optional<scfa::online::SteamInvite> RoomToInviteTo(
    Service& s
  )
  {
    if (!s.rooms) {
      return std::nullopt;
    }
    const scfa::online::MasterRooms::View view = s.rooms->Look();
    const auto& own = view.own;
    if (!own || !own->member || own->state != "open" || static_cast<int>(own->members.size()) >= own->maxPlayers) {
      return std::nullopt;
    }
    return scfa::online::SteamInvite{
      true, kRoomKey + own->id, own->needsCode ? view.ownCode : std::string(), own->needsCode
    };
  }

  /**
   * Whether one of our servers lists lobby `key` with a seat any signed-in player may take.
   */
  bool HasSeatForAFriend(
    Service& s,
    const std::string& key
  )
  {
    for (const auto& control : s.controls) {
      for (const ServerRoom& lobby : control->Lobbies()) {
        if (lobby.key == key) {
          return HasClaimableSeat(lobby);
        }
      }
    }
    return false;
  }
#endif

  /**
   * The lobby or room this player is in and others can still join, as an invite names it, with its password; nothing in
   * a matchmaker's game, once the game has started, and while FAF or the master server doesn't list it (yet).
   */
  std::optional<scfa::online::SteamInvite> LobbyToInviteTo(
    Service& s
  )
  {
    if (moho::WLD_GetActiveSession() != nullptr) {
      return std::nullopt;
    }
#if SCFA_SERVER_MODE
    if (s.match == MatchState::Idle || s.match == MatchState::Failed) {
      return RoomToInviteTo(s);
    }
#endif
    if (s.match != MatchState::Running) {
      return std::nullopt;
    }
    if (s.serverGame) {
#if SCFA_SERVER_MODE
      std::string key = s.serverGameKey;
      if (key == kOwnGameKey) {
        const std::string listing = gHostedGame ? gHostedGame->ListingId() : std::string();
        key = listing.empty() ? std::string() : kPlayerGameKey + listing;
      }
      if (moho::SERVERROOM_Launched()) {
        return std::nullopt;
      }
      if (key.starts_with(kRoomKey)) {
        return RoomToInviteTo(s);
      }
      if (key.starts_with(kPlayerGameKey)) {
        const auto listed = FindPlayerGame(s, key.substr(std::string_view(kPlayerGameKey).size())).second;
        if (listed && listed->openSeats <= 0) {
          return std::nullopt;
        }
        const bool locked = listed ? listed->password : !s.serverPassword.empty();
        return scfa::online::SteamInvite{true, key, s.serverPassword, locked};
      }
      // One of our servers' own lobbies has no password. The seats of a tournament's game are given out.
      if (HasSeatForAFriend(s, key)) {
        return scfa::online::SteamInvite{true, key, {}};
      }
#endif
      return std::nullopt;
    }
    // Signed out, FAF has closed the lobby to others, and the list is an old one.
    if (s.launch.gameType == "matchmaker" || s.lobby.GetState() != FafServerSession::State::SignedIn) {
      return std::nullopt;
    }
    for (const FafGame& game : s.lobby.Games()) {
      if (game.uid == s.launch.uid && game.state == "open" && game.gameType != "matchmaker") {
        // A full co-op game takes nobody; any other lobby takes a player too many as an observer.
        if (game.featuredMod == "coop" && game.maxPlayers > 0 && game.numPlayers >= game.maxPlayers) {
          return std::nullopt;
        }
        return scfa::online::SteamInvite{
          false,
          game.uid,
          game.passwordProtected ? s.fafPassword : std::string(),
          game.passwordProtected,
          game.visibility == "friends"
        };
      }
    }
    return std::nullopt;
  }

  void KeepSteamJoin(
    Service& s,
    const std::optional<scfa::online::SteamInvite>& invite,
    const std::string& friendName
  )
  {
    if (!invite) {
      LogLine("steam: an invite that isn't one of ours"); // its text is another player's: not into the log
      return;
    }
    LogLine(("steam: asked to join " + std::string(invite->server ? "server game " : "FAF game ") + invite->game +
             (invite->password.empty() ? "" : " (with its password)"))
              .c_str());
    s.steamJoin = {*invite, friendName, std::chrono::steady_clock::now()};
    // What the game says or asks about the invite would otherwise be behind Steam's window.
    if (moho::sMainWindow != nullptr && moho::WLD_GetActiveSession() == nullptr) {
      platform::window::AskForAttention(moho::sMainWindow->GetPlatformWindow());
    }
  }

  /**
   * Steam's step, once a second from ONLINE_Frame: the lobby as Steam's friends list shows it, where Join Game leads
   * to it (without the password, which every friend could read there), and the invites the player accepted.
   */
  void UpdateSteam(
    Service& s
  )
  {
    const auto now = std::chrono::steady_clock::now();
    if (now < s.steamCheckAt) {
      return;
    }
    s.steamCheckAt = now + std::chrono::seconds(1);
    std::map<std::string, std::string> shown;
    auto lobby = LobbyToInviteTo(s);
    s.steamCanInvite = lobby.has_value() && moho::STEAM_Connected();
    if (lobby) {
      lobby->password.clear();
      if (std::string text = scfa::online::SteamInviteText(*lobby); !text.empty()) {
        // Every Steam friend would be offered a game that FAF lets only the host's own friends into.
        if (!lobby->friendsOnly) {
          shown["connect"] = std::move(text);
        }
        shown["status"] = "In a lobby";
        // Friends in the same lobby stand together in Steam's list.
        shown["steam_player_group"] = (lobby->server ? "server:" : "faf:") + lobby->game;
      }
    }
    moho::STEAM_ShowGame(shown);

    if (!std::exchange(s.steamArgsRead, true)) {
      const std::vector<std::string> args = platform::process::CurrentArgs();
      if (scfa::online::HasInvite(args)) {
        KeepSteamJoin(s, scfa::online::InviteInArgs(args), {});
      }
    }
    for (const moho::SteamJoin& join : moho::STEAM_TakeJoins()) {
      KeepSteamJoin(s, scfa::online::ReadSteamInvite(join.text), join.friendName);
    }
    // The launcher or the lobby takes it as soon as it can: after the sign-in, a battle or a skirmish. By then the
    // game may be closed, which they tell the player, as they do about an invite that waited too long.
    if (s.steamJoin && !s.steamJoin->late && now - s.steamJoin->came > std::chrono::minutes(10)) {
      LogLine(("steam: the invite to " + s.steamJoin->invite.game + " waited 10 minutes and is dropped").c_str());
      s.steamJoin->late = true;
      s.steamJoin->invite.password.clear();
    }
  }

  /**
   * bool FafOnline_CanSteamInvite().
   */
  int CanSteamInviteBody(
    lua_State* const L
  )
  {
    lua_pushboolean(L, TheService().steamCanInvite ? 1 : 0);
    return 1;
  }

  /**
   * table|nil FafOnline_SteamFriends().
   */
  int SteamFriendsBody(
    lua_State* const L
  )
  {
    const auto friends = moho::STEAM_Friends();
    if (!friends) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    int index = 1;
    for (const scfa::online::SteamFriend& person : *friends) {
      lua_newtable(L);
      SetField(L, "id", std::to_string(person.id)); // as text: a number here holds only 24 bits
      SetField(L, "name", person.name);
      SetBool(L, "playing", person.playing);
      lua_rawseti(L, -2, index++);
    }
    return 1;
  }

  /**
   * ok, why, withPassword, asksPassword = FafOnline_SteamInvite(id).
   */
  int SteamInviteBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    const std::string person = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    std::uint64_t id = 0;
    const auto read = std::from_chars(person.data(), person.data() + person.size(), id);
    const auto lobby = LobbyToInviteTo(s);
    const std::string text = lobby ? scfa::online::SteamInviteText(*lobby) : std::string();
    if (read.ec != std::errc{} || read.ptr != person.data() + person.size() || id == 0) {
      PushResult(L, std::unexpected(std::string("FafOnline_SteamInvite needs a friend's id")));
    } else if (!lobby) {
      PushResult(L, std::unexpected(std::string("Nobody can be invited to this lobby now.")));
    } else if (text.empty() || !moho::STEAM_InviteFriend(id, text)) {
      PushResult(L, std::unexpected(std::string("Steam didn't send the invite.")));
    } else {
      LogLine("steam: invited a friend to the lobby");
      PushResult(L, {});
    }
    // Of the text itself: a password can be too long for it, or unknown after a restart of the game.
    const auto sent = scfa::online::ReadSteamInvite(text);
    const bool with = sent && !sent->password.empty();
    lua_pushboolean(L, with ? 1 : 0);
    lua_pushboolean(L, lobby && lobby->locked && !with ? 1 : 0);
    return 4;
  }

  /**
   * table|nil FafOnline_TakeSteamJoin([look]).
   */
  int TakeSteamJoinBody(
    lua_State* const L
  )
  {
    Service& s = TheService();
    if (!s.steamJoin) {
      lua_pushnil(L);
      return 1;
    }
    const Service::SteamJoinAsked asked = *s.steamJoin;
    if (lua_toboolean(L, 1) == 0) {
      s.steamJoin.reset();
    }
    lua_newtable(L);
    SetField(L, "uid", asked.invite.game);
    SetBool(L, "server", asked.invite.server);
    SetField(L, "password", asked.invite.password);
    SetField(L, "friend", asked.friendName);
    SetBool(L, "late", asked.late);
    return 1;
  }

} // namespace

void moho::ONLINE_HostedMapChanged(
  const std::string& scenario
)
{
#if SCFA_SERVER_MODE
  if (gHostedGame && gService && gService->serverGameKey == kOwnGameKey) { // not the map of another's game
    gHostedGame->SetMap(scfa::remote::net::MapFolderOf(scenario));
  }
#else
  (void)scenario;
#endif
}

std::string moho::ONLINE_LoadedInitFile()
{
  fa::vector<fa::string> init;
  if (!moho::CFG_GetArgOption("/init", 1, &init) || init.empty()) {
    // Started without /init (the exe run directly): the init file the default data-path script ran.
    return InitFromDataPathScript();
  }
  // The file the game loaded, not the bare name: the x64 exe in bin_x64 finds `/init init_faf.lua` in FAF's bin folder
  // beside it (DISK_SetupDataAndSearchPaths), and every featured mod's init file, fa_path.lua and the replays folder
  // are looked up from there (#518).
  const std::filesystem::path loaded = moho::DISK_GetDataPathScriptFile();
  return moho::PathToUtf8(loaded.empty() ? moho::CFG_GetArgPath("/init") : loaded);
}

bool moho::ONLINE_Asking()
{
  if (!gService) {
    return false;
  }
  const FafAuth::State signIn = gService->auth.GetState();
  return signIn == FafAuth::State::Working || signIn == FafAuth::State::WaitingForApproval ||
    gService->matchmaking == "searching" || gService->matchmaking == "found" ||
    gService->match == MatchState::Preparing || (gServerRequest && !gServerRequest->done.load());
}

void moho::ONLINE_Frame()
{
  // SCFA_ONLINE_AUTOTEST=screens (a test hook): the launcher walks through every screen it opens and back, then quits
  // (launcher.lua TestWalk, which runs once per Lua state).
  static const bool screensTest = TestSetting(SCFA_ENV("ONLINE_AUTOTEST")) == "screens";
  if (moho::WLD_GetActiveSession() != nullptr) {
    gSessionSeen = true; // FafOnline_ReplayFilesDone
  }
  if (screensTest && moho::WLD_GetActiveSession() == nullptr) {
    static auto nextTry = std::chrono::steady_clock::now();
    if (const auto now = std::chrono::steady_clock::now(); now >= nextTry) {
      nextTry = now + std::chrono::seconds(2);
      if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
        (void)moho::SCR_LuaDoString(
          "local launcher = __modules and __modules['/scfa/modules/lua/ui/launcher/launcher.lua'] "
          "if launcher and launcher.TestWalk then launcher.TestWalk() end",
          state
        );
      }
    }
  }
  if (!gService) {
    // An autotest (a test hook) starts the service on its own, as the launcher's screen would.
    static const bool autotest = TestSetting(SCFA_ENV("ONLINE_AUTOTEST")).starts_with("host:") ||
      TestSetting(SCFA_ENV("ONLINE_AUTOTEST")).starts_with("join:") ||
      TestSetting(SCFA_ENV("ONLINE_AUTOTEST")).starts_with("map:") ||
      TestSetting(SCFA_ENV("ONLINE_AUTOTEST")) == "return" ||
      TestSetting(SCFA_ENV("ONLINE_AUTOTEST")).starts_with("server:");
    // A launcher's handoff (`/scfahandoff`, answered only when the startup check allowed it) starts it too.
    static const bool handoff = moho::CFG_GetArgOption("/scfahandoff", 2, nullptr);
    if ((!autotest && !handoff) || moho::USER_GetLuaState() == nullptr) {
      return;
    }
    (void)TheService();
  }
  Service& s = *gService;
  if (s.liveViewer) {
    if (moho::WLD_GetActiveSession() || moho::WLD_GetFrameAction() != moho::EWldFrameAction::Inactive) {
      s.liveSessionSeen = true;
    } else if (s.liveSessionSeen || std::chrono::steady_clock::now() >= s.liveDeadline) {
      s.CancelLiveViewer();
    }
  }
  // The sign-in's code came: its page goes to the browser (not through Lua's OpenURL, which only opens what the init
  // file's protocol list allows, from the game's thread).
  if (s.auth.TakeOpenPage()) {
    OpenSignInPage(s);
  }
  // Signed in with a name: it goes beside this server's sign-in, for the launcher's server menus (KeptAccount).
  if (!s.OutsideToken() && s.SignedIn()) {
    if (const std::string name = s.auth.UserName(); !name.empty() && name != s.accountWritten) {
      s.accountWritten = name;
      std::ofstream(DataFolder() / CurrentServer().accountFile, std::ios::binary | std::ios::trunc) << name << "\n";
    }
  }
  // Signed in: into FAF's lobby and our control services' event streams; signed out: out of them.
  // Not beside a signed-in FAF client: its lobby session is on the same account, and a second one would end it.
  if (s.SignedIn() && !s.lobbyStarted && !s.lobbyPaused && !moho::CFG_FafClientMayBeSignedIn()) {
    s.lobby.Connect(s.Tokens());
    s.lobbyStarted = true;
    // Our master server by the name that suits the way to FAF's server. Until it answers once it stays out of sight.
    const std::string master = CurrentServer().master;
    for (const std::string& address : ControlServiceAddresses(master)) {
      auto control =
        std::make_unique<ControlServiceClient>(address, std::string("scfa-re-client/") + scfa::diag::BuildVersion());
      control->SetLog(LogLine);
      control->SetTokens(s.Tokens());
      control->SetQuietUntilLive(address == master);
      control->Start();
      LogLine(("control service " + address + ": following its lobbies").c_str());
      s.controls.push_back(std::move(control));
    }
#if SCFA_SERVER_MODE
    if (const std::string address = RoomServerAddress(); !address.empty()) {
      s.rooms = std::make_unique<scfa::online::MasterRooms>(scfa::online::CallMasterOverHttp(
        address, std::string("scfa-re-client/") + scfa::diag::BuildVersion(), s.Tokens()
      ));
      LogLine(("room server " + address + ": following its rooms").c_str());
    }
#endif
  } else if (!s.SignedIn() && s.auth.GetState() == FafAuth::State::LoggedOut && (s.lobbyStarted || s.lobbyPaused)) {
    s.lobby.Disconnect();
    s.lobbyStarted = false;
    s.lobbyPaused = false;
    s.lobbyRetryAt = {};
    s.lobbyFailures = 0;
#if SCFA_SERVER_MODE
    StopHostedGame(); // listed through one of the services that go now
    DropSeatMeeting();
#endif
    s.rooms.reset();
    for (const auto& control : s.controls) {
      control->Stop();
    }
    s.controls.clear();
  }
  // FAF's lobby dropped or never answered: tried again by itself, 5 s after the first failure, the wait doubling up
  // to 80 s, as the official client reconnects. Not while a match starts or runs: its game messages use this
  // connection, and a new one would be a second session in FAF's eyes.
  if (
    // A kick (the same account signed in elsewhere) waits for the player's Try again: connecting at once would sign
    // the other session out in turn.
    s.lobbyStarted && !s.lobbyPaused && s.lobby.GetState() == FafServerSession::State::Failed && !s.lobby.Kicked() &&
    (s.match == MatchState::Idle || s.match == MatchState::Failed)
  ) {
    const auto now = std::chrono::steady_clock::now();
    if (s.lobbyRetryAt == std::chrono::steady_clock::time_point{}) {
      s.lobbyRetryAt = now + std::chrono::seconds(5 << std::min(s.lobbyFailures, 4));
      ++s.lobbyFailures;
    } else if (now >= s.lobbyRetryAt) {
      RetryLobby(s);
    }
  } else if (s.lobby.GetState() == FafServerSession::State::SignedIn) {
    s.lobbyFailures = 0;
    if (!s.askedQueues) {
      s.askedQueues = true;
      (void)s.lobby.Send(JsonObject({{"command", JsonString("matchmaker_info")}}));
    }
  }
  if (s.lobby.GetState() != FafServerSession::State::SignedIn && (s.askedQueues || !s.players.empty())) {
    s.askedQueues = false;
    s.ClearPlayers();
    s.searching.clear();
    s.matchmaking = "idle";
    // The lobby drops a party member whose connection ends (party_service.py on_connection_lost).
    s.partyOwner.clear();
    s.partyMembers.clear();
    s.partyInvites.clear();
  }
  for (const JsonNode& message : s.lobby.TakeMessages()) {
    const std::string command = message.String("command");
    if (command == "welcome") {
      s.ClearPlayers();
      if (const JsonNode* const me = message.Get("me")) {
        s.me = ReadLaunchPlayer(*me);
        s.haveMe = true;
      }
    } else if (command == "player_info" && s.lobby.GetState() == FafServerSession::State::SignedIn) {
      if (
        const JsonNode* const players = message.Get("players");
        players != nullptr && players->kind == JsonNode::Kind::Array
      ) {
        for (const JsonNode& player : players->items) {
          LaunchPlayer record = ReadLaunchPlayer(player);
          // A player who left FAF: the lobby says so with state "offline" (Java commons' Player.State).
          s.UpdatePlayer(std::move(record), player.String("state") == "offline");
        }
      }
    } else if (command == "social") {
      s.social.Read(message); // sent after sign-in
      LogLine(("social: " + std::to_string(s.social.Friends().size()) + " friends, " +
               std::to_string(s.social.Foes().size()) + " foes")
                .c_str());
    } else if (command == "matchmaker_info") {
      // Every queue with how many search in it and when it next makes matches (lobby_ws.rs, Java MatchmakerInfo).
      if (const JsonNode* const list = message.Get("queues"); list != nullptr && list->kind == JsonNode::Kind::Array) {
        const auto now = std::chrono::steady_clock::now();
        for (const JsonNode& queue : list->items) {
          const std::string name = queue.String("queue_name");
          if (name.empty()) {
            continue;
          }
          Service::MatchQueue& kept = s.queues[name];
          kept.name = name;
          if (const JsonNode* const size = queue.Get("team_size"); size != nullptr) {
            kept.teamSize = static_cast<int>(size->number);
          }
          if (const JsonNode* const players = queue.Get("num_players"); players != nullptr) {
            kept.players = static_cast<int>(players->number);
          }
          if (const JsonNode* const pop = queue.Get("queue_pop_time_delta"); pop != nullptr) {
            kept.popAt = now + std::chrono::milliseconds(static_cast<long long>(pop->number * 1000.0));
          }
        }
      }
    } else if (command == "search_info") {
      const std::string name = message.String("queue_name");
      if (message.String("state") == "start") {
        s.searching.insert(name);
      } else {
        s.searching.erase(name);
      }
      // A late "stop" doesn't take back a match already found (lobby_ws.rs update_search).
      if (s.matchmaking != "found") {
        s.matchmaking = s.searching.empty() ? "idle" : "searching";
      }
    } else if (command == "match_found") {
      s.matchmaking = "found";
      s.matchedQueue = message.String("queue_name");
      ++s.matchesFound;
      LogLine(("matchmaker: match found in " + s.matchedQueue).c_str());
      // The launcher's alert (notify.lua) is heard with the window minimized too, as FAF's client plays its own:
      // the minimized window's mute waits until it has played.
      moho::SND_LiftMute(kMatchFoundSoundSeconds);
      // Ready at once, as FAF's clients answer; the game_launch that follows starts the match.
      (void)s.lobby.Send(JsonObject({{"command", JsonString("match_ready")}}));
    } else if (command == "match_cancelled") {
      LogLine("matchmaker: the match was cancelled");
      s.matchmaking = "cancelled";
      s.searching.clear();
      CancelMatch(s, message);
    } else if (command == "update_party") {
      // The whole party each time: its owner and members with their factions; one member or none when it broke up.
      s.partyMembers.clear();
      if (
        const JsonNode* const members = message.Get("members");
        members != nullptr && members->kind == JsonNode::Kind::Array
      ) {
        for (const JsonNode& member : members->items) {
          Service::PartyMember kept;
          if (const JsonNode* const id = member.Get("player"); id != nullptr) {
            kept.id = id->text;
          }
          if (
            const JsonNode* const factions = member.Get("factions");
            factions != nullptr && factions->kind == JsonNode::Kind::Array
          ) {
            for (const JsonNode& faction : factions->items) {
              kept.factions.push_back(Lower(faction.text));
            }
          }
          if (!kept.id.empty()) {
            s.partyMembers.push_back(std::move(kept));
          }
        }
      }
      const JsonNode* const owner = message.Get("owner");
      s.partyOwner = s.partyMembers.size() > 1 && owner != nullptr ? owner->text : "";
      if (s.partyMembers.size() <= 1) {
        s.partyMembers.clear();
      }
      s.partyInvites.erase(s.partyOwner);
      LogLine(("party: " + std::to_string(s.partyMembers.size()) + " members, owner " +
               (s.partyOwner.empty() ? std::string("none") : s.partyOwner))
                .c_str());
    } else if (command == "party_invite") {
      if (const JsonNode* const sender = message.Get("sender"); sender != nullptr && !sender->text.empty()) {
        s.partyInvites[sender->text] = std::chrono::steady_clock::now();
        LogLine(("party: invited by " + sender->text).c_str());
      }
    } else if (command == "kicked_from_party") {
      s.partyOwner.clear();
      s.partyMembers.clear();
      s.partyNote = "You were removed from the party.";
      LogLine("party: removed from the party");
    } else if (std::string back = FafServerSession::RestoreRefusal(message); !back.empty()) {
      LogLine(("FAF won't give the match back: " + back).c_str());
      if (s.returning && (s.match == MatchState::Preparing || moho::REJOIN_SetupPending())) {
        const bool forGood = back != FafServerSession::kRestoreNotReady;
        AbortReturn(s, std::move(back), forGood);
      }
    } else if (std::string why = FafServerSession::GameRefusal(message); !why.empty()) {
      s.refusal = std::move(why);
      LogLine(("FAF refused: " + s.refusal).c_str());
    } else if (command == "notice") {
      s.notice = message.String("text");
    } else if (command == "failed_message") {
      LogLine(("FAF refused a message: " + message.String("message")).c_str());
    } else if (command == "game_launch") {
      // A matched game starts as any other; the search is over.
      s.matchmaking = "idle";
      s.searching.clear();
      BeginLaunch(s, message);
    }
  }
#if SCFA_SERVER_MODE
  PollHostedGame(s);
  PollRoom(s);
#endif
  PollServerGame(s);
  // The match's map first (it may end the match when it can't be had), polled while a download runs even after.
  const bool mapReady = PollMatchMap(s);
  if (s.match == MatchState::Preparing && !s.serverGame && mapReady && s.iceReady.load()) {
    if (moho::WLD_GetActiveSession() != nullptr || moho::WLD_GetFrameAction() != moho::EWldFrameAction::Inactive) {
      // The launcher's background battle (a sandbox game behind it, battle.lua) ends first, also while it is still
      // loading; FAF's lobby takes the UI once no game runs or loads. Asked once; the next polls wait for it to go.
      if (!s.battleEnding) {
        s.battleEnding = true;
        LogLine("a match is ready while the launcher's battle runs; ending the battle first");
        if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
          (void)moho::SCR_LuaDoString(
            "local ok, battle = pcall(import, '/scfa/modules/lua/ui/launcher/battle.lua') "
            "if ok and battle.EndForMatch then battle.EndForMatch() end",
            state
          );
        }
      }
    } else {
      s.battleEnding = false;
      if (s.iceThread.joinable()) {
        s.iceThread.join();
      }
      if (s.returning) {
        StartReturn(s);
      } else {
        StartMatch(s);
      }
    }
  }
  NoticeGameGone(s);
  RememberMatch(s);
  PollReturnTest(s);
  if (s.match == MatchState::Ending && moho::WLD_GetActiveSession() == nullptr) {
    FinishMatch(s);
  }
  RunHandoff(s);
  if (!s.autotestMap.empty()) {
    const auto now = std::chrono::steady_clock::now();
    if (!s.autotestMapFolder.empty()) {
      // map:<folder>: the match's map step on its own (no lobby, no game), then whether the game sees the map.
      if (s.autotestStep == 0) {
        s.launch = GameLaunch{};
        s.launch.uid = "autotest";
        s.launch.mapName = s.autotestMapFolder;
        if (s.autotestMapShown) {
          // As BeginLaunch has it; no ICE servers are asked for, so the game never starts.
          s.match = MatchState::Preparing;
          s.matchMessage = "Preparing the game";
          s.iceReady = false;
        }
        (void)BeginMatchMap(s);
        s.autotestStep = 1;
      } else if (s.autotestStep == 1 && s.mapJob != 0 && s.autotestMapShown) {
        if (s.matchMessage != s.autotestShown && now - s.autotestSince > std::chrono::milliseconds(500)) {
          s.autotestSince = now;
          s.autotestShown = s.matchMessage;
          LogLine(("autotest: the launcher shows: " + s.matchMessage).c_str());
        }
      } else if (s.autotestStep == 1 && s.mapJob == 0) {
        LogLine(("autotest: map " + s.autotestMapFolder + ": " +
                 (moho::LIBRARY_HasMap(s.autotestMapFolder) ? "the game has it" : "the game still lacks it") +
                 "; the launcher shows: " + s.matchMessage)
                  .c_str());
        if (s.match == MatchState::Preparing) {
          s.match = MatchState::Idle;
          s.matchMessage.clear();
        }
        s.autotestStep = 4;
        if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
          (void)moho::SCR_LuaDoString("ExitApplication()", state);
        }
      }
    } else if (s.autotestStep == 0 && s.autotestJoin) {
      // The launcher's own Join on the first open game it lists (launcher.lua TestJoin), tried every 2 s.
      if (s.match != MatchState::Idle) {
        s.autotestStep = 1;
      } else if (now - s.autotestSince > std::chrono::seconds(2)) {
        s.autotestSince = now;
        if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
          (void)moho::SCR_LuaDoString(
            "local launcher = __modules and __modules['/scfa/modules/lua/ui/launcher/launcher.lua'] "
            "if launcher and launcher.TestJoin then launcher.TestJoin() end",
            state
          );
        }
      }
    } else if (s.autotestStep == 0 && s.autotestServer) {
      // Our server or On my PC: the launcher's Host game dialog, that place, the seats, the map, Create (launcher.lua
      // TestServerHost), tried every 2 s until the control service's lobbies are live; the launcher joins by itself.
      if (s.match != MatchState::Idle) {
        s.autotestStep = 1;
      } else if (now - s.autotestSince > std::chrono::seconds(2)) {
        s.autotestSince = now;
        const ControlServiceClient* const target = RequestControl(s);
        const bool live = target != nullptr && target->GetState() == ControlServiceClient::State::Live;
        if (LuaPlus::LuaState* const state = moho::USER_GetLuaState(); state != nullptr && live) {
          (void)moho::SCR_LuaDoString(
            ("local launcher = __modules and __modules['/scfa/modules/lua/ui/launcher/launcher.lua'] "
             "if launcher and launcher.TestServerHost then launcher.TestServerHost('" +
             s.autotestMap + "', '" + s.autotestPlace + "') end")
              .c_str(),
            state
          );
        }
      }
    } else if (s.autotestStep == 0 && s.lobby.GetState() == FafServerSession::State::SignedIn) {
      FafHostRequest request;
      request.title = "scfa-re in-game launcher test";
      request.mapname = s.autotestMap;
      if (const std::string loaded = LoadedFeaturedMod(s); !loaded.empty()) {
        request.featuredMod = loaded; // on the featured mod this test client runs
      }
      const auto sent = HostOnFaf(s, request);
      LogLine(sent ? "autotest: game_host sent" : ("autotest: game_host failed: " + sent.error()).c_str());
      s.autotestStep = 1;
    } else if (s.autotestStep == 1 && s.match == MatchState::Running) {
      s.autotestStep = 2;
      s.autotestSince = now;
    } else if (s.autotestStep == 2 && s.autotestGame && now - s.autotestSince > std::chrono::seconds(8)) {
      // A game: the host presses Launch in FAF's lobby (the engine's lobby hook, data/scfa).
      LogLine("autotest: pressing Launch in FAF's lobby");
      if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
        (void)moho::SCR_LuaDoString(
          "local lobby = __modules and __modules['/lua/ui/lobby/lobby.lua'] "
          "LOG('ONLINE: autotest: Launch pressed: ' .. tostring(lobby and lobby.ScfaTestPressLaunch and "
          "lobby.ScfaTestPressLaunch()))",
          state
        );
      }
      s.autotestStep = 5;
      s.autotestSince = now;
    } else if (s.autotestStep == 5 && moho::WLD_GetActiveSession() != nullptr) {
      LogLine("autotest: the game's session runs");
      s.autotestStep = 6;
      s.autotestSince = now;
    } else if (s.autotestStep == 5 && now - s.autotestSince > std::chrono::seconds(90)) {
      LogLine("autotest: no game session 90 s after Launch; pressing Exit in the lobby");
      s.autotestStep = 2;
      s.autotestGame = false;
      s.autotestSeconds = 0;
    } else if (s.autotestStep == 6 && now - s.autotestSince > std::chrono::seconds(s.autotestSeconds)) {
      // What the score screen's Continue and the game menu's exit call with /gpgnet (FAF score.lua, tabs.lua).
      LogLine("autotest: leaving the game as the score screen does (EscapeHandler.SafeQuit)");
      if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
        (void)moho::SCR_LuaDoString("import('/lua/ui/dialogs/eschandler.lua').SafeQuit()", state);
      }
      s.autotestStep = 3;
      s.autotestSince = now;
    } else if (
      s.autotestStep == 2 && !s.autotestGame && now - s.autotestSince > std::chrono::seconds(s.autotestSeconds)
    ) {
      LogLine("autotest: pressing Exit (ExitApplication)");
      if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
        (void)moho::SCR_LuaDoString("ExitApplication()", state);
      }
      s.autotestStep = 3;
      s.autotestSince = now;
    } else if (
      s.autotestStep == 3 && s.autotestThenPreview && s.match == MatchState::Idle &&
      now - s.autotestSince > std::chrono::seconds(8)
    ) {
      // The next game in this process is a lockstep one: the changelog's unit preview, a single-player session.
      LogLine("autotest: back in the launcher; starting a single-player session (the unit preview)");
      if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
        (void)moho::SCR_LuaDoString(
          "local launcher = __modules and __modules['/scfa/modules/lua/ui/launcher/launcher.lua'] "
          "if launcher and launcher.TestPreviewNow then launcher.TestPreviewNow() end",
          state
        );
      }
      s.autotestThenPreview = false;
      s.autotestStep = 7;
      s.autotestSince = now;
    } else if (s.autotestStep == 7 && moho::WLD_GetActiveSession() != nullptr) {
      LogLine("autotest: the single-player session runs");
      s.autotestStep = 8;
      s.autotestSince = now;
    } else if (s.autotestStep == 8 && moho::WLD_GetActiveSession() == nullptr) {
      LogLine("autotest: the single-player session ended");
      s.autotestStep = 3;
      s.autotestSince = now;
    } else if (s.autotestStep == 7 && now - s.autotestSince > std::chrono::seconds(60)) {
      LogLine("autotest: no single-player session 60 s after the preview");
      s.autotestStep = 3;
      s.autotestSince = now;
    } else if (s.autotestStep == 3 && s.match == MatchState::Idle && now - s.autotestSince > std::chrono::seconds(8)) {
      LogLine("autotest: the game still runs 8 s after leaving, back in the launcher; quitting for real");
      s.autotestStep = 4;
      s.autotestMap.clear();
      if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
        (void)moho::SCR_LuaDoString("ExitApplication()", state); // no launcher match now: this one quits
      }
    } else if (s.autotestStep == 1 && s.match == MatchState::Failed) {
      LogLine(("autotest: the match failed: " + s.matchMessage).c_str());
      s.autotestStep = 4;
      s.autotestMap.clear();
    }
  }
  UpdateDiscord(s);
  UpdateSteam(s);
  // Never waited for here, in a frame, nor told to hurry: a relay ends by itself when nothing moves any more.
  std::erase_if(s.finishingRelays, [](const std::unique_ptr<ReplayRelay>& relay) {
    return relay->Ended();
  });
}

bool moho::ONLINE_CanReturnToLauncher()
{
  return gService && gService->match == MatchState::Running;
}

bool moho::ONLINE_ServerMatchKept()
{
  if (!gService || !gService->serverGame || !gService->memory.seen || gService->memory.over) {
    return false;
  }
  const auto match = scfa::online::LoadRunningMatch(moho::PEERRETURN_MatchFile());
  return match && match->key == gService->serverGameKey;
}

bool moho::ONLINE_ReturnToLauncherInsteadOfQuitting()
{
  if (!gService) {
    return false;
  }
  Service& s = *gService;
  if (s.match == MatchState::Ending) {
    return true; // FAF's lobby's own exit, from its ReturnToMenu (LeaveMatchLobby)
  }
  if (s.match != MatchState::Running) {
    return false;
  }
  if (moho::REJOIN_SetupPending()) {
    AbortReturn(s, "you left before the other players had answered.", false);
    return true;
  }
  if (moho::WLD_GetActiveSession() == nullptr) {
    LeaveMatchLobby(s);
    return true;
  }
  // A game: its session ends as the engine ends any (the front end opens after it, and with it the launcher).
  s.match = MatchState::Ending;
  s.endedFromLobby = false;
  moho::CON_Execute("quit"); // the console's quit: CON_WLD_RequestEndSession, the session only
  return true;
}

scfa::online::ReturnFacts moho::ONLINE_ReturnFacts(
  const scfa::online::RunningMatch& match
)
{
  scfa::online::ReturnFacts facts;
  if (!gService) {
    return facts;
  }
  const Service& s = *gService;
  facts.account = s.lobby.GetState() == FafServerSession::State::SignedIn ? s.lobby.PlayerId() : std::string();
  for (const FafGame& game : s.lobby.Games()) {
    facts.playing = facts.playing || (game.uid == match.key && game.state == "playing");
  }
  facts.gamesKnown = scfa::online::GamesKnown(facts.playing, s.lobby.GameListAge());
  facts.returning = s.returning && s.launch.uid == match.key &&
    (s.match == MatchState::Preparing || s.match == MatchState::Running || s.match == MatchState::Ending);
  if (s.returnFailedUid == match.key) {
    (s.returnRefused ? facts.refused : facts.failed) = s.returnFailedWhy;
  }
  return facts;
}

std::expected<void, std::string> moho::ONLINE_BeginReturn(
  const scfa::online::RunningMatch& match
)
{
  Service& s = TheService();
  if (s.lobby.GetState() != FafServerSession::State::SignedIn || !s.lobby.AllGamesKnown()) {
    return std::unexpected(std::string("The game isn't connected to FAF yet."));
  }
  if (s.match != MatchState::Idle && s.match != MatchState::Failed) {
    return std::unexpected(std::string("Another match runs in this game."));
  }
  const std::string wanted = "init_" + match.featuredMod + ".lua";
  if (!s.realInit.empty() && Lower(PathToUtf8(PathFromUtf8(s.realInit).filename())) != Lower(wanted)) {
    return std::unexpected(
      "This match uses FAF's " + match.featuredMod + " files. Start the game with /init " + wanted +
      " to go back to it."
    );
  }
  ForgetLastAnswer(s);
  s.returnFailedUid.clear();
  s.returnFailedWhy.clear();
  s.returnRefused = false;
  s.launch = GameLaunch{};
  s.launch.uid = match.key;
  s.launch.featuredMod = match.featuredMod;
  s.launch.mapName = match.map;
  s.match = MatchState::Preparing;
  s.matchMessage = "Coming back to the match";
  s.matchProblem.clear();
  s.serverGame = false;
  s.returning = true;
  HoldSpeedTest(true);
  s.remembered = match;
  s.remembered->put = false; // asked about again after the next crash
  s.seatKeyFile = match.keyFile;
  s.notesSeen = 0;

  // The link first: the other players' games keep asking for a new connection, and the first of it may come at once.
  s.link = std::make_shared<GameLink>();
  s.link->SetLog(LogLine);
  GameLinkSettings link;
  link.login = match.login;
  link.playerId = platform::ReadInt(match.account.c_str());
  s.link->StartReturn(link, match, MessagesToLobby(s), MessagesToGame());
  TakeLobbyGameMessages(s);
  if (const auto asked = s.lobby.RestoreGame(match.key); !asked) {
    AbortReturn(s, asked.error(), false);
    return std::unexpected(asked.error());
  }
  LogLine(("match " + match.key + ": asked FAF for the way back").c_str());
  if (!BeginMatchMap(s)) {
    return std::unexpected(s.matchMessage);
  }
  AskIceServers(s);
  return {};
}

void moho::ONLINE_ForgetReturn(
  const scfa::online::RunningMatch& match
)
{
  if (gService && gService->returning && gService->launch.uid == match.key) {
    return; // the player is on the way back, or in the match
  }
  if (gService) {
    WaitForMatchWrite(*gService);
  }
  scfa::online::ForgetRunningMatch(PEERRETURN_MatchFile());
  if (!match.keyFile.empty()) {
    std::error_code ignored;
    std::filesystem::remove(PathFromUtf8(match.keyFile), ignored);
  }
  if (gService && gService->returnFailedUid == match.key) {
    gService->returnFailedUid.clear();
  }
  if (gService && gService->lobby.RestoredGame() == match.key) {
    SendGameEnded(*gService); // a try to come back failed, and FAF counts the player in the match since
  }
}

bool moho::ONLINE_ReturnFailed(
  const std::string& why
)
{
  if (!gService || !gService->returning) {
    return false;
  }
  AbortReturn(*gService, why, REJOIN_SeatRefused());
  return true;
}

std::filesystem::path moho::ONLINE_DataFolder()
{
  return DataFolder();
}

std::filesystem::path moho::ONLINE_CacheFolder()
{
  return scfa::update::GameCacheFolder();
}

std::string moho::ONLINE_ApiBase()
{
  return GameEndpoints().apiUrl;
}

std::string moho::ONLINE_ContentBase()
{
  return CurrentServer().content;
}

std::string moho::ONLINE_ContentUrl(
  const std::string& url
)
{
  return scfa::update::ContentUrlOn(CurrentServer(), url);
}

std::string moho::ONLINE_ServiceUrl(
  const std::string& url
)
{
  return scfa::update::ServiceUrlOn(CurrentServer(), url);
}

bool moho::ONLINE_ThroughRelay()
{
  return std::string_view(CurrentServer().name) != CurrentServer().base;
}

std::string moho::ONLINE_ReplayBase()
{
  return CurrentServer().replay;
}

std::string moho::ONLINE_WebsiteBase()
{
  return CurrentServer().website;
}

std::expected<std::string, std::string> moho::ONLINE_AccessToken()
{
  // Made on the game's thread by the launcher's first call; a worker only reads it.
  if (!gService || !gService->SignedIn()) {
    return std::unexpected(std::string("not signed in to FAF"));
  }
  return gService->Tokens()();
}

std::filesystem::path moho::ONLINE_InitFile()
{
  return moho::PathFromUtf8(TheService().realInit);
}

std::vector<std::filesystem::path> moho::ONLINE_InitFiles()
{
  return {moho::PathFromUtf8(TheService().realInit), moho::PathFromUtf8(TheService().returnInit)};
}

void moho::ONLINE_Shutdown()
{
  moho::LANSHARE_Shutdown();
  moho::LIBRARY_Shutdown();
  moho::UPDATES_Shutdown();
  if (gService && gService->match != MatchState::Idle && gService->match != MatchState::Failed) {
    CloseServerMatch(*gService); // the player closed the game: they left, unless the server was gone before
    gService->lobby.SetGameHandler({});
    moho::CFG_ClearLaunchArgs();
    // On the way back the match stays on file. The session is gone by now and can't say whether the player was in it.
    if (!gService->returning || gService->playing) {
      ForgetMatch(*gService); // the player closed the game in the match, and left it with that
    }
    CloseWayBack(*gService);
  }
  gService.reset();
}

void moho::ONLINE_JoinThreads()
{
#if !SCFA_PLATFORM_ANDROID // a phone is only ever shared to
  moho::PHONESHARE_Shutdown();
#endif
  if (gClosingViewer.valid()) {
    gClosingViewer.wait();
  }
}
