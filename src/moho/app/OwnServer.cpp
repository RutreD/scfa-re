// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/OwnServer.h"

// Added in our engine implementation: see OwnServer.h.

#if SCFA_SERVER_MODE

#include <algorithm>
#include <charconv>
#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "moho/app/OnlineLauncher.h"
#include "moho/app/ServerRoomUi.h"
#include "moho/app/WinApp.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/SessionStartup.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/LaunchInfoBuilder.h"
#include "moho/net/NetConVars.h"
#include "moho/sim/CWldSession.h"
#include "online/HostedGame.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"
#include "remote/client/ServerConnect.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"
#include "update/Utf8Path.h"

#if SCFA_PLATFORM_POSIX
#include <unistd.h> // getuid
#endif

namespace
{
  using Clock = std::chrono::steady_clock;

  constexpr int kMostAis = 15;
  constexpr std::int32_t kPlayerUid = 1;              // the server gives it to nobody else
  constexpr auto kMostWait = std::chrono::minutes(5); // the server loads the game's files before it listens
  constexpr auto kFolderKept = std::chrono::hours(24);

  enum class EStage
  {
    ServerLoads,
    Joining,
    Joined,
  };

  struct SState
  {
    std::unique_ptr<scfa::online::HostedGame> game;
    EStage stage = EStage::ServerLoads;
    Clock::time_point startedAt = Clock::now();
    bool played = false;   // the game began to load
    bool launched = false; // the server launched it: a new window comes in place of the crash dialog

    SState() = default;
    SState(const SState&) = delete;
    SState& operator=(const SState&) = delete;
    ~SState()
    {
      if (launched) {
        scfa::diag::LeaveCrashDialogOut(0);
      }
    }
  };

  /**
   * Stopped before the end by `OWNSERVER_Stop`.
   */
  std::unique_ptr<SState> sState;

  /**
   * Where this game's server has its match, output and recording. Those of games of the days before go.
   */
  [[nodiscard]] std::expected<std::filesystem::path, std::string> ServerFolder()
  {
    std::error_code error;
    std::filesystem::path root = std::filesystem::temp_directory_path(error);
    if (error) {
      return std::unexpected("there is no folder for temporary files: " + error.message());
    }
    root /= "scfa-own-server";
#if SCFA_PLATFORM_POSIX
    // /tmp is every user's and the match holds the player's token: a folder of this user's, closed to the others.
    root += "-" + std::to_string(::getuid());
#endif
    std::filesystem::create_directories(root, error);
#if SCFA_PLATFORM_POSIX
    std::filesystem::permissions(root, std::filesystem::perms::owner_all, error);
#endif
    if (error) {
      return std::unexpected("can't use " + moho::PathToUtf8(root) + ": " + error.message());
    }
    for (const auto& entry : std::filesystem::directory_iterator(root, error)) {
      std::error_code ignored;
      const auto written = std::filesystem::last_write_time(entry.path() / "server.out", ignored);
      if (!ignored && std::filesystem::file_time_type::clock::now() - written > kFolderKept) {
        std::filesystem::remove_all(entry.path(), ignored);
      }
    }
    return root / std::to_string(platform::process::CurrentProcessId());
  }

  /**
   * What `/ownserver` asks for, or what is wrong with it.
   */
  [[nodiscard]] std::expected<scfa::online::HostedGameSpec, std::string> ReadSpec(
    const fa::vector<fa::string>& args
  )
  {
    for (const char* const flag :
         {"/connectserver",
          "/simulate",
          "/hostgame",
          "/joingame",
          "/replay",
          "/load",
          "/scenario",
          "/map",
          "/gpgnet",
          "/rejoin",
          "/perf",
          "/scfahandoff"}) {
      if (moho::CFG_GetArgOption(flag, 0, nullptr)) {
        return std::unexpected(std::string("/ownserver can't stand together with ") + flag + ".");
      }
    }
    if (args.size() < 2) {
      return std::unexpected("/ownserver takes a map and how many computer players, as /ownserver scmp_009 1.");
    }
    scfa::online::HostedGameSpec spec;
    spec.ownTry = true;
    const std::string count = args[1].c_str();
    const auto [end, error] = std::from_chars(count.data(), count.data() + count.size(), spec.ais);
    if (error != std::errc{} || end != count.data() + count.size() || spec.ais < 0 || spec.ais > kMostAis) {
      return std::unexpected(
        "/ownserver takes 0 to " + std::to_string(kMostAis) + " computer players, not \"" + count + "\"."
      );
    }
    spec.scenarioFile = moho::FindMapScenario(args[0].c_str()).c_str();
    if (!moho::FILE_GetFileInfo(spec.scenarioFile.c_str(), nullptr, false)) {
      return std::unexpected(std::string("There is no map \"") + args[0].c_str() + "\" (" + spec.scenarioFile + ").");
    }
    const LuaPlus::LuaObject map =
      moho::WLD_LoadScenarioInfo(fa::string(spec.scenarioFile.c_str()), moho::USER_GetLuaState());
    const int starts = map.IsTable() ? static_cast<int>(moho::ScenarioArmies(map).size()) : 0;
    if (starts < 1 + spec.ais) {
      return std::unexpected(
        std::string("The map \"") + args[0].c_str() + "\" has " + std::to_string(starts) +
        " starting points, too few for " + std::to_string(spec.ais) + " computer players beside you."
      );
    }
    spec.name = "a server of this computer";
    spec.hostUid = kPlayerUid;
    spec.hostName = moho::OPTIONS_GetCurrentProfileName().c_str();
    if (spec.hostName.size() < 2) { // FAF's Lua takes no shorter one
      spec.hostName = "Player";
    }
    const auto program = scfa::online::ServerProgramPath();
    if (!program) {
      return std::unexpected(program.error());
    }
    spec.serverProgram = *program;
    if (const std::string init = moho::ONLINE_LoadedInitFile(); !init.empty()) {
      spec.engineArgs = {"/init", init}; // the files that this game has
    }
    const auto folder = ServerFolder();
    if (!folder) {
      return std::unexpected(folder.error());
    }
    spec.folder = moho::PathToUtf8(*folder);
    if (moho::net_KeepSimulating != 0) {
      scfa::online::OutliveThisWindow(spec, moho::ONLINE_LoadedInitFile());
    }
    return spec;
  }

  [[nodiscard]] moho::EOwnServer Fail(
    const std::string& text
  )
  {
    // The reason goes to the log first; the box waits for a click that an unattended run never gives.
    scfa::Warnf("OWNSERVER: %s", text.c_str());
    const bool joined = sState && sState->stage == EStage::Joined;
    sState.reset();
    if (!joined) { // else the world still reads the session, and goes with the program (CScApp::Destroy)
      scfa::remote::EndServerSession(0);
    }
    moho::WIN_OkBox("Ack!", text.c_str());
    return moho::EOwnServer::Failed;
  }

  /**
   * `why`, with what the server said last and where the rest is.
   */
  [[nodiscard]] std::string WithTheServersWords(
    const std::string& why
  )
  {
    return why + "\n\n" + sState->game->LastOutputLine() + "\n\nIts output: " + sState->game->LogFile();
  }

  /**
   * The server listens: opens the channel to it. An error is why it can't.
   */
  [[nodiscard]] std::expected<void, std::string> Join()
  {
    // `/connectserver <address> /servertoken <token> /serveruid <uid>`, as other players get it.
    const std::string& line = sState->game->HostJoinLine();
    const auto after = [&line](const std::string& option) {
      const std::size_t from = line.find(option + " ") + option.size() + 1u;
      return line.substr(from, line.find(' ', from) - from);
    };
    scfa::remote::SServerConnectRequest request;
    if (
      auto made =
        scfa::remote::MakeServerConnectRequest(after("/connectserver"), after("/servertoken"), kPlayerUid, request);
      !made
    ) {
      return made;
    }
    std::string error;
    if (!scfa::remote::BeginServerSession(request, error)) {
      return std::unexpected(error);
    }
    scfa::Logf("OWNSERVER: the server listens on %s; joining it.", request.endpoint.c_str());
    return {};
  }
} // namespace

moho::EOwnServer moho::OWNSERVER_StartFromCommandLine()
{
  fa::vector<fa::string> args;
  if (!CFG_GetArgOption("/ownserver", 0, nullptr)) {
    return EOwnServer::NotRequested;
  }
  (void)CFG_GetArgOption("/ownserver", 2, &args);
  const auto spec = ReadSpec(args);
  if (!spec) {
    return Fail(spec.error());
  }
  auto game = scfa::online::HostedGame::Start(*spec, nullptr);
  if (!game) {
    return Fail("The server didn't start: " + game.error());
  }
  sState = std::make_unique<SState>();
  sState->game = std::move(*game);
  scfa::Logf(
    "OWNSERVER: started %s with %d computer players on %s; its output: %s",
    spec->serverProgram.c_str(),
    spec->ais,
    spec->scenarioFile.c_str(),
    sState->game->LogFile().c_str()
  );
  return EOwnServer::Started;
}

moho::EOwnServer moho::OWNSERVER_Frame()
{
  if (!sState) {
    return EOwnServer::NotRequested;
  }
  if (sState->stage != EStage::Joined) {
    if (!sState->game->Running()) {
      return Fail(WithTheServersWords("The server ended before the game began."));
    }
    if (Clock::now() - sState->startedAt > kMostWait) {
      return Fail(WithTheServersWords("The server takes too long to begin."));
    }
  }
  switch (sState->stage) {
  case EStage::ServerLoads:
    if (sState->game->LobbyOpen()) {
      if (const auto joins = Join(); !joins) {
        return Fail(WithTheServersWords("The game can't join its server: " + joins.error()));
      }
      sState->stage = EStage::Joining;
    }
    return EOwnServer::NotRequested;
  case EStage::Joining: {
    std::string error;
    switch (scfa::remote::PollServerSession(&SERVERROOM_Start, error)) {
    case scfa::remote::EServerSessionStart::NotRequested:
      return EOwnServer::NotRequested;
    case scfa::remote::EServerSessionStart::Started:
      sState->stage = EStage::Joined;
      return EOwnServer::Started;
    case scfa::remote::EServerSessionStart::Failed:
      return Fail(WithTheServersWords("The game couldn't join its server: " + error));
    }
    return EOwnServer::NotRequested;
  }
  case EStage::Joined:
    if (!sState->launched && SERVERROOM_Launched()) {
      sState->launched = true;
      scfa::diag::LeaveCrashDialogOut(sState->game->ServerThatGoesOn());
    }
    // Only the world's teardown makes the frame action inactive again, also when the load was left or failed.
    if (WLD_GetFrameAction() != EWldFrameAction::Inactive) {
      sState->played = true;
    } else if (sState->played) {
      SERVERROOM_End();
    }
    if (!scfa::remote::ServerSessionStarted()) {
      scfa::Logf("OWNSERVER: the game is over; its server ends.");
      sState.reset();
    } else if (!sState->game->Running() && sState->game->ExitCode() != 0) {
      // Nobody starts it again, so the game would wait for its answer for nothing.
      return Fail(WithTheServersWords(
        "The server ended during the game, with the exit code " + std::to_string(sState->game->ExitCode()) + "."
      ));
    }
    return EOwnServer::NotRequested;
  }
  return EOwnServer::NotRequested;
}

void moho::OWNSERVER_Stop()
{
  sState.reset();
}

#else // !SCFA_SERVER_MODE

moho::EOwnServer moho::OWNSERVER_StartFromCommandLine()
{
  return EOwnServer::NotRequested;
}

moho::EOwnServer moho::OWNSERVER_Frame()
{
  return EOwnServer::NotRequested;
}

void moho::OWNSERVER_Stop() {}

#endif
