// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation, dedicated server (plan WP1.1, WP0.7, WP1.5): the `server`
// program. The sim and what a game needs of the engine, with no CScApp, window-library, D3D, XACT or
// Win32.
//
// This is the first slice of it: a match with no players connected, the server being the one client,
// an observer with no army. It plays the match in `--match` to its end and leaves the replay, a result
// and the engine's log in `--out`. Seats (WP3.1), the lobby (WP2) and the net channel (WP10) come onto
// this.
//
// The console is for whoever runs the server: state changes, a status line every so often, and the
// sim's speed when it changes or comes close to -1. Everything else the engine says goes to the log.

#include "platform/PlatformDefines.h"

#include <Windows.h>
#if SCFA_PLATFORM_WINDOWS
#include <io.h>
#include <psapi.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <charconv>
#include <exception>
#include <expected>
#include <filesystem>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <print>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <memory>
#include <ranges>
#include "scfa/core/containers/String.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/algorithms/MD5.h"
#include "headless/ReplayLuaState.h"
#include "headless/SessionLoad.h"
#include "headless/StateDigest.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "scfa/core/utils/Global.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "scfa/core/streams/BinaryReader.h"
#include "moho/audio/CSimSoundManager.h"
#include "moho/net/CarryMatch.h"
#include "moho/net/CMessage.h"
#include "moho/net/NetConVars.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/MatchLobbyMsg.h"
#include "remote/net/RoomSignals.h"
#include "moho/app/IWinApp.h"
#include "moho/app/WinApp.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/MathReflection.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"
#include "moho/misc/SessionStartup.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/LaunchInfoBuilder.h"
#include "moho/net/SessionSave.h"
#include "moho/sim/CWldMap.h"
#include "remote/ServerClient.h"
#include "remote/ServerGameEnd.h"
#include "remote/ViewAudit.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/WldSessionInfo.h"
#include "platform/FpControl.h"
#include "platform/X87Precision.h"
#if SCFA_PLATFORM_POSIX
#include "platform/posix/SystemPosix.h"
#endif
#include "remote/net/UdpSocket.h"
#include "remote/ContentTables.h"
#include "server/ArmyBoard.h"
#include "server/ControlListener.h"
#include "server/HostedLaunch.h"
#include "server/LobbyHandoff.h"
#include "server/LiveReplaySender.h"
#include "server/ObserverListener.h"
#include "server/ReplayLog.h"
#include "server/RoomSignaller.h"
#include "server/Nftables.h"
#include "server/ServerNet.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "moho/sim/SimKeyframe.h"
#include "server/RecoveryFeed.h"
#include "server/ServerRecovery.h"
#include "server/ServerSaveVote.h"
#include "server/ServerViews.h"
#include "headless/GameWindow.h"
#include "remote/SpeedLimit.h"
#include "remote/SyncRouting.h"
#include "server/LinkSpeed.h"
#include "server/SpeedWatch.h"
#include "update/Utf8Path.h"
#include "platform/LocalTime.h"
#include "platform/NumberText.h"

namespace
{
  /**
   * WP1.5.
   */
  constexpr int kExitEnded = 0;
  constexpr int kExitNobodyCame = 2;
  constexpr int kExitCrash = 3;
  constexpr int kExitBadInput = 4;
  constexpr int kExitStopped = 5;

  /**
   * The server's own client: an observer, named after the players in the launch.
   */
  constexpr std::int32_t kServerUid = 0;
  constexpr const char* kServerName = "server";

  constexpr const char* kUsage =
    "usage: server --match <file.lua> --out <dir> /init <init.lua> | --data <dir> [--describe-settings <file.json> "
    "[--map <scenario>]] [--cpus <list>] [--full-effects] "
    "[--speed <n>] "
    "[--stop-beat <n>] [--timeout <minutes>] [--status-minutes <n>] "
    "[--warn-beat-ms <n>] [--listen <ip:port>] [--parent <process id>] [--join-seconds <n>] [--reconnect-seconds <n>] "
    "[--lead-ms <n>] "
    "[--view-threads <n>] [--per-player-views] [--team-views] [--away-pause-seconds <n>] [--defeated-view "
    "observe|disconnect] [--lobby-seconds <n> [--start-when-ready <seconds>] [--host-maps <dir>] [--lobby-only]] "
    "[--lobby-away-seconds <n>] [--window <process id> --window-start <file>] "
    "[--stats-every <beats>] [--pose-budget-kbps <n>] [--no-effect-ops | --effect-ops-all] [--no-command-records] "
    "[--view-audit] [--no-congestion-control | --congestion-delay-ms <ms>] [--link-stats <s>] [--reorder-persist <n>] "
    "[--timeout-copy-ms <ms>] "
    "[--view-repeats <n> [--view-repeat-max-kb <kb>] [--view-repeat-hold-ms <ms>] [--view-repeat-min-loss <percent>] "
    "[--view-repeat-max-loss-rise <percent>] [--view-repeat-stop-ms <ms>] [--view-repeat-stop-max-ms <ms>]] "
    "[--view-compression <level>] "
    "[--pose-tracks <0|1>] [--pose-still-first <0|1>] "
    "[--nftables-out <file> "
    "[--nftables-only] "
    "[--unlisted-pps <n>] [--unlisted-total-pps <n>]] [--sync-policy <file>] [--unvalidated-policy] [--allow-sim-mods] "
    "[--control <ip:port> --control-key <file>] [--rest <ip:port> --rest-token-file <file> [--rest-cors-origin "
    "<origin>]] "
    "[--checksum-period <beats>] [--digests <file>] [--state-digests <file>] "
    "[--save-at-beat <n>] [--autosave-beats <n>] [--restore <file.scfamp> | --restore-folder <dir> | --recover "
    "<dir>]\n";

  constexpr double kDefaultStatusMinutes = 10.0;
  /**
   * Plan WP13.7: how long a defeated player keeps their view with `DefeatedPlayerView = "disconnect"`: the defeat
   * banner and the commander's explosion (`AIBrain.OnDefeat`, `lua/aibrain.lua`, waits 10 s before it hands the army
   * over).
   */
  constexpr double kDefeatedLeaveSeconds = 10.0;
  /**
   * Issue #190: from the score history sent to such a player to their link's end, time for it to arrive.
   */
  constexpr double kDefeatedScoreSeconds = 1.0;
  /**
   * `net_Lag` is 500 ms in a lockstep game, time for every player's beats to arrive. Here it's only the
   * sim's head start on the next beat, and a player's command waits for all of it.
   */
  constexpr float kDefaultLeadMs = 150.0f;
  constexpr float kDefaultWarnBeatMs = 90.0f; // speed -1 starts at `scfa::server::kSpeedZeroBeatMs`
  constexpr double kStallSeconds = 30.0;
  /**
   * After a slow stretch the game runs fast for at most this long to make up the time.
   */
  constexpr double kMaxCatchUpSeconds = 1.0;

  using Clock = std::chrono::steady_clock;

  /**
   * Plan WP16.1: a beat the sim wrote no checksum digest for (`--digests` skips it, as headless does).
   */
  [[nodiscard]] bool IsZeroDigest(
    const scfa::MD5Digest& digest
  ) noexcept
  {
    return (digest.vals[0] | digest.vals[1] | digest.vals[2] | digest.vals[3]) == 0u;
  }

  volatile std::sig_atomic_t gStopSignal = 0;
  volatile std::sig_atomic_t gPauseRequests = 0;
  volatile std::sig_atomic_t gForceStartRequests =
    0; // plan WPR.49: SIGUSR2, the operator starts the match from the lobby
  scfa::server::CControlListener* gControl = nullptr; // plan WP17.2: the console's lines also go to the control service

  [[nodiscard]] double SecondsSince(
    const Clock::time_point start
  )
  {
    return std::chrono::duration<double>(Clock::now() - start).count();
  }

#if SCFA_PLATFORM_WINDOWS
  /**
   * The command line as UTF-8 text: the C runtime's `__argv` has it in the code page, which may lack a path's letters.
   */
  [[nodiscard]] const std::vector<std::string>& Utf8Args()
  {
    static const std::vector<std::string> sArgs = [] {
      std::vector<std::string> args;
      int count = 0;
      LPWSTR* const list = ::CommandLineToArgvW(::GetCommandLineW(), &count);
      if (list != nullptr) {
        for (int i = 0; i < count; ++i) {
          args.emplace_back(scfa::STR_WideToUtf8(list[i]).c_str());
        }
        ::LocalFree(list);
      }
      return args;
    }();
    return sArgs;
  }
#endif

  /**
   * An option's value as UTF-8 text (a path goes through moho::PathFromUtf8 before a file is opened).
   */
  [[nodiscard]] bool ReadOption(
    const char* const name,
    std::string& value
  )
  {
#if SCFA_PLATFORM_WINDOWS
    const std::vector<std::string>& utf8 = Utf8Args();
    for (std::size_t i = 1; i + 1 < utf8.size(); ++i) {
      if (scfa::STR_CompareNoCase(utf8[i].c_str(), name) == 0) {
        value = utf8[i + 1];
        return true;
      }
    }
#endif
    fa::vector<fa::string> args;
    if (!moho::CFG_GetArgOption(name, 1, &args) || args.empty()) {
      return false;
    }
    value = args[0].c_str();
    return true;
  }

  /**
   * A line for whoever runs the server, also in the log so the two can be read together.
   */
  void Say(
    const char* const format,
    ...
  )
  {
    char text[1024];
    va_list args;
    va_start(args, format);
    (void)std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);

    const std::tm local = platform::LocalTime(std::time(nullptr)).value_or(std::tm{});
    char stamp[32];
    (void)std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
    // As C strings: std::format prints a char array whole, its NULs and the bytes past the text included.
    std::println("[{}] {}", static_cast<const char*>(stamp), static_cast<const char*>(text));
    scfa::Logf("server: %s", text);
    if (gControl != nullptr) {
      gControl->Event("log", "\"text\":" + scfa::server::JsonString(text));
    }
  }

  [[nodiscard]] std::uint64_t ControlNowUs()
  {
    return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()
    );
  }

  [[nodiscard]] std::string ClockText(
    const double seconds
  )
  {
    const int whole = static_cast<int>(seconds);
    char text[32];
    (void)std::snprintf(text, sizeof(text), "%02d:%02d:%02d", whole / 3600, whole / 60 % 60, whole % 60);
    return text;
  }

  /**
   * A tick is a tenth of a second of game time; beats go on in a pause, ticks don't.
   */
  [[nodiscard]] std::string GameClockText(
    const int tick
  )
  {
    return ClockText(tick / 10.0);
  }

  [[nodiscard]] long ResidentMegabytes()
  {
#if SCFA_PLATFORM_WINDOWS
    // A player's game runs this server too (docs/servers/CLIENT_SERVER.md): the working set is Windows' resident
    // memory.
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    if (::GetProcessMemoryInfo(::GetCurrentProcess(), &counters, sizeof(counters)) == 0) {
      return 0;
    }
    return static_cast<long>(counters.WorkingSetSize / (1024u * 1024u));
#else
    std::ifstream file("/proc/self/statm");
    long totalPages = 0;
    long residentPages = 0;
    file >> totalPages >> residentPages;
    return residentPages * ::sysconf(_SC_PAGESIZE) / (1024 * 1024);
#endif
  }

  void CrashSignal(
    const int signalNumber
  )
  {
    char text[64];
    const int length = std::snprintf(text, sizeof(text), "server: crash, signal %d\n", signalNumber);
#if SCFA_PLATFORM_WINDOWS
    (void)::_write(1, text, static_cast<unsigned int>(length));
#else
    (void)!::write(STDOUT_FILENO, text, static_cast<std::size_t>(length));
#endif
    std::_Exit(kExitCrash);
  }

  /**
   * The end that the engine chooses itself, for example when the system gives the simulation no memory. A failed
   * assertion comes here too; the match goes on after it.
   */
  void EndWithReason(
    const char* const reason
  )
  {
    if (scfa::TakeAssertFailureReport()) {
      return;
    }
    char text[512];
    const int length = std::snprintf(text, sizeof(text), "server: crash, %s", reason);
    const std::size_t shown = std::min(static_cast<std::size_t>(std::max(length, 0)), sizeof(text) - 2U);
    std::replace(text, text + shown, '\n', ' ');
    text[shown] = '\n';
#if SCFA_PLATFORM_WINDOWS
    (void)::_write(1, text, static_cast<unsigned int>(shown + 1U));
#else
    (void)!::write(STDOUT_FILENO, text, shown + 1U);
#endif
    std::_Exit(kExitCrash);
  }

#if SCFA_PLATFORM_POSIX
  /**
   * SIGUSR1 and SIGUSR2; Windows has neither and uses the control channel instead.
   */
  void PauseSignal(
    const int
  )
  {
    gPauseRequests = gPauseRequests + 1;
  }

  void ForceStartSignal(
    const int
  )
  {
    gForceStartRequests = gForceStartRequests + 1;
  }
#endif

  void StopSignal(
    const int signalNumber
  )
  {
    gStopSignal = signalNumber;
  }

  /**
   * `--window`: the window of the player who hosts this server on their PC. Once the game was launched, the server
   * outlives a crash of it and starts a new one, which takes the host's seat again; it ends when the window was closed.
   */
  class CHostWindow
  {
  public:
    CHostWindow(
      const unsigned long id,
      std::string startFile
    )
      : mWindow(id, std::move(startFile))
      , mThread([this] {
        Run();
      })
    {}

    ~CHostWindow()
    {
      mEnd.store(true);
      mThread.join();
    }

    CHostWindow(const CHostWindow&) = delete;
    CHostWindow& operator=(const CHostWindow&) = delete;

    void GameLaunched() noexcept
    {
      mLaunched.store(true);
    }

  private:
    void Run()
    {
      using ENews = scfa::headless::CGameWindow::ENews;
      while (!mEnd.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        const auto news = mWindow.Look(mLaunched.load() ? std::string() : "its game was not launched yet");
        if (news.what == ENews::None) {
          continue;
        }
        Say("Host: %s", news.text.c_str());
        if (news.what == ENews::Gone) {
          gStopSignal = SIGTERM;
          return;
        }
      }
    }

    scfa::headless::CGameWindow mWindow;
    std::atomic<bool> mLaunched{false};
    std::atomic<bool> mEnd{false};
    std::thread mThread; // last: it uses the rest
  };

  /**
   * Counts the engine's warnings, as the console shows a number and leaves the text to the log.
   */
  class CLogWarningCounter final : public scfa::LogTarget
  {
  public:
    CLogWarningCounter()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      const scfa::LogSeverity level,
      const fa::string&,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      if (level == scfa::LogSeverity::Warn) {
        mWarnings.fetch_add(1, std::memory_order_relaxed);
      }
    }

    [[nodiscard]] unsigned long Count() const
    {
      return mWarnings.load(std::memory_order_relaxed);
    }

  private:
    std::atomic<unsigned long> mWarnings{0};
  };

  class CServerApp final : public moho::IWinApp
  {
  public:
    CServerApp()
      : moho::IWinApp("SupCom", "SupremeCommander")
    {}

    bool Init() override
    {
      return AppInitCommonServices();
    }
    void Main() override {}
    void Destroy() override {}
  };

  /**
   * One army with a player or an AI behind it, in the launch's order (`BuildLaunchInfo`).
   */
  struct SMatchPlayer
  {
    int slot = 0;
    std::string name;
    int team = 0;
    bool human = false;
    std::string result;
    std::int32_t uid = 0; // a human's OwnerID; 0 for an AI
  };

  /**
   * The match file: Lua that sets `MatchConfig`, the table `CMatchLobby.LaunchGame` takes, `MatchSeed` and
   * `MatchName`.
   */
  [[nodiscard]] std::expected<void, std::string> LoadMatch(
    LuaPlus::LuaState* const state,
    const std::string& path,
    LuaPlus::LuaObject& config,
    std::int32_t& seed
  )
  {
    std::ifstream file(moho::PathFromUtf8(path), std::ios::binary);
    if (!file) {
      return std::unexpected("unreadable: " + path);
    }
    std::stringstream text;
    text << file.rdbuf();
    if (!moho::SCR_LuaDoString(text.str().c_str(), state)) {
      return std::unexpected(path + " doesn't run");
    }
    config = state->GetGlobal("MatchConfig");
    if (!config.IsTable()) {
      return std::unexpected(path + " sets no MatchConfig");
    }
    const LuaPlus::LuaObject seedObject = state->GetGlobal("MatchSeed");
    seed = seedObject.IsNumber() ? static_cast<std::int32_t>(seedObject.GetNumber()) : 1;

    // The server is in the launch as an observer, so no army waits on it.
    LuaPlus::LuaObject observers = config["Observers"];
    if (!observers.IsTable()) {
      observers.AssignNewTable(state, 1, 0u);
      config.SetObject("Observers", observers);
    }
    LuaPlus::LuaObject self;
    self.AssignNewTable(state, 0, 2u);
    self.SetString("OwnerID", "0"); // `kServerUid`, as a lobby writes ids
    self.SetString("PlayerName", kServerName);
    observers.SetObject(observers.GetN() + 1, self);
    return {};
  }

  /**
   * `MatchTokens`, by `OwnerID`: outside `MatchConfig`, as what's in there goes in the replay and to every player.
   */
  [[nodiscard]] std::map<std::int32_t, std::string> ReadTokens(
    LuaPlus::LuaState* const state
  )
  {
    std::map<std::int32_t, std::string> tokens;
    LuaPlus::LuaObject table = state->GetGlobal("MatchTokens");
    if (!table.IsTable()) {
      return tokens;
    }
    for (LuaPlus::LuaTableIterator it(&table, 1); !it.m_isDone; it.Next()) {
      const LuaPlus::LuaObject key = it.GetKey();
      const LuaPlus::LuaObject value = it.GetValue();
      if (key.IsString() && value.IsString()) {
        tokens[platform::ReadInt(key.GetString())] = value.GetString();
      }
    }
    return tokens;
  }

  /**
   * Plan WPR.45: `MatchAddresses`, by `OwnerID`, each an IPv4 or IPv6 address or a list of them, outside `MatchConfig`
   * as the tokens are. The addresses FAF knows its players by; an IPv6 one lists its /64 (`AddressPrefix`).
   */
  [[nodiscard]] std::expected<void, std::string> ReadAddresses(
    LuaPlus::LuaState* const state,
    std::vector<scfa::remote::net::IpAddress>& addresses
  )
  {
    LuaPlus::LuaObject table = state->GetGlobal("MatchAddresses");
    if (!table.IsTable()) {
      return {};
    }
    std::string error;
    const auto add = [&](const LuaPlus::LuaObject& value) {
      scfa::remote::net::IpAddress address{};
      if (
        !value.IsString() || !scfa::remote::net::ParseAddress(value.GetString(), address) ||
        scfa::remote::net::IsAnyAddress(address)
      ) {
        error = std::string("MatchAddresses holds ") +
          (value.IsString() ? value.GetString() : "a value that isn't a string") + ", not an IPv4 or IPv6 address";
        return false;
      }
      addresses.push_back(address);
      return true;
    };
    for (LuaPlus::LuaTableIterator it(&table, 1); !it.m_isDone; it.Next()) {
      LuaPlus::LuaObject value = it.GetValue();
      if (value.IsTable()) {
        for (LuaPlus::LuaTableIterator one(&value, 1); !one.m_isDone; one.Next()) {
          if (!add(one.GetValue())) {
            return std::unexpected(error);
          }
        }
      } else if (!add(value)) {
        return std::unexpected(error);
      }
    }
    return {};
  }

  /**
   * Plan WPR.42: the sim mods a match names. FAF's lobby puts only sim mods in `GameMods` (`Mods.GetGameMods`).
   */
  [[nodiscard]] int CountSimMods(
    const LuaPlus::LuaObject& config
  )
  {
    LuaPlus::LuaObject mods = config["GameMods"];
    int count = 0;
    if (mods.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&mods, 1); !it.m_isDone; it.Next()) {
        ++count;
      }
    }
    return count;
  }

  [[nodiscard]] std::vector<SMatchPlayer> ReadPlayers(
    const LuaPlus::LuaObject& config
  )
  {
    std::vector<SMatchPlayer> players;
    LuaPlus::LuaObject options = config["PlayerOptions"];
    if (!options.IsTable()) {
      return players;
    }
    LuaPlus::LuaTableIterator it(&options, 1);
    while (!it.m_isDone) {
      LuaPlus::LuaObject key = it.GetKey();
      LuaPlus::LuaObject value = it.GetValue();
      SMatchPlayer player;
      player.slot = key.GetInteger();
      const LuaPlus::LuaObject name = value["PlayerName"];
      player.name = name.IsString() ? name.GetString() : "?";
      const LuaPlus::LuaObject team = value["Team"];
      player.team = team.IsNumber() ? static_cast<int>(team.GetNumber()) : 0;
      const LuaPlus::LuaObject human = value["Human"];
      player.human = human.IsBoolean() && human.GetBoolean();
      if (const LuaPlus::LuaObject owner = value["OwnerID"]; player.human && owner.IsString()) {
        player.uid = static_cast<std::int32_t>(platform::ReadInt(owner.GetString()));
      }
      players.push_back(player);
      it.Next();
    }
    std::sort(players.begin(), players.end(), [](const SMatchPlayer& lhs, const SMatchPlayer& rhs) {
      return lhs.slot < rhs.slot;
    });
    return players;
  }

  /**
   * Plan WP2.14: what a launch check compares, from a game configuration.
   */
  [[nodiscard]] scfa::server::SLaunchFacts ReadLaunchFacts(
    const LuaPlus::LuaObject& config
  )
  {
    scfa::server::SLaunchFacts facts;
    LuaPlus::LuaObject options = config["GameOptions"];
    if (options.IsTable()) {
      const LuaPlus::LuaObject scenario = options["ScenarioFile"];
      facts.scenario = scenario.IsString() ? scenario.GetString() : "";
    }
    LuaPlus::LuaObject players = config["PlayerOptions"];
    if (players.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&players, 1); !it.m_isDone; it.Next()) {
        LuaPlus::LuaObject player = it.GetValue();
        if (!player.IsTable()) {
          continue;
        }
        if (const LuaPlus::LuaObject slot = it.GetKey(); slot.IsNumber()) {
          facts.lastSlot = std::max(facts.lastSlot, static_cast<int>(slot.GetNumber()));
        }
        const LuaPlus::LuaObject human = player["Human"];
        if (!human.IsBoolean() || !human.GetBoolean()) {
          continue;
        }
        const LuaPlus::LuaObject owner = player["OwnerID"];
        facts.humans.push_back(
          owner.IsString() ? platform::ReadInt(owner.GetString())
                           : (owner.IsNumber() ? static_cast<std::int32_t>(owner.GetNumber()) : -1)
        );
      }
    }
    facts.gameMods = CountSimMods(config);
    // A server started with --allow-sim-mods takes a launch with sim mods (the match's facts carry it).
    facts.allowSimMods = moho::CFG_GetArgOption("--allow-sim-mods", 0, nullptr);
    return facts;
  }

  /**
   * A launch request's configuration, decoded as `CMatchLobby` decodes script data; false when it isn't a table.
   */
  [[nodiscard]] bool DecodeLaunchConfig(
    LuaPlus::LuaState* const state,
    const std::span<const std::uint8_t> bytes,
    LuaPlus::LuaObject& codec,
    LuaPlus::LuaObject& out
  )
  {
    try {
      moho::CMessage message(moho::EMatchLobbyMsg::LOBMSG_DirectScriptData);
      (void)message.Append(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      moho::CMessageStream stream(&message, moho::CMessageStream::Access::kReadOnly);
      const scfa::BinaryReader reader{&stream};
      codec.SCR_FromByteStream(out, state, &reader);
    } catch (const std::exception&) {
      return false;
    }
    return out.IsTable();
  }

  /**
   * One Lua value in the lobby's byte form (`LuaObject::ToByteStream`, as script data carries it); empty on failure.
   */
  [[nodiscard]] std::vector<std::uint8_t> LuaValueBytes(
    LuaPlus::LuaObject value
  )
  {
    moho::CMessage message(moho::EMatchLobbyMsg::LOBMSG_DirectScriptData);
    bool written = false;
    {
      moho::CMessageStream stream(message, moho::CMessageStream::Access::kReadWrite);
      written = value.ToByteStream(stream);
    }
    constexpr std::size_t kHeaderBytes = 3u; // type, 16-bit size
    const std::size_t size = message.mBuff.Size();
    if (!written || size <= kHeaderBytes) {
      return {};
    }
    const auto* const bytes = reinterpret_cast<const std::uint8_t*>(message.mBuff.start_);
    return std::vector<std::uint8_t>(bytes + kHeaderBytes, bytes + size);
  }

  /**
   * Plan WPR.49: the game options no participant's lobby may change, with the match's values. The match file's
   * `MatchPinnedOptions`, a list of `GameOptions` keys, outside `MatchConfig` as the tokens are; without one.
   */
  [[nodiscard]] scfa::server::SPinnedOptions ReadPinnedOptions(
    LuaPlus::LuaState* const state,
    const LuaPlus::LuaObject& config
  )
  {
    scfa::server::SPinnedOptions pinned;
    LuaPlus::LuaObject options = config["GameOptions"];
    if (!options.IsTable()) {
      return pinned;
    }
    const auto pin = [&](const char* const key) {
      std::vector<std::uint8_t> bytes = LuaValueBytes(options[key]);
      if (options[key].IsNil() || bytes.empty()) {
        Say("MatchPinnedOptions names %s, which MatchConfig.GameOptions doesn't set; not pinned", key);
        return;
      }
      pinned[key] = std::move(bytes);
    };
    LuaPlus::LuaObject keys = state->GetGlobal("MatchPinnedOptions");
    if (keys.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&keys, 1); !it.m_isDone; it.Next()) {
        const LuaPlus::LuaObject key = it.GetValue();
        if (key.IsString()) {
          pin(key.GetString());
        }
      }
      return pinned;
    }
    for (LuaPlus::LuaTableIterator it(&options, 1); !it.m_isDone; it.Next()) {
      const LuaPlus::LuaObject key = it.GetKey();
      if (key.IsString()) {
        pin(key.GetString());
      }
    }
    return pinned;
  }

  /**
   * Plan WP2.6: the match file's `MatchContentCheck` ("off", "warn", "refuse"); "warn" without one.
   */
  [[nodiscard]] std::expected<scfa::remote::EContentCheck, std::string> ReadContentCheck(
    LuaPlus::LuaState* const state
  )
  {
    const LuaPlus::LuaObject text = state->GetGlobal("MatchContentCheck");
    if (text.IsNil()) {
      return scfa::remote::EContentCheck::Warn;
    }
    const std::optional<scfa::remote::EContentCheck> read =
      text.IsString() ? scfa::remote::ReadContentCheck(text.GetString()) : std::nullopt;
    if (!read) {
      return std::unexpected("MatchContentCheck is \"off\", \"warn\" or \"refuse\"");
    }
    return *read;
  }

  /**
   * Plan WP17.8: the match file's `MatchUiMods`, the UI mods a player may run (`{}`: none); nothing when it isn't set.
   */
  [[nodiscard]] std::expected<void, std::string> ReadUiMods(
    LuaPlus::LuaState* const state,
    std::optional<std::vector<std::string>>& allowed
  )
  {
    LuaPlus::LuaObject table = state->GetGlobal("MatchUiMods");
    if (table.IsNil()) {
      return {};
    }
    if (!table.IsTable()) {
      return std::unexpected("MatchUiMods is a table of mod uids ({} for none)");
    }
    allowed.emplace();
    for (LuaPlus::LuaTableIterator it(&table, 1); !it.m_isDone; it.Next()) {
      const LuaPlus::LuaObject value = it.GetValue();
      const std::size_t size = value.IsString() ? std::strlen(value.GetString()) : 0u;
      if (size == 0u || size > scfa::remote::kMaxModText) {
        return std::unexpected(
          "MatchUiMods holds mod uids: strings of 1 to " + std::to_string(scfa::remote::kMaxModText) + " characters"
        );
      }
      allowed->emplace_back(value.GetString());
    }
    return {};
  }

  /**
   * Plan WP15.1: a tournament's rules, the match file's `MatchRules` table; each unset unless the match sets it.
   */
  struct SMatchRules
  {
    std::optional<double> reconnectSeconds;     // how long a player may be away (`--reconnect-seconds`)
    std::optional<double> awayPauseSeconds;     // each player's pause while away (`--away-pause-seconds`)
    std::optional<double> lobbyAwaySeconds;     // the logical host's succession (`--lobby-away-seconds`)
    std::optional<double> observerDelaySeconds; // plan WP13.1: how far behind observers watch; unset, the lobby option
    std::optional<double>
      startWhenReadySeconds;        // plan WP17.12: once every player is ready, start after this (`--start-when-ready`)
    bool fixedSpeed = false;        // nobody changes the game speed
    bool noCheats = false;          // `CheatsEnabled` is "false", whatever a host or organiser sets
    std::string defeatedPlayerView; // plan WP13.4: "observe" (as the original game) or "disconnect" (`--defeated-view`)
    std::optional<int> gameVersion; // plan WP15.1: the FAF game version the match is for (`/lua/version.lua`)
    /**
     * Plan WPR.8: the download each player needs, KB/s, published with the match (WPR.7's measured rates).
     */
    std::optional<double> minConnectionKBps;
    /**
     * A player-hosted game on our servers is for players against players: the host's Launch is refused while fewer
     * of the match's players are in the lobby, and a lobby whose time runs out with fewer ends with no game.
     */
    std::optional<int> minPlayers;
  };

  [[nodiscard]] std::expected<void, std::string> ReadMatchRules(
    LuaPlus::LuaState* const state,
    SMatchRules& matchRules
  )
  {
    const LuaPlus::LuaObject table = state->GetGlobal("MatchRules");
    if (table.IsNil()) {
      return {};
    }
    if (!table.IsTable()) {
      return std::unexpected("MatchRules is a table");
    }
    std::string error;
    const auto seconds = [&](const char* const key, std::optional<double>& out) {
      const LuaPlus::LuaObject value = table[key];
      if (value.IsNil()) {
        return true;
      }
      if (!value.IsNumber() || value.GetNumber() < 0.0 || value.GetNumber() > 86400.0) {
        error = std::string("MatchRules.") + key + " is seconds, 0 to 86400";
        return false;
      }
      out = value.GetNumber();
      return true;
    };
    const auto flag = [&](const char* const key, bool& out) {
      const LuaPlus::LuaObject value = table[key];
      if (value.IsNil()) {
        return true;
      }
      if (!value.IsBoolean()) {
        error = std::string("MatchRules.") + key + " is true or false";
        return false;
      }
      out = value.GetBoolean();
      return true;
    };
    if (!(seconds("ReconnectSeconds", matchRules.reconnectSeconds) &&
          seconds("AwayPauseSeconds", matchRules.awayPauseSeconds) &&
          seconds("LobbyAwaySeconds", matchRules.lobbyAwaySeconds) &&
          seconds("ObserverDelaySeconds", matchRules.observerDelaySeconds) &&
          seconds("StartWhenReadySeconds", matchRules.startWhenReadySeconds) &&
          flag("FixedSpeed", matchRules.fixedSpeed) && flag("NoCheats", matchRules.noCheats))) {
      return std::unexpected(error);
    }
    if (const LuaPlus::LuaObject value = table["MinConnectionKBps"]; !value.IsNil()) {
      if (!value.IsNumber() || value.GetNumber() <= 0.0 || value.GetNumber() > 1000000.0) {
        return std::unexpected("MatchRules.MinConnectionKBps is the download each player needs, KB/s, above 0");
      }
      matchRules.minConnectionKBps = value.GetNumber();
    }
    if (const LuaPlus::LuaObject value = table["MinPlayers"]; !value.IsNil()) {
      if (
        !value.IsNumber() || value.GetNumber() < 1.0 || value.GetNumber() > 16.0 ||
        value.GetNumber() != static_cast<double>(static_cast<int>(value.GetNumber()))
      ) {
        return std::unexpected("MatchRules.MinPlayers is how many players the game needs in the lobby, 1 to 16");
      }
      matchRules.minPlayers = static_cast<int>(value.GetNumber());
    }
    if (const LuaPlus::LuaObject version = table["GameVersion"]; !version.IsNil()) {
      // A number, or the text FAF's `GetVersion()` returns ("3839").
      const double number =
        version.IsNumber() ? version.GetNumber() : (version.IsString() ? std::atof(version.GetString()) : 0.0);
      if (number < 1.0 || number > 1000000.0 || number != static_cast<double>(static_cast<int>(number))) {
        return std::unexpected("MatchRules.GameVersion is FAF's game version, a whole number such as 3839");
      }
      matchRules.gameVersion = static_cast<int>(number);
    }
    if (const LuaPlus::LuaObject view = table["DefeatedPlayerView"]; !view.IsNil()) {
      const std::string text = view.IsString() ? view.GetString() : "";
      if (text != "observe" && text != "disconnect") {
        return std::unexpected("MatchRules.DefeatedPlayerView is \"observe\" or \"disconnect\"");
      }
      matchRules.defeatedPlayerView = text;
    }
    return {};
  }

  /**
   * Plan WP13.1: the match file's `MatchObservers`, the tokens observers may watch with (a list, or uid = token).
   */
  [[nodiscard]] std::expected<void, std::string> ReadMatchObservers(
    LuaPlus::LuaState* const state,
    std::vector<std::string>& tokens,
    const char* const name = "MatchObservers"
  )
  {
    LuaPlus::LuaObject table = state->GetGlobal(name);
    if (table.IsNil()) {
      return {};
    }
    if (!table.IsTable()) {
      return std::unexpected(std::string(name) + " is a table of tokens");
    }
    for (LuaPlus::LuaTableIterator it(&table, 1); !it.m_isDone; it.Next()) {
      const LuaPlus::LuaObject value = it.GetValue();
      const std::size_t size = value.IsString() ? std::strlen(value.GetString()) : 0u;
      if (size == 0u || size > 1000u) {
        return std::unexpected(std::string(name) + " holds tokens: strings of 1 to 1000 characters");
      }
      tokens.emplace_back(value.GetString());
    }
    return {};
  }

  /**
   * Plan WP17.1: the match file's `MatchLobbyControl` ("organiser", "player"); "organiser" without one.
   */
  [[nodiscard]] std::expected<scfa::server::ERoomControl, std::string> ReadRoomControl(
    LuaPlus::LuaState* const state
  )
  {
    const LuaPlus::LuaObject text = state->GetGlobal("MatchLobbyControl");
    if (text.IsNil()) {
      return scfa::server::ERoomControl::Organiser;
    }
    const std::optional<scfa::server::ERoomControl> read =
      text.IsString() ? scfa::server::ReadRoomControl(text.GetString()) : std::nullopt;
    if (!read) {
      return std::unexpected("MatchLobbyControl is \"organiser\" or \"player\"");
    }
    return *read;
  }

  /**
   * Plan WP17.1: a game option's value as the console shows it.
   */
  [[nodiscard]] std::string OptionText(
    const LuaPlus::LuaObject& value
  )
  {
    if (value.IsString()) {
      return value.GetString();
    }
    if (value.IsNumber()) {
      char text[32];
      std::snprintf(text, sizeof(text), "%g", value.GetNumber());
      return text;
    }
    if (value.IsBoolean()) {
      return value.GetBoolean() ? "true" : "false";
    }
    return value.IsNil() ? "nil" : "a table";
  }

  /**
   * Plan WP17.1: the same option value: strings, numbers and booleans by value; a table is always taken as new.
   */
  [[nodiscard]] bool SameOption(
    const LuaPlus::LuaObject& a,
    const LuaPlus::LuaObject& b
  )
  {
    if (a.IsString() && b.IsString()) {
      return std::strcmp(a.GetString(), b.GetString()) == 0;
    }
    if (a.IsNumber() && b.IsNumber()) {
      return a.GetNumber() == b.GetNumber();
    }
    if (a.IsBoolean() && b.IsBoolean()) {
      return a.GetBoolean() == b.GetBoolean();
    }
    return a.IsNil() && b.IsNil();
  }

  struct STakenOption
  {
    std::string key;
    LuaPlus::LuaObject before; // nil when the match didn't set it
  };

  /**
   * Plan WP17.1: a player-hosted lobby's launch, already checked against the match (`CheckLaunch`: map, human seats, no
   * sim mods): the host's game options go over the match's `GameOptions`, the map among them when the host may pick it.
   */
  [[nodiscard]] std::vector<STakenOption> TakeHostOptions(
    LuaPlus::LuaObject& config,
    LuaPlus::LuaObject& requested,
    const SMatchRules& matchRules,
    const bool hostPicksMap
  )
  {
    std::vector<STakenOption> taken;
    LuaPlus::LuaObject options = config["GameOptions"];
    LuaPlus::LuaObject hostOptions = requested["GameOptions"];
    if (!options.IsTable() || !hostOptions.IsTable()) {
      return taken;
    }
    for (LuaPlus::LuaTableIterator it(&hostOptions, 1); !it.m_isDone; it.Next()) {
      const LuaPlus::LuaObject key = it.GetKey();
      const LuaPlus::LuaObject value = it.GetValue();
      if (!key.IsString()) {
        continue;
      }
      const std::string name = key.GetString();
      if (
        (name == "ScenarioFile" && !hostPicksMap) || name == "GameSpeed" || name == "TeamLock" ||
        (matchRules.noCheats && name == "CheatsEnabled") ||
        (matchRules.observerDelaySeconds && name == scfa::server::kSpectatorDelayOption)
      ) {
        continue;
      }
      const LuaPlus::LuaObject before = options[name.c_str()];
      if (SameOption(before, value)) {
        continue;
      }
      taken.push_back(STakenOption{name, before});
      options.SetObject(name.c_str(), value);
    }
    return taken;
  }

  /**
   * Plan WP17.2: a request's "Key=Value,Key=Value"; pairs without a key are skipped.
   */
  [[nodiscard]] std::vector<std::pair<std::string, std::string>> OptionPairs(
    const std::string& text
  )
  {
    std::vector<std::pair<std::string, std::string>> pairs;
    for (std::size_t start = 0; start < text.size();) {
      const std::size_t comma = std::min(text.find(',', start), text.size());
      const std::string pair = text.substr(start, comma - start);
      if (const std::size_t equals = pair.find('='); equals != std::string::npos && equals > 0u) {
        pairs.emplace_back(pair.substr(0, equals), pair.substr(equals + 1));
      }
      start = comma + 1;
    }
    return pairs;
  }

  /**
   * Plan WP17.2: the match's `PlayerOptions` entry of the human with this uid as `OwnerID`; nothing when there is
   * none.
   */
  [[nodiscard]] std::optional<LuaPlus::LuaObject> MatchPlayerOf(
    const LuaPlus::LuaObject& config,
    const std::int64_t uid
  )
  {
    LuaPlus::LuaObject players = config["PlayerOptions"];
    if (players.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&players, 1); !it.m_isDone; it.Next()) {
        LuaPlus::LuaObject player = it.GetValue();
        if (!player.IsTable()) {
          continue;
        }
        const LuaPlus::LuaObject human = player["Human"];
        const LuaPlus::LuaObject owner = player["OwnerID"];
        const std::int64_t id = owner.IsString()
          ? std::atoll(owner.GetString())
          : (owner.IsNumber() ? static_cast<std::int64_t>(owner.GetNumber()) : -1);
        if (human.IsBoolean() && human.GetBoolean() && id == uid) {
          return player;
        }
      }
    }
    return std::nullopt;
  }

  /**
   * Issue #577: a game that goes on from a save of the host's (`--restore-folder`) stays on the save's map. Why `map`,
   * the launch's, isn't it; empty when it is or no save is restored (a save that isn't there is told at the start).
   */
  [[nodiscard]] std::string OtherMapThanTheSaves(
    const LuaPlus::LuaObject& gameOptions,
    const std::string& map
  )
  {
    std::string folder;
    const LuaPlus::LuaObject id = gameOptions["ScfaRestoreSave"];
    if (!id.IsString() || !ReadOption("--restore-folder", folder)) {
      return {};
    }
    moho::SMultiplayerSaveInfo save;
    const std::string path = moho::SESSIONSAVE_FindSave(folder, id.GetString());
    if (path.empty() || !moho::SESSIONSAVE_ReadInfo(path, save) || scfa::server::SameMap(save.map, map)) {
      return {};
    }
    return "the saved game was played on another map (" + save.map + ")";
  }

  void PutBackOptions(
    LuaPlus::LuaObject& config,
    const std::vector<STakenOption>& taken
  )
  {
    LuaPlus::LuaObject options = config["GameOptions"];
    for (const STakenOption& option : taken) {
      if (option.before.IsNil()) {
        options.SetNil(option.key.c_str());
      } else {
        options.SetObject(option.key.c_str(), option.before);
      }
    }
  }

  /**
   * Plan WP17.1: why a rebuilt launch's seats aren't the ones the server's seats were made for; empty when they are.
   */
  [[nodiscard]] std::string SeatsDiffer(
    const moho::SLaunchBuild& before,
    const moho::CLaunchRoster& beforeRoster,
    const moho::SLaunchBuild& after,
    const moho::CLaunchRoster& afterRoster
  )
  {
    if (
      after.clientCount != before.clientCount || after.localClientIndex != before.localClientIndex ||
      after.localSourceId != before.localSourceId
    ) {
      return "the clients or the server's own source differ";
    }
    const std::vector<moho::SLaunchClient>& a = beforeRoster.Remotes();
    const std::vector<moho::SLaunchClient>& b = afterRoster.Remotes();
    if (a.size() != b.size()) {
      return "the players differ";
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
      if (a[i].uid != b[i].uid || a[i].clientIndex != b[i].clientIndex || a[i].commandSource != b[i].commandSource) {
        return std::string(a[i].name.c_str()) + "'s seat differs";
      }
    }
    return {};
  }

  /**
   * What to call the game: the match file's `MatchName`, or the map's name.
   */
  [[nodiscard]] std::string ReadMatchTitle(
    const LuaPlus::LuaObject& config,
    LuaPlus::LuaState* const state
  )
  {
    const LuaPlus::LuaObject matchName = state->GetGlobal("MatchName");
    if (matchName.IsString()) {
      return matchName.GetString();
    }
    LuaPlus::LuaObject options = config["GameOptions"];
    const LuaPlus::LuaObject scenarioFile = options["ScenarioFile"];
    if (!scenarioFile.IsString()) {
      return "unnamed";
    }
    LuaPlus::LuaObject scenario = moho::WLD_LoadScenarioInfo(fa::string(scenarioFile.GetString()), state);
    return scenario.IsTable() ? scfa::server::ScenarioName(scenario, scenarioFile.GetString())
                              : scenarioFile.GetString();
  }

  [[nodiscard]] std::string JsonText(
    const std::string& text
  )
  {
    std::string escaped;
    for (const char c : text) {
      if (c == '"' || c == '\\') {
        escaped += '\\';
        escaped += c;
      } else if (static_cast<unsigned char>(c) >= 0x20) {
        escaped += c;
      }
    }
    return escaped;
  }

  struct SMatchEnd
  {
    std::string title;
    std::string map;
    bool ended = false;
    int beats = 0;
    int lastBeat = 0;
    int lastTick = 0;
    double seconds = 0.0;
    std::string stoppedBy;
    std::string error;
    std::vector<SMatchPlayer> players;
    std::string stats; // plan WP15.2: the sim's `Sync.StatsToSend` (score.lua's ArmyScore) as JSON, empty before it
  };

  /**
   * Plan WP15.2: a Lua value as JSON, as FAF's UserSync.lua encodes `Sync.StatsToSend` for `JsonStats` (dkson): a table
   * whose keys are 1..n is an array, any other an object with its keys as strings; a number that isn't finite.
   */
  void LuaToJson(
    const LuaPlus::LuaObject& value,
    std::string& out,
    const int depth = 0
  )
  {
    if (value.IsBoolean()) {
      out += value.GetBoolean() ? "true" : "false";
    } else if (value.IsNumber()) {
      const double number = value.GetNumber();
      if (!std::isfinite(number)) {
        out += "null";
      } else if (number == std::floor(number) && std::fabs(number) < 1e15) {
        out += std::to_string(static_cast<long long>(number));
      } else {
        char text[32];
        std::snprintf(
          text, sizeof(text), "%.14g", number
        ); // Lua's own number format (LUA_NUMBER_FMT), as the UI's JSON has it
        out += text;
      }
    } else if (value.IsString()) {
      out += scfa::server::JsonString(value.GetString());
    } else if (value.IsTable() && depth < 32) {
      LuaPlus::LuaObject table = value;
      std::size_t count = 0;
      bool sequence = true;
      {
        LuaPlus::LuaTableIterator scan(&table, 1);
        while (!scan.m_isDone) {
          ++count;
          const LuaPlus::LuaObject key = scan.GetKey();
          sequence =
            sequence && key.IsNumber() && key.GetNumber() >= 1.0 && key.GetNumber() == std::floor(key.GetNumber());
          scan.Next();
        }
      }
      for (std::size_t index = 1; sequence && index <= count; ++index) {
        sequence = !table[static_cast<int>(index)].IsNil();
      }
      if (sequence) {
        out += '[';
        for (std::size_t index = 1; index <= count; ++index) {
          out += index == 1 ? "" : ",";
          LuaToJson(table[static_cast<int>(index)], out, depth + 1);
        }
        out += ']';
        return;
      }
      LuaPlus::LuaTableIterator it(&table, 1);
      out += '{';
      bool first = true;
      while (!it.m_isDone) {
        const LuaPlus::LuaObject key = it.GetKey();
        std::string name;
        if (key.IsString()) {
          name = key.GetString();
        } else if (key.IsNumber()) {
          LuaToJson(key, name, depth + 1);
        } else {
          it.Next();
          continue;
        }
        out += first ? "" : ",";
        first = false;
        out += scfa::server::JsonString(name);
        out += ':';
        LuaToJson(it.GetValue(), out, depth + 1);
        it.Next();
      }
      out += '}';
    } else {
      out += "null";
    }
  }

  /**
   * Plan WP17.20: the settings a lobby can set, as FAF's own Lua defines them (they are computed: loops, functions),
   * run through the engine's import on the game's mounted data.
   */
  [[nodiscard]] int DescribeSettings(
    const std::string& outPath,
    const std::string& mapScenario,
    const std::string& mapOptions
  )
  {
    // A Lua state with the engine's "Core" bindings (doscript, the disk access `import` uses) and FAF's `import`
    // (/lua/system/import.lua) with the string and table helpers (/lua/system/utils.lua).
    static LuaPlus::LuaState sState(LuaPlus::LuaState::LIB_BASE);
    LuaPlus::LuaState* const state = &sState;
    if (moho::CScrLuaInitFormSet* const core = moho::SCR_FindLuaInitFormSet("Core"); core != nullptr) {
      core->RunInits(state);
    }
    (void)moho::SCR_LuaDoString("__diskwatch = {}", state); // globalInit.lua makes it before import.lua uses it
    // aitypes.lua's GetAItypes() reads the player's selected mods (mods.lua GetSelectedMods -> GetPreference, a user
    // binding): a server has no player preferences, so every preference is its default (no mod selected).
    (void)moho::SCR_LuaDoString("GetPreference = function(_, default) return default end", state);
    // The lobby's options that only a game between players' PCs has (lobbyoptions.lua) are left out of the list.
    (void)moho::SCR_LuaDoString("ServerProgramSettings = true", state);
    for (const char* const script : {"/lua/system/import.lua", "/lua/system/utils.lua"}) {
      if (!moho::SCR_LuaDoScript(state, script, nullptr)) {
        std::println("--describe-settings: {} didn't run (is the game's data mounted? /init)", script);
        return kExitBadInput;
      }
    }
    std::string json = "{\"game_version\":" + std::to_string(moho::SCFA_GetGameDataVersion()) + ",";
    const auto moduleTables = [&](const char* const module, std::initializer_list<const char*> names) {
      LuaPlus::LuaObject object = moho::SCR_Import(state, module);
      std::string part = "{";
      bool first = true;
      for (const char* const name : names) {
        LuaPlus::LuaObject value = object.IsTable() ? object[name] : LuaPlus::LuaObject(state);
        part += std::string(first ? "" : ",") + scfa::server::JsonString(name) + ":";
        first = false;
        LuaToJson(value, part);
      }
      return part + "}";
    };
    json += "\"lobby\":" + moduleTables("/lua/ui/lobby/lobbyOptions.lua", {"globalOpts", "teamOptions", "AIOpts"});
    // (a module that failed to import is reported in the log by SCR_Import and comes out as nulls here)
    {
      LuaPlus::LuaObject aitypes = moho::SCR_Import(state, "/lua/ui/lobby/aitypes.lua");
      LuaPlus::LuaObject get = aitypes.IsTable() ? aitypes["GetAItypes"] : LuaPlus::LuaObject(state);
      json += ",\"ai\":";
      if (get.IsFunction()) {
        LuaPlus::LuaFunction<LuaPlus::LuaObject> call(get);
        LuaToJson(call(), json);
      } else {
        json += "null";
      }
    }
    json += ",\"map\":";
    // `mapOptions`: the map's <map>_options.lua as a file on disk (the host knows each map's folder; a vault map's
    // isn't always mounted under /maps/); else derived from a mounted scenario path.
    std::string text;
    if (!mapOptions.empty()) {
      std::ifstream file(moho::PathFromUtf8(mapOptions), std::ios::binary);
      text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    LuaPlus::LuaObject mapTable(state);
    if (!text.empty()) {
      (void)moho::SCR_LuaDoString("options = nil", state);
      if (moho::SCR_LuaDoString(text.c_str(), state)) {
        mapTable = state->GetGlobal("options");
      }
    } else if (const std::size_t at = mapScenario.rfind("_scenario.lua"); at != std::string::npos) {
      LuaPlus::LuaObject env;
      env.AssignNewTable(state, 0, 0);
      if (moho::SCR_LuaDoFile(state, (mapScenario.substr(0, at) + "_options.lua").c_str(), &env)) {
        mapTable = env["options"];
      }
    }
    if (mapTable.IsTable()) {
      LuaToJson(mapTable, json);
    } else {
      json += "null";
    }
    json += "}\n";
    std::ofstream out(moho::PathFromUtf8(outPath), std::ios::binary | std::ios::trunc);
    out << json;
    if (!out) {
      std::println("--describe-settings: cannot write {}", outPath);
      return kExitBadInput;
    }
    std::println("Settings: {} bytes of JSON in {}", json.size(), outPath);
    return 0;
  }

  void WriteResult(
    const std::string& path,
    const SMatchEnd& end
  )
  {
    std::ofstream file(moho::PathFromUtf8(path), std::ios::trunc);
    file << "{\"name\": \"" << JsonText(end.title) << "\", \"map\": \"" << JsonText(end.map)
         << "\", \"ended\": " << (end.ended ? "true" : "false") << ", \"beats\": " << end.beats
         << ", \"lastBeat\": " << end.lastBeat << ", \"seconds\": " << static_cast<int>(end.seconds)
         << ", \"stoppedBy\": \"" << JsonText(end.stoppedBy) << "\", \"error\": \"" << JsonText(end.error)
         << "\", \"players\": [";
    for (std::size_t index = 0; index < end.players.size(); ++index) {
      const SMatchPlayer& player = end.players[index];
      file << (index == 0 ? "" : ", ") << "{\"army\": " << index + 1 << ", \"name\": \"" << JsonText(player.name)
           << "\", \"team\": " << player.team << ", \"human\": " << (player.human ? "true" : "false")
           << ", \"result\": \"" << JsonText(player.result) << "\"}";
    }
    file << "], \"stats\": " << (end.stats.empty() ? std::string("null") : end.stats) << "}\n";
  }

  /**
   * `text` as the file `path`, there whole or not at all: whoever waits for the file never reads half of it.
   */
  [[nodiscard]] bool WriteWholeFile(
    const std::string& path,
    const std::string& text
  )
  {
    const std::filesystem::path whole = moho::PathFromUtf8(path);
    const std::filesystem::path part = moho::PathFromUtf8(path + ".part");
    {
      std::ofstream file(part, std::ios::binary | std::ios::trunc);
      file << text;
      file.close();
      if (!file) {
        return false;
      }
    }
    std::error_code failed;
    std::filesystem::rename(part, whole, failed);
    return !failed;
  }

  /**
   * `Sync.GameResult` (`SimSyncUtils.SyncGameResult`): a list of `{ army index, "victory 10" }`.
   */
  void ReadGameResults(
    LuaPlus::LuaObject& results,
    std::vector<SMatchPlayer>& players
  )
  {
    LuaPlus::LuaTableIterator it(&results, 1);
    while (!it.m_isDone) {
      LuaPlus::LuaObject entry = it.GetValue();
      const LuaPlus::LuaObject army = entry[1];
      const LuaPlus::LuaObject outcome = entry[2];
      if (army.IsNumber() && outcome.IsString()) {
        const int index = static_cast<int>(army.GetNumber()) - 1;
        if (index >= 0 && static_cast<std::size_t>(index) < players.size()) {
          SMatchPlayer& player = players[static_cast<std::size_t>(index)];
          player.result = outcome.GetString();
          Say("%s: %s", player.name.c_str(), player.result.substr(0, player.result.find(' ')).c_str());
        }
      }
      it.Next();
    }
  }

  [[nodiscard]] int Run(
    CLogWarningCounter& warnings,
    SMatchEnd& end
  )
  {
    std::string matchPath;
    std::string outDir;
    (void)ReadOption("--match", matchPath);
    (void)ReadOption("--out", outDir);
    std::string text;
    const bool speedGiven = ReadOption("--speed", text);
    const int speedOption = speedGiven ? std::atoi(text.c_str()) : 0;
    const int stopBeat = ReadOption("--stop-beat", text) ? std::atoi(text.c_str()) : 0;
    const double timeLimit = 60.0 * (ReadOption("--timeout", text) ? std::atof(text.c_str()) : 240.0);
    const double statusSeconds =
      60.0 * (ReadOption("--status-minutes", text) ? std::atof(text.c_str()) : kDefaultStatusMinutes);
    const float warnBeatMs =
      ReadOption("--warn-beat-ms", text) ? static_cast<float>(std::atof(text.c_str())) : kDefaultWarnBeatMs;
    const std::string resultPath = outDir + "/result.json";
    const int viewThreads = ReadOption("--view-threads", text) ? std::atoi(text.c_str()) : 1;
    const bool perPlayerViews = moho::CFG_GetArgOption("--per-player-views", 0, nullptr);
    const float leadMs = ReadOption("--lead-ms", text) ? static_cast<float>(std::atof(text.c_str())) : kDefaultLeadMs;
    scfa::server::SServerNetConfig netConfig;
    const bool listening = ReadOption("--listen", text);
    // Issue #977: port 0 has the system choose one, which the line "Listening on" names. No player's address has it, so
    // the endpoint's own rule refuses it.
    const bool anyPort = listening && text.ends_with(":0");
    if (anyPort) {
      text.back() = '1';
    }
    const bool understood = !listening || scfa::remote::net::ParseEndpoint(text, netConfig.listen);
    if (anyPort) {
      text.back() = '0';
      netConfig.listen.port = 0;
    }
    if (!understood) {
      end.error = "--listen takes <ip:port>, not " + text;
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    (void)ReadOption("--meeting-folder", netConfig.meetingFolder);
    std::unique_ptr<CHostWindow> hostWindow;
    if (std::string startFile; ReadOption("--window", text) && ReadOption("--window-start", startFile)) {
      hostWindow = std::make_unique<CHostWindow>(platform::ReadUnsigned(text.c_str()), startFile);
      netConfig.hostUid = scfa::headless::CGameWindow::SeatOf(startFile);
    }
    const bool joinSecondsGiven = ReadOption("--join-seconds", text);
    if (joinSecondsGiven) {
      netConfig.joinSeconds = std::atof(text.c_str());
    }
    const bool reconnectGiven = ReadOption("--reconnect-seconds", text);
    if (reconnectGiven) {
      netConfig.reconnectSeconds = std::atof(text.c_str());
    }
    netConfig.congestionControl = !moho::CFG_GetArgOption("--no-congestion-control", 0, nullptr); // plan WP10.7
    if (ReadOption("--congestion-delay-ms", text)) {
      netConfig.congestionDelayMs = std::atof(text.c_str());
    }
    if (ReadOption("--reorder-persist", text)) {
      netConfig.reorderPersist = static_cast<std::uint32_t>(std::atoi(text.c_str())); // issue #529
    }
    if (ReadOption("--timeout-copy-ms", text)) {
      netConfig.timeoutCopyMs = std::atof(text.c_str()); // issue #529
    }
    if (ReadOption("--view-repeats", text)) {
      netConfig.viewRepeats = static_cast<std::uint32_t>(std::max(0, std::atoi(text.c_str()))); // issue #529
    }
    if (ReadOption("--view-repeat-max-kb", text)) {
      netConfig.viewRepeatMaxKb = std::atof(text.c_str()); // issue #529
    }
    if (ReadOption("--view-repeat-hold-ms", text)) {
      netConfig.viewRepeatHoldMs = std::atof(text.c_str()); // issue #529
    }
    if (ReadOption("--view-repeat-min-loss", text)) {
      netConfig.viewRepeatMinLossPercent = std::atof(text.c_str()); // issue #529
    }
    if (ReadOption("--view-repeat-max-loss-rise", text)) {
      netConfig.viewRepeatMaxLossRisePercent = std::atof(text.c_str()); // issue #529
    }
    if (ReadOption("--view-repeat-stop-ms", text)) {
      netConfig.viewRepeatStopMs = std::atof(text.c_str()); // issue #529
    }
    if (ReadOption("--view-repeat-stop-max-ms", text)) {
      netConfig.viewRepeatStopMaxMs = std::atof(text.c_str()); // issue #529
    }
    if (ReadOption("--link-stats", text)) {
      netConfig.linkStatsSeconds = std::atof(text.c_str()); // issue #529
    }
    // Plan WP10.13: `--view-compression <level>` is `srv_ViewCompression`; each player's stream at that zstd level.
    if (ReadOption("--view-compression", text)) {
      scfa::server::SetViewCompressionSwitch(std::atoi(text.c_str()));
    }
    netConfig.viewCompression = scfa::server::ViewCompressionSwitch();
    // Plan WP8.5: `--pose-tracks <0|1>` is `srv_PoseTracks`; the clients play the units' animations themselves.
    if (ReadOption("--pose-tracks", text)) {
      scfa::remote::SetPoseTracksSwitch(std::atoi(text.c_str()) != 0);
    }
    // `--pose-still-first <0|1>` is `srv_PoseStillFirst`: under a pose budget, a unit that plays tracks while its
    // client plays none of it goes first.
    if (ReadOption("--pose-still-first", text)) {
      scfa::remote::SetPoseStillFirstSwitch(std::atoi(text.c_str()) != 0);
    }
    const bool awayPauseGiven = ReadOption("--away-pause-seconds", text);
    double awayPauseSeconds = awayPauseGiven ? std::atof(text.c_str()) : 0.0;
    std::string defeatedView; // plan WP13.4
    const bool defeatedViewGiven = ReadOption("--defeated-view", defeatedView);
    // Plan WP2.2: a lobby before the game, the server signalling it. Until launch interception (WP2.14) it stays
    // open this long and then the game starts as the match file says.
    const double lobbySeconds = ReadOption("--lobby-seconds", text) ? std::atof(text.c_str()) : 0.0;
    // A lobby's players may join while it is open: a friend joining a player's game a few minutes in kept the default
    // 120 s, was ejected as "never joined", and the host's Launch was refused from then on.
    if (!joinSecondsGiven && lobbySeconds > netConfig.joinSeconds) {
      netConfig.joinSeconds = lobbySeconds;
    }
    // Issue #196: `--recover <dir>` goes on with the game another server ran with `--out <dir>` until it stopped
    // unexpectedly: the sim from that game's newest autosave, then that game's own replay up to where it ended, then
    // its players, who come back to this server as to one they lost.
    std::string recoverDir;
    const bool recovering = ReadOption("--recover", recoverDir);
    if (recovering && lobbySeconds > 0.0) {
      end.error = "--recover goes on with a game past its lobby, so it takes no --lobby-seconds";
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    // Its replay as it was when its server stopped, read before this game's replay is opened (the same file when --out
    // is the same folder).
    std::vector<std::uint8_t> recoverReplay;
    if (recovering) {
      const std::string oldReplay = recoverDir + "/game.scfareplay";
      if (std::ifstream in(moho::PathFromUtf8(oldReplay), std::ios::binary); in) {
        recoverReplay.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      }
      if (recoverReplay.empty()) {
        end.error = "--recover: " + oldReplay + " is missing or empty";
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
    }
    // Plan WP16.1 (I2): per-beat digests beside the replay, in headless's formats, so the game's replay played back
    // elsewhere (Windows x64, x86) compares beat by beat (`scfa_replays server-game`): `--digests` the sim's own
    // checksum digest of every checksummed beat, `--state-digests` what the sim published each beat. The checksums the
    // server records in its replay are ignored on playback (source 255), hence the side files. `--checksum-period` is
    // `sim_ChecksumPeriod` (it changes only the checksum, never the sim); 1 digests every beat.
    std::string digestPath;
    std::string stateDigestPath;
    (void)ReadOption("--digests", digestPath);
    (void)ReadOption("--state-digests", stateDigestPath);
    // Plan WP13.3: the same checksums live, as `checksum` control events, for a verifier (`scfa_replays server-watch`)
    // that re-simulates the game as a referee and compares them as they come.
    const bool checksumEvents = moho::CFG_GetArgOption("--checksum-events", 0, nullptr);
    if (ReadOption("--checksum-period", text)) {
      const int period = std::atoi(text.c_str());
      if (period <= 0) {
        end.error = "--checksum-period takes a number of beats above 0, not " + text;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      moho::gSimConVar_sim_ChecksumPeriod.mDefaultValue = period;
    }
    const auto openDigests = [&end](const std::string& path) -> std::unique_ptr<std::FILE, int (*)(std::FILE*)> {
      std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(nullptr, &std::fclose);
      if (!path.empty()) {
#if SCFA_PLATFORM_WINDOWS
        file.reset(::_wfopen(moho::PathFromUtf8(path).c_str(), L"w"));
#else
        file.reset(std::fopen(path.c_str(), "w"));
#endif
        if (!file) {
          end.error = "unwritable: " + path;
        }
      }
      return file;
    };
    const auto digestFile = openDigests(digestPath);
    const auto stateDigestFile = openDigests(stateDigestPath);
    if (!end.error.empty()) {
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
#if SCFA_ARCH_64BIT
    // The state digest reads whole entity and unit records, as headless's --state-digests does (ReplayRunner), so
    // the short records of sim_SyncUnitDelta and sim_SyncEntityDelta are off. The player views turn them off too,
    // but a game with no player seats has none, and its packets would hold records the digest doesn't read.
    if (stateDigestFile) {
      moho::BlockSyncUnitDelta();
    }
#endif
    std::uint64_t digestsWritten = 0;

    LuaPlus::LuaState* const state = scfa::headless::ReplayLuaState();
    LuaPlus::LuaObject config;
    std::int32_t seed = 1;
    if (auto loaded = LoadMatch(state, matchPath, config, seed); !loaded) {
      end.error = loaded.error();
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    // Plan WP15.1: the tournament's rules from the match file; a command-line flag given still wins.
    SMatchRules matchRules;
    if (auto read = ReadMatchRules(state, matchRules); !read) {
      end.error = read.error();
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    netConfig.absencesAddUp = true;
    if (!reconnectGiven) {
      netConfig.reconnectSeconds = scfa::server::RejoinWaitSeconds(config["GameOptions"], matchRules.reconnectSeconds);
    }
    if (!awayPauseGiven && matchRules.awayPauseSeconds) {
      awayPauseSeconds = *matchRules.awayPauseSeconds;
    }
    // Plan WP17.12: start the lobby's game once every player is ready, after this many seconds (0: off). The flag wins.
    double startWhenReadySeconds = matchRules.startWhenReadySeconds.value_or(0.0);
    if (ReadOption("--start-when-ready", text)) {
      startWhenReadySeconds = std::atof(text.c_str());
      if (startWhenReadySeconds < 0.0 || startWhenReadySeconds > 3600.0) {
        end.error = "--start-when-ready takes seconds, 0 to 3600, not " + text;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
    }
    if (!defeatedViewGiven) {
      defeatedView = matchRules.defeatedPlayerView.empty() ? "observe" : matchRules.defeatedPlayerView;
    } else if (defeatedView != "observe" && defeatedView != "disconnect") {
      end.error = "--defeated-view takes observe or disconnect, not " + defeatedView;
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    const bool disconnectDefeated = defeatedView == "disconnect";
    if (matchRules.noCheats) {
      LuaPlus::LuaObject options = config["GameOptions"];
      if (options.IsTable()) {
        options.SetString("CheatsEnabled", "false");
      }
    }
    if (matchRules.observerDelaySeconds) {
      // The players' lobby screens show the delay the match has.
      LuaPlus::LuaObject options = config["GameOptions"];
      if (options.IsTable()) {
        char seconds[32];
        std::snprintf(seconds, sizeof(seconds), "%.0f", *matchRules.observerDelaySeconds);
        options.SetString(scfa::server::kSpectatorDelayOption, seconds);
      }
    }
    {
      std::string said;
      const auto add = [&said](const std::string& part) {
        said += (said.empty() ? "" : ", ") + part;
      };
      if (matchRules.reconnectSeconds) {
        add(
          "reconnect " + std::to_string(static_cast<int>(*matchRules.reconnectSeconds)) + " s" +
          (reconnectGiven ? " (the flag wins)" : "")
        );
      }
      if (matchRules.awayPauseSeconds) {
        add(
          "away pause " + std::to_string(static_cast<int>(*matchRules.awayPauseSeconds)) + " s" +
          (awayPauseGiven ? " (the flag wins)" : "")
        );
      }
      if (matchRules.lobbyAwaySeconds) {
        add("host succession after " + std::to_string(static_cast<int>(*matchRules.lobbyAwaySeconds)) + " s");
      }
      if (matchRules.fixedSpeed) {
        add("fixed speed");
      }
      if (matchRules.noCheats) {
        add("no cheats");
      }
      if (!said.empty()) {
        Say("Match rules: %s", said.c_str());
      }
    }
    // A sim mod's Lua would run unchecked inside the server's sim; UI mods stay on the players' machines. A server
    // whose operator trusts the mods (a player hosting on their own PC, with the mods they play with anyway) is
    // started with --allow-sim-mods and runs them; its game data must hold them, and so must the players' games.
    if (const int simMods = CountSimMods(config); simMods > 0) {
      if (!moho::CFG_GetArgOption("--allow-sim-mods", 0, nullptr)) {
        end.error = "the match names " + std::to_string(simMods) +
          " sim mods, and a dedicated server runs none (--allow-sim-mods runs them)";
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      Say("Running the match's %d sim mods (--allow-sim-mods)", simMods);
    }
    std::vector<scfa::remote::net::IpAddress> allowedAddresses;
    if (auto read = ReadAddresses(state, allowedAddresses); !read) {
      end.error = read.error();
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    // Plan WPR.45: the kernel's half of the allowlist, for the deployment to load before the port opens (Nftables.h).
    if (std::string nftablesPath; ReadOption("--nftables-out", nftablesPath)) {
      if (!listening || anyPort) {
        end.error = "--nftables-out needs --listen with a port, which the ruleset guards";
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      scfa::server::SNftablesConfig nft;
      nft.port = netConfig.listen.port;
      nft.listed = allowedAddresses;
      nft.unlistedPerSourcePps =
        ReadOption("--unlisted-pps", text) ? static_cast<std::uint32_t>(std::max(0, std::atoi(text.c_str()))) : 100u;
      nft.unlistedTotalPps = ReadOption("--unlisted-total-pps", text)
        ? static_cast<std::uint32_t>(std::max(0, std::atoi(text.c_str())))
        : 2000u;
      std::ofstream file(moho::PathFromUtf8(nftablesPath), std::ios::binary | std::ios::trunc);
      file << scfa::server::MakeNftablesRuleset(nft);
      if (!file.good()) {
        end.error = "the nftables ruleset couldn't be written to " + nftablesPath;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      file.close();
      if (nft.unlistedPerSourcePps == 0) {
        Say(
          "nftables ruleset for UDP port %u written to %s: %d listed addresses pass, every other address is dropped",
          nft.port,
          nftablesPath.c_str(),
          static_cast<int>(nft.listed.size())
        );
      } else {
        Say(
          "nftables ruleset for UDP port %u written to %s: %d listed addresses pass; others %u datagrams a second "
          "each, %u together, into the challenge",
          nft.port,
          nftablesPath.c_str(),
          static_cast<int>(nft.listed.size()),
          nft.unlistedPerSourcePps,
          nft.unlistedTotalPps
        );
      }
      if (moho::CFG_GetArgOption("--nftables-only", 0, nullptr)) {
        return 0;
      }
    }
    scfa::remote::EContentCheck contentCheck = scfa::remote::EContentCheck::Warn;
    if (
      auto read = ReadContentCheck(state)
                    .transform([&contentCheck](const scfa::remote::EContentCheck mode) {
      contentCheck = mode;
    }).and_then([&] {
      return ReadUiMods(state, netConfig.uiModsAllowed);
    });
      !read
    ) {
      end.error = read.error();
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    if (netConfig.uiModsAllowed) {
      Say(
        "UI mods: %d allowed (MatchUiMods), judged under MatchContentCheck",
        static_cast<int>(netConfig.uiModsAllowed->size())
      );
    }
    if (ReadOption("--lobby-away-seconds", text)) {
      netConfig.lobbyAwaySeconds = std::atof(text.c_str());
    } else if (matchRules.lobbyAwaySeconds) {
      netConfig.lobbyAwaySeconds = *matchRules.lobbyAwaySeconds;
    }
    if (auto lobbyControl = ReadRoomControl(state); lobbyControl) {
      netConfig.lobbyControl = *lobbyControl;
    } else {
      end.error = lobbyControl.error();
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }

    // Where the maps of a player-hosted lobby's host are: this server runs beside the host's game, so the host may pick
    // another map in the lobby, one that came there after the start too. A match that starts from a save given here
    // (`--restore`) stays on the save's map.
    std::optional<std::filesystem::path> hostMaps;
    if (
      netConfig.lobbyControl == scfa::server::ERoomControl::Player && ReadOption("--host-maps", text) &&
      !moho::CFG_GetArgOption("--restore", 1, nullptr)
    ) {
      hostMaps = moho::PathFromUtf8(text);
    }

    moho::CLaunchRoster roster(kServerUid, kServerName, {});
    // Added in our engine implementation (#712): the match names the sim fixes its sim plays with, so its replay plays
    // with them whatever its game version; a later build of the launch from `config` keeps them.
    {
      LuaPlus::LuaObject options = config["GameOptions"];
      moho::SCFA_RecordSimFixes(options);
    }
    // As a lockstep game's host launches it: each player may pause as often as the match's `Timeouts` says
    // (`Sim::Pause` spends them), and an observer never. The server's own source pauses for the operator, unlimited.
    moho::SLaunchBuild build = moho::BuildLaunchInfo(config, roster, seed, true, state);
    if (build.failure != nullptr) {
      Say("Can't host: the match can't launch: %s", build.failure);
      return kExitBadInput;
    }
    for (moho::SSTICommandSource& source : build.launchInfo->mCommandSources.mSrcs) {
      if (source.mIndex == build.localSourceId) {
        source.mTimeouts = -1;
      }
    }
    // Plan WP15.4 (#200): each player's pause budget stays with the server, by command source; the sim gets unlimited.
    std::map<std::uint32_t, int> pauseBudgets;
    const auto pauseBook = std::make_shared<scfa::server::CPauseBook>(); // what the players are shown (step 5)
    std::map<std::uint32_t, int> pauseGranted;                           // what each source was given, for the book
    const auto takePauseBudgets = [&pauseBudgets, &pauseBook, &pauseGranted](moho::SLaunchBuild& launch) {
      pauseBudgets.clear();
      pauseGranted.clear();
      for (moho::SSTICommandSource& source : launch.launchInfo->mCommandSources.mSrcs) {
        if (source.mIndex != launch.localSourceId) {
          pauseBudgets[source.mIndex] = source.mTimeouts;
          pauseGranted[source.mIndex] = source.mTimeouts;
          pauseBook->SetGranted(source.mIndex, source.mTimeouts);
          source.mTimeouts = -1;
        }
      }
    };
    takePauseBudgets(build);
    if (recovering) {
      // Issue #196: a game that went through a lobby launched with the options its host set there, which the match file
      // doesn't hold; its replay's header does. The rest of the launch is the match's own, and the header check below
      // still refuses a replay of another game.
      auto recorded = scfa::server::ReadRecordedOptions(recoverReplay.data(), recoverReplay.size());
      if (!recorded) {
        end.error = "--recover: the replay in " + recoverDir + ": " + recorded.error();
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      moho::LaunchInfoNew& launch = *build.launchInfo;
      if (
        std::string_view(launch.mScenarioInfo.data(), launch.mScenarioInfo.size()) != recorded->scenarioInfo ||
        launch.mCheatsEnabled != recorded->cheatsEnabled
      ) {
        launch.mScenarioInfo.assign(recorded->scenarioInfo.data(), recorded->scenarioInfo.size());
        launch.mCheatsEnabled = recorded->cheatsEnabled;
        Say("Recovering a game whose lobby changed its options: they are taken from its replay");
      }
      LuaPlus::LuaObject options = config["GameOptions"];
      scfa::server::TakeRecordedSpectatorDelay(recorded->scenarioInfo, options);
    }
    end.title = ReadMatchTitle(config, state);
    end.map = build.mapName.c_str();
    end.players = ReadPlayers(config);

    LuaPlus::LuaObject gameOptions = config["GameOptions"];
    moho::SLaunchSpeed launchSpeed = moho::ReadLaunchSpeed(gameOptions);
    if (matchRules.fixedSpeed) {
      launchSpeed.adjustable = false; // plan WP15.1: the speed the match sets, whatever a player asks
    }
    if (speedGiven) {
      launchSpeed.speed = speedOption;
    }
    // Team views only where teams can't change: with `TeamLock` "locked" FAF's sim Lua refuses a player's
    // diplomacy (`SimUtils.BreakAlliance`, `OnAllianceResult`). A map's own script still can; then that army is cut.
    const LuaPlus::LuaObject teamLock = gameOptions["TeamLock"];
    const bool teamsLocked = teamLock.IsString() && std::strcmp(teamLock.GetString(), "locked") == 0;
    const bool teamViews = !perPlayerViews && (teamsLocked || moho::CFG_GetArgOption("--team-views", 0, nullptr));

    Say(
      "Hosting game \"%s\" on %s, %d players, speed %+d%s",
      end.title.c_str(),
      end.map.c_str(),
      static_cast<int>(end.players.size()),
      launchSpeed.speed,
      launchSpeed.adjustable ? " (adjustable)" : ""
    );
    for (const SMatchPlayer& player : end.players) {
      Say("  %s, team %d%s", player.name.c_str(), player.team, player.human ? "" : ", AI");
    }

    auto sessionInfo = std::make_unique<moho::SWldSessionInfo>();
    sessionInfo->mReplayWanted = true;
    sessionInfo->mIsReplay = false;
    sessionInfo->mIsMultiplayer = false;
    sessionInfo->mSourceId = build.localSourceId;
    sessionInfo->mMapName = build.mapName;
    sessionInfo->mLaunchInfo = std::static_pointer_cast<moho::LaunchInfoBase>(build.launchInfo);
    sessionInfo->mClientManager = moho::CLIENT_CreateClientManager(
      static_cast<std::size_t>(build.clientCount), nullptr, launchSpeed.speed, launchSpeed.adjustable
    );
    sessionInfo->mClientManager->CreateLocalClient(
      kServerName, build.localClientIndex, kServerUid, sessionInfo->mSourceId
    );
    // Not listening, nobody can sit in these: they count as loaded and stay silent, and the game goes on regardless.
    std::unique_ptr<scfa::server::CServerNet> net;
    if (listening) {
      net = std::make_unique<scfa::server::CServerNet>(netConfig);
    }
    // Plan WP17.2: the control API, for the control service only (research/WP17.2-control-api.md).
    std::unique_ptr<scfa::server::CControlListener> control;
    struct SControlUnhook
    {
      ~SControlUnhook()
      {
        gControl = nullptr;
      } // before `control` goes: no `Say` reaches it after
    } controlUnhook;
    if (ReadOption("--control", text)) {
      scfa::remote::net::SEndpoint controlAt;
      std::string keyPath;
      scfa::server::ControlKey controlKey{};
      std::string controlError;
      if (!scfa::remote::net::ParseEndpoint(text, controlAt)) {
        controlError = "--control takes <ip:port>, not " + text;
      } else if (!ReadOption("--control-key", keyPath)) {
        controlError = "--control needs --control-key <file>: 64 hex digits";
      } else {
        std::ifstream keyFile(moho::PathFromUtf8(keyPath));
        std::stringstream keyText;
        keyText << keyFile.rdbuf();
        if (!keyFile || !scfa::server::ReadControlKey(keyText.str(), controlKey)) {
          controlError = "--control-key " + keyPath + " isn't 64 hex digits";
        }
      }
      if (controlError.empty()) {
        control = std::make_unique<scfa::server::CControlListener>();
        if (auto opened = control->Open(controlAt, controlKey); !opened) {
          controlError = opened.error();
          control.reset();
        }
      }
      if (!control) {
        end.error = controlError;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      gControl = control.get();
      Say("Control API on %s", controlAt.Text().c_str());
    }
    // Plan WP17.11: the same API over HTTP/JSON for a dashboard, guarded by an admin token from a file (not the command
    // line, which every user of the machine can read).
    if (ReadOption("--rest", text)) {
      scfa::remote::net::SEndpoint restAt;
      std::string tokenPath;
      std::string restError;
      std::string token;
      if (!scfa::remote::net::ParseEndpoint(text, restAt)) {
        restError = "--rest takes <ip:port>, not " + text;
      } else if (!ReadOption("--rest-token-file", tokenPath)) {
        restError = "--rest needs --rest-token-file <file>: the admin token, at least 16 characters";
      } else {
        std::ifstream tokenFile(moho::PathFromUtf8(tokenPath));
        std::stringstream tokenText;
        tokenText << tokenFile.rdbuf();
        token = tokenText.str();
        while (!token.empty() &&
               (token.back() == '\n' || token.back() == '\r' || token.back() == ' ' || token.back() == '\t')) {
          token.pop_back();
        }
        if (!tokenFile) {
          restError = "--rest-token-file " + tokenPath + " is unreadable";
        }
      }
      std::string corsOrigin;
      (void)ReadOption("--rest-cors-origin", corsOrigin);
      if (restError.empty()) {
        if (!control) {
          control = std::make_unique<scfa::server::CControlListener>();
        }
        if (auto opened = control->OpenRest(restAt, std::move(token), corsOrigin); !opened) {
          restError = opened.error();
          control.reset();
        }
      }
      if (!control || !restError.empty()) {
        end.error = restError;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      gControl = control.get();
      Say(
        "REST API on http://%s/api/v1 (admin token required%s%s)",
        restAt.Text().c_str(),
        corsOrigin.empty() ? "" : "; browsers from ",
        corsOrigin.c_str()
      );
    }
    // Issue #854: this server runs the lobby alone and hands its players over to the game server that its operator
    // starts.
    const bool lobbyOnly = moho::CFG_GetArgOption("--lobby-only", 0, nullptr);
    if (
      lobbyOnly &&
      (!net || !control || lobbySeconds <= 0.0 || netConfig.lobbyControl != scfa::server::ERoomControl::Player)
    ) {
      end.error = "--lobby-only needs --listen, --lobby-seconds, --control or --rest, and a match with "
                  "MatchLobbyControl = 'player'";
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    const auto controlSeats = [&net]() {
      std::string seats = "\"seats\":[";
      if (net) {
        bool first = true;
        for (const scfa::server::CServerNet::SSeatState& seat : net->Seats()) {
          const auto flag = [](const bool on) {
            return on ? "true" : "false";
          };
          seats += std::string(first ? "" : ",") + "{\"uid\":" + std::to_string(seat.uid) +
            ",\"name\":" + scfa::server::JsonString(seat.name) + ",\"joined\":" + flag(seat.joined) +
            ",\"loaded\":" + flag(seat.loaded) + ",\"lost\":" + flag(seat.lost) + ",\"gone\":" + flag(seat.gone) +
            (seat.returnSeconds
               ? ",\"return_seconds\":" + std::to_string(static_cast<std::int64_t>(*seat.returnSeconds))
               : std::string()) +
            ",\"away\":" + flag(seat.away) + ",\"ping_ms\":" + scfa::server::JsonWhole(seat.pingMs) +
            ",\"ready\":" + scfa::server::JsonString(seat.ready) + ",\"slot\":" + std::to_string(seat.lobbySlot) +
            ",\"country\":" + scfa::server::JsonString(seat.country) +
            ",\"address\":" + scfa::server::JsonString(seat.address) +
            ",\"speed_limit\":" + scfa::server::JsonWhole(seat.speedLimit) +
            ",\"camera_updates\":" + std::to_string(seat.cameraUpdates) +
            ",\"backlog_kb\":" + std::to_string(seat.backlogBytes / 1024u) +
            ",\"behind_beats\":" + std::to_string(seat.behindBeats) +
            ",\"load\":" + scfa::server::JsonString(seat.load) +
            ",\"content\":" + scfa::server::JsonString(seat.content) +
            ",\"mods\":" + scfa::server::JsonString(seat.mods) + ",\"ui_mods\":[";
          for (std::size_t i = 0; i < seat.uiMods.size(); ++i) {
            seats += (i == 0 ? "" : ",") + scfa::server::JsonString(seat.uiMods[i]);
          }
          seats += "]}";
          first = false;
        }
      }
      return seats + "]";
    };
    // The requests that mean the same in the lobby and the game; false for one the caller answers.
    const auto controlCommon = [&net, &control](const scfa::server::SControlRequest& request) {
      if (request.op == "allow" || request.op == "disallow") {
        scfa::remote::net::IpAddress address{};
        if (!net) {
          control->Refuse(request.id, "this server has no players (--listen)");
        } else if (
          !scfa::remote::net::ParseAddress(request.address, address) || scfa::remote::net::IsAnyAddress(address)
        ) {
          control->Refuse(request.id, request.op + " needs an IPv4 address (a.b.c.d) or an IPv6 address");
        } else {
          net->RequestAddress(address, request.op == "allow");
          Say(
            "The control service %s %s",
            request.op == "allow" ? "allows" : "takes off the allowlist",
            request.address.c_str()
          );
          control->Reply(request.id, {});
        }
        return true;
      }
      if (request.op != "eject") {
        return false;
      }
      if (!net) {
        control->Refuse(request.id, "this server has no players (--listen)");
      } else if (request.uid <= 0 || request.uid > INT32_MAX) {
        control->Refuse(request.id, "eject needs a participant's uid");
      } else if (!net->RequestEject(
                   static_cast<std::int32_t>(request.uid),
                   "ejected by the organiser" + (request.reason.empty() ? std::string() : ": " + request.reason)
                 )) {
        control->Refuse(request.id, "no participant with uid " + std::to_string(request.uid));
      } else {
        control->Reply(request.id, {});
      }
      return true;
    };
    // Plan WP17.2: what happened, as data, beside the console's lines.
    const auto controlEvent = [&control](const std::string_view name, const std::string& fields) {
      if (control) {
        control->Event(name, fields);
      }
    };
    std::set<std::int32_t> controlLeftSaid; // a seat's `left` once, from the lobby or the game
    const auto controlLeft = [&controlEvent, &controlLeftSaid](const std::int32_t uid) {
      if (controlLeftSaid.insert(uid).second) {
        controlEvent("left", "\"uid\":" + std::to_string(uid));
      }
    };
    const auto controlNews = [&control] {
      for (const std::string& line : control->TakeNews()) {
        Say("%s", line.c_str());
      }
    };
    const std::map<std::int32_t, std::string> tokens = ReadTokens(state);
    std::map<std::uint32_t, scfa::remote::CServerClient*> pauseSeats; // plan WP15.4: by command source
    std::map<std::int32_t, std::uint32_t> pauseSources;               // and each uid's source
    std::map<std::int32_t, scfa::remote::CServerClient*> seatsByUid;
    for (const moho::SLaunchClient& client : roster.Remotes()) {
      scfa::remote::CServerClient& seat = scfa::remote::CServerClient::Create(
        *static_cast<moho::CClientManagerImpl*>(sessionInfo->mClientManager),
        client.name.c_str(),
        client.clientIndex,
        client.uid,
        client.commandSource
      );
      seatsByUid[client.uid] = &seat;
      pauseSeats[client.commandSource] = &seat;
      pauseSources[client.uid] = client.commandSource;
      if (
        const auto budget = pauseBudgets.find(client.commandSource); budget != pauseBudgets.end() && budget->second == 0
      ) {
        seat.SetPauseAllowed(false);
      }
      if (!net) {
        seat.MarkLoaded();
        continue;
      }
      const auto token = tokens.find(client.uid);
      if (token == tokens.end() || token->second.empty()) {
        end.error = std::string("MatchTokens has no token for ") + client.name.c_str();
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      net->AddSeat(client.uid, client.name.c_str(), token->second, seat);
    }
    if (net) {
      for (const scfa::remote::net::IpAddress& address : allowedAddresses) {
        net->AllowAddress(address);
      }
      if (!allowedAddresses.empty()) {
        Say(
          "%d addresses from MatchAddresses get a full handshake budget; others share a small one, and a valid token "
          "lists them",
          static_cast<int>(allowedAddresses.size())
        );
      }
      scfa::server::SPinnedOptions lobbyPins; // plan WP17.2: the organised lobby's pins, which set_options adds to
      if (lobbySeconds <= 0.0) {
        net->CloseLobby(); // the game starts at once: nothing to relay (plan WPR.51)
      } else if (netConfig.lobbyControl == scfa::server::ERoomControl::Player) {
        // Plan WP17.1: a player hosts with a host's powers: nothing pinned, and the host's ejects go through.
        Say(
          "Lobby: hosted by a player (MatchLobbyControl \"player\"): the host may change game options%s and eject",
          hostMaps ? ", the map" : ""
        );
      } else {
        scfa::server::SPinnedOptions pinned = ReadPinnedOptions(state, config);
        std::string keys;
        for (const auto& [key, bytes] : pinned) {
          keys += (keys.empty() ? "" : ", ") + key;
        }
        Say(
          "Lobby: %d game options pinned%s%s", static_cast<int>(pinned.size()), keys.empty() ? "" : ": ", keys.c_str()
        );
        lobbyPins = pinned;
        net->PinLobbyOptions(std::move(pinned));
      }
      if (recovering) {
        net->PrepareRecovery();
      }
      if (auto started = net->Start(); !started) {
        end.error = started.error();
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      Say(
        "Listening on %s, %d seats, %.0f s to join; view compression %s (srv_ViewCompression %d)",
        net->Local().Text().c_str(),
        static_cast<int>(roster.Remotes().size()),
        netConfig.joinSeconds,
        netConfig.viewCompression > 0 ? "on" : "off",
        netConfig.viewCompression
      );
      if (lobbySeconds > 0.0) {
        // Plan WP2.2, WP2.12: the server signals each participant's game as FAF's lobby server does over launcher link;
        // the match's first participant hosts the lobby in its own FAF lobby; their lobbies talk through the relay. The
        // host's lobby starts on the match's scenario (`HostGame`'s scenario file, not the map file).
        const LuaPlus::LuaObject scenarioFile = gameOptions["ScenarioFile"];
        scfa::server::CRoomSignaller signaller(
          scenarioFile.IsString() ? scenarioFile.GetString() : "",
          static_cast<std::uint8_t>(
            (netConfig.lobbyControl == scfa::server::ERoomControl::Organiser ? scfa::remote::net::kLobbySignalOrganised
                                                                             : 0u) |
            (moho::CFG_GetArgOption("--allow-sim-mods", 0, nullptr) ? scfa::remote::net::kLobbySignalSimMods : 0u)
          )
        );
        for (const moho::SLaunchClient& client : roster.Remotes()) {
          signaller.AddParticipant(client.uid, client.name.c_str());
        }
        Say("Lobby open for %.0f s, hosted by uid %d", lobbySeconds, static_cast<int>(signaller.Host()));
        net->SetLobbyHost(signaller.Host()); // plan WP17.1: whose ejects go through in a player-hosted lobby
        Clock::time_point lobbyEnd =
          Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(lobbySeconds));
        std::vector<scfa::server::CRoomSignaller::SOutgoing> out;
        std::size_t lastIn = 0;
        std::uint64_t toServer = 0;
        bool hostLeftSaid = false;
        bool everyoneLeftLobby = false; // every player who joined left before the game: no game
        bool launched = false;
        std::int32_t lastHost = signaller.Host();
        int forceStartsBefore = gForceStartRequests;
        // Plan WP17.12: each participant's last ready state, and when the countdown that starts the game ends.
        std::map<std::int32_t, bool> readyOf;
        std::optional<Clock::time_point> countdownEnd;
        if (startWhenReadySeconds > 0.0) {
          Say("Lobby: the game starts %.0f s after every player is ready", startWhenReadySeconds);
        }
        if (matchRules.minPlayers) {
          Say("Lobby: the game needs at least %d players in the lobby (MatchRules.MinPlayers)", *matchRules.minPlayers);
        }
        if (matchRules.minConnectionKBps) {
          Say(
            "Lobby: each player needs at least %.0f KB/s (%.1f Mbit/s) down (MatchRules.MinConnectionKBps)",
            *matchRules.minConnectionKBps,
            *matchRules.minConnectionKBps * 8.0 / 1000.0
          );
        }
        // Plan WP2.14: what the host's launch is checked against. The match file's configuration stays the one the
        // game starts with (plan WPR.55: the clients' launch comes from the server, never from the lobby's message).
        scfa::server::SLaunchFacts matchFacts = ReadLaunchFacts(config);
        // A player-hosted game goes by the map: the seats it was made with may stay empty, down to MinPlayers. An
        // organiser's (a tournament's) match keeps every seat it was made with.
        const bool seatsMayStayEmpty = netConfig.lobbyControl == scfa::server::ERoomControl::Player;
        std::set<std::int32_t> playing; // a player-hosted game's players, once it is seated
        bool seated = false;
        // Issue #854, with `--lobby-only`: the last launch `seatGame` found good, as the game server's match file.
        using EHandoff = scfa::server::CLobbyHandoff::EState;
        using scfa::remote::net::ERoomSignal;
        scfa::server::CLobbyHandoff handoff;
        std::string heldLaunch;
        // A launch came to nothing: the countdown doesn't launch again before somebody changed something.
        bool countdownRests = false;
        const std::string launchPath = outDir + "/launch.lua";
        matchFacts.minHumans =
          seatsMayStayEmpty ? matchRules.minPlayers.value_or(0) : static_cast<int>(matchFacts.humans.size());
        const auto tellPlayer =
          [&net](const std::int32_t to, const scfa::remote::net::ERoomSignal kind, std::string text) {
          scfa::remote::net::SRoomSignal message;
          message.kind = kind;
          message.text = std::move(text);
          net->QueueLobbyFromServer(to, scfa::remote::net::EncodeRoomSignal(message));
        };
        // Plan WP17.2: the launch built again once the organiser changed config's GameOptions or a player's, on the
        // seats the server made, so the server's sim starts from what the players' LaunchInfo says. Empty, or why not
        // (then `taken` is put back).
        const auto relaunch = [&](const std::vector<STakenOption>& taken) -> std::string {
          moho::CLaunchRoster rebuiltRoster(kServerUid, kServerName, {});
          moho::SLaunchBuild rebuilt = moho::BuildLaunchInfo(config, rebuiltRoster, seed, true, state);
          std::string why = rebuilt.failure != nullptr ? std::string("they don't launch: ") + rebuilt.failure
                                                       : SeatsDiffer(build, roster, rebuilt, rebuiltRoster);
          if (!why.empty()) {
            PutBackOptions(config, taken);
            return why;
          }
          for (moho::SSTICommandSource& source : rebuilt.launchInfo->mCommandSources.mSrcs) {
            if (source.mIndex == rebuilt.localSourceId) {
              source.mTimeouts = -1; // as for the match's own launch above
            }
          }
          build = std::move(rebuilt);
          takePauseBudgets(build); // the options may set another `Timeouts`
          sessionInfo->mLaunchInfo = std::static_pointer_cast<moho::LaunchInfoBase>(build.launchInfo);
          for (const auto& [source, seat] : pauseSeats) {
            const auto budget = pauseBudgets.find(source);
            seat->SetPauseAllowed(budget == pauseBudgets.end() || budget->second != 0);
          }
          return {};
        };
        // The map the game is on: the match's, until the host picks another that can be played (`pickedMap`).
        std::string lobbyMap = matchFacts.scenario;
        std::optional<scfa::server::SMapFacts> pickedMap;
        const auto changeMap = [&](const scfa::server::SLaunchFacts& to) {
          if (scfa::server::SameMap(to.scenario, lobbyMap)) {
            return;
          }
          lobbyMap = to.scenario;
          pickedMap = to.map;
          signaller.SetScenario(lobbyMap);
          Say("Lobby: the game is on the map %s now", lobbyMap.c_str());
          for (const std::int32_t uid : signaller.InLobbyUids()) {
            tellPlayer(uid, scfa::remote::net::ERoomSignal::MapTaken, lobbyMap);
          }
        };
        const auto readMap = [&](scfa::server::SLaunchFacts& facts) {
          if (hostMaps && !scfa::server::SameMap(facts.scenario, matchFacts.scenario)) {
            std::vector<std::string> news;
            facts.map = scfa::server::ReadMapFacts(facts.scenario, *hostMaps, state, news);
            for (const std::string& line : news) {
              Say("Lobby: %s", line.c_str());
            }
          }
        };
        // What a start that isn't the host's launch plays (the countdown's end, a force start, the lobby's time).
        const auto startsOn = [&] {
          return scfa::server::SameMap(lobbyMap, matchFacts.scenario)
            ? "the match starts as the match file says"
            : "the match starts on the match file's options and the map the host picked";
        };
        // A player-hosted game's launch: its players' armies, with the names, factions, teams, colours and start spots
        // the host's lobby gave them, on the host's game options and map (`hostLaunch`; without one, a start that
        // isn't the host's: the match file's options, on the map the host picked, whose first start spots the players
        // take). Nobody plays an empty seat's army. The seats are numbered again as each player's game numbers them
        // from the launch it is sent (ServerRoomUi's Launch). Empty, or why it can't be played so; then the match is as
        // before.
        const auto seatGame = [&](LuaPlus::LuaObject* const hostLaunch, std::set<std::int32_t> players) -> std::string {
          const LuaPlus::LuaObject keptPlayers = config["PlayerOptions"];
          const LuaPlus::LuaObject keptObservers = config["Observers"];
          std::vector<STakenOption> taken;
          if (hostLaunch != nullptr) {
            taken = TakeHostOptions(config, *hostLaunch, matchRules, hostMaps.has_value());
          } else if (!scfa::server::SameMap(lobbyMap, matchFacts.scenario)) {
            taken.push_back(STakenOption{"ScenarioFile", gameOptions["ScenarioFile"]});
            gameOptions.SetString("ScenarioFile", lobbyMap.c_str());
          }
          const bool firstSlots = hostLaunch == nullptr && !scfa::server::SameMap(lobbyMap, matchFacts.scenario);
          scfa::server::SeatThePlayers(state, config, hostLaunch, players, firstSlots);
          moho::CLaunchRoster seats(kServerUid, kServerName, {});
          moho::SLaunchBuild rebuilt;
          std::string why;
          try {
            scfa::server::SLaunchFacts facts = ReadLaunchFacts(config);
            readMap(facts);
            why = scfa::server::CheckMap(facts, matchFacts);
            if (why.empty()) {
              rebuilt = moho::BuildLaunchInfo(config, seats, seed, true, state);
              if (rebuilt.failure != nullptr) {
                why = moho::LaunchFailureText(rebuilt.failure, facts.scenario, true);
                why.erase(why.find_last_not_of('.') + 1u); // the lobby ends the sentence
              } else if (
                rebuilt.clientCount != build.clientCount || rebuilt.localClientIndex != build.localClientIndex ||
                rebuilt.localSourceId != build.localSourceId || seats.Remotes().size() != roster.Remotes().size()
              ) {
                why = "the server's own seat would move";
              } else {
                why = OtherMapThanTheSaves(gameOptions, rebuilt.mapName.c_str());
              }
            }
          } catch (const std::exception& error) {
            why = std::string("it doesn't launch: ") + error.what();
          }
          if (lobbyOnly && why.empty()) {
            // The game server puts itself among the observers, as this one did.
            LuaPlus::LuaObject nobody;
            nobody.AssignNewTable(state, 0, 0u);
            config.SetObject("Observers", nobody);
            heldLaunch =
              "MatchSeed = " + std::to_string(seed) + "\nMatchConfig = " + moho::LuaSourceText(config) + "\n";
          }
          if (lobbyOnly || !why.empty()) {
            config.SetObject("PlayerOptions", keptPlayers);
            config.SetObject("Observers", keptObservers);
            PutBackOptions(config, taken);
            return why;
          }
          for (moho::SSTICommandSource& source : rebuilt.launchInfo->mCommandSources.mSrcs) {
            if (source.mIndex == rebuilt.localSourceId) {
              source.mTimeouts = -1; // as for the match's own launch
            }
          }
          takePauseBudgets(rebuilt); // the options may set another `Timeouts`
          std::vector<scfa::remote::CServerClient::SReseat> reseats;
          pauseSeats.clear();
          pauseSources.clear();
          std::string names;
          for (const moho::SLaunchClient& client : seats.Remotes()) {
            scfa::remote::CServerClient* const seat = seatsByUid.at(client.uid);
            reseats.push_back(
              scfa::remote::CServerClient::SReseat{
                seat, client.clientIndex, client.commandSource, std::string(client.name.c_str())
              }
            );
            pauseSeats[client.commandSource] = seat;
            pauseSources[client.uid] = client.commandSource;
            const auto budget = pauseBudgets.find(client.commandSource);
            seat->SetPauseAllowed(budget == pauseBudgets.end() || budget->second != 0);
            net->RequestReseat(client.uid, client.name.c_str(), client.clientIndex, client.commandSource);
            if (players.contains(client.uid)) {
              names += (names.empty() ? "" : ", ") + std::string(client.name.c_str());
            }
          }
          scfa::remote::CServerClient::Reseat(
            *static_cast<moho::CClientManagerImpl*>(sessionInfo->mClientManager), reseats
          );
          build = std::move(rebuilt);
          roster = std::move(seats);
          sessionInfo->mLaunchInfo = std::static_pointer_cast<moho::LaunchInfoBase>(build.launchInfo);
          sessionInfo->mMapName = build.mapName;
          end.title = ReadMatchTitle(config, state);
          end.map = build.mapName.c_str();
          end.players = ReadPlayers(config);
          if (!taken.empty()) {
            std::string changed;
            for (const STakenOption& option : taken) {
              changed += (changed.empty() ? "" : ", ") + option.key + "=" + OptionText(gameOptions[option.key.c_str()]);
            }
            Say("Lobby: the host's game options: %s", changed.c_str());
          }
          Say("Lobby: the game starts with %d players: %s", static_cast<int>(players.size()), names.c_str());
          playing = std::move(players);
          seated = true;
          return {};
        };
        std::string spotsNotice; // what the host was last told about its map's start spots
        const auto toEveryone = [&](const scfa::remote::net::ERoomSignal kind, const std::string& text) {
          for (const std::int32_t uid : signaller.InLobbyUids()) {
            tellPlayer(uid, kind, text);
          }
        };
        const auto secondsNow = [] {
          return static_cast<double>(ControlNowUs()) / 1.0e6;
        };
        const auto handoffFacts = [&handoff] {
          std::string uids;
          for (const auto& [uid, place] : handoff.Players()) {
            uids += (uids.empty() ? "" : ",") + std::to_string(uid);
          }
          return "\"launch\":" + std::to_string(handoff.Number()) + ",\"players\":[" + uids + "]";
        };
        // Issue #854: the launch that `seatGame` just found good, played by `players`, waits for a game server.
        const auto holdLaunch = [&](const std::set<std::int32_t>& players, const char* const by) -> std::string {
          if (handoff.State() != EHandoff::Open) {
            return "the game waits for its game server already";
          }
          if (!WriteWholeFile(launchPath, heldLaunch)) {
            Say("Lobby: %s can't be written", launchPath.c_str());
            return "the server couldn't write the launch down";
          }
          (void)handoff.Hold({players.begin(), players.end()}, signaller.InLobbyUids(), secondsNow());
          countdownEnd.reset(); // when the launch is called off, a new countdown starts from its beginning
          Say("Lobby: launched with %d players; waiting for a game server", static_cast<int>(players.size()));
          controlEvent("handoff_wanted", handoffFacts() + ",\"by\":\"" + by + "\"");
          toEveryone(ERoomSignal::LaunchHeld, "The game starts as soon as its game server is ready.");
          return {};
        };
        const auto dropLaunch = [&](const std::string& why) {
          handoff.Drop();
          Say("Lobby: the launch is off: %s", why.c_str());
          controlEvent(
            "handoff_off",
            "\"launch\":" + std::to_string(handoff.Number()) + ",\"reason\":" + scfa::server::JsonString(why)
          );
          toEveryone(ERoomSignal::LaunchRefused, why);
          countdownRests = true;
          // Time to launch again, also when the lobby's own ran out meanwhile.
          lobbyEnd = std::max(lobbyEnd, Clock::now() + std::chrono::seconds(120));
        };
        // A start that isn't the host's launch, with everyone in the lobby who plays in the match.
        const auto launchAsItIs = [&](const char* const by) {
          std::set<std::int32_t> players;
          for (const std::int32_t uid : signaller.InLobbyUids()) {
            if (std::ranges::find(matchFacts.humans, uid) != matchFacts.humans.end()) {
              players.insert(uid);
            }
          }
          std::string refusal = players.empty() ? "no player is in the lobby" : seatGame(nullptr, players);
          if (refusal.empty()) {
            refusal = holdLaunch(players, by);
          }
          if (!refusal.empty()) {
            Say("Lobby: no start: %s", refusal.c_str());
            toEveryone(ERoomSignal::LaunchRefused, refusal);
            countdownRests = true;
          }
        };
        bool startedAtTheEnd = !lobbyOnly; // the lobby's time ran out, which starts the game too
        while (!launched && gStopSignal == 0 &&
               (Clock::now() < lobbyEnd || handoff.State() != EHandoff::Open || !startedAtTheEnd)) {
          if (Clock::now() >= lobbyEnd && !std::exchange(startedAtTheEnd, true) && handoff.State() == EHandoff::Open) {
            if (static_cast<int>(signaller.InLobby()) >= matchRules.minPlayers.value_or(1)) {
              launchAsItIs("time");
            }
          }
          for (const scfa::server::CServerNet::SMatchLobbyMessage& message : net->TakeLobbyMessages()) {
            ++toServer;
            std::span<const std::uint8_t> bytes;
            if (scfa::remote::net::IsSetupChange(message.message)) {
              // Only who can change something: an observer's word would keep a launch from ever going through.
              if (
                message.from != signaller.Host() &&
                std::ranges::find(matchFacts.humans, message.from) == matchFacts.humans.end()
              ) {
                continue;
              }
              countdownRests = false;
              // With every place given the players are sent off below: the game server has them already.
              if (handoff.State() == EHandoff::Waiting && !handoff.Complete()) {
                dropLaunch(std::string(scfa::server::CLobbyHandoff::kSetupChanged));
              }
              continue;
            }
            if (std::string picked; scfa::remote::net::IsMapPick(message.message, picked)) {
              if (launched || message.from != signaller.Host() || scfa::server::SameMap(picked, lobbyMap)) {
                continue;
              }
              if (handoff.State() != EHandoff::Open) {
                tellPlayer(
                  message.from, ERoomSignal::MapRefused, "the game was launched and waits for its game server"
                );
                continue;
              }
              scfa::server::SLaunchFacts wanted;
              wanted.scenario = picked;
              readMap(wanted);
              if (const std::string why = scfa::server::CheckMap(wanted, matchFacts); !why.empty()) {
                Say("Lobby: the map %s, which the host picked, can't be played: %s", picked.c_str(), why.c_str());
                tellPlayer(message.from, scfa::remote::net::ERoomSignal::MapRefused, why);
              } else {
                changeMap(wanted);
              }
              continue;
            }
            if (!scfa::remote::net::IsLaunchRequest(message.message, bytes)) {
              continue;
            }
            if (message.from != signaller.Host() || launched) {
              Say("Lobby: a launch from uid %d, who isn't the host, ignored", static_cast<int>(message.from));
              continue;
            }
            if (handoff.State() != EHandoff::Open) {
              tellPlayer(message.from, ERoomSignal::LaunchHeld, "The game starts as soon as its game server is ready.");
              continue;
            }
            LuaPlus::LuaObject requested;
            scfa::server::SLaunchFacts asked;
            std::string refusal;
            // First the plainest reason a player can act on: too few players in the lobby.
            if (
              const int in = static_cast<int>(signaller.InLobby()); matchRules.minPlayers && in < *matchRules.minPlayers
            ) {
              refusal = "the game needs at least " + std::to_string(*matchRules.minPlayers) +
                " players in the lobby; " + std::to_string(in) + (in == 1 ? " is" : " are") + " in";
            } else if (!DecodeLaunchConfig(state, bytes, config, requested)) {
              refusal = "the launch couldn't be read";
            } else {
              asked = ReadLaunchFacts(requested);
              readMap(asked);
              refusal = scfa::server::CheckLaunch(asked, matchFacts);
            }
            // Plan WP17.1: a player-hosted lobby starts with its host's game options, map and slots.
            if (refusal.empty() && seatsMayStayEmpty) {
              std::set<std::int32_t> players;
              for (const std::int32_t uid : signaller.InLobbyUids()) {
                if (std::ranges::find(asked.humans, uid) != asked.humans.end()) {
                  players.insert(uid);
                }
              }
              refusal = players.empty() ? "nobody in the slots is in the lobby" : seatGame(&requested, players);
              if (refusal.empty()) {
                changeMap(asked); // a map picked at random at the launch
              }
              if (refusal.empty() && lobbyOnly) {
                refusal = holdLaunch(players, "host");
                if (refusal.empty()) {
                  continue;
                }
              }
            }
            if (!refusal.empty()) {
              Say("Lobby: launch refused: %s", refusal.c_str());
              // Everyone in the lobby: FAF's joiners leave the lobby window on the host's own `Launch` message, which
              // reaches them before the server has checked anything (lobby.lua's `Launch` handler), and all of them
              // should see why the game didn't start.
              for (const std::int32_t uid : signaller.InLobbyUids()) {
                tellPlayer(uid, scfa::remote::net::ERoomSignal::LaunchRefused, refusal);
              }
              continue;
            }
            Say("Lobby: the host launched; starting the match");
            controlEvent("launched", "\"by\":\"host\"");
            for (const std::int32_t uid : signaller.InLobbyUids()) {
              tellPlayer(uid, scfa::remote::net::ERoomSignal::Launching, {});
            }
            launched = true;
          }
          // Plan WPR.49: the operator's force start (SIGUSR2): a launch on the match file's options, with no lobby
          // message; each client starts from the server's LaunchInfo whatever its lobby is doing.
          if (!launched && gForceStartRequests != forceStartsBefore) {
            Say("Lobby: the operator forces the start; %s", startsOn());
            forceStartsBefore = gForceStartRequests;
            if (lobbyOnly) {
              launchAsItIs("operator");
            } else {
              controlEvent("launched", "\"by\":\"operator\"");
              launched = true;
            }
          }
          for (const std::int32_t uid : net->TakeLobbyJoined()) {
            signaller.OnJoined(uid, out);
            controlEvent("joined", "\"uid\":" + std::to_string(uid));
          }
          for (const std::int32_t uid : net->TakeLobbyLeft()) {
            signaller.OnLeft(uid, out);
            controlLeft(uid);
          }
          // Plan WPR.50: a logical host gone quiet is succeeded; whoever is heard again gets the role it missed.
          for (const scfa::server::CServerNet::SPresence& change : net->TakeLobbyPresence()) {
            controlEvent(change.away ? "away" : "back", "\"uid\":" + std::to_string(change.uid));
            if (change.away) {
              signaller.OnAway(change.uid, out);
            } else {
              signaller.OnBack(change.uid, out);
            }
          }
          for (const scfa::server::CRoomSignaller::SOutgoing& message : out) {
            net->QueueLobbyFromServer(message.to, message.message);
          }
          out.clear();
          if (const std::int32_t host = signaller.Host(); host != lastHost && host != 0) {
            Say(
              "Lobby: uid %d hosts now, in place of uid %d (succession %u)",
              static_cast<int>(host),
              static_cast<int>(lastHost),
              signaller.Successions()
            );
            lastHost = host;
            net->SetLobbyHost(host);
            controlEvent("host", "\"uid\":" + std::to_string(host));
          }
          if (const std::size_t in = signaller.InLobby(); in != lastIn) {
            lastIn = in;
            countdownRests = false;
            Say("Lobby: %d of %d participants in", static_cast<int>(in), static_cast<int>(roster.Remotes().size()));
          }
          // The host hears it when not everybody in the lobby can play on the map it picked.
          if (
            std::string notice = pickedMap ? scfa::server::SpotsNotice(*pickedMap, signaller.InLobby()) : std::string();
            notice != spotsNotice
          ) {
            spotsNotice = std::move(notice);
            if (!spotsNotice.empty() && !launched) {
              tellPlayer(signaller.Host(), scfa::remote::net::ERoomSignal::Notice, spotsNotice);
            }
          }
          if (signaller.HostLeft() && !std::exchange(hostLeftSaid, true)) {
            Say("Lobby: the host left and nobody is left to take over; the lobby can't go on");
          }
          if (handoff.Complete()) {
            for (const auto& [uid, place] : handoff.Players()) {
              scfa::remote::net::SRoomSignal message;
              message.kind = scfa::remote::net::ERoomSignal::Handoff;
              message.uid = uid;
              message.name = place->token;
              message.text = place->address;
              net->QueueLobbyFromServer(uid, scfa::remote::net::EncodeRoomSignal(message));
            }
            for (const std::int32_t uid : signaller.InLobbyUids()) {
              if (!handoff.Players().contains(uid)) {
                tellPlayer(uid, ERoomSignal::Notice, "The game starts without you: you had no slot in it");
              }
            }
            handoff.Sent(secondsNow());
            Say("Lobby: the game server is ready; the players go there");
          }
          if (const std::string why = handoff.OffBecause(signaller.InLobbyUids(), secondsNow()); !why.empty()) {
            dropLaunch(why);
          }
          if (handoff.Done(signaller.InLobbyUids(), secondsNow())) {
            break;
          }
          if (net->EveryoneGone()) {
            // Nobody is left to play: the lobby ends here, with no game of the AI alone after it.
            everyoneLeftLobby = true;
            break;
          }
          for (const std::string& line : net->TakeNews()) {
            Say("%s", line.c_str());
          }
          // Plan WP17.2: the control service's requests in the lobby.
          if (control) {
            std::vector<scfa::server::SControlRequest> requests;
            control->Poll(requests, ControlNowUs());
            for (const scfa::server::SControlRequest& request : requests) {
              if (request.op == "status") {
                std::string countdown =
                  ",\"start_when_ready_seconds\":" + std::to_string(static_cast<int>(startWhenReadySeconds));
                if (matchRules.minConnectionKBps) {
                  countdown +=
                    ",\"min_connection_kbps\":" + std::to_string(static_cast<int>(*matchRules.minConnectionKBps));
                }
                if (countdownEnd) {
                  const double left =
                    std::max(0.0, std::chrono::duration<double>(*countdownEnd - Clock::now()).count());
                  char text[32];
                  std::snprintf(text, sizeof(text), "%.1f", left);
                  countdown += ",\"countdown_seconds\":" + std::string(text);
                }
                if (lobbyOnly) {
                  countdown += std::string(",\"handoff\":{\"state\":\"") +
                    (handoff.State() == EHandoff::Waiting  ? "waiting"
                       : handoff.State() == EHandoff::Sent ? "sent"
                                                           : "none") +
                    "\"," + handoffFacts() + "}";
                }
                control->Reply(
                  request.id,
                  "\"phase\":\"lobby\",\"host\":" + std::to_string(signaller.Host()) + countdown + "," + controlSeats()
                );
              } else if (lobbyOnly && request.op == "handoff") {
                if (
                  const std::string why = handoff.Give(request.count, request.uid, {request.address, request.token});
                  why.empty()
                ) {
                  control->Reply(request.id, std::string("\"complete\":") + (handoff.Complete() ? "true" : "false"));
                } else {
                  control->Refuse(request.id, why);
                }
              } else if (lobbyOnly && request.op == "handoff_failed") {
                if (const std::string why = handoff.NotWaiting(request.count); !why.empty()) {
                  control->Refuse(request.id, why);
                } else {
                  dropLaunch(request.reason.empty() ? "no game server can be had" : request.reason);
                  control->Reply(request.id, {});
                }
              } else if (
                handoff.State() != EHandoff::Open && (request.op == "set_options" || request.op == "set_player")
              ) {
                control->Refuse(request.id, "the game was launched and waits for its game server");
              } else if (request.op == "set_options") {
                // Plan WP17.2: an organised lobby's options from the organiser: the launch, the pins, and the players'
                // screens.
                const std::vector<std::pair<std::string, std::string>> pairs = OptionPairs(request.options);
                const auto fixed = std::find_if(pairs.begin(), pairs.end(), [&matchRules](const auto& pair) {
                  return pair.first == "ScenarioFile" || pair.first == "GameSpeed" || pair.first == "TeamLock" ||
                    (matchRules.noCheats && pair.first == "CheatsEnabled") ||
                    (matchRules.observerDelaySeconds && pair.first == scfa::server::kSpectatorDelayOption);
                });
                if (netConfig.lobbyControl == scfa::server::ERoomControl::Player) {
                  control->Refuse(request.id, "a player-hosted lobby's options are its host's");
                } else if (pairs.empty()) {
                  control->Refuse(request.id, "set_options needs options: Key=Value,Key=Value");
                } else if (fixed != pairs.end()) {
                  control->Refuse(
                    request.id,
                    fixed->first == "CheatsEnabled"
                      ? std::string("the match's rules keep cheats off (MatchRules.NoCheats)")
                      : fixed->first + " is set before the lobby opens; the match file has it"
                  );
                } else {
                  LuaPlus::LuaObject options = config["GameOptions"];
                  std::vector<STakenOption> taken;
                  for (const auto& [key, value] : pairs) {
                    taken.push_back(STakenOption{key, options[key.c_str()]});
                    options.SetString(key.c_str(), value.c_str());
                  }
                  if (const std::string why = relaunch(taken); !why.empty()) {
                    control->Refuse(request.id, "those options change the match's seats: " + why);
                  } else {
                    LuaPlus::LuaObject table;
                    table.AssignNewTable(state, 0, static_cast<unsigned>(pairs.size()));
                    for (const auto& [key, value] : pairs) {
                      lobbyPins[key] = LuaValueBytes(options[key.c_str()]);
                      table.SetString(key.c_str(), value.c_str());
                    }
                    net->RequestPins(lobbyPins);
                    // The other participants' lobby screens, in the host's name (lobby.lua takes GameOptions from the
                    // host alone). The host isn't sent one: a frame in its own uid would look like a new peer to it.
                    LuaPlus::LuaObject data;
                    data.AssignNewTable(state, 0, 2u);
                    data.SetString("Type", "GameOptions");
                    data.SetObject("Options", table);
                    moho::CMessage script(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData);
                    bool encoded = false;
                    {
                      moho::CMessageStream stream(script, moho::CMessageStream::Access::kReadWrite);
                      encoded = data.ToByteStream(stream);
                    }
                    std::size_t told = 0;
                    if (encoded) {
                      const auto* const bytes = reinterpret_cast<const std::uint8_t*>(script.mBuff.start_);
                      const std::vector<std::uint8_t> message(bytes, bytes + script.mBuff.Size());
                      for (const std::int32_t uid : signaller.InLobbyUids()) {
                        if (uid != signaller.Host()) {
                          net->QueueLobbyAs(uid, signaller.Host(), message);
                          ++told;
                        }
                      }
                    }
                    Say("The control service sets the game options: %s", request.options.c_str());
                    control->Reply(
                      request.id, "\"options\":" + std::to_string(pairs.size()) + ",\"told\":" + std::to_string(told)
                    );
                    controlEvent("options", "\"options\":" + scfa::server::JsonString(request.options));
                  }
                }
              } else if (request.op == "set_player") {
                // Plan WP17.2: a participant's team, faction and colours from the organiser: the match's launch, then
                // the lobby screens' slot (in the host's name, as `set_options`).
                const std::vector<std::pair<std::string, std::string>> pairs = OptionPairs(request.options);
                std::optional<LuaPlus::LuaObject> player = MatchPlayerOf(config, request.uid);
                std::vector<std::pair<std::string, int>> values;
                std::string bad;
                for (const auto& [key, text] : pairs) {
                  int value = 0;
                  const auto [last, error] = std::from_chars(text.data(), text.data() + text.size(), value);
                  if (key != "Team" && key != "Faction" && key != "PlayerColor" && key != "ArmyColor") {
                    bad = key + " isn't the organiser's to set here (Team, Faction, PlayerColor, ArmyColor)";
                  } else if (error != std::errc{} || last != text.data() + text.size() || value < 1 || value > 64) {
                    bad = key + " takes a whole number from 1 to 64";
                  } else {
                    values.emplace_back(key, value);
                    continue;
                  }
                  break;
                }
                if (netConfig.lobbyControl == scfa::server::ERoomControl::Player) {
                  control->Refuse(request.id, "a player-hosted lobby's slots are its host's");
                } else if (!player) {
                  control->Refuse(request.id, "no player of the match has uid " + std::to_string(request.uid));
                } else if (!bad.empty()) {
                  control->Refuse(request.id, bad);
                } else if (values.empty()) {
                  control->Refuse(request.id, "set_player needs a uid and options: Team=2,Faction=1");
                } else {
                  std::vector<std::pair<std::string, LuaPlus::LuaObject>> before;
                  for (const auto& [key, value] : values) {
                    before.emplace_back(key, (*player)[key.c_str()]);
                    player->SetInteger(key.c_str(), value);
                  }
                  if (const std::string why = relaunch({}); !why.empty()) {
                    for (const auto& [key, value] : before) {
                      if (value.IsNil()) {
                        player->SetNil(key.c_str());
                      } else {
                        player->SetObject(key.c_str(), value);
                      }
                    }
                    control->Refuse(request.id, "that changes the match's seats: " + why);
                  } else {
                    int slot = 0;
                    for (const scfa::server::CServerNet::SSeatState& seat : net->Seats()) {
                      if (seat.uid == request.uid) {
                        slot = seat.lobbySlot;
                      }
                    }
                    std::size_t told = 0;
                    if (slot > 0) {
                      LuaPlus::LuaObject table;
                      table.AssignNewTable(state, 0, static_cast<unsigned>(values.size()));
                      for (const auto& [key, value] : values) {
                        table.SetInteger(key.c_str(), value);
                      }
                      LuaPlus::LuaObject data;
                      data.AssignNewTable(state, 0, 3u);
                      data.SetString("Type", "PlayerOptions");
                      data.SetInteger("Slot", slot);
                      data.SetObject("Options", table);
                      moho::CMessage script(moho::EMatchLobbyMsg::LOBMSG_BroadcastScriptData);
                      bool encoded = false;
                      {
                        moho::CMessageStream stream(script, moho::CMessageStream::Access::kReadWrite);
                        encoded = data.ToByteStream(stream);
                      }
                      if (encoded) {
                        const auto* const bytes = reinterpret_cast<const std::uint8_t*>(script.mBuff.start_);
                        const std::vector<std::uint8_t> message(bytes, bytes + script.mBuff.Size());
                        for (const std::int32_t uid : signaller.InLobbyUids()) {
                          if (uid != signaller.Host()) {
                            net->QueueLobbyAs(uid, signaller.Host(), message);
                            ++told;
                          }
                        }
                      }
                    }
                    Say(
                      "The control service sets uid %d's %s (lobby slot %d)",
                      static_cast<int>(request.uid),
                      request.options.c_str(),
                      slot
                    );
                    control->Reply(
                      request.id,
                      "\"options\":" + std::to_string(values.size()) + ",\"slot\":" + std::to_string(slot) +
                        ",\"told\":" + std::to_string(told)
                    );
                    controlEvent(
                      "player",
                      "\"uid\":" + std::to_string(request.uid) + ",\"options\":" +
                        scfa::server::JsonString(request.options) + ",\"slot\":" + std::to_string(slot)
                    );
                  }
                }
              } else if (request.op == "force_start") {
                Say("The control service forces the start");
                gForceStartRequests = gForceStartRequests + 1;
                control->Reply(request.id, {});
              } else if (!controlCommon(request)) {
                control->Refuse(
                  request.id,
                  request.op == "pause" || request.op == "resume" || request.op == "end" ||
                      request.op == "substitute" || request.op == "extend_timeouts" || request.op == "armies"
                    ? "the game hasn't started"
                    : "unknown op " + request.op
                );
              }
            }
            controlNews();
          }
          // Plan WP17.2: who readied up or stood down in the lobby (kept for WP17.12's countdown).
          for (const auto& [uid, ready] : net->TakeReadyChanges()) {
            readyOf[uid] = ready;
            countdownRests = false;
            controlEvent("ready", "\"uid\":" + std::to_string(uid) + ",\"ready\":" + (ready ? "true" : "false"));
          }
          // Plan WP17.12: every player of the match in the lobby and ready starts the countdown; anyone leaving or
          // standing down before it ends stops it; at its end the match starts as the operator's force start does.
          if (startWhenReadySeconds > 0.0 && !launched && handoff.State() == EHandoff::Open && !countdownRests) {
            const std::vector<std::int32_t> inLobby = signaller.InLobbyUids();
            std::string waitingFor;
            for (const moho::SLaunchClient& client : roster.Remotes()) {
              if (client.uid == signaller.Host()) {
                continue; // as in FAF's lobby, the host has no Ready: it is the one who launches once the others are
              }
              const bool in = std::find(inLobby.begin(), inLobby.end(), client.uid) != inLobby.end();
              if (!in && seatsMayStayEmpty) {
                continue; // a player-hosted game starts with whoever came
              }
              const auto ready = readyOf.find(client.uid);
              if (!in || ready == readyOf.end() || !ready->second) {
                waitingFor = std::string(client.name.c_str()) + (in ? " isn't ready" : " isn't in the lobby");
                break;
              }
            }
            // At least two players, and MinPlayers of them where the seats may stay empty.
            const std::size_t least = seatsMayStayEmpty
              ? static_cast<std::size_t>(std::max(matchRules.minPlayers.value_or(2), 2))
              : std::size_t{2};
            if (waitingFor.empty() && (seatsMayStayEmpty ? inLobby.size() : roster.Remotes().size()) < least) {
              waitingFor = "fewer than " + std::to_string(least) + " players are in the lobby";
            }
            const bool everyoneReady = waitingFor.empty();
            if (everyoneReady && !countdownEnd) {
              countdownEnd = Clock::now() +
                std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(startWhenReadySeconds));
              Say("Lobby: every player is ready; the game starts in %.0f s", startWhenReadySeconds);
              controlEvent("countdown", "\"seconds\":" + std::to_string(static_cast<int>(startWhenReadySeconds)));
            } else if (!everyoneReady && countdownEnd) {
              countdownEnd.reset();
              Say("Lobby: the countdown stops: %s", waitingFor.c_str());
              controlEvent("countdown_cancelled", "\"reason\":" + scfa::server::JsonString(waitingFor));
            }
            if (countdownEnd && Clock::now() >= *countdownEnd) {
              Say("Lobby: the countdown ended; %s", startsOn());
              countdownEnd.reset();
              if (lobbyOnly) {
                launchAsItIs("ready");
              } else {
                controlEvent("launched", "\"by\":\"ready\"");
                launched = true;
              }
            }
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        net->CloseLobby();
        if (lobbyOnly && gStopSignal == 0) {
          const bool handedOver = handoff.State() == EHandoff::Sent;
          end.stoppedBy = handedOver ? "handed over" : everyoneLeftLobby ? "every player left" : "no launch in time";
          Say("Lobby: %s; this server is done", end.stoppedBy.c_str());
          controlEvent("ended", "\"reason\":" + scfa::server::JsonString(end.stoppedBy));
          WriteResult(resultPath, end);
          return kExitEnded;
        }
        // The lobby's time ran out short of players: no game (an operator's force start still starts it).
        if (
          const int in = static_cast<int>(signaller.InLobby());
          !launched && !everyoneLeftLobby && gStopSignal == 0 && matchRules.minPlayers && in < *matchRules.minPlayers
        ) {
          end.stoppedBy = "too few players";
          Say(
            "Lobby: the time to start ran out with %d of the %d players the game needs; no game",
            in,
            *matchRules.minPlayers
          );
          controlEvent("ended", "\"reason\":\"too few players\"");
          WriteResult(resultPath, end);
          return kExitEnded;
        }
        if (everyoneLeftLobby) {
          end.stoppedBy = "every player left";
          Say("Lobby: every player left before the game; no game");
          controlEvent("ended", "\"reason\":\"every player left\"");
          WriteResult(resultPath, end);
          return kExitEnded;
        }
        // A player-hosted game may start with seats left empty (the host's launch, the countdown, a force start or the
        // lobby's time running out with enough players): those seats are out of the game now, so it doesn't wait for
        // them until the join time runs out. Their armies are abandoned at the start, as a player who drops is.
        if (seatsMayStayEmpty && gStopSignal == 0) {
          const std::vector<std::int32_t> inLobby = signaller.InLobbyUids();
          const auto in = [&inLobby](const std::int32_t uid) {
            return std::ranges::find(inLobby, uid) != inLobby.end();
          };
          if (!seated) { // not the host's launch, which seats the game itself
            for (const std::int32_t uid : matchFacts.humans) {
              if (in(uid)) {
                playing.insert(uid);
              }
            }
            // On the map the host picked. When these players can't play there, on the match's, as without a pick.
            if (!playing.empty() && !scfa::server::SameMap(lobbyMap, matchFacts.scenario)) {
              if (const std::string why = seatGame(nullptr, playing); !why.empty()) {
                Say("Lobby: the map the host picked can't be played now: %s", why.c_str());
                changeMap(matchFacts);
              }
            }
            if (!seated && !playing.empty() && playing.size() < matchFacts.humans.size()) {
              if (const std::string why = seatGame(nullptr, playing); !why.empty()) {
                Say("Lobby: the game keeps every seat's army: %s", why.c_str());
              }
            }
          }
          for (const std::int32_t uid : matchFacts.humans) {
            const char* const why = in(uid) ? "not in the host's slots at launch" : "not in the lobby at launch";
            // Whoever left while the host's launch was taken is in `playing` and out of the lobby.
            if ((!playing.contains(uid) || !in(uid)) && net->RequestEject(uid, why)) {
              Say("Lobby: uid %d is out of the game: %s", uid, why);
            }
          }
        }
        Say(
          "Lobby closed: %d of %d participants in, %llu messages to the server",
          static_cast<int>(lastIn),
          static_cast<int>(roster.Remotes().size()),
          static_cast<unsigned long long>(toServer)
        );
      }
    } else if (!roster.Remotes().empty()) {
      Say("%d seats stay empty: this server isn't listening (--listen)", static_cast<int>(roster.Remotes().size()));
    }
    std::unique_ptr<scfa::server::CObserverListener> observers;  // plan WP13.1, with the replay below
    std::unique_ptr<scfa::server::CLiveReplaySender> liveReplay; // plan WP15.3, likewise
    const auto sayNetNews = [&net, &observers, &liveReplay] {
      if (net) {
        for (const std::string& line : net->TakeNews()) {
          Say("%s", line.c_str());
        }
      }
      if (observers) {
        for (const std::string& line : observers->TakeNews()) {
          Say("%s", line.c_str());
        }
      }
      if (liveReplay) {
        for (const std::string& line : liveReplay->TakeNews()) {
          Say("%s", line.c_str());
        }
      }
    };

    Say("Loading the map");
    if (hostWindow) {
      hostWindow->GameLaunched();
    }
    // Added in our engine implementation (issue #779): a sim-speed probe gives up its sim before this game's loads.
    if (moho::gStopBackgroundSim != nullptr) {
      moho::gStopBackgroundSim();
    }
    const Clock::time_point loadStart = Clock::now();
    moho::SWldGameData gameData{};
    if (auto loaded = scfa::headless::LoadSessionScenario(*sessionInfo, gameData); !loaded) {
      end.error = loaded.error();
      Say("Can't host: %s", end.error.c_str());
      WriteResult(resultPath, end);
      return kExitBadInput;
    }
    // `WLD_DoLoading`: the game version (and with it the engine patches) is fixed before the replay
    // names it and before the driver creates the sim.
    moho::SCFA_BeginSession(*sessionInfo);
    // Plan WP15.1: a match for one FAF release is played on that release's game data, or not at all. The players' data
    // is the content check's (WP2.6).
    if (matchRules.gameVersion && *matchRules.gameVersion != moho::SCFA_GetSessionGameVersion()) {
      end.error = "the match is for FAF game version " + std::to_string(*matchRules.gameVersion) +
        ", and this server's game data is version " + std::to_string(moho::SCFA_GetSessionGameVersion());
      Say("Can't host: %s", end.error.c_str());
      WriteResult(resultPath, end);
      return kExitBadInput;
    }
    // Plan WPR.32: each player's Lua `Sync` is routed by a table validated per FAF version (remote/SyncRouting.h); on
    // another version a new key would reach observers only, and the players' UI would miss it without a sign.
    // `--sync-policy <file>`: a policy file (scfa_replays sync-rules) instead of the compiled table; it is for
    // the one FAF version it names.
    if (
      fa::vector<fa::string> policyArgs; moho::CFG_GetArgOption("--sync-policy", 1, &policyArgs) && !policyArgs.empty()
    ) {
      if (auto used = scfa::remote::UseSyncPolicyFile(policyArgs[0].c_str()); !used) {
        end.error = "the Sync routing policy can't be used: " + used.error();
        Say("Can't host: %s", end.error.c_str());
        WriteResult(resultPath, end);
        return kExitBadInput;
      }
      Say(
        "Sync routing policy %s: %zu keys, FAF game version %s",
        policyArgs[0].c_str(),
        scfa::remote::SyncKeyRoutes().size(),
        scfa::remote::SyncPolicyGameVersionsText().c_str()
      );
    }
    if (
      const int dataVersion = moho::SCFA_GetSessionGameVersion(); !scfa::remote::ActiveSyncPolicyCovers(dataVersion)
    ) {
      if (!moho::CFG_GetArgOption("--unvalidated-policy", 0, nullptr)) {
        end.error = "the game data is FAF game version " + std::to_string(dataVersion) +
          ", and the Sync routing policy is validated on " + scfa::remote::SyncPolicyGameVersionsText() +
          " only (plan WPR.5); --unvalidated-policy hosts anyway";
        Say("Can't host: %s", end.error.c_str());
        WriteResult(resultPath, end);
        return kExitBadInput;
      }
      Say(
        "Hosting on FAF game version %d, which the Sync routing policy is not validated on (%s): keys new since then "
        "reach observers only",
        dataVersion,
        scfa::remote::SyncPolicyGameVersionsText().c_str()
      );
    }

    std::unique_ptr<LuaPlus::LuaState> sessionState(gameData.mState);
    std::unique_ptr<moho::RRuleGameRules> rules(gameData.mGameRules);
    std::unique_ptr<moho::CWldMap> wldMap(gameData.mWldMap);
    gameData = moho::SWldGameData{};
    moho::STIMap* const launchMap =
      scfa::headless::CompleteSessionLaunchInfo(*sessionInfo, *rules, *wldMap, *sessionState);
    const moho::math::AxisAlignedBox3f mapBounds = launchMap->GetBounds3D();
    const float mapSizeX = mapBounds.Max.x - mapBounds.Min.x;
    const float mapSizeZ = mapBounds.Max.z - mapBounds.Min.z;

    // The sim's sounds go to the players (the views' sounds lane): its sound manager is made without audio here.
    moho::sSimSoundsForClients = true;
    // Each player's view, before the driver: the sync walk's observer sees the sim from its first beat.
    const scfa::remote::wire::SContentTables contentTables = scfa::remote::BuildContentTables(*rules);
    std::unique_ptr<scfa::server::CServerViews> views;
    std::map<std::size_t, std::int32_t> armyUids;                 // each player's army
    std::set<std::size_t> defeatedArmies;                         // plan WP13.7: defeats seen
    std::set<std::size_t> focusFreed;                             // plan WP11.1: defeated players free to focus
    std::vector<std::pair<double, std::int32_t>> defeatedLeaving; // and when each such player goes
    std::vector<std::pair<double, std::int32_t>> defeatedScored;  // issue #190: sent their score, going after a second
    std::vector<std::pair<double, std::int32_t>> endedScored;     // players who ended their game, likewise
    if (net) {
      // Plan WP2.6, WP1.4: what each player's report is compared with: the server's own rules, before any player has
      // the launch to load them from.
      scfa::remote::SContentReport content;
      content.blueprints = contentTables.Hash();
      const fa::string& gameMods = sessionInfo->mLaunchInfo->mGameMods; // the Lua byte form: NULs inside
      content.mods =
        scfa::remote::HashModUids(scfa::remote::ReadModUids(std::string(gameMods.c_str(), gameMods.size())));
      net->SetContentCheck(contentCheck, content);
      static constexpr const char* kModes[] = {"not compared", "warned of", "refused"};
      Say(
        "Content: blueprints %016llx, mods %016llx; a player whose content differs is %s",
        static_cast<unsigned long long>(content.blueprints),
        static_cast<unsigned long long>(content.mods),
        kModes[static_cast<int>(contentCheck)]
      );
    }
    if (net && !roster.Remotes().empty()) {
      // Plan WPR.55: every client's launch comes from here; a game too large for one message is refused at start.
      const std::vector<std::uint8_t> launchInfo = scfa::server::MakeLaunchInfo(config);
      if (launchInfo.empty()) {
        end.error = "the match's configuration doesn't fit one launch message";
        Say("Can't host: %s", end.error.c_str());
        WriteResult(resultPath, end);
        return kExitBadInput;
      }
      // The tables by name, so a client whose game data differs reads the views' blueprints and meshes by them.
      const std::vector<std::uint8_t> contentNames = scfa::remote::EncodeContentNames(contentTables);
      std::map<std::size_t, std::int32_t> viewPlayers;
      const auto& armies = sessionInfo->mLaunchInfo->mArmyLaunchInfo;
      // As each army decides it (CArmyImpl): fog unless the game option
      // FogOfWar is "none".
      const LuaPlus::LuaObject fogOption = config["GameOptions"]["FogOfWar"];
      const bool fogOfWar = !(fogOption.IsString() && std::strcmp(fogOption.GetString(), "none") == 0);
      // The host of a lobby turns cheats on; whether players' Lua may run here is the operator's to say, as for mods.
      const scfa::remote::ESeatCheats cheats = !sessionInfo->mLaunchInfo->mCheatsEnabled
        ? scfa::remote::ESeatCheats::Off
        : moho::CFG_GetArgOption("--allow-sim-mods", 0, nullptr) ? scfa::remote::ESeatCheats::WithLua
                                                                 : scfa::remote::ESeatCheats::Units;
      net->Intake().SetCheats(cheats);
      for (const moho::SLaunchClient& client : roster.Remotes()) {
        if (const auto seat = pauseSeats.find(client.commandSource); seat != pauseSeats.end()) {
          seat->second->SetCheats(cheats);
        }
        std::int32_t playerArmy = -1;
        for (std::size_t army = 0; army < armies.size(); ++army) {
          if (armies[army].mUnitSources.Contains(client.commandSource)) {
            viewPlayers[army] = client.uid;
            playerArmy = static_cast<std::int32_t>(army);
            break;
          }
        }
        net->QueueView(client.uid, launchInfo);
        net->QueueView(client.uid, contentNames);
        net->QueueView(
          client.uid, scfa::server::MakeGameInfo(mapSizeX, mapSizeZ, playerArmy, client.commandSource, fogOfWar)
        );
        net->SetFocusRule(client.uid, playerArmy); // plan WP11.1: their SetFocusArmy keeps them on it
      }
      armyUids = viewPlayers;
      // Plan WP6.9: `--view-audit` is `srv_ViewAudit 1`: the views check what they send each player against the
      // rules for that player's view, and log what breaks them (remote/ViewAudit.h).
      if (moho::CFG_GetArgOption("--view-audit", 0, nullptr)) {
        scfa::remote::SetViewAuditSwitch(true);
        Say("View audit: on (--view-audit)");
      }
      views = std::make_unique<scfa::server::CServerViews>(
        contentTables,
        *rules,
        mapSizeX,
        mapSizeZ,
        *net,
        std::move(viewPlayers),
        static_cast<unsigned int>(std::max(viewThreads, 1)),
        teamViews
      );
      if (teamViews && !disconnectDefeated) {
        views->EnableObserverViews(); // plan WP13.6
      }
      if (std::string statsEvery; ReadOption("--stats-every", statsEvery)) {
        views->SetStatsEveryBeats(static_cast<std::uint32_t>(std::max(1, std::atoi(statsEvery.c_str()))));
      }
      views->SetPauseBook(pauseBook);
      // Plan WP8.2: each view's pose lane within a budget, the units nearest its player's cameras first.
      if (std::string poseBudget; ReadOption("--pose-budget-kbps", poseBudget)) {
        const int kbps = std::max(0, std::atoi(poseBudget.c_str()));
        views->SetPoseBudget(static_cast<std::size_t>(kbps) * 1024u / 10u); // a beat is a tenth of a second at speed 0
        Say(
          "Poses: within %d KB/s a view (%zu bytes a beat), nearest the player's cameras first",
          kbps,
          views->PoseBudget()
        );
      }
      {
        std::map<std::int32_t, std::size_t> uidArmies;
        for (const auto& [army, uid] : armyUids) {
          uidArmies[uid] = army;
        }
        scfa::server::CServerViews* const cameraViews = views.get();
        net->SetCameraSink(
          [cameraViews, uidArmies](const std::int32_t uid, const std::vector<scfa::remote::SCameraReport>& cameras) {
          if (const auto found = uidArmies.find(uid); found != uidArmies.end()) {
            cameraViews->SetCameras(found->second, cameras);
          }
        }
        );
      }
      // Plan WP9.1 step 3: the sim's effect operations go in every player's view as its effects lane; plan WP9.2: each
      // view gets those its client can place, or with `--effect-ops-all` every op (to compare).
      if (!moho::CFG_GetArgOption("--no-effect-ops", 0, nullptr)) {
        const bool all = moho::CFG_GetArgOption("--effect-ops-all", 0, nullptr);
        views->EnableEffectOps(!all);
        Say(
          "Effects lane: %s",
          all ? "every op to every player (--effect-ops-all)" : "routed to the players who can place them"
        );
      }
      // Plan WP5.14: each player's view carries the command records of their army's units (queues, rally points,
      // enhancement queues), as their lockstep client's beat would.
      if (!moho::CFG_GetArgOption("--no-command-records", 0, nullptr)) {
        views->EnableCommandRecords();
        Say("Command records lane: each player gets their army's units' command records");
      }
      views->Install();
      Say(
        "Views: %s",
        teamViews          ? (teamsLocked ? "one per team, and each player's own units"
                                          : "one per team (--team-views), with teams unlocked")
          : perPlayerViews ? "one per player (--per-player-views)"
                           : "one per player, as teams aren't locked (TeamLock)"
      );
    }
    sessionInfo->mLaunchInfo->mCommandSources.mOriginalSource = -1;

    // Issue #577: a game restored from a multiplayer save (`--restore`, or the host's lobby naming a save with
    // `--restore-folder`); its replay starts with the saved game's (issue #608).
    std::string restoreGiven;
    std::string restoreFolder;
    const bool restoring = ReadOption("--restore", restoreGiven) ||
      (ReadOption("--restore-folder", restoreFolder) && config["GameOptions"].IsTable() &&
       config["GameOptions"]["ScfaRestoreSave"].IsString());
    std::string recoverSave;
    moho::SSimKeyframeHeader recoverKeyframe{};
    if (recovering) {
      if (restoring) {
        end.error = "--recover goes on from the game's own autosave, so it takes no --restore";
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      for (const std::filesystem::path& candidate :
           scfa::server::AutosavesNewestFirst(moho::PathFromUtf8(recoverDir) / "autosave")) {
        std::shared_ptr<std::FILE> game;
        std::string why;
        const std::string candidateText = moho::PathToUtf8(candidate);
        if (moho::SESSIONSAVE_OpenGame(candidateText, game, recoverKeyframe, why)) {
          recoverSave = candidateText;
          break;
        }
        Say("The autosave %s doesn't open: %s", candidateText.c_str(), why.c_str());
      }
      if (recoverSave.empty()) {
        end.error = "--recover: no autosave in " + recoverDir +
          "/autosave opens (the game ran without --autosave-beats, or stopped before its first)";
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
    }
    // Issue #608: a restored game is recorded too; its replay starts with the saved game's (SESSIONSAVE_BeginRecording
    // below), so it plays from the start of the game.
    const std::string replayPath = outDir + "/game.scfareplay";
    std::unique_ptr<scfa::Stream> replay =
      moho::VCR_OpenLinkStreamURI(replayPath.c_str(), moho::ELinkStreamMode::Write);
    if (replay == nullptr) {
      end.error = "cannot write " + replayPath;
      Say("Can't host: %s", end.error.c_str());
      return kExitBadInput;
    }
    // Plan WP13.1, WP15.3: with observers or a live replay, the replay goes through a tee into a log they're both
    // served from, header included, each byte the spectators' delay late.
    const double spectatorDelay =
      scfa::server::SpectatorDelaySeconds(config["GameOptions"], matchRules.observerDelaySeconds);
    if (net) {
      const double wait = reconnectGiven
        ? netConfig.reconnectSeconds
        : scfa::server::RejoinWaitSeconds(config["GameOptions"], matchRules.reconnectSeconds);
      net->SetReconnectSeconds(wait);
      Say("A player may be away for %.0f s in all", wait);
    }
    std::string observeText;
    std::string liveText;
    const bool observeGiven = ReadOption("--observe", observeText);
    const bool liveGiven = ReadOption("--live-replay", liveText);
    std::shared_ptr<scfa::server::CReplayLog> replayLog;
    if (observeGiven || liveGiven) {
      replayLog = std::make_shared<scfa::server::CReplayLog>();
      replay = std::make_unique<scfa::server::CReplayTee>(std::move(replay), replayLog, &ControlNowUs);
    }
    if (liveGiven) {
      if (
        const std::optional<scfa::server::SLauncherLinkAddress> to = scfa::server::ParseLauncherLinkAddress(liveText);
        !to
      ) {
        end.error = "--live-replay takes gpgnet://host[:port]/path, not " + liveText;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      } else {
        liveReplay = std::make_unique<scfa::server::CLiveReplaySender>(replayLog, &ControlNowUs, spectatorDelay, *to);
        if (liveReplay->Start()) {
          Say(
            "Live replay to %s:%d%s, %.0f s behind the game",
            to->host.c_str(),
            static_cast<int>(to->port),
            to->path.c_str(),
            spectatorDelay
          );
        }
      }
    }
    if (observeGiven) {
      text = observeText;
      scfa::remote::net::SEndpoint observeAt;
      std::vector<std::string> tokens;
      std::vector<std::string> referees; // plan WP13.2
      if (!scfa::remote::net::ParseEndpoint(text, observeAt)) {
        end.error = "--observe takes <ip:port>, not " + text;
      } else if (
        auto read = ReadMatchObservers(state, tokens).and_then([&] {
        return ReadMatchObservers(state, referees, "MatchReferees");
      });
        !read
      ) {
        end.error = read.error();
      } else {
        observers = std::make_unique<scfa::server::CObserverListener>(replayLog, &ControlNowUs, spectatorDelay);
        if (control) {
          observers->HoldUnknownTokens(); // plan WP17.9: the organiser approves on the web
        }
        for (std::string& token : tokens) {
          observers->AllowToken(std::move(token));
        }
        for (const std::string& token : referees) {
          observers->AllowReferee(token);
        }
        if (auto started = observers->Start(observeAt); !started) {
          end.error = started.error();
        } else {
          Say(
            "Observers on %s: %d tokens, %.0f s behind the game; %d referees, no delay",
            observeAt.Text().c_str(),
            static_cast<int>(tokens.size()),
            spectatorDelay,
            static_cast<int>(referees.size())
          );
        }
      }
      if (!end.error.empty()) {
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
    }
    // Issue #196: outlives the driver, whose seats' beat hooks call it.
    std::unique_ptr<scfa::server::CRecoveryFeed> recoveryFeed;
    if (replay && recovering) {
      // The game's replay goes on in this one: its header has to be the one this match writes (the same match and
      // build), and it keeps the old replay up to the save's beat; the beats after are played again below and
      // recorded as they go.
      scfa::MemBufferStream header{4096u};
      moho::VCR_WriteReplayHeader(header, *sessionInfo);
      const std::size_t headerBytes = header.GetLength();
      const scfa::MemBuffer<const char> written = header.GetConstBuffer();
      if (
        recoverReplay.size() < headerBytes ||
        !std::equal(written.data(), written.data() + headerBytes, reinterpret_cast<const char*>(recoverReplay.data()))
      ) {
        end.error = "--recover: the replay in " + recoverDir +
          " is of another game: its start isn't what this match and build write (another match file, other "
          "seats or another build)";
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      std::vector<std::uint32_t> seatSources;
      for (const auto& [source, seat] : pauseSeats) {
        seatSources.push_back(source);
      }
      auto parsed = scfa::server::CRecoveryFeed::Parse(
        recoverReplay.data() + headerBytes,
        recoverReplay.size() - headerBytes,
        static_cast<std::int32_t>(recoverKeyframe.beat) - 1,
        seatSources,
        static_cast<std::int32_t>(sessionInfo->mSourceId)
      );
      if (!parsed) {
        end.error = "--recover: " + parsed.error();
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      recoveryFeed = std::move(*parsed);
      const std::size_t keep = headerBytes + recoveryFeed->ResumeOffset();
      replay->Write(reinterpret_cast<const char*>(recoverReplay.data()), keep);
      std::string why;
      if (!moho::SESSIONSAVE_Arm(recoverSave, {}, why)) {
        end.error = "--recover: " + why;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      moho::SESSIONSAVE_PrepareRestore(*sessionInfo);
      scfa::server::CRecoveryFeed* const feed = recoveryFeed.get();
      for (const auto& [source, seat] : pauseSeats) {
        seat->SetHoldLive(true);
        seat->SetBeatHook([feed](scfa::remote::CServerClient& beatSeat, const std::int32_t beat) {
          feed->Deliver(beatSeat, beat);
        });
      }
      Say(
        "Recovering the game in %s from its autosave at beat %u, then %d recorded beats (%zu commands, %zu server "
        "pauses and resumes) as fast as the sim runs",
        recoverDir.c_str(),
        recoverKeyframe.beat,
        recoveryFeed->BeatsToPlay(),
        recoveryFeed->OpCount(),
        recoveryFeed->ServerOpCount()
      );
    }

    // Issue #577: `--restore <file.scfamp>` starts the sim from a multiplayer save instead of a new game. Every saved
    // player has to sit in their saved seat, as the match file names them (SESSIONSAVE_PrepareRestore stops otherwise).
    std::string restorePath;
    if (ReadOption("--restore", restorePath)) {
      std::string why;
      if (!moho::SESSIONSAVE_Arm(restorePath, {}, why)) {
        end.error = "--restore: " + why;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      if (!moho::SESSIONSAVE_TryPrepareRestore(*sessionInfo, why)) {
        end.error = "--restore: " + why;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      Say("Restoring the multiplayer save %s", restorePath.c_str());
    } else if (
      std::string folder; ReadOption("--restore-folder", folder) && config["GameOptions"].IsTable() &&
      config["GameOptions"]["ScfaRestoreSave"].IsString()
    ) {
      // A game hosted on a player's PC: the host's lobby restores one of the host's saves (restore.lua puts its id in
      // the game options), and this server runs beside the host's game, so it reads the save from the host's folder.
      const std::string id = config["GameOptions"]["ScfaRestoreSave"].GetString();
      restorePath = moho::SESSIONSAVE_FindSave(folder, id);
      std::string why = "it isn't in " + folder;
      if (restorePath.empty() || !moho::SESSIONSAVE_ArmAsSeated(restorePath, why)) {
        end.error = "the host's multiplayer save " + id + ": " + why;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      if (!moho::SESSIONSAVE_TryPrepareRestore(*sessionInfo, why)) {
        end.error = "the host's multiplayer save " + id + ": " + why;
        Say("Can't host: %s", end.error.c_str());
        return kExitBadInput;
      }
      Say("Restoring the host's multiplayer save %s", restorePath.c_str());
    }

    // Issue #608: the replay header, or a restored game's saved replay so far; the recording keeps a copy that this
    // server's vote saves take. A game (issue #196) has written its own above.
    if (replay && !recovering) {
      replay = moho::SESSIONSAVE_BeginRecording(std::move(replay), *sessionInfo, true);
      if (replay == nullptr) {
        if (replayLog) {
          end.error = "the multiplayer save has no replay of the game so far, so this game has no observers or "
                      "live replay: they watch its replay";
          Say("Can't host: %s", end.error.c_str());
          return kExitBadInput;
        }
        Say("No replay: the multiplayer save has no replay of the game so far");
      }
    }

    // The issue thread only keeps `net_Lag` of beats ready past the last one taken, so what sets the
    // game's pace is when beats are taken: a client's frames, or this program's loop below.
    moho::sim_LocalLead = 0;
    moho::net_Lag = leadMs;
    moho::net_LagAuto = 0; // the lead is this program's pacing, not an order delay to adapt
    moho::SIM_SetSessionPacing(moho::ESimSessionPacing::Local);
    moho::SIM_SetIssueWhilePaused(true);
    moho::IClientManager* const clientManager = sessionInfo->mClientManager;
    sessionInfo->mClientManager = nullptr;
    std::unique_ptr<moho::ISTIDriver> driver(
      moho::SIM_CreateDriver(
        static_cast<moho::CClientManagerImpl*>(clientManager),
        replay.release(),
        sessionInfo->mLaunchInfo,
        sessionInfo->mSourceId
      )
    );
    auto* const simDriver = static_cast<moho::CSimDriver*>(driver.get());
    // Ahead of the driver going away, on every way out: the network's thread touches its seats.
    struct SStopNet
    {
      scfa::server::CServerNet* net;
      ~SStopNet()
      {
        if (net != nullptr) {
          net->Stop();
        }
      }
    } const stopNet{net.get()};
    Say("Map loaded in %.1f s", SecondsSince(loadStart));

    // Issue #577: the server saves its own game (a multiplayer save, .scfamp) into --out, at a beat: `--save-at-beat N`
    // or the control API's `save`. Each saved player is a seat of the match, connected or not.
    const std::shared_ptr<moho::LaunchInfoBase> saveLaunch = moho::SESSIONSAVE_LaunchToKeep(sessionInfo->mLaunchInfo);
    const std::string saveMap = sessionInfo->mMapName.c_str();
    // The players' save vote (`ESeatMessage::SaveVote`); shared with a save's callback, which the driver may still run
    // while it stops.
    const auto saveVote = std::make_shared<scfa::server::CServerSaveVote>();
    // Issue #196: `--autosave-beats N` saves the game every N beats into <out>/autosave and keeps the newest
    // kAutosavesKept, so a game whose server stops unexpectedly can go on from the newest (`--recover`).
    std::int32_t autosaveBeats = 0;
    if (std::string text; ReadOption("--autosave-beats", text)) {
      autosaveBeats = std::max(0, std::atoi(text.c_str()));
    }
    const std::string autosaveDir = outDir + "/autosave";
    const auto autosaving = std::make_shared<std::atomic<bool>>(false); // one autosave at a time
    std::int32_t nextAutosave = autosaveBeats;
    const auto serverSave =
      [&](const std::int32_t beat, std::string& why, const bool voted, const bool autosave = false) {
      moho::SMultiplayerSaveInfo info;
      std::random_device random;
      for (std::uint8_t& byte : info.saveId) {
        byte = static_cast<std::uint8_t>(random());
      }
      info.unixTime = static_cast<std::int64_t>(std::time(nullptr));
      info.map = saveMap;
      info.sessionName = saveMap;
      info.localPlayer = "server";
      const auto& sources = saveLaunch->mCommandSources.mSrcs;
      for (std::size_t source = 0; source < sources.size(); ++source) {
        moho::SMultiplayerSavePlayer player;
        player.name = sources[source].mName.c_str();
        player.sourceIndex = static_cast<std::int32_t>(source);
        player.connected = true;
        player.army = -1;
        for (std::size_t army = 0; army < end.players.size(); ++army) {
          if (end.players[army].human && end.players[army].name == player.name) {
            player.ownerId = end.players[army].uid;
            player.army = static_cast<std::int32_t>(army);
          }
        }
        info.players.push_back(std::move(player));
      }
      return moho::SESSIONSAVE_RequestSave(
        *simDriver,
        moho::SESSIONSAVE_LaunchHeader(saveLaunch, saveMap),
        std::move(info),
        beat,
        autosave ? autosaveDir : outDir,
        [saveVote, voted, autosave, autosaving, autosaveDir](const bool ok, const std::string& pathOrWhy) {
        if (autosave) {
          if (ok) {
            scfa::server::KeepNewestAutosaves(moho::PathFromUtf8(autosaveDir), scfa::server::kAutosavesKept);
          } else {
            Say("The autosave failed: %s", pathOrWhy.c_str());
          }
          autosaving->store(false);
          return;
        }
        if (ok) {
          Say("Game saved: %s", pathOrWhy.c_str());
        } else {
          Say("The save failed: %s", pathOrWhy.c_str());
        }
        if (voted) {
          saveVote->Saved(ok, ok ? moho::PathToUtf8(moho::PathFromUtf8(pathOrWhy).filename()) : pathOrWhy);
        }
      },
        &why
      );
    };
    std::int32_t saveAtBeat = -1;
    if (std::string text; ReadOption("--save-at-beat", text)) {
      saveAtBeat = std::atoi(text.c_str());
    }

    const Clock::time_point playStart = Clock::now();
    const HANDLE syncAvailable = driver->GetSyncDataAvailableEvent();
    scfa::server::CSpeedWatch speedWatch(warnBeatMs);
    bool started = false;
    bool ready = false;
    bool stopped = false;
    bool stalled = false;
    // Issue #538: the organiser's end, sent to the players in the next beat's `Sync` (`CServerViews::EndGame`); the
    // game stops once that beat is out, or after kOrganiserEndSeconds without it.
    struct SOrganiserEnd
    {
      double at = 0.0;
      std::vector<std::pair<std::size_t, std::string>> results; // army index from 0, outcome
    };
    std::optional<SOrganiserEnd> organiserEnd;
    constexpr double kOrganiserEndSeconds = 5.0;
    int statusBeats = 0;
    std::uint64_t statusNetBytes = 0;
    double nextBeatAt = 0.0;
    bool recoveryDone = false; // issue #196
    std::array<std::pair<double, int>, 10> beatHistory{};
    std::size_t beatSamples = 0;
    double lastSample = 0.0;
    double lastStatus = 0.0;
    double lastBeatAt = 0.0;
    std::int32_t pausedBy = -1;
    scfa::server::CArmyBoard armyBoard; // plan WP17.15: each army's state for `armies`
    const auto boardPlayers = [&end]() {
      auto players = end.players | std::views::transform([&](const SMatchPlayer& player) {
        return scfa::server::CArmyBoard::SPlayer{player.name, player.team, player.human, player.uid, player.result};
      }) |
        std::ranges::to<std::vector<scfa::server::CArmyBoard::SPlayer>>();
      return players;
    };
    // The operator's (SIGUSR1, control API) pause or resume asked of the driver, until the game is so: a beat or more.
    std::optional<bool> operatorPauseWanted;
    int pauseRequestsDone = 0;
    // `--away-pause-seconds`: the game waits for a player who lost the connection, from a budget each has for the game.
    const auto serverSource = static_cast<std::int32_t>(sessionInfo->mSourceId);
    std::map<std::int32_t, double> awayBudget; // by uid: seconds of pause left
    std::map<std::int32_t, bool> away;         // by uid, while away
    std::map<std::int32_t, std::string> seatNames;
    for (const moho::SLaunchClient& client : roster.Remotes()) {
      seatNames[client.uid] = client.name.c_str();
    }
    bool awayPending = false; // someone went away and the game hasn't waited for them yet
    bool awayPausing = false; // the game is paused (or about to be) for whoever is away
    bool awayPauseSeen = false;
    double awayCharged = 0.0;

    // Plan WP10.7: the speed the game runs at: the one requested, held to the slowest playing seat's sim-speed limit,
    // as lockstep's `CClientManagerImpl::GetSimRate` holds it to the slowest client's.
    std::int32_t speedHolder = 0;
    scfa::server::CLinkSpeedGovernor linkSpeeds; // plan WP10.7 step 2: links that fall behind hold the game too
    int pacedNow = 0;
    const auto pacedSpeed = [&net, &linkSpeeds](const int requested) {
      int paced = requested;
      if (net) {
        if (const auto slowest = net->SlowestSpeedLimit(); slowest && slowest->first < paced) {
          paced = slowest->first;
        }
        if (const auto link = linkSpeeds.Slowest(); link && link->first < paced) {
          paced = link->first;
        }
      }
      return std::clamp(paced, scfa::remote::kMinSpeedLimit, std::max(requested, scfa::remote::kMinSpeedLimit));
    };
    const auto watchSpeed = [&](const double elapsed) {
      moho::CClientManagerImpl* const manager = driver->GetClientManager();
      if (manager == nullptr) {
        return;
      }
      const float gameRate = moho::SIM_GetMeasuredGameRate();
      const float beatMs = gameRate > 0.0f ? scfa::server::kSpeedZeroBeatMs / gameRate : 0.0f;
      const int asked = manager->GetSimRateRequested();
      // Plan WP10.7 step 2: each seat's link, how far behind it is at the speed the game runs at now.
      std::vector<scfa::server::CServerNet::SSeatState> seatStates;
      const auto nameOf = [&seatStates](const std::int32_t uid) {
        for (const scfa::server::CServerNet::SSeatState& seat : seatStates) {
          if (seat.uid == uid) {
            return seat.name;
          }
        }
        return "uid " + std::to_string(uid);
      };
      if (net) {
        seatStates = net->Seats();
        std::vector<scfa::server::SLinkSample> samples;
        samples.reserve(seatStates.size());
        for (const scfa::server::CServerNet::SSeatState& seat : seatStates) {
          // Plan WP3.8: a lost seat (its channel timed out, the reconnect window running) holds nothing, as a gone one.
          samples.push_back(
            scfa::server::SLinkSample{seat.uid, seat.behindSeconds, seat.gone || seat.lost, seat.silentSeconds}
          );
        }
        for (const scfa::server::SLinkNews& change : linkSpeeds.Update(elapsed, pacedNow, asked, samples)) {
          if (change.stallChanged) {
            // The link's own numbers with each line: whether its datagrams still go, come back acked, are counted
            // lost, and whether anything comes from the player at all.
            std::string link;
            for (const scfa::server::CServerNet::SSeatState& seat : seatStates) {
              if (seat.uid == change.uid) {
                char text[200];
                std::snprintf(
                  text,
                  sizeof(text),
                  "ping %s, %llu KB unconfirmed; datagrams to them %llu sent, %llu acked, %llu lost; %llu from them",
                  (seat.pingMs ? std::to_string(*seat.pingMs) + " ms" : std::string("not measured")).c_str(),
                  static_cast<unsigned long long>(seat.backlogBytes / 1024u),
                  static_cast<unsigned long long>(seat.datagramsSent),
                  static_cast<unsigned long long>(seat.datagramsAcked),
                  static_cast<unsigned long long>(seat.datagramsLost),
                  static_cast<unsigned long long>(seat.datagramsReceived)
                );
                link = text;
              }
            }
            if (change.stalled) {
              Say(
                "%s's link is stalled: it confirmed nothing for a window and is %.1f s behind; the game doesn't slow "
                "for it (%s)",
                nameOf(change.uid).c_str(),
                change.behindSeconds,
                link.c_str()
              );
            } else {
              Say(
                "%s's link moves again, %.1f s behind (%s)",
                nameOf(change.uid).c_str(),
                change.behindSeconds,
                link.c_str()
              );
            }
          } else if (change.limit) {
            Say(
              "%s's link is %.1f s behind: it holds the game at %+d at most",
              nameOf(change.uid).c_str(),
              change.behindSeconds,
              *change.limit
            );
          } else {
            Say("%s's link keeps up again: it no longer holds the game", nameOf(change.uid).c_str());
          }
        }
      }
      const int requested = pacedSpeed(asked);
      pacedNow = requested;
      // Plan WP10.7: who holds the game back (a player's game, step 0, or their link, step 2), when it changes.
      const auto slowest = net ? net->SlowestSpeedLimit() : std::nullopt;
      const auto link = net ? linkSpeeds.Slowest() : std::nullopt;
      const bool byLink = link && link->first < asked && (!slowest || link->first < slowest->first);
      const std::int32_t holder = byLink ? link->second : (slowest && slowest->first < asked ? slowest->second : 0);
      if (holder != speedHolder) {
        speedHolder = holder;
        if (holder != 0) {
          Say(
            "Game speed held at %+d by %s's %s (requested %+d)",
            requested,
            nameOf(holder).c_str(),
            byLink ? "link" : "game",
            asked
          );
        } else {
          Say("Game speed no longer held by a player (requested %+d)", asked);
        }
      }
      if (views) {
        views->SetFrameSimRate(requested); // #178: the players' clients pace their display by it
      }
      // What the game really did over the last seconds: a median beat time doesn't show spikes.
      int speed = requested;
      std::pair<double, int>& oldest = beatHistory[beatSamples % beatHistory.size()];
      if (beatSamples >= beatHistory.size() && elapsed > oldest.first) {
        speed =
          std::min(requested, scfa::server::SpeedOfBeatRate((end.beats - oldest.second) / (elapsed - oldest.first)));
      }
      oldest = {elapsed, end.beats};
      ++beatSamples;

      const scfa::server::SSpeedNews news = speedWatch.Update(
        scfa::server::SSpeedSample{elapsed, asked, speed, beatMs}
      ); // what was asked; a hold is said above
      if (news.requestChanged) {
        Say("Game speed requested: %+d (was %+d)", requested, news.requestedBefore);
      }
      if (news.speedChanged) {
        Say("Sim speed %+d (was %+d, requested %+d), a beat takes %.0f ms", speed, news.speedBefore, asked, beatMs);
      }
      if (news.slowStarted) {
        Say(
          "WARNING: the sim is close to speed -1: a beat takes %.0f ms, -1 starts at %.0f ms",
          beatMs,
          scfa::server::kSpeedZeroBeatMs
        );
      }
      if (news.slowEnded) {
        Say("The sim is clear of speed -1 again: a beat takes %.0f ms", beatMs);
      }

      if (statusSeconds > 0.0 && elapsed - lastStatus >= statusSeconds) {
        const double beatsPerSecond = (end.beats - statusBeats) / (elapsed - lastStatus);
        const std::uint64_t netBytes = net ? net->BytesSent() : 0u;
        // Plan WP10.7: the player whose link is furthest behind, when anyone is more than a second behind.
        std::string behind;
        if (net) {
          const scfa::server::CServerNet::SSeatState* worst = nullptr;
          const std::vector<scfa::server::CServerNet::SSeatState> seats = net->Seats();
          for (const scfa::server::CServerNet::SSeatState& seat : seats) {
            if (!seat.gone && (worst == nullptr || seat.behindBeats > worst->behindBeats)) {
              worst = &seat;
            }
          }
          if (worst != nullptr && worst->behindBeats > 10u) {
            behind = ", " + worst->name + " " + std::to_string(worst->behindBeats) + " beats behind (" +
              std::to_string(worst->backlogBytes / 1024u) + " KB)";
          }
        }
        Say(
          "Status: game time %s, real time %s, speed %+d (requested %+d%s), %.1f beats/s, a beat takes %.0f ms, memory "
          "%ld MB, %.0f KB/s to players%s, %lu warnings in the log",
          GameClockText(end.lastTick).c_str(),
          ClockText(elapsed).c_str(),
          speed,
          asked,
          requested < asked ? (", held at " + std::string(requested >= 0 ? "+" : "") + std::to_string(requested) +
                               " by a player (see the hold line)")
                                .c_str()
                            : "",
          beatsPerSecond,
          beatMs,
          ResidentMegabytes(),
          static_cast<double>(netBytes - statusNetBytes) / 1024.0 / (elapsed - lastStatus),
          behind.c_str(),
          warnings.Count()
        );
        statusNetBytes = netBytes;
        lastStatus = elapsed;
        statusBeats = end.beats;
      }
    };

    while (!end.ended && !stopped) {
      const double elapsed = SecondsSince(playStart);
      if (elapsed > timeLimit) {
        end.error = "out of time";
        break;
      }
      if (organiserEnd && elapsed - organiserEnd->at > kOrganiserEndSeconds) {
        // Issue #538: no beat came to carry the end to the players (the sim stalled); the result stands without it.
        Say(
          "WARNING: no beat carried the organiser's end to the players in %.0f s; the game stops", kOrganiserEndSeconds
        );
        for (const auto& [index, outcome] : organiserEnd->results) {
          end.players[index].result = outcome + " 0";
        }
        end.ended = !organiserEnd->results.empty();
        break;
      }
      if (simDriver->DiagDriverState() == moho::EDriverState::Failed) {
        std::string why;
        (void)moho::SIM_DriverFailure(simDriver, &why);
        end.error = "the sim driver failed: " + why;
        break;
      }
      if (gStopSignal != 0) {
        end.stoppedBy = "signal " + std::to_string(gStopSignal);
        Say("Stopping on signal %d", gStopSignal);
        break;
      }
      sayNetNews();
      // Issue #196: the autosave, when it's due and none is still being written.
      if (autosaveBeats > 0 && started && simDriver->DiagDispatchBeat() >= nextAutosave && !autosaving->load()) {
        const std::int32_t beat = simDriver->DiagDispatchBeat() + 10;
        std::string why;
        autosaving->store(true);
        if (!serverSave(beat, why, false, true)) {
          autosaving->store(false);
          Say("The autosave at beat %d didn't start: %s", beat, why.c_str());
        }
        nextAutosave = beat + autosaveBeats;
      }
      if (saveAtBeat > 0 && started) {
        std::string why;
        if (!serverSave(saveAtBeat, why, false)) {
          Say("The save at beat %d failed: %s", saveAtBeat, why.c_str());
        } else {
          Say("Saving the game at beat %d", saveAtBeat);
        }
        saveAtBeat = -1;
      }
      // Issue #577: the players' save vote. Voters are the humans whose seat is connected and whose army is still in
      // the game; when all agree, the server saves a few beats ahead, as the control API's `save` does.
      if (net) {
        const double voteNow = SecondsSince(playStart);
        for (const scfa::server::CServerNet::SMatchLobbyMessage& in : net->TakeSaveVotes()) {
          const std::optional<scfa::remote::ESaveVoteKind> kind = scfa::remote::SaveVoteKind(in.message);
          if (kind == scfa::remote::ESaveVoteKind::Answer) {
            saveVote->Answer(in.from, scfa::remote::DecodeSaveVoteAnswer(in.message).value_or(false));
            continue;
          }
          std::vector<scfa::server::CServerSaveVote::SVoter> voters;
          const std::vector<scfa::server::CServerNet::SSeatState> seats = net->Seats();
          for (std::size_t army = 0; army < end.players.size(); ++army) {
            const SMatchPlayer& player = end.players[army];
            if (!player.human || player.uid == 0 || armyBoard.IsOut(army)) {
              continue;
            }
            for (const scfa::server::CServerNet::SSeatState& seat : seats) {
              if (seat.uid == player.uid && seat.joined && !seat.lost && !seat.gone) {
                voters.push_back(scfa::server::CServerSaveVote::SVoter{player.uid, player.name});
              }
            }
          }
          const std::size_t voterCount = voters.size();
          std::optional<std::string> refused;
          if (!started) {
            refused = "The game hasn't started.";
          } else {
            refused = saveVote->Ask(in.from, std::move(voters), voteNow);
          }
          if (!refused) {
            Say(
              "Player %d asks to save the game (vote %u, %zu voters)",
              static_cast<int>(in.from),
              saveVote->State().id,
              voterCount
            );
          } else if (
            saveVote->State().phase == scfa::remote::ESaveVotePhase::Voting ||
            saveVote->State().phase == scfa::remote::ESaveVotePhase::Saving
          ) {
            net->QueueView(in.from, scfa::remote::EncodeSaveVoteState(saveVote->State())); // the running vote
          } else {
            scfa::remote::SSaveVoteState refusal;
            refusal.phase = scfa::remote::ESaveVotePhase::Failed;
            refusal.text = "No save: " + *refused;
            net->QueueView(in.from, scfa::remote::EncodeSaveVoteState(refusal));
          }
        }
        if (saveVote->Tick(voteNow)) {
          const std::int32_t beat = simDriver->DiagDispatchBeat() + 10;
          std::string why;
          if (!serverSave(beat, why, true)) {
            saveVote->Saved(false, why);
          } else {
            Say("The players agreed to save; saving the game at beat %d", beat);
          }
        }
        if (const std::optional<scfa::remote::SSaveVoteState> change = saveVote->TakeChange()) {
          if (change->phase == scfa::remote::ESaveVotePhase::Failed) {
            Say("Save vote %u: %s", change->id, change->text.c_str());
          }
          const std::vector<std::uint8_t> message = scfa::remote::EncodeSaveVoteState(*change);
          for (const scfa::server::CServerNet::SSeatState& seat : net->Seats()) {
            if (seat.joined && !seat.gone) {
              net->QueueView(seat.uid, message);
            }
          }
        }
      }
      // Plan WP17.2: the control service's requests in the game. Pause and resume take the operator's path (SIGUSR1).
      if (control) {
        std::vector<scfa::server::SControlRequest> requests;
        control->Poll(requests, ControlNowUs());
        for (const scfa::server::SControlRequest& request : requests) {
          const bool pending = gPauseRequests != pauseRequestsDone;
          if (request.op == "status") {
            // Plan WP17.9: the requests to watch still waiting, for a page that opened after their events.
            std::string waiting;
            if (observers) {
              waiting = ",\"observers_waiting\":[";
              bool first = true;
              for (const scfa::server::CObserverListener::SRequest& asked : observers->Waiting()) {
                waiting += std::string(first ? "" : ",") + "{\"token\":" + scfa::server::JsonString(asked.token) +
                  ",\"from\":" + scfa::server::JsonString(asked.from) + "}";
                first = false;
              }
              waiting += "]";
            }
            control->Reply(
              request.id,
              "\"phase\":\"game\",\"started\":" + std::string(started ? "true" : "false") +
                ",\"beat\":" + std::to_string(end.lastBeat) + ",\"tick\":" + std::to_string(end.lastTick) +
                ",\"paused\":" + std::string(pausedBy != -1 ? "true" : "false") + ",\"observer_delay_seconds\":" +
                std::to_string(static_cast<int>(spectatorDelay)) + waiting + "," + controlSeats()
            );
          } else if (request.op == "save") {
            // Issue #577: the game as it is a few beats from now, into --out.
            const std::int32_t beat = simDriver->DiagDispatchBeat() + 10;
            std::string why;
            if (!started) {
              control->Refuse(request.id, "the game hasn't started");
            } else if (!serverSave(beat, why, false)) {
              control->Refuse(request.id, why);
            } else {
              Say("The operator saves the game at beat %d", beat);
              control->Reply(request.id, "\"beat\":" + std::to_string(beat));
            }
          } else if (request.op == "armies") {
            control->Reply(
              request.id,
              "\"tick\":" + std::to_string(end.lastTick) + "," + armyBoard.Json(end.lastBeat, boardPlayers())
            );
          } else if (request.op == "pause" || request.op == "resume") {
            const bool pause = request.op == "pause";
            if (!started) {
              control->Refuse(request.id, "the game hasn't started");
            } else if (pending) {
              control->Refuse(request.id, "a pause or resume is on its way");
            } else if (pause == operatorPauseWanted.value_or(pausedBy != -1)) {
              control->Refuse(request.id, pause ? "the game is paused already" : "the game isn't paused");
            } else {
              gPauseRequests = gPauseRequests + 1;
              control->Reply(request.id, {});
            }
          } else if (request.op == "verifier") {
            // Plan WP13.3: a verifier's verdict (`scfa_replays server-watch`): `name`, `count` the beat, `results` ok,
            // mismatch or stopped, `reason` the detail. A mismatch is the admin's alert: a console line and an event.
            const std::string& verdict = request.results;
            if (verdict != "ok" && verdict != "mismatch" && verdict != "stopped") {
              control->Refuse(
                request.id, "verifier takes results ok, mismatch or stopped, a beat as count, a name and a reason"
              );
            } else {
              const std::string who = request.name.empty() ? std::string("a verifier") : request.name.substr(0, 64);
              const std::string why = request.reason.substr(0, 300);
              if (verdict == "mismatch") {
                Say(
                  "VERIFIER %s: MISMATCH at beat %lld: %s",
                  who.c_str(),
                  static_cast<long long>(request.count),
                  why.c_str()
                );
              } else if (verdict == "stopped") {
                Say(
                  "Verifier %s stopped at beat %lld: %s",
                  who.c_str(),
                  static_cast<long long>(request.count),
                  why.c_str()
                );
              }
              controlEvent(
                "verifier",
                "\"name\":" + scfa::server::JsonString(who) + ",\"verdict\":\"" + verdict +
                  "\",\"beat\":" + std::to_string(request.count) + ",\"reason\":" + scfa::server::JsonString(why)
              );
              control->Reply(request.id, {});
            }
          } else if (request.op == "force_start") {
            control->Refuse(request.id, "the game has started");
          } else if (request.op == "approve_observer" || request.op == "refuse_observer") {
            // Plan WP17.9: the organiser answers an observer's request (or lets a token in before anyone asks).
            if (!observers) {
              control->Refuse(request.id, "this server takes no observers (--observe)");
            } else if (request.token.empty() || request.token.size() > 1000u) {
              control->Refuse(request.id, request.op + " needs the observer's token");
            } else {
              if (request.op == "approve_observer") {
                observers->AllowToken(request.token);
              } else {
                observers->RefuseToken(request.token);
              }
              Say(
                "The control service %s observer token %s",
                request.op == "approve_observer" ? "approves" : "refuses",
                request.token.c_str()
              );
              control->Reply(request.id, {});
            }
          } else if (request.op == "substitute") {
            // Plan WP15.4 (#200): another person takes a player's seat (army, sources, pauses) from now on.
            if (!net) {
              control->Refuse(request.id, "this server has no players (--listen)");
            } else if (
              request.token.empty() || request.token.size() > 1024u || request.name.empty() ||
              request.name.size() > 256u
            ) {
              control->Refuse(request.id, "substitute needs a token (1 to 1024 characters) and a name (1 to 256)");
            } else if (
              request.uid <= 0 || request.uid > INT32_MAX ||
              !net->RequestSubstitute(static_cast<std::int32_t>(request.uid), request.token, request.name)
            ) {
              control->Refuse(request.id, "no player in the game with uid " + std::to_string(request.uid));
            } else {
              control->Reply(request.id, {});
              controlEvent(
                "substitute",
                "\"uid\":" + std::to_string(request.uid) + ",\"name\":" + scfa::server::JsonString(request.name)
              );
            }
          } else if (request.op == "extend_timeouts") {
            // Plan WP15.4 (#200): more pauses for one player.
            const auto source = pauseSources.find(static_cast<std::int32_t>(request.uid));
            const auto budget = source == pauseSources.end() ? pauseBudgets.end() : pauseBudgets.find(source->second);
            if (budget == pauseBudgets.end()) {
              control->Refuse(request.id, "no player with uid " + std::to_string(request.uid));
            } else if (request.count <= 0 || request.count > 1000) {
              control->Refuse(request.id, "extend_timeouts takes a count from 1 to 1000");
            } else if (budget->second < 0) {
              control->Refuse(request.id, "that player's pauses are unlimited already");
            } else {
              budget->second += static_cast<int>(request.count);
              pauseGranted[budget->first] += static_cast<int>(request.count);
              pauseBook->SetGranted(budget->first, pauseGranted[budget->first]);
              if (const auto seat = pauseSeats.find(budget->first); seat != pauseSeats.end()) {
                seat->second->SetPauseAllowed(true);
              }
              Say(
                "The control service gives uid %lld %lld more pause%s: %d left",
                static_cast<long long>(request.uid),
                static_cast<long long>(request.count),
                request.count == 1 ? "" : "s",
                budget->second
              );
              control->Reply(request.id, "\"left\":" + std::to_string(budget->second));
            }
          } else if (request.op == "end") {
            // Plan WP15.4 (#200): the organiser ends the game now, with each army's result if given
            // ("1=victory,2=defeat", army numbers from 1 as the sim's `GameResult` has them). With results it counts as
            // ended; without, as stopped.
            std::vector<std::pair<std::size_t, std::string>> results;
            std::string bad;
            for (std::size_t start = 0; start < request.results.size() && bad.empty();) {
              const std::size_t comma = std::min(request.results.find(',', start), request.results.size());
              const std::string pair = request.results.substr(start, comma - start);
              const std::size_t equals = pair.find('=');
              const int army = equals == std::string::npos ? 0 : platform::ReadInt(pair.substr(0, equals).c_str());
              const std::string outcome = equals == std::string::npos ? std::string() : pair.substr(equals + 1);
              if (
                army < 1 || static_cast<std::size_t>(army) > end.players.size() ||
                (outcome != "victory" && outcome != "defeat" && outcome != "draw")
              ) {
                bad = pair;
              } else {
                results.emplace_back(static_cast<std::size_t>(army - 1), outcome);
              }
              start = comma + 1;
            }
            if (!bad.empty()) {
              control->Refuse(
                request.id,
                "end takes results as army=victory|defeat|draw, armies 1 to " + std::to_string(end.players.size()) +
                  ", not " + bad
              );
            } else if (organiserEnd) {
              control->Refuse(request.id, "the game is ending already");
            } else {
              for (const auto& [index, outcome] : results) {
                Say("%s: %s (set by the organiser)", end.players[index].name.c_str(), outcome.c_str());
              }
              end.stoppedBy = "the organiser" + (request.reason.empty() ? std::string() : ": " + request.reason);
              Say("The control service ends the game%s", results.empty() ? "" : " with a result");
              // Issue #538: the players' games learn it as from a game that ends by itself: the next beat's `Sync`
              // carries `GameResult` and `GameEnded` (each UI shows its result and tells its launcher), and the
              // server's reading of that beat ends the game below. Without Lua routing nothing reaches them that way.
              std::vector<std::pair<std::int32_t, std::string>> ending;
              for (const auto& [index, outcome] : results) {
                ending.emplace_back(static_cast<std::int32_t>(index + 1), outcome + " 0");
              }
              if (views && views->EndGame(std::move(ending))) {
                organiserEnd = SOrganiserEnd{SecondsSince(playStart), results};
              } else {
                for (const auto& [index, outcome] : results) {
                  end.players[index].result = outcome + " 0";
                }
                end.ended = !results.empty();
                stopped = true;
              }
              control->Reply(request.id, "\"results\":" + std::to_string(results.size()));
            }
          } else if (!controlCommon(request)) {
            control->Refuse(
              request.id,
              request.op == "set_options" || request.op == "set_player" || request.op == "force_start"
                ? "the game has started"
                : "unknown op " + request.op
            );
          }
        }
        controlNews();
      }
      // Requests wait in the listener until a control service is connected to hear them.
      if (net) {
        // A player who ends their game from its menu: their score screen waits for the score history, as a lockstep
        // player's gets it from their own sim; then they leave as any player who does.
        const double now = SecondsSince(playStart);
        for (const std::int32_t uid : net->TakeEndingGame()) {
          if (views) {
            views->SendScoreHistory(uid);
          }
          endedScored.emplace_back(now + kDefeatedScoreSeconds, uid);
          Say("uid %d ends their game", static_cast<int>(uid));
        }
        std::erase_if(endedScored, [&](const std::pair<double, std::int32_t>& ending) {
          if (now < ending.first) {
            return false;
          }
          (void)net->RequestEject(ending.second, "ended their game");
          return true;
        });
      }
      if (net && !defeatedLeaving.empty()) {
        // Plan WP13.7: out of the match as a player who leaves is (the seat's eject); no view after this.
        const double now = SecondsSince(playStart);
        // Issue #190: first the score history for their score screen, as a lockstep player who leaves gets it from
        // their own sim, then a second for it to arrive before the link goes.
        std::erase_if(defeatedLeaving, [&](const std::pair<double, std::int32_t>& leaving) {
          if (now < leaving.first) {
            return false;
          }
          if (views) {
            views->SendScoreHistory(leaving.second);
          }
          defeatedScored.emplace_back(now + kDefeatedScoreSeconds, leaving.second);
          return true;
        });
      }
      if (net && !defeatedScored.empty()) {
        const double now = SecondsSince(playStart);
        std::erase_if(defeatedScored, [&](const std::pair<double, std::int32_t>& leaving) {
          if (now < leaving.first) {
            return false;
          }
          (void)net->RequestEject(leaving.second, "defeated (DefeatedPlayerView is disconnect)");
          return true;
        });
      }
      if (control && net) {
        // Plan WP17.2, WP17.8: a seat's content or mod verdict as it is made: who differs, for the web.
        for (const scfa::server::CServerNet::SSeatState& seat : net->TakeJudged()) {
          std::string fields = "\"uid\":" + std::to_string(seat.uid) +
            ",\"name\":" + scfa::server::JsonString(seat.name) +
            ",\"content\":" + scfa::server::JsonString(seat.content) +
            ",\"mods\":" + scfa::server::JsonString(seat.mods) + ",\"ui_mods\":[";
          for (std::size_t i = 0; i < seat.uiMods.size(); ++i) {
            fields += (i == 0 ? "" : ",") + scfa::server::JsonString(seat.uiMods[i]);
          }
          controlEvent("content", fields + "]");
        }
      }
      if (control && observers && control->Connected()) {
        for (const scfa::server::CObserverListener::SRequest& asked : observers->TakeRequests()) {
          controlEvent(
            "observer_request",
            "\"token\":" + scfa::server::JsonString(asked.token) + ",\"from\":" + scfa::server::JsonString(asked.from)
          );
        }
      }
      if (net && net->NobodyCame()) {
        end.stoppedBy = "nobody connected";
        Say("Nobody connected in time");
        break;
      }
      if (net && net->EveryoneGone()) {
        end.stoppedBy = "every player left";
        Say("Every player left: the game ends");
        break;
      }
      // Issue #196: while a game catches up, the recording's pauses are the
      // ones that count; an operator's request waits, and nobody is paused for
      // being away.
      const bool catchingUp = recoveryFeed && !recoveryDone;
      if (const int requests = gPauseRequests; started && !catchingUp && requests != pauseRequestsDone) {
        pauseRequestsDone = requests;
        const bool pause =
          !operatorPauseWanted.value_or(pausedBy != -1); // against what the game will be, not what it was
        Say("The operator asks to %s the game", pause ? "pause" : "resume");
        operatorPauseWanted = pause;
        if (pause) {
          driver->RequestPause();
        } else {
          driver->Resume();
        }
      }
      if (net && started) {
        // Plan WP3.5, WP14.2. The reconnect window runs on meanwhile. A pause someone else ends or takes over isn't
        // renewed.
        for (const scfa::server::CServerNet::SPresence& change : net->TakePresence()) {
          if (change.gone || change.away) {
            saveVote->Left(change.uid); // issue #577: a vote they're in can't be unanimous
          }
          if (change.gone) {
            controlLeft(change.uid);
          } else {
            controlEvent(change.away ? "away" : "back", "\"uid\":" + std::to_string(change.uid));
          }
          if (awayPauseSeconds <= 0.0) {
            continue;
          }
          if (change.away) {
            away[change.uid] = true;
            awayBudget.try_emplace(change.uid, awayPauseSeconds);
            awayPending = true;
          } else {
            away.erase(change.uid);
          }
        }
        if (awayPausing && pausedBy == serverSource) {
          for (const auto& [uid, isAway] : away) {
            awayBudget[uid] -= elapsed - awayCharged;
          }
        }
        awayCharged = elapsed;
        std::string waitingFor;
        double budgetLeft = 0.0;
        for (const auto& [uid, isAway] : away) {
          if (awayBudget[uid] > 0.0) {
            waitingFor = seatNames[uid];
            budgetLeft = std::max(budgetLeft, awayBudget[uid]);
          }
        }
        if (awayPausing && pausedBy == serverSource) {
          awayPauseSeen = true;
        } else if (awayPausing && awayPauseSeen) {
          awayPausing = false; // resumed, or paused by someone else
        }
        if (!waitingFor.empty() && awayPending && !awayPausing && pausedBy == -1 && !catchingUp) {
          awayPending = false;
          awayPausing = true;
          awayPauseSeen = false;
          Say("Pausing the game while %s is away, for %.0f s at most", waitingFor.c_str(), budgetLeft);
          driver->RequestPause();
        } else if (waitingFor.empty() && awayPausing) {
          awayPausing = false;
          awayPending = false;
          Say(
            "%s",
            away.empty() ? "Resuming the game: nobody is away"
                         : "Resuming the game: the time to wait for whoever is away has run out"
          );
          driver->Resume();
        }
      }
      if (started && elapsed - lastSample >= 1.0) {
        lastSample = elapsed;
        watchSpeed(elapsed);
        if (!stalled && elapsed - lastBeatAt >= kStallSeconds) {
          stalled = true;
          Say("WARNING: no beat for %.0f s, at game time %s", kStallSeconds, GameClockText(end.lastTick).c_str());
        }
      }

      driver->Dispatch();
      if (driver->HasSyncData() && SecondsSince(playStart) < nextBeatAt) {
        const double wait = std::min(nextBeatAt - SecondsSince(playStart), 0.05);
        if (wait > 0.0) {
          std::this_thread::sleep_for(std::chrono::duration<double>(wait));
        }
        continue;
      }
      if (!driver->HasSyncData()) {
        // `WLD_DoPostInitializing` / `WLD_DoWaiting`: the first beat is out and this client is ready;
        // once every client is, the issue thread may run.
        if (started && !ready) {
          if (
            moho::CClientManagerImpl* const manager = driver->GetClientManager();
            manager != nullptr && manager->IsEveryoneReady()
          ) {
            driver->DecrementOutstandingRequestsAndSignal();
            ready = true;
          }
        }
        (void)::WaitForSingleObject(syncAvailable, 50);
        continue;
      }
      {
        moho::SSyncData* rawPacket = nullptr;
        driver->GetSyncData(rawPacket);
        const std::unique_ptr<moho::SSyncData> packet(rawPacket);
        if (!packet) {
          continue;
        }
        ++end.beats;
        end.lastBeat = packet->mCurBeat;
        end.lastTick = packet->mCurTick;
        lastBeatAt = SecondsSince(playStart);
        armyBoard.ReadPacket(*packet);
        // Plan WP16.1: as headless writes them (ReplayRunner), line for line.
        if ((digestFile || checksumEvents) && packet->mCurBeat >= 0) {
          if (const moho::Sim* const sim = simDriver->GetSimForReplayCheck(); sim != nullptr) {
            const scfa::MD5Digest& digest = sim->mSimHashes[static_cast<std::uint32_t>(packet->mCurBeat) & 0x7Fu];
            if (!IsZeroDigest(digest)) {
              if (digestFile) {
                std::println(digestFile.get(), "{} {}", packet->mCurBeat, digest.ToString().c_str());
                ++digestsWritten;
              }
              if (checksumEvents) {
                controlEvent(
                  "checksum",
                  "\"beat\":" + std::to_string(packet->mCurBeat) + ",\"md5\":\"" + digest.ToString().c_str() + "\""
                );
              }
            }
          }
        }
        if (stateDigestFile) {
          std::println(
            stateDigestFile.get(),
            "{} {:016x}",
            packet->mCurBeat,
            static_cast<unsigned long long>(scfa::headless::DigestPublishedState(*packet))
          );
        }
        if (net) {
          net->NoteBeat(end.lastBeat);
        }
        if (packet->mPausedBy != pausedBy) {
          const auto& sources = sessionInfo->mLaunchInfo->mCommandSources.mSrcs;
          if (packet->mPausedBy == -1) {
            Say("Game resumed, at game time %s", GameClockText(end.lastTick).c_str());
          } else if (static_cast<std::size_t>(packet->mPausedBy) < sources.size()) {
            Say(
              "Game paused by %s, at game time %s",
              sources[static_cast<std::size_t>(packet->mPausedBy)].mName.c_str(),
              GameClockText(end.lastTick).c_str()
            );
          } else {
            Say("Game paused, at game time %s", GameClockText(end.lastTick).c_str());
          }
          // Plan WP15.4: the pause a player's budget pays for, as the sim would have spent it (only from running to
          // paused).
          if (pausedBy == -1 && packet->mPausedBy != -1 && !(recoveryFeed && !recoveryDone)) {
            const auto source = static_cast<std::uint32_t>(packet->mPausedBy);
            if (const auto budget = pauseBudgets.find(source); budget != pauseBudgets.end() && budget->second > 0) {
              --budget->second;
              if (budget->second == 0) {
                if (const auto seat = pauseSeats.find(source); seat != pauseSeats.end()) {
                  seat->second->SetPauseAllowed(false);
                }
              }
              Say(
                "%s has %d pause%s left",
                source < sources.size() ? sources[static_cast<std::size_t>(source)].mName.c_str() : "a player",
                budget->second,
                budget->second == 1 ? "" : "s"
              );
            }
          }
          pausedBy = packet->mPausedBy;
          if (operatorPauseWanted && *operatorPauseWanted == (pausedBy != -1)) {
            operatorPauseWanted.reset(); // the game is where the operator asked
          }
        }
        if (moho::CClientManagerImpl* const manager = driver->GetClientManager(); manager != nullptr) {
          nextBeatAt = std::max(nextBeatAt, lastBeatAt - kMaxCatchUpSeconds) +
            scfa::server::SecondsPerBeat(pacedSpeed(manager->GetSimRateRequested()));
        }
        // Issue #196: the recorded beats run as fast as the sim does; then the players' own commands count again.
        if (recoveryFeed && !recoveryDone) {
          if (recoveryFeed->CatchingUp()) {
            nextBeatAt = lastBeatAt;
          } else {
            recoveryDone = true;
            for (const auto& [source, seat] : pauseSeats) {
              seat->SetHoldLive(false);
            }
            // The stopped server had paused the game (for its operator, or a player who was away): that reason went
            // with it, and this server pauses again for its own.
            if (recoveryFeed->EndsPausedByServer()) {
              Say("Resuming the game the stopped server had paused");
              driver->Resume();
            }
            Say("Recovered at game time %s: %s", GameClockText(end.lastTick).c_str(), recoveryFeed->Report().c_str());
          }
        }
        if (stalled) {
          stalled = false;
          Say("Beats are coming again, at game time %s", GameClockText(end.lastTick).c_str());
        }
        if (!started) {
          // `WLD_DoInitializing`: the first beat is applied, then this client declares itself ready.
          started = true;
          Say("Game started");
          controlEvent(
            "game_started", "\"beat\":" + std::to_string(end.lastBeat) + ",\"tick\":" + std::to_string(end.lastTick)
          );
          if (moho::CClientManagerImpl* const manager = driver->GetClientManager(); manager != nullptr) {
            manager->Cleanup();
          }
        }

        LuaPlus::LuaObject sync;
        if (
          scfa::headless::ReadSyncNaming(
            *packet, state, {"GameResult", "GameEnded", "StatsToSend", "Score", "UserUnitEnhancements"}, sync
          )
        ) {
          armyBoard.ReadSync(sync);
          // Plan WP15.2: the server reports the game's army stats itself, as each player's UI would (UserSync.lua
          // encodes `Sync.StatsToSend` for `GpgNetSend('JsonStats', ...)`): into result.json and as a control event.
          if (LuaPlus::LuaObject stats = sync["StatsToSend"]; stats.IsTable()) {
            end.stats.clear();
            LuaToJson(stats, end.stats);
            Say("Army stats: %zu bytes of JSON", end.stats.size());
            controlEvent("stats", "\"stats\":" + end.stats);
          }
          LuaPlus::LuaObject results = sync["GameResult"];
          if (results.IsTable()) {
            const std::vector<SMatchPlayer> before = end.players;
            ReadGameResults(results, end.players);
            // Plan WP15.2: each army's result as data, once it has one or it changes.
            for (std::size_t army = 0; army < end.players.size(); ++army) {
              if (
                army < before.size() && before[army].result != end.players[army].result &&
                !end.players[army].result.empty()
              ) {
                controlEvent(
                  "result",
                  "\"army\":" + std::to_string(army + 1) +
                    ",\"name\":" + scfa::server::JsonString(end.players[army].name) +
                    ",\"result\":" + scfa::server::JsonString(end.players[army].result)
                );
              }
            }
            // Plan WP11.1: with `DefeatedPlayerView = "observe"`, a defeated player may focus on any army (the original
            // client's `SetFocusArmy(-1)` on defeat); they see only what their view (WP13.6) was sent.
            for (std::size_t army = 0; net && !disconnectDefeated && army < end.players.size(); ++army) {
              if (end.players[army].result.starts_with("defeat") && focusFreed.insert(army).second) {
                if (const auto found = armyUids.find(army); found != armyUids.end()) {
                  net->FreeFocus(found->second);
                }
              }
            }
            // Plan WP13.7: with `DefeatedPlayerView = "disconnect"`, a defeated player goes once they've seen it.
            for (std::size_t army = 0; disconnectDefeated && army < end.players.size(); ++army) {
              if (end.players[army].result.starts_with("defeat") && defeatedArmies.insert(army).second) {
                if (const auto found = armyUids.find(army); found != armyUids.end()) {
                  defeatedLeaving.emplace_back(SecondsSince(playStart) + kDefeatedLeaveSeconds, found->second);
                }
              }
            }
          }
          const LuaPlus::LuaObject gameEnded = sync["GameEnded"];
          if (!gameEnded.IsNil() && (!gameEnded.IsBoolean() || gameEnded.GetBoolean())) {
            // Issue #538: the organiser's end without results counts as stopped, as before; with them, as ended.
            if (organiserEnd && organiserEnd->results.empty()) {
              stopped = true;
            } else {
              end.ended = true;
            }
          }
        }
        if (stopBeat > 0 && end.lastBeat >= stopBeat) {
          stopped = true;
          end.stoppedBy = "--stop-beat";
        }
      }
    }

    end.seconds = SecondsSince(playStart);
    if (net) {
      // Issue #538: the players get what is queued to them (the last beat's views and `Sync`, with the game's end)
      // before the links close: at least kDrainMinSeconds for the views' pipeline to queue it, then until every
      // player in the game has acked all of it, for at most kDrainMaxSeconds.
      constexpr double kDrainMinSeconds = 0.3;
      constexpr double kDrainMaxSeconds = 3.0;
      const auto drainStart = Clock::now();
      // Each player is told the link closes for good, after what is queued to them, so their game doesn't try to
      // connect again and report a lost link (`ESeatMessage::Closing`).
      {
        const std::string why = scfa::remote::ClosingWords(end.ended, end.error, end.stoppedBy);
        std::vector<std::uint8_t> closing;
        closing.push_back(static_cast<std::uint8_t>(scfa::remote::net::ESeatMessage::Closing));
        closing.insert(closing.end(), why.begin(), why.end());
        for (const scfa::server::CServerNet::SSeatState& seat : net->Seats()) {
          if (!seat.gone) {
            net->QueueView(seat.uid, closing);
          }
        }
      }
      for (;;) {
        bool behind = false;
        for (const scfa::server::CServerNet::SSeatState& seat : net->Seats()) {
          if (seat.joined && !seat.lost && !seat.gone && (seat.backlogBytes != 0u || seat.behindBeats != 0u)) {
            behind = true;
          }
        }
        const double waited = std::chrono::duration<double>(Clock::now() - drainStart).count();
        if (waited >= kDrainMaxSeconds || (!behind && waited >= kDrainMinSeconds)) {
          if (behind) {
            Say("Players still had unacknowledged data after %.0f s; the links close anyway", kDrainMaxSeconds);
          }
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      net->Stop();
      sayNetNews();
    }
    // `WLD_Teardown`: the driver stops and gives up the packets it holds, which finishes the replay.
    driver->ShutDown();
    if (views) {
      if (views->Failures() != 0u) {
        Say("WARNING: %llu view lanes didn't encode", static_cast<unsigned long long>(views->Failures()));
      }
      net->SetCameraSink({}); // plan WP8.2: no camera reaches the views from here on
      if (views->PoseBudget() != 0u) {
        Say("Poses: %zu units owed a pose across the views at the end", views->OwedPoses());
      }
      views->Uninstall();
      Say("%s", net->Intake().Report().c_str());
      Say("%s", views->LaneReport().c_str());
      if (const std::string effects = views->EffectReport(); !effects.empty()) {
        Say("%s", effects.c_str());
      }
      if (const std::string commands = views->CommandReport(); !commands.empty()) {
        Say("%s", commands.c_str());
      }
      if (const std::string audit = views->FinishViewAudit(); !audit.empty()) {
        Say("%s", audit.c_str());
      }
    }
    if (net) {
      net->Stop(); // its counters are the network thread's
      Say("%s", net->LinkReport().c_str());
      for (const std::string& line : net->CompressionReport()) {
        Say("%s", line.c_str()); // plan WP10.13
      }
    }
    while (driver->HasSyncData()) {
      moho::SSyncData* rawPacket = nullptr;
      driver->GetSyncData(rawPacket);
      delete rawPacket;
    }
    if (digestFile || stateDigestFile) {
      Say(
        "Digests: %llu checksum digests (period %d), state digests for %d beats, up to beat %d",
        static_cast<unsigned long long>(digestsWritten),
        static_cast<int>(moho::gSimConVar_sim_ChecksumPeriod.mDefaultValue),
        stateDigestFile ? end.beats : 0,
        end.lastBeat
      );
    }
    sessionState.reset();
    rules.reset();
    wldMap.reset();
    driver.reset(); // the replay closes: the observers' log is finished

    WriteResult(resultPath, end);
    controlEvent(
      "game_ended",
      "\"ended\":" + std::string(end.ended ? "true" : "false") + ",\"beats\":" + std::to_string(end.beats) +
        ",\"tick\":" + std::to_string(end.lastTick) + ",\"stopped_by\":" + scfa::server::JsonString(end.stoppedBy) +
        ",\"error\":" + scfa::server::JsonString(end.error)
    );
    if (end.ended) {
      Say(
        "Game ended: game time %s, real time %s", GameClockText(end.lastTick).c_str(), ClockText(end.seconds).c_str()
      );
    } else if (!end.error.empty()) {
      Say(
        "ERROR: the game didn't finish: %s, at game time %s, real time %s",
        end.error.c_str(),
        GameClockText(end.lastTick).c_str(),
        ClockText(end.seconds).c_str()
      );
    } else {
      Say(
        "Game stopped (%s): game time %s, real time %s",
        end.stoppedBy.c_str(),
        GameClockText(end.lastTick).c_str(),
        ClockText(end.seconds).c_str()
      );
    }
    Say("Replay %s, result %s, %lu warnings in the log", replayPath.c_str(), resultPath.c_str(), warnings.Count());
    if (observers || liveReplay) {
      // Observers and the live replay are behind the game, whose result is out by now: they get the rest of it before
      // the server goes, at once as the game is over; one that takes it slowly, within 30 s.
      const auto waitEnd = Clock::now() + std::chrono::seconds(30);
      while (((observers && !observers->AllSent()) || (liveReplay && !liveReplay->Done())) && Clock::now() < waitEnd &&
             gStopSignal == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        sayNetNews();
      }
      sayNetNews();
      if (observers) {
        observers->Stop();
      }
      if (liveReplay) {
        liveReplay->Stop();
      }
    }
    if (!end.error.empty()) {
      return kExitCrash;
    }
    if (end.stoppedBy == "nobody connected") {
      return kExitNobodyCame;
    }
    return gStopSignal != 0 ? kExitStopped : kExitEnded;
  }
} // namespace

#if SCFA_PLATFORM_POSIX
/**
 * The command line as the engine reads it (src/platform/posix/Win32Shim.cpp sets them before main). The Windows C
 * runtime declares and sets its own.
 */
extern int __argc;
extern char** __argv;
#endif

int main(
  int,
  char**
)
{
  (void)scfa::diag::DiagLogPath(); // made before there are other threads or a crash handler
  (void)scfa::SetDieHandler(&EndWithReason);
  scfa::RefusalsEndTheProgram();
#if SCFA_PLATFORM_WINDOWS
  for (const int signalNumber : {SIGSEGV, SIGFPE, SIGILL, SIGABRT}) {
    (void)std::signal(signalNumber, &CrashSignal);
  }
  for (const int signalNumber : {SIGINT, SIGTERM, SIGBREAK}) {
    (void)std::signal(signalNumber, &StopSignal);
  }
  // No SIGUSR1 or SIGUSR2 here: the operator pauses and starts through the control channel and the REST API.
  std::setvbuf(stdout, nullptr, _IONBF, 0); // Windows' C runtime has no line buffering
#else
  for (const int signalNumber : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP}) {
    (void)std::signal(signalNumber, &CrashSignal);
  }
  for (const int signalNumber : {SIGINT, SIGTERM}) {
    (void)std::signal(signalNumber, &StopSignal);
  }
  (void)std::signal(SIGUSR1, &PauseSignal);
  (void)std::signal(SIGUSR2, &ForceStartSignal);
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
#endif

  // `WinMain` / `CScApp::CScApp`, and `CScApp::Init` without the splash, fonts, UI manager and device.
  moho::APP_InitializeIdentity();
  moho::PLAT_Init();
  platform::UseBaselineCrtMath(); // the same C runtime math results on every processor

#if SCFA_PLATFORM_POSIX // Windows: the game's job object does it (Process.h, Child)
  // Issue #977: the game that started this server ends it with itself, also when it crashes.
  if (std::string parent; ReadOption("--parent", parent)) {
    if (const std::error_code refused = platform::posix::ExitWithParent(std::atoi(parent.c_str()))) {
      std::println("The system can't end this server with the game that started it: {}", refused.message());
      return kExitBadInput;
    }
  }
#endif

  std::string matchPath;
  std::string outDir;
  // Plan WP17.20: `--describe-settings <file.json> [--map <scenario>]` writes the game's settings and exits.
  std::string describePath;
  const bool describe = ReadOption("--describe-settings", describePath);
  if (describe && !ReadOption("--out", outDir)) {
    outDir = moho::PathToUtf8(moho::PathFromUtf8(describePath).parent_path());
    if (outDir.empty()) {
      outDir = ".";
    }
  }
  if (!describe && (!ReadOption("--match", matchPath) || !ReadOption("--out", outDir))) {
    std::print("{}", kUsage);
    return kExitBadInput;
  }
  // Plan WP0.7: `--data <dir>`, the game data a deployment ships in one folder (fa/, faf/, vault/, as the server's
  // images and runs lay it out): without `/init`, its `faf/bin/init_replay.lua` is the init file. The engine reads
  // the switches set here as if they were on the command line, as UTF-8 text (CFG_SetLaunchArgs, issue #833).
  if (std::string dataDir; ReadOption("--data", dataDir) && !moho::CFG_GetArgOption("/init", 1, nullptr)) {
    const std::filesystem::path init = moho::PathFromUtf8(dataDir) / "faf" / "bin" / "init_replay.lua";
    std::error_code initError;
    if (!std::filesystem::is_regular_file(init, initError)) {
      std::println("--data {}: no {}", dataDir, moho::PathToUtf8(init));
      return kExitBadInput;
    }
    moho::CFG_SetLaunchArgs({"/init", moho::PathToUtf8(init)});
  }
  // Plan WP17.13: a server started on chosen CPUs (server-host pins each lobby's process before it starts, or
  // `--cpus`) keeps them. Without the lock FAF's init script moves the process onto its own CPU range through
  // `SetProcessAffinityMask` (2-23 on the Linux test server); headless locks the same way (`--cpus`).
  {
    std::string cpuList;
    if (ReadOption("--cpus", cpuList)) {
      if (const auto assigned = moho::AssignProcessCpus(cpuList.c_str()); !assigned) {
        std::println("--cpus {}: {}", cpuList, assigned.error());
        return kExitBadInput;
      }
    }
    moho::LockAssignedProcessCpus();
    if (moho::ProcessCpusAreLocked()) {
      DWORD_PTR processMask = 0;
      DWORD_PTR systemMask = 0;
      (void)::GetProcessAffinityMask(::GetCurrentProcess(), &processMask, &systemMask);
      std::println(
        "CPUs: mask {:x} of {:x}, kept (scripts can't change it)",
        static_cast<unsigned long long>(processMask),
        static_cast<unsigned long long>(systemMask)
      );
    }
  }
  // Issue #529: two sim workers by default, as many as the process's CPUs less two allow (none on 2 CPUs, one on 3;
  // `/simworkers` still decides). The sim's full Lua collection every 70th tick holds that beat's views until it
  // ends, and the workers share its mark and sweep (`lua_ParallelMark`, `lua_ParallelSweep`, same results): in a
  // 15-minute 4-player game on 4 CPUs the beat's view left a median 95 ms late without workers and 64 ms with two,
  // and gaps over 200 ms between a player's views fell from 56-68 to 11-25. A server pinned to 1 or 2 CPUs, as dense
  // hosting pins lobbies, stays serial.
  moho::gSimDefaultWorkers = 2;
  // Plan WP9.4: effects only run out their lifetime, no particles or emitter curves, as headless does
  // (`EFFECT_SetLifetimeOnly`, same results): nobody draws the server's particles and none go on the wire.
  // `--full-effects` keeps them (an A/B, or a later WP9 step that needs them).
  moho::EFFECT_SetLifetimeOnly(!moho::CFG_GetArgOption("--full-effects", 0, nullptr));
  std::error_code directoryError;
  std::filesystem::create_directories(moho::PathFromUtf8(outDir), directoryError);

  // Without `/log`, the engine's log goes next to the replay. A target here sees all of startup.
  static CLogWarningCounter warnings;
  std::string logOption;
  if (!ReadOption("/log", logOption)) {
    static std::ofstream logFile(moho::PathFromUtf8(outDir) / "server.log", std::ios::out | std::ios::trunc);
    if (logFile) {
      static scfa::StreamLogTarget logTarget(logFile, 3U);
    }
  }

  Say("scfa-re dedicated server, build %s", scfa::diag::BuildIdentity());
  CServerApp app;
  if (!app.Init()) {
    Say("ERROR: the engine's services didn't start");
    return kExitCrash;
  }
  moho::USER_LoadPreferences(fa::string("Game.prefs"));
  platform::SetX87PrecisionControl(_PC_24);
  moho::PlaceCurrentThread(moho::EThreadRole::Main);
  if (describe) {
    std::string mapScenario;
    std::string mapOptions;
    (void)ReadOption("--map", mapScenario);
    (void)ReadOption("--map-options-file", mapOptions);
    int describeCode = kExitBadInput;
    try {
      describeCode = DescribeSettings(describePath, mapScenario, mapOptions);
    } catch (const std::exception& error) {
      std::println("--describe-settings: {}", error.what());
    }
    // Nothing of a game was made: leave without the engine's teardown, which expects a session.
    std::fflush(stdout);
    std::_Exit(describeCode);
  }

  int code = kExitCrash;
  SMatchEnd end;
  try {
    code = Run(warnings, end);
  } catch (const std::exception& error) {
    Say("ERROR: %s", error.what());
    end.error = error.what();
    WriteResult(outDir + "/result.json", end);
  }
  std::fflush(stdout);
  // What's left of the engine ends with the process, as headless's does.
  std::_Exit(code);
}
