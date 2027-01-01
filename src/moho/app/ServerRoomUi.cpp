// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/ServerRoomUi.h"
#include "platform/EnvNames.h"
#include "platform/NumberText.h"

#if SCFA_SERVER_MODE

#include <chrono>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/app/OnlineLauncher.h"
#include "moho/app/WinApp.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/Common.h"
#include "moho/task/CTask.h"
#include "moho/ui/IUIManager.h"
#include "moho/ui/UiStateTypes.h"
#include "netlink/EngineLinks.h"
#include "scfa/core/streams/BinaryReader.h"
#include "lua/LuaTableIterator.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/net/MatchLobby.h"
#include "moho/net/CMessage.h"
#include "moho/net/LauncherLink.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/MatchLobbyMsg.h"
#include "moho/net/LaunchInfoBuilder.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/WldSessionInfo.h"
#include "remote/client/NetworkSimDriver.h"
#include "remote/client/ServerConnect.h"
#include "remote/net/GameLinks.h"
#include "remote/net/RoomSignals.h"

// Added in our engine implementation, server mode: see ServerRoomUi.h.

namespace
{
  using scfa::remote::net::ERoomSignal;
  using scfa::remote::net::SRoomSignal;

  /**
   * The participant's virtual connection, as the lobby Lua passes addresses: "a.b.c.d:port" (netlink/EngineLinks.h).
   */
  [[nodiscard]] std::string AddressText(
    const std::int32_t uid
  )
  {
    const scfa::netlink::EngineAddress address = scfa::netlink::EngineAddressFor(uid);
    return std::string(moho::NET_GetDottedOctetFromUInt32(address.addrHost).c_str()) + ":" +
      std::to_string(address.portHost);
  }

  struct SLauncherMessage
  {
    std::string command;
    std::vector<std::string> args;
  };

  /**
   * Plan WP12.2: what waits for the launcher's launcher link link. Started with /gpgnet and /connectserver, the game
   * joins the server first and attaches to launcher link after; the server may launch before that link is up (seen: the
   * launch came first and the launcher never heard `Launching`).
   */
  std::vector<SLauncherMessage> sForLauncher;
  constexpr std::size_t kMaxForLauncher = 64;
  bool sInGameLauncherOwns = false; // Added in our engine implementation: SERVERROOM_StartForLauncher

  bool net_ServerGames = true;
  moho::TConVar<bool> gTConVar_net_ServerGames(
    "net_ServerGames",
    "Join games on our servers when a launcher asks (1, the default: the in-game launcher's and GPGNet's JoinServer) "
    "or only list them (0). Games on FAF, replays and single-player games are the same either way.",
    &net_ServerGames
  );

  /**
   * Sends what waits, in order, while the launcher's link takes it.
   */
  void FlushLauncher()
  {
    if (sForLauncher.empty()) {
      return;
    }
    const std::shared_ptr<moho::CLauncherLink> gpgnet = moho::LAUNCHLINK_GetPtr();
    if (!gpgnet) {
      sForLauncher.clear(); // the launcher has gone
      return;
    }
    std::size_t sent = 0;
    for (; sent < sForLauncher.size(); ++sent) {
      fa::vector<moho::SNetCommandArg> list;
      for (const std::string& arg : sForLauncher[sent].args) {
        list.push_back(moho::SNetCommandArg(fa::string(arg.c_str())));
      }
      try {
        gpgnet->WriteCommand(sForLauncher[sent].command.c_str(), list);
      } catch (const std::exception&) {
        break; // not connected yet; the next frame tries again
      }
    }
    sForLauncher.erase(sForLauncher.begin(), sForLauncher.begin() + static_cast<std::ptrdiff_t>(sent));
  }

  /**
   * Plan WP12.2: one message to the launcher when the game has one (`/gpgnet`): the states a lockstep game reports
   * (`GameState`), and `ServerSession`. Kept, in order, until the launcher's link is up. Nothing without a launcher.
   */
  void TellLauncher(
    const char* const command,
    const std::initializer_list<const char*> args
  )
  {
    if (!moho::LAUNCHLINK_GetPtr()) {
      return;
    }
    if (sForLauncher.size() >= kMaxForLauncher) {
      scfa::Warnf("SERVER LOBBY: the launcher's link isn't up; %s dropped", command);
      return;
    }
    SLauncherMessage message{command, {}};
    for (const char* const arg : args) {
      message.args.emplace_back(arg);
    }
    sForLauncher.push_back(std::move(message));
    FlushLauncher();
  }

  class CServerRoomTask;
  /**
   * Added in our engine implementation (in-game launcher): the session's lobby task, deleted when the session
   * ends (SERVERROOM_End).
   */
  CServerRoomTask* sLobbyTask = nullptr;

  class CServerRoomTask final : public moho::CPullTask<CServerRoomTask>
  {
  public:
    CServerRoomTask()
    {
      sLobbyTask = this;
    }
    ~CServerRoomTask() override
    {
      if (sLobbyTask == this) {
        sLobbyTask = nullptr;
      }
      delete mLobby; // the Lua state is up: the session ends before the process does
    }

    void PullTask();

    [[nodiscard]] bool Launched() const noexcept
    {
      return mLaunched;
    }

  private:
    /**
     * SCFA_SERVER_TEST_LOBBY (a test hook, unset for players): the lobby and the game played unattended.
     */
    void TestLobby();

    void Apply(const SRoomSignal& signal);
    /**
     * Plan WP2.8, WPR.55: the server's `LaunchInfo` makes the session: this client's launch comes from it alone.
     */
    void Launch(const std::vector<std::uint8_t>& message);
    void CreateLobby(const SRoomSignal& signal);
    [[nodiscard]] LuaPlus::LuaObject LobbyMethod(const char* name) const;

    /**
     * What onlineprovider.lua's `CreateLobby` returned (FAF's lobby module), as `CLauncherLink::mLobbyObject`. On
     * the heap and never freed: it must not outlive the Lua state at exit.
     */
    LuaPlus::LuaObject* mLobby = nullptr;
    std::int32_t mHostUid = 0;
    bool mLostSaid = false;
    bool mLaunched = false;
    /**
     * Issue #854: the lobby's server sent this player to the game server (`mGoTo`); then, `mGoing`, the channel to it
     * opens.
     */
    void LeaveForGameServer();
    void PollGameServer();
    std::optional<scfa::remote::SServerConnectRequest> mGoTo;
    bool mGoing = false;
    bool mLaunchToldLauncher = false; // the closing lobby screen said `GameState Launching`
    bool mLobbyToldLauncher = false; // plan WP12.2: `GameState Lobby` once, as CLauncherLink::CreateLobby says it
    // TestLobby's clock: when the lobby was made, the last press, and when the game's session was first seen.
    std::chrono::steady_clock::time_point mTestLobbyAt{};
    std::chrono::steady_clock::time_point mTestPressAt{};
    std::chrono::steady_clock::time_point mTestGameAt{};
    bool mTestQuit = false;
  };

  /**
   * SCFA_SERVER_TEST_LOBBY=<launch after s>:<leave after s> (a test hook, unset for players): a game started with
   * /connectserver plays its server lobby unattended.
   */
  void CServerRoomTask::TestLobby()
  {
    static const std::string setting = [] {
      const char* const value = std::getenv(SCFA_ENV("SERVER_TEST_LOBBY"));
      return std::string(value != nullptr ? value : "");
    }();
    if (setting.empty() || mTestQuit) {
      return;
    }
    const std::size_t colon = setting.find(':');
    const double launchAfter = std::atof(setting.substr(0, colon).c_str());
    const double leaveAfter = colon == std::string::npos ? 60.0 : std::atof(setting.substr(colon + 1).c_str());
    const auto now = std::chrono::steady_clock::now();
    const auto seconds = [now](const std::chrono::steady_clock::time_point since) {
      return std::chrono::duration<double>(now - since).count();
    };
    LuaPlus::LuaState* const state = moho::USER_GetLuaState();
    if (state == nullptr) {
      return;
    }
    if (mLaunched) {
      if (moho::WLD_GetActiveSession() == nullptr) {
        return;
      }
      if (mTestGameAt == std::chrono::steady_clock::time_point{}) {
        mTestGameAt = now;
        scfa::Logf("SERVER LOBBY TEST: the game's session runs; leaving after %.0f s", leaveAfter);
      } else if (seconds(mTestGameAt) >= leaveAfter) {
        mTestQuit = true;
        scfa::Logf("SERVER LOBBY TEST: leaving the game (ExitApplication)");
        (void)moho::SCR_LuaDoString("ExitApplication()", state);
      }
      return;
    }
    if (mLobby == nullptr) {
      return;
    }
    if (mTestLobbyAt == std::chrono::steady_clock::time_point{}) {
      mTestLobbyAt = now;
      mTestPressAt = now;
      return;
    }
    const bool host = mHostUid == scfa::remote::ServerSessionUid();
    if (host ? (seconds(mTestLobbyAt) < launchAfter || seconds(mTestPressAt) < 10.0) : seconds(mTestPressAt) < 3.0) {
      return;
    }
    mTestPressAt = now;
    (void)moho::SCR_LuaDoString(
      host ? "local lobby = __modules and __modules['/lua/ui/lobby/lobby.lua'] "
             "LOG('SERVER LOBBY TEST: Launch pressed: ' .. tostring(lobby and lobby.ScfaTestPressLaunch and "
             "lobby.ScfaTestPressLaunch()))"
           : "local lobby = __modules and __modules['/lua/ui/lobby/lobby.lua'] "
             "local ready = lobby and lobby.ScfaTestReady and lobby.ScfaTestReady() "
             "if ready == 'pressed' then LOG('SERVER LOBBY TEST: Ready pressed') end",
      state
    );
  }

  /**
   * What the player sees while no lobby and no game is there: the in-game launcher's waiting window, when it started
   * this session; `toGame`: on the way from the lobby to the game server. False when it can't be shown.
   */
  bool ShowLauncherWait(
    LuaPlus::LuaState* const state,
    const bool toGame
  )
  {
    return sInGameLauncherOwns &&
      moho::SCR_LuaDoString(
             toGame ? "import('/scfa/modules/lua/ui/launcher/launcher.lua').ShowServerWait(true)"
                    : "import('/scfa/modules/lua/ui/launcher/launcher.lua').ShowServerWait(false)",
             state
      );
  }

  /**
   * FAF's front end for a game that a launcher outside started (gpgnet.lua).
   */
  void ShowPlainWait(
    LuaPlus::LuaState* const state
  )
  {
    try {
      const LuaPlus::LuaObject gpgNetModule = moho::SCR_ImportLuaModule(state, "/lua/multiplayer/gpgnet.lua");
      const LuaPlus::LuaObject createUi = moho::SCR_GetLuaTableField(state, gpgNetModule, "CreateUI");
      if (!createUi.IsNil()) {
        LuaPlus::LuaFunction<void> createUiFn(createUi);
        createUiFn();
      }
    } catch (const std::exception& error) {
      scfa::Warnf("SERVER LOBBY: no waiting screen: %s", error.what());
    }
  }

  void CServerRoomTask::LeaveForGameServer()
  {
    const scfa::remote::SServerConnectRequest request = *std::exchange(mGoTo, std::nullopt);
    scfa::Logf("SERVER LOBBY: the game is on the game server at %s; going there.", request.endpoint.c_str());
    if (mLobby != nullptr) {
      mLaunchToldLauncher = true;
      moho::LOBBY_ServerSessionLaunched(); // the lobby's screen closes as a launched lobby's does
      delete mLobby;
      mLobby = nullptr;
    }
    moho::LOBBY_EndServerSessionLobby(); // as in SERVERROOM_End: nothing may pull from the old channel any more
    if (LuaPlus::LuaState* const state = moho::USER_GetLuaState()) {
      if (!ShowLauncherWait(state, true)) {
        ShowPlainWait(state);
      }
    }
    std::string error;
    mGoing = scfa::remote::MoveServerSession(request, error);
    if (!mGoing) {
      scfa::Warnf("SERVER LOBBY: the game server can't be reached: %s", error.c_str());
    }
  }

  void CServerRoomTask::PollGameServer()
  {
    std::string error;
    constexpr auto kNoLobbyUi = [] { // this task goes on; no second one
      return true;
    };
    switch (scfa::remote::PollServerSession(kNoLobbyUi, error)) {
    case scfa::remote::EServerSessionStart::NotRequested:
      return;
    case scfa::remote::EServerSessionStart::Started:
      mGoing = false;
      return;
    case scfa::remote::EServerSessionStart::Failed:
      mGoing = false;
      mLostSaid = true;
      if (!sInGameLauncherOwns) { // the launcher sees that the session is gone and says so itself
        moho::WIN_OkBox("Ack!", error.c_str());
      }
      return;
    }
  }

  void CServerRoomTask::PullTask()
  {
    FlushLauncher();
    if (mGoing) {
      PollGameServer();
      return;
    }
    SRoomSignal signal;
    while (scfa::remote::TakeServerLobbySignal(signal)) {
      try {
        Apply(signal);
      } catch (const std::exception& error) {
        scfa::Warnf("SERVER LOBBY: signal %d failed: %s", static_cast<int>(signal.kind), error.what());
      }
    }
    if (mGoTo && !mLaunched) {
      LeaveForGameServer();
      return;
    }
    // The server's launch: its first game message is the configuration it launched (with or without a lobby before).
    if (!mLaunched) {
      std::vector<std::uint8_t> message;
      if (scfa::remote::TakeServerGameMessage(message)) {
        if (!message.empty() && message[0] == static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::LaunchInfo)) {
          Launch(message);
        } else {
          scfa::Warnf(
            "SERVER LOBBY: a game message (%d) before the launch; dropped",
            message.empty() ? -1 : static_cast<int>(message[0])
          );
        }
      }
    }
    if (mLaunched) {
      scfa::remote::KeepServerSessionAlive(); // the map loads; the driver reads the channel once the session runs
    }
    TestLobby();
    if (mLobby == nullptr && !mLostSaid && !mLaunched && !scfa::remote::ServerSessionUp()) {
      mLostSaid = true;
      scfa::Logf("SERVER LOBBY: the channel to the server is gone before the lobby started.");
      if (!sInGameLauncherOwns) {
        moho::WIN_OkBox("Ack!", "The connection to the game server was lost.");
      }
    }
  }

  LuaPlus::LuaObject CServerRoomTask::LobbyMethod(
    const char* const name
  ) const
  {
    if (mLobby == nullptr) {
      throw std::runtime_error("Lobby is missing.");
    }
    return moho::SCR_GetLuaTableFieldOrThrow(*mLobby, name, "Lobby is missing.", "Lobby method \"%s\" is unavailable.");
  }

  void CServerRoomTask::CreateLobby(
    const SRoomSignal& signal
  )
  {
    if (mLobby != nullptr) {
      // Plan WPR.50: a role while this game has a lobby: the logical host changed (the old one left or went quiet),
      // and a lobby can't change its host. The lobby script's `GameLaunched` closes the screen and destroys the
      // lobby (its connector with it) without leaving the game, as a launch does; the new lobby is made below.
      scfa::Logf("SERVER LOBBY: the lobby starts again with a new host.");
      moho::LOBBY_ServerSessionLaunched();
      delete mLobby;
      mLobby = nullptr;
    }
    // As `CLauncherLink::CreateLobby`: the user state to the UI manager, the lobby UI state, then
    // onlineprovider.lua's `CreateLobby(autolaunch, "UDP", port, name, uid, natTraversal, hasSupcom)`.
    LuaPlus::LuaState* const state = moho::USER_GetLuaState();
    moho::sUIState = moho::UIS_lobby;
    if (state == nullptr || !moho::UI_GetManager()->SetNewLuaState(state)) {
      throw std::runtime_error("UI_GetManager()->SetNewLuaState() did not succeed.");
    }
    // Plan WP17.6: the lobby screen's hook (data/scfa/lua/ui/lobby/lobby.lua) reads who runs this lobby, and
    // (WP2.14) that a game server starts the match, so a launch may be refused.
    state->GetGlobals().SetBoolean("ServerLobbySession", true);
    if ((signal.flags & scfa::remote::net::kLobbySignalOrganised) != 0) {
      state->GetGlobals().SetString("ServerLobbyControl", "organiser");
    } else {
      state->GetGlobals().SetNil("ServerLobbyControl");
    }
    // The lobby hook keeps the host's sim mods only on a server that plays them.
    if ((signal.flags & scfa::remote::net::kLobbySignalSimMods) != 0) {
      state->GetGlobals().SetBoolean("ServerLobbySimMods", true);
    } else {
      state->GetGlobals().SetNil("ServerLobbySimMods");
    }
    constexpr const char* kOnlineProviderModule = "/lua/multiplayer/onlineprovider.lua";
    const LuaPlus::LuaObject provider = moho::SCR_Import(state, scfa::StrArg(kOnlineProviderModule));
    if (!provider.IsTable()) {
      throw std::runtime_error(std::string("Unable to load \"") + kOnlineProviderModule + "\".");
    }
    LuaPlus::LuaObject createLobby = provider["CreateLobby"];
    LuaPlus::LuaFunction<LuaPlus::LuaObject> createLobbyFn(createLobby);
    const std::string uidText = std::to_string(scfa::remote::ServerSessionUid());
    // In a player-hosted lobby the player goes by their own name, as the launcher they signed in with knows it: the
    // server's is the seat's ("Player 2") when they took a free one. The host's launch carries it to the game. An
    // organiser's match names its players itself.
    std::string name = signal.name;
    if (
      const std::string own = scfa::remote::ServerSessionPlayerName();
      !own.empty() && (signal.flags & scfa::remote::net::kLobbySignalOrganised) == 0
    ) {
      name = own;
    }
    // No NAT-traversal object: `InternalCreateLobby` takes the session's relay connector (CMatchLobby.cpp).
    mLobby = new LuaPlus::LuaObject(createLobbyFn.Call_UDP(
      (signal.flags & scfa::remote::net::kLobbySignalAutoLobby) != 0,
      0,
      fa::string(name.c_str()),
      uidText.c_str(),
      nullptr,
      1
    ));
    scfa::Logf("SERVER LOBBY: lobby made for \"%s\" (uid %s).", name.c_str(), uidText.c_str());
    if (!std::exchange(mLobbyToldLauncher, true)) {
      TellLauncher("GameState", {"Lobby"});
    }
  }

  void CServerRoomTask::Launch(
    const std::vector<std::uint8_t>& message
  )
  {
    mLaunched = true;
    LuaPlus::LuaState* const state = moho::USER_GetLuaState();
    LuaPlus::LuaObject config;
    try {
      moho::CMessage bytes(moho::EMatchLobbyMsg::LOBMSG_DirectScriptData);
      (void)bytes.Append(reinterpret_cast<const char*>(message.data() + 1), message.size() - 1u);
      moho::CMessageStream stream(&bytes, moho::CMessageStream::Access::kReadOnly);
      const scfa::BinaryReader reader{&stream};
      LuaPlus::LuaObject codec = state->GetGlobals();
      codec.SCR_FromByteStream(config, state, &reader);
    } catch (const std::exception& error) {
      scfa::Warnf("SERVER LOBBY: the server's launch doesn't read: %s", error.what());
      return;
    }
    if (!config.IsTable()) {
      scfa::Warnf("SERVER LOBBY: the server's launch isn't a table");
      return;
    }
    // This player's name, from their slot in the launch; the server's own observer entry (uid 0) is left out.
    const std::int32_t uid = scfa::remote::ServerSessionUid();
    std::string name = "Player";
    LuaPlus::LuaObject players = config["PlayerOptions"];
    if (players.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&players, 1); !it.m_isDone; it.Next()) {
        LuaPlus::LuaObject player = it.GetValue();
        const LuaPlus::LuaObject owner = player.IsTable() ? player["OwnerID"] : LuaPlus::LuaObject{};
        const LuaPlus::LuaObject playerName = player.IsTable() ? player["PlayerName"] : LuaPlus::LuaObject{};
        if (owner.IsString() && platform::ReadInt(owner.GetString()) == uid && playerName.IsString()) {
          name = playerName.GetString();
        }
      }
    }
    LuaPlus::LuaObject noObservers;
    noObservers.AssignNewTable(state, 0, 0u);
    config.SetObject("Observers", noObservers);
    moho::CLaunchRoster roster(uid, fa::string(name.c_str()), {});
    moho::SLaunchBuild build = moho::BuildLaunchInfo(config, roster, 1, true, state); // the seed is the server's sim's
    if (build.failure != nullptr) {
      // A missing map was an empty reason here, and the player saw nothing: the reason in words, in the log and the
      // lobby's chat (FAF's lobby.lua; the matchmaker's autolobby.lua has no chat, and the log line covers it).
      const LuaPlus::LuaObject options = config["GameOptions"];
      const LuaPlus::LuaObject scenarioObject = options.IsTable() ? options["ScenarioFile"] : LuaPlus::LuaObject{};
      const std::string scenario = scenarioObject.IsString() ? scenarioObject.GetString() : "";
      const std::string text = "The game can't start here: " + moho::LaunchFailureText(build.failure, scenario, true);
      scfa::Warnf("SERVER LOBBY: %s", text.c_str());
      if (mLobby != nullptr) {
        if (LuaPlus::LuaObject chat = (*mLobby)["AddChatText"]; chat.IsFunction()) {
          LuaPlus::LuaFunction<void> addChatText(chat);
          addChatText(text.c_str());
        }
      }
      return;
    }
    scfa::remote::client::SServerLaunch launch;
    launch.playerName = name;
    launch.clientIndex = build.localClientIndex;
    launch.uid = uid;
    launch.source = build.localSourceId;
    scfa::remote::client::SetServerLaunch(launch);
    scfa::Logf(
      "SERVER LOBBY: launched by the server: map %s, client %d, source %u",
      build.mapName.c_str(),
      static_cast<int>(build.localClientIndex),
      static_cast<unsigned>(build.localSourceId)
    );

    auto sessionInfo = fa::auto_ptr<moho::SWldSessionInfo>(new moho::SWldSessionInfo());
    sessionInfo->mReplayWanted = false; // the server keeps the replay
    sessionInfo->mIsReplay = false;
    sessionInfo->mIsMultiplayer = true;
    sessionInfo->mSourceId = build.localSourceId;
    sessionInfo->mMapName = build.mapName;
    sessionInfo->mLaunchInfo = std::static_pointer_cast<moho::LaunchInfoBase>(build.launchInfo);
    sessionInfo->mClientManager = nullptr; // the network driver makes its own (remote/client/NetworkSimDriver.h)
    if (mLobby == nullptr && !mLaunchToldLauncher) {
      // Plan WP12.2: a match with no lobby: the launcher hears the launch as from a lobby (lobby.lua's GameLaunched
      // says it in the other case).
      TellLauncher("GameState", {"Launching"});
    }
    moho::LOBBY_ServerSessionLaunched(); // the lobby's screen closes as a launched lobby's does
    delete mLobby;
    mLobby = nullptr;
    moho::WLD_BeginSession(sessionInfo);
  }

  void CServerRoomTask::Apply(
    const SRoomSignal& signal
  )
  {
    switch (signal.kind) {
    case ERoomSignal::Host: {
      CreateLobby(signal);
      mHostUid = scfa::remote::ServerSessionUid();
      scfa::Logf("SERVER LOBBY: hosting, map \"%s\".", signal.text.c_str());
      // As `CLauncherLink::HostGame`: `HostGame(gameName, scenarioFile)`.
      LuaPlus::LuaFunction<void> hostGame(LobbyMethod("HostGame"));
      hostGame("ServerGame", signal.text.c_str());
      return;
    }
    case ERoomSignal::Join: {
      CreateLobby(signal);
      mHostUid = signal.uid;
      const std::string address = AddressText(signal.uid);
      const std::string uidText = std::to_string(signal.uid);
      scfa::Logf("SERVER LOBBY: joining \"%s\" (uid %d) at %s.", signal.text.c_str(), signal.uid, address.c_str());
      // As `CLauncherLink::JoinGame`:
      // `JoinGame(hostAddress, false, hostName, hostUid)`.
      LuaPlus::LuaFunction<void> joinGame(LobbyMethod("JoinGame"));
      joinGame(address.c_str(), false, signal.text.c_str(), uidText.c_str());
      return;
    }
    case ERoomSignal::ConnectToPeer: {
      const std::string address = AddressText(signal.uid);
      const std::string uidText = std::to_string(signal.uid);
      scfa::Logf("SERVER LOBBY: peer \"%s\" (uid %d) at %s.", signal.name.c_str(), signal.uid, address.c_str());
      // As `CLauncherLink::ConnectToPeer`.
      LuaPlus::LuaFunction<void> connectToPeer(LobbyMethod("ConnectToPeer"));
      connectToPeer(address.c_str(), signal.name.c_str(), uidText.c_str());
      return;
    }
    case ERoomSignal::Handoff: {
      scfa::remote::SServerConnectRequest request;
      if (
        auto made = scfa::remote::MakeServerConnectRequest(signal.text, signal.name, signal.uid, request);
        !made || signal.uid != scfa::remote::ServerSessionUid()
      ) {
        scfa::Warnf(
          "SERVER LOBBY: the way to the game server doesn't read: %s", made ? "another player's" : made.error().c_str()
        );
        return;
      }
      mGoTo = std::move(request); // once the signals are taken: this one came over the channel that ends
      return;
    }
    case ERoomSignal::LaunchHeld:
    case ERoomSignal::LaunchRefused:
    case ERoomSignal::Launching: {
      const std::string text = signal.kind == ERoomSignal::Launching
        ? std::string("The game server is starting the match.")
        : signal.kind == ERoomSignal::LaunchHeld ? signal.text
                                                 : "The game server won't start this: " + signal.text + ".";
      scfa::Logf("SERVER LOBBY: %s", text.c_str());
      // Plan WP2.14: after a refused launch the host's lobby must be put back first (FAF's TryLaunch flattened its game
      // info); our lobby hook's `ServerLaunchRefused` does that and says why. Without the hook: FAF's lobby.lua
      // `AddChatText(text)`; autolobby.lua has neither, which the log line covers.
      // A held launch puts it back too: the lobby goes on until the game server is ready.
      if (signal.kind != ERoomSignal::Launching && mLobby != nullptr) {
        if (LuaPlus::LuaObject restore = (*mLobby)["ServerLaunchRefused"]; restore.IsFunction()) {
          LuaPlus::LuaFunction<void> serverLaunchRefused(restore);
          serverLaunchRefused(text.c_str());
          return;
        }
      }
      LuaPlus::LuaFunction<void> addChatText(LobbyMethod("AddChatText"));
      addChatText(text.c_str());
      return;
    }
    case ERoomSignal::MapTaken: {
      scfa::Logf("SERVER LOBBY: the game is on the map \"%s\" now.", signal.text.c_str());
      moho::ONLINE_HostedMapChanged(signal.text); // the listing, when this game started the server
      return;
    }
    case ERoomSignal::MapRefused:
    case ERoomSignal::Notice: {
      const std::string text =
        (signal.kind == ERoomSignal::MapRefused ? "The game server can't play this map: " : "") + signal.text + ".";
      scfa::Logf("SERVER LOBBY: %s", text.c_str());
      LuaPlus::LuaFunction<void> addChatText(LobbyMethod("AddChatText"));
      addChatText(text.c_str());
      return;
    }
    case ERoomSignal::DisconnectFromPeer: {
      scfa::Logf("SERVER LOBBY: uid %d left.", signal.uid);
      if (signal.uid == mHostUid) {
        // The host's connection ends: `CMatchLobby` tells the Lua the host left, as it does when the host's link drops.
        scfa::remote::EndServerLobbyPeer(signal.uid);
        return;
      }
      // As `CLauncherLink::DisconnectFromPeer`. `CMatchLobby::PeerDisconnected` ends the connection itself;
      // ending it here as well would hand `CMatchLobby::Reconnect` a connection it no longer knows.
      const std::string uidText = std::to_string(signal.uid);
      LuaPlus::LuaFunction<void> disconnectFromPeer(LobbyMethod("DisconnectFromPeer"));
      disconnectFromPeer(uidText.c_str());
      return;
    }
    }
  }
} // namespace

bool moho::SERVERROOM_Start()
{
  // As the `/gpgnet` start (CScApp.cpp): the user state to the UI manager and gpgnet.lua's waiting front end.
  LuaPlus::LuaState* const state = USER_GetLuaState();
  IUIManager* const uiManager = UI_GetManager();
  if (state == nullptr || uiManager == nullptr || !uiManager->SetNewLuaState(state)) {
    return false;
  }
  // Added in our engine implementation: a game the in-game launcher joined shows the launcher's waiting window again,
  // in the same place, until the lobby screen opens (launcher.lua's ShowServerJoinScreen), instead of FAF's empty
  // front end.
  if (ShowLauncherWait(state, false)) {
    (void)new CServerRoomTask();
    scfa::Logf("SERVER LOBBY: waiting for the server's lobby signals.");
    return true;
  }
  ShowPlainWait(state);
  (void)new CServerRoomTask(); // runs every frame until the session ends (SERVERROOM_End), as CLauncherLink's
  scfa::Logf("SERVER LOBBY: waiting for the server's lobby signals.");
  return true;
}

bool moho::SERVERROOM_GamesOn()
{
  return net_ServerGames;
}

bool moho::SERVERROOM_StartForLauncher()
{
  sInGameLauncherOwns = true;
  return SERVERROOM_Start();
}

bool moho::SERVERROOM_Launched()
{
  return sLobbyTask != nullptr && sLobbyTask->Launched();
}

void moho::SERVERROOM_End()
{
  sInGameLauncherOwns = false;
  if (!scfa::remote::ServerSessionStarted() && sLobbyTask == nullptr) {
    return;
  }
  delete sLobbyTask; // unlinks itself from its task thread (CTask::~CTask)
  // Issue #773: a lobby still open would keep pulling from the channel EndServerSession frees.
  moho::LOBBY_EndServerSessionLobby();
  sForLauncher.clear();
  if (LuaPlus::LuaState* const state = USER_GetLuaState()) {
    state->GetGlobals().SetNil("ServerLobbySession");
    state->GetGlobals().SetNil("ServerLobbyControl");
    state->GetGlobals().SetNil("ServerLobbySimMods");
  }
  scfa::remote::EndServerSession();
  scfa::Logf("SERVER LOBBY: the server session is over.");
}

namespace
{
  /**
   * `/gpgnet` started the game: its waiting front end is up already (CScApp.cpp), only the task is new.
   */
  bool StartServerLobbyTask()
  {
    (void)new CServerRoomTask();
    scfa::Logf("SERVER LOBBY: waiting for the server's lobby signals.");
    return true;
  }

  void JoinServer(
    moho::CLauncherLink& gpgnet,
    const fa::vector<moho::SNetCommandArg>& args
  )
  {
    using moho::SNetCommandArg;
    if (
      args.size() != 3 || args[0].mType != SNetCommandArg::NETARG_String ||
      args[1].mType != SNetCommandArg::NETARG_String || args[2].mType != SNetCommandArg::NETARG_Num
    ) {
      TellLauncher(scfa::remote::kServerSessionCommand, {"refused", "JoinServer takes address, token and uid"});
      throw std::runtime_error("Wrong arguments to JoinServer, expected address (string), token (string), uid (int)");
    }
    if (!net_ServerGames) {
      scfa::Logf("GPGNET: JoinServer refused: games on our servers are turned off (net_ServerGames 0).");
      TellLauncher(scfa::remote::kServerSessionCommand, {"refused", "games on game servers are turned off"});
      return;
    }
    if (scfa::remote::ServerSessionStarted()) {
      scfa::Logf("GPGNET: JoinServer ignored: this game is on a game server already.");
      TellLauncher(scfa::remote::kServerSessionCommand, {"refused", "this game is on a game server already"});
      return;
    }
    if (gpgnet.HasLobby()) {
      // The lobby `CreateLobby` made owns its port and screen; a launcher sends JoinServer in CreateLobby's place.
      scfa::Logf("GPGNET: JoinServer refused: CreateLobby has made a lobby already.");
      TellLauncher(scfa::remote::kServerSessionCommand, {"refused", "CreateLobby has made a lobby already"});
      return;
    }
    scfa::remote::SServerConnectRequest request;
    if (
      auto made =
        scfa::remote::MakeServerConnectRequest(args[0].mStr.view(), args[1].mStr.view(), args[2].mNum, request);
      !made
    ) {
      scfa::Logf("GPGNET: JoinServer refused: %s", made.error().c_str());
      TellLauncher(scfa::remote::kServerSessionCommand, {"refused", made.error().c_str()});
      moho::WIN_OkBox("Ack!", made.error().c_str());
      return;
    }
    // The token stays out of the log, as on the command-line path.
    scfa::Logf(
      "GPGNET: the launcher puts this game on the game server at %s as player %d.",
      request.endpoint.c_str(),
      request.uid
    );
    std::string error;
    if (
      scfa::remote::StartServerSession(request, &StartServerLobbyTask, error) !=
      scfa::remote::EServerSessionStart::Started
    ) {
      TellLauncher(scfa::remote::kServerSessionCommand, {"failed", error.c_str()});
      return;
    }
    TellLauncher(scfa::remote::kServerSessionCommand, {"connected", request.endpoint.c_str()});
  }
} // namespace

bool moho::SERVERROOM_HandleLauncherCommand(
  CLauncherLink& gpgnet,
  const fa::string& name,
  const fa::vector<SNetCommandArg>& args
)
{
  const std::string_view command = name.view();
  if (command == scfa::remote::kJoinServerCommand) {
    JoinServer(gpgnet, args);
    return true;
  }
  if (scfa::remote::ServerSessionStarted() && scfa::remote::IsPeerLinkCommand(command)) {
    scfa::Logf("GPGNET: %s ignored: this game plays on a game server.", name.c_str());
    return true;
  }
  return false;
}

#endif
