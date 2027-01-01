// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation, server mode (docs/reference/SWITCHES.md, "headless"): the entry
// point of `headless`, a console program that plays one replay with no window, render device or
// audio engine and reports whether every checksum the players recorded matches.
//
// It brings up the parts of the game's startup the sim depends on, in the game's order
// (`WinMain`, `WIN_AppExecute`, `CScApp::Init`, `InitializeSessionFromCommandLine`), and leaves
// out every window, device, audio and UI step.

#include <Windows.h>
#if SCFA_PLATFORM_WINDOWS
#include <objbase.h>
#else
#include <csignal>
#include <unistd.h>

#include "platform/posix/Backtrace.h"
#include "platform/posix/FatalSignals.h"
#include "platform/posix/SystemPosix.h"
#endif

#include <algorithm>
#include <cfloat>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <print>
#include <string>
#include <system_error>
#include <vector>

#include "scfa/core/diagnostics/CrashHooks.h"
#include "scfa/core/utils/Global.h"
#include "moho/app/IWinApp.h"
#include "moho/app/WinApp.h"
#include "moho/console/CConCommand.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/MathReflection.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"
#include "moho/misc/CZipFile.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/resource/RScmResource.h"
#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/SimWorkerOrder.h"
#include "moho/sim/SimWorkerPool.h"
#include "platform/FpControl.h"
#include "platform/NumberText.h"
#include "platform/X87Precision.h"
#include "headless/ReplayLaunchCheck.h"
#include "headless/HeadlessMain.h"
#include "headless/LiveOptions.h"
#include "headless/ReplayRunner.h"
#include "moho/net/RejoinKey.h"
#include "moho/path/FlowField.h"
#include "moho/animation/CAniActor.h"
#include "scfa/core/memory/MemoryRefusal.h"
#if SCFA_SERVER_MODE
#include "remote/AnimationTracks.h"
#include "remote/SyncRouting.h"
#include "remote/ViewAudit.h"
#endif

namespace
{
  /**
   * Exit codes: 0 every recorded checksum matched and the replay reached its end; 1 at least
   * one mismatch; 2 the replay did not reach its end in time; 3 a crash or fatal error;
   * 4 bad arguments, or the replay could not be loaded or needs sim fixes this build doesn't have.
   */
  constexpr int kExitMatched = 0;
  constexpr int kExitMismatch = 1;
  constexpr int kExitIncomplete = 2;
  constexpr int kExitCrash = 3;
  constexpr int kExitBadInput = 4;

  /**
   * `sim_ChecksumPeriod` of the players' games, the period the recorded checksums were taken at.
   */
  constexpr int kRecordedChecksumPeriod = 50;

  std::string gLabel = "headless";

#if defined(SCFA_COVERAGE_PROFILE)
  extern "C" int __llvm_profile_write_file(void);
#endif

  [[noreturn]] void EndProcess(
    const int exitCode
  )
  {
    // Every output stream: stdout, stderr and the --disk-trace file.
    std::fflush(nullptr);
#if defined(SCFA_COVERAGE_PROFILE)
    // A build with -fprofile-instr-generate writes its counters from an atexit
    // handler, which TerminateProcess skips.
    (void)__llvm_profile_write_file();
#endif
    // The sim and loader threads are still running; nothing after the verdict is observed,
    // so the process ends here instead of tearing them down.
#if SCFA_PLATFORM_WINDOWS
    ::TerminateProcess(::GetCurrentProcess(), static_cast<UINT>(exitCode));
#endif
    std::_Exit(exitCode);
  }

  void ReplayDieHandler(
    const char* const message
  )
  {
    std::println("[{}] FATAL {}", gLabel, message != nullptr ? message : "engine Die()");
    std::println("[{}] VERDICT ended=False mismatches={} crash=True", gLabel, scfa::headless::ChecksumMismatchCount());
    EndProcess(kExitCrash);
  }

#if SCFA_PLATFORM_WINDOWS
  LONG WINAPI ReplayCrashFilter(
    EXCEPTION_POINTERS* const info
  )
  {
    const EXCEPTION_RECORD* const record = info != nullptr ? info->ExceptionRecord : nullptr;
    std::println(
      "[{}] CRASH exception 0x{:08X} at {}",
      gLabel,
      record != nullptr ? record->ExceptionCode : 0ul,
      record != nullptr ? record->ExceptionAddress : nullptr
    );
    std::println("[{}] VERDICT ended=False mismatches={} crash=True", gLabel, scfa::headless::ChecksumMismatchCount());
    EndProcess(kExitCrash);
  }
#else
  /**
   * The POSIX counterpart of the crash filter: a fatal signal is reported as a crash. It takes no memory and waits for
   * no lock, as the crash may have come in the middle of either (platform/posix/FatalSignals.h).
   */
  void ReplayCrashSignal(
    const int signalNumber,
    siginfo_t* const info,
    void*
  )
  {
    char line[512];
    const auto write = [&line](const int length) {
      const std::size_t most = sizeof(line) - 1; // a longer label is cut
      (void)!::write(1, line, std::min(static_cast<std::size_t>(std::max(length, 0)), most));
    };
    const void* const address = info != nullptr ? info->si_addr : nullptr;
    write(std::snprintf(line, sizeof(line), "[%s] CRASH signal %d at %p\n", gLabel.c_str(), signalNumber, address));
    void* frames[64];
    platform::posix::BacktraceSymbolsFd(frames, platform::posix::Backtrace(frames, 64), 1);
    write(
      std::snprintf(
        line,
        sizeof(line),
        "[%s] VERDICT ended=False mismatches=%d crash=True\n",
        gLabel.c_str(),
        scfa::headless::ChecksumMismatchCount()
      )
    );
    std::_Exit(kExitCrash);
  }
#endif

  /**
   * The common services every engine app sets up (`IWinApp::AppInitCommonServices`).
   */
  class ReplayApp final : public moho::IWinApp
  {
  public:
    ReplayApp()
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
   * This program's command line, for the readers it shares with a live player in the game's own process.
   */
  [[nodiscard]] scfa::headless::ArgReader CommandLineArgs()
  {
    return [](const char* const name, const std::size_t count, std::vector<std::string>* const values) {
      fa::vector<fa::string> given;
      if (!moho::CFG_GetArgOption(name, static_cast<std::uint32_t>(count), values != nullptr ? &given : nullptr)) {
        return false;
      }
      if (values != nullptr) {
        values->clear();
        for (const fa::string& value : given) {
          values->emplace_back(value.c_str());
        }
      }
      return true;
    };
  }

  [[nodiscard]] bool ReadOption(
    const char* const name,
    std::string& value
  )
  {
    return scfa::headless::ReadTextOption(CommandLineArgs(), name, value);
  }

  [[nodiscard]] bool ReadIntOption(
    const char* const name,
    int& value,
    bool& bad
  )
  {
    return scfa::headless::ReadNumberOption(CommandLineArgs(), name, value, bad);
  }

  /**
   * A path as UTF-8 text, with the letters that the system's code page doesn't have.
   */
  [[nodiscard]] bool ReadPathOption(
    const char* const name,
    std::string& value
  )
  {
    if (!ReadOption(name, value)) {
      return false;
    }
    value = moho::DISK_PathText(moho::CFG_GetArgPath(name));
    return true;
  }

  void PrintUsage()
  {
    std::println(
      "usage: headless --replay <file.scfareplay or .fafreplay> /init <init.lua> [options]\n  --focus <army|-1>        "
      " army whose "
      "view the sim builds (0-based; -1 observer, default)\n  --digests <file>          write \"beat md5\" for every "
      "checksummed beat\n  --tick-times <file>       write each beat's sim-thread time in microseconds; prints "
      "p50/p95/p99\n  --load-trace <file>       with the beat order of --tick-times: units, entities and Lua heap "
      "every 10 beats, "
      "the 70-tick collections and the driver's dispatch time per beat (issue #779)\n  --sync-keys <file>        write "
      "every top-level Lua Sync key seen, with beat counts\n"
      "  --lua-bad-calls <plan>   call every engine function of the sim's Lua with bad values, report crashes and\n"
      "                            endless calls (tools/lua-badcalls)\n  "
      "--sync-dump <file>        write each beat's Lua Sync bytes (scfa_replays sync-rules compare)\n  --sync-allies "
      "<file>      write each army's allies on the first beat and when they change\n                            "
      "(scfa_replays sync-rules observe)\n  --lua-routing-dump <pre>  with --lua-routing: each view's Sync bytes, to "
      "<pre>_<view>.bin\n  --lua-move-view <b:v:a>   with --lua-routing: at beat b, view v moves to army a\n  "
      "--lua-resync <b:v>        with --lua-routing: at beat b, view v gets a reconnect's resync\n  --focus-switch "
      "<b:a>      at beat b, the sim's focus moves to army a, as a lockstep client's does\n  --state-digests <file>    "
      "write \"beat digest\" of what the sim published, every beat\n  --bot-obs <file>          with --focus: that "
      "army's view (fog of war as its UI shows it) and its player's\n                            commands, one JSON "
      "line per sample (bot training data; docs/reference/SWITCHES.md lists the\n                            switches "
      "it can't "
      "be combined with)\n  --bot-obs-every <beats>   with --bot-obs: one sample every <beats> (default 10, one second "
      "of game time)\n  --predict-trace <file>    with --focus: ground-truth prediction trace JSONL (server-mode "
      "build)\n  --predict-trace-from <b>  with --predict-trace: first beat to emit\n  --predict-trace-to <b>    "
      "with --predict-trace: last beat to emit\n  --fpu-report              at beat 1, every thread's floating-point "
      "control state (sampled): "
      "x87 control word and MXCSR, FPCR on arm64\n  "
      "--keyframe-every <beats>  save the sim between beats every <beats>, as a saved game; size, zlib size, md5, "
      "time\n  --keyframe-first <beat>   with --keyframe-every: the first save at this beat instead of at <beats>\n  "
      "--keyframe-dir <dir>      where the keyframe files go (default: keyframes)\n  --keyframe-keep           keep "
      "the keyframe files after measuring them\n  --keyframe-prepare        for the replay viewer: files get their "
      "names when complete, nothing is measured\n  --keyframe-quiet          with --keyframe-prepare: compressed as "
      "they are saved, named by their tick; the init file can't raise the priority\n  --keyframe-limits "
      "<bytes>:<bytes>\n"
      "                            with --keyframe-every: each keyframe is packed as it is saved and kept, as "
      "<name>.bin.zst,\n                            when it is whole and has at most so many bytes unpacked and "
      "packed; "
      "else nothing\n                            is left of it, and the game goes on\n  --resume-from <file>      "
      "continue the replay from one of its keyframes instead of its start\n  --seek <beat,beat,...>    with "
      "--keyframe-every: move to each beat in turn inside this process, by ending\n                            the "
      "session and restoring the newest keyframe before it, then play to the end;\n                            "
      "--digests, --state-digests and --lane-sizes get one numbered file per session\n  --bone-stats <file>      write "
      "changed bones per beat (CSV) and per blueprint (<file>.blueprints.csv)\n  --lane-sizes <file>      write "
      "per-beat element counts and bytes of every sync lane (CSV)\n  --blueprint-order <file> write every blueprint by "
      "ordinal, in the rules' load order\n  --lua-pairs <file>       write the sim Lua globals' and moho class tables' "
      "pairs() order, before BeginSession\n  --wire-stats <file>      run the wire format's entities lane on every "
      "beat (CSV; server-mode build)\n  --loopback [--loopback-dr <steps> [--loopback-turns <units>]]  every packet "
      "through the wire format and the\n                            client's rebuild; dead reckoning in 1/64-unit "
      "steps, turns in 1/65536 turns\n                            (server-mode build)\n  --command-check           "
      "every command decoded and marshalled again as a client sends it, compared\n                            "
      "(server-mode build)\n  --seats                   the commands through the game server's seats, one per command "
      "source\n                            (server-mode build)\n  --seats-listen <ip:port>  with --seats, Linux: and "
      "each seat's view over UDP to whoever joins as it, uid\n                            the source's index, token "
      "seat-<uid> (--view-pipeline: its threads)\n  --target-audit            with --seats-listen: how many recorded "
      "targets a server's view wouldn't have held\n  --pose-budget-kbps <n>    with --seats-listen or --view-bench: "
      "each view's pose lane within n KB/s, as the\n                            server's (plan WP8.2)\n  --pose-check  "
      "            with --seats-listen: each view's pose lane applied to a copy of its client's poses,\n               "
      "             every unit it isn't owed compared with the server's (plan WP8.2)\n  --pose-tracks <0|1>       "
      "with --seats-listen or --view-bench: as the server's (plan WP8.5, default 1)\n  --pose-still-first <0|1>  "
      "with --seats-listen or --view-bench: as the server's (plan WP8.5, default 1)\n  --oracle-check            the "
      "visibility oracle for the --focus army against what the sim publishes,\n                            every "
      "entity and beat (server-mode build)\n  --oracle-digests <file>  with --oracle-check: per beat, the oracle's "
      "answers for every army (unfocused)\n                            or for the focus army, one digest line each\n  "
      "--changeset-check         the sync walk's change set against its packet, every beat (server-mode build;\n       "
      "                     not with --oracle-check)\n  --view-packets <army> <file>  per beat, a digest of each "
      "entity lane of that army's packet: rebuilt\n                            from the change set when unfocused, the "
      "sim's own when focused on the army\n                            (server-mode build; not with the other two "
      "checks)\n  --view-packets-entries <file>  with --view-packets: one line per record (beat, lane, id, digest),\n  "
      "                          so two runs can be compared entry by entry\n  --view-packets-entries-every <n>  with "
      "--view-packets-entries: the records of every nth beat only\n  --view-frames <file>      unfocused: every army's "
      "frame per beat (CSV: entities, withheld, delta bytes),\n                            each decoded again and "
      "compared (server-mode build; not with the checks above)\n  --view-ids                with --view-frames: blips, "
      "foreign projectiles and foreign command ids renumbered\n                            per view, and every "
      "renumbered id checked to map back to its sim id\n  --view-loss <percent> [--view-ack-delay <beats>]  with "
      "--view-frames: every view's frames also go over a\n                            simulated channel that loses "
      "that share of frames and acknowledges late; each\n                            frame is encoded against the "
      "newest acknowledged one and must decode exactly\n  --view-bench <file>       unfocused: only the server's view "
      "work per beat (views with their own ids, every\n                            lane encoded for every client), "
      "timed (CSV: build, send and beat ms, entities,\n                            bytes; server-mode build; not with "
      "the checks above)\n  --keep-client-data        keep what only a client reads: model vertices and indices, the "
      "session's and the rules' blueprint tables, files read from archives, what effects draw, the pose handles kept "
      "for a client\n  --any-mod-version         play a replay whose mod folders hold another version than it was "
      "recorded with (it is refused otherwise)\n  --view-bench-check        with --view-bench: every view's kept frame "
      "is compared with one built "
      "whole\n  --lua-routing             with --view-bench: the Lua lane too: each player's Sync routed "
      "(remote/SyncRouting.h)\n  --view-pipeline <n>       with --view-bench: n threads finish the views while the sim "
      "goes on (default 0: it waits)\n  --view-teams              with --view-pipeline: one view per team and each "
      "player's own units\n  --view-armies <n,n,...>   with --view-bench: views for these army indices only, as a "
      "host of those players\n                            builds them: two hosts of one player must send it the same\n "
      " "
      "--view-tables             with --view-bench: the session tables as a server keeps them "
      "(sounds, names, unit\n                            stats, deposits and terrain edits), each beat's record "
      "written\n  --stats-every <beats>     with --view-tables: each unit's stats read every <beats> beats (default "
      "4)\n  --view-poses              with --view-bench: each view's pose lane (the units' bones) as a server sends "
      "it\n  --view-effects            with --view-bench: each view's effects lane routed and with every op, "
      "compared\n  --effect-dump <prefix>    with --view-effects --view-poses --keep-client-data --focus <army>: each "
      "effect of\n                            that army, lockstep against its server-mode client hosting its view's "
      "lane\n                            (<prefix>.lockstep.csv, .client.csv, .join.txt)\n  --pose-dump <prefix>      "
      "with --view-poses --keep-client-data --focus <army>: every unit that\n                            "
      "army sees, drawn by lockstep and by its server-mode client applying its view's pose\n                          "
      "  lane, bone by bone (<prefix>.beats.csv, .worst.csv, .summary.txt)\n  --pose-camera <x,z,half>  with "
      "--view-bench --focus <army>: that army's client reports a top-down camera over\n                            "
      "this square (the pose budget's order; --pose-dump also compares the units in it)\n  --effect-dump-centred     "
      "with --effect-dump: the effect curves' random spread held at its centre in both\n                            "
      "runtimes, so each emitter's counts compare one for one\n  --view-commands           with --view-bench: each "
      "view's command-records lane as a server sends it, read back\n  --command-dump <file>     with --view-commands "
      "(serial views): per beat and unit, an army's command queues as\n                            its client holds "
      "them: with --focus <army> lockstep's, unfocused with\n                            --command-dump-army <army> "
      "its server-mode client's; two runs compare line for line\n  --view-dump <file>       with --view-bench: what "
      "each player's client holds every 2000 beats, to compare two runs\n"
      "  --view-dump-every <n> [--view-dump-until <beat>]  with --view-dump: every n beats instead, up to a beat,\n"
      "                            each record also as its client holds it, and each frame's created and\n"
      "                            changed records with their field masks\n"
      "  --view-bytes <file>      with --view-bench: each lane's size and a hash of its bytes, per beat and view\n"
      "                            (CSV), to compare two machines' runs of one replay (issue #718)\n"
      "  --view-lane-text <beat>  with --view-bytes: the effects and pose lanes as text for 100 beats from this\n"
      "                            one, to <file>.lanes.txt (serial views)\n"
      "  --parallel-views          with "
      "--view-frames or --view-bench: the views are built on the sim's workers\n  --cpus <list>             run on "
      "these CPUs only, for example 8-15 or 0,2,4,6; a CPU set from taskset or a\n                            "
      "container counts too, and FAF's init scripts cannot change it\n  --sync-policy <file>      with --lua-routing: "
      "route each Sync key by this policy file instead of the\n                            compiled table "
      "(scfa_replays sync-rules generate writes them)\n  --spy                     with --view-bench --lua-routing: "
      "every Lua key each view receives checked;\n                            with --view-frames: every view's decoded "
      "frame checked against the oracle and\n                            for names of entities its client does not "
      "hold\n  --view-audit              with --view-bench: srv_ViewAudit 1, the server's own audit of every view's "
      "Lua\n                            keys and ids, command records and army records (counted as failures)\n  "
      "--inbound-check           with --view-ids: every command sent again in its army's view ids and translated\n     "
      "                       back as the server would; it must marshal to the same bytes\n  --launch-check           "
      "rebuild the header's launch with BuildLaunchInfo and compare (plays nothing)\n  --disk-trace <file>       write "
      "every file the engine finds, reads or maps and every directory listing\n  --path-spelling <file>    Linux: "
      "write each path found on disk only by ignoring case, as asked and as on disk\n  --rejoin-source <n>       play "
      "as this command source of a live game, every other client fed from the\n                            replay "
      "(needs --focus on its army); the rehearsal of a rejoin\n  --rejoin-beat <n>         with --rejoin-source: the "
      "driver issues this client's beats after this one\n  --rejoin-peers <list>     no replay: take seat "
      "--rejoin-source back in a running game from these peers,\n                            written "
      "address:port=source,...; needs the seat's key (/rejoinkeyfile)\n  --rejoin-port <n>         with "
      "--rejoin-peers: this client's game port\n  --live-match <file>       no replay: play as --live-uid <id> in a "
      "live lockstep game of this server\n"
      "                            match file, linked to its other human players over native links; with\n"
      "                            --live-signal-dir <dir> (shared ICE signalling), --live-bind <addr>,\n"
      "                            --live-ice-servers <json>, --live-relay, --live-connect-seconds <s>,\n"
      "                            --live-tunnel <address:port> (the links go through this PC's game),\n"
      "                            --live-own-links (with it: links of its own too, used once they are up),\n"
      "                            --orders <schedule>, --order-log <csv>, --beat-log <csv>, --link-log <csv>,\n"
      "                            --stop-beat <n> (issue #529, tools/netcompare), --record <replay> (issue #608),\n"
      "                            --record-seal <file>: what the replay is known by (issue #1488)\n"
      "                            --live-carried-orders <schedule>: the orders of the players the match's\n"
      "                            MatchCarried table gives this one to carry; --live-quit-beat <n>: end at\n"
      "                            once at this beat, as a crash; --live-beat-work-ms <n>: this player's PC\n"
      "                            takes n ms longer over every beat, as a slow PC does (issue #724);\n"
      "                            --live-eject-seconds <s>: eject a player\n"
      "                            whose link has been down this long or who has held the game up this\n"
      "                            long; --live-carried-leave <uid> <beat>:\n"
      "                            that carried player leaves the game at that beat (issue #719);\n"
      "                            --live-host-listen <ip:port>: serve the match's carried players there, as\n"
      "                            a game server serves its players (scfa_server_probe plays one; their\n"
      "                            tokens are the match's MatchTokens; --view-pipeline: its threads;\n"
      "                            --live-host-digests <csv>: each view message's beat, army, size and hash,\n"
      "                            to compare two hosts of one game; --live-host-beat-clock: the views carry\n"
      "                            the beat's time, not this host's clock) (issue #720); --live-own-seat:\n"
      "                            this player's own army is served there too, to a game window that joins\n"
      "                            as this player and gives its orders (not with --orders);\n"
      "                            --live-wait-players <s>: the first beat waits up to that long for the\n"
      "                            players this one serves from the start to load; --live-host-alter-beat <n>:\n"
      "                            from that beat this host's views carry altered values (issue #721);\n"
      "                            --live-carried-gone-seconds <s>: a carried player with no link to the\n"
      "                            simulating player that serves it for that long has its command source\n"
      "                            ended (default 30, 0: never); --live-keep-ejected: a simulating player\n"
      "                            that is ejected keeps its army and becomes a carried player\n"
      "                            with three or more simulating players the state most of them hold is the\n"
      "                            game: the others eject a player whose state differs, and that player\n"
      "                            leaves (issue #723); --live-alter-state-beat <n>: this player's state is\n"
      "                            altered at that beat, to test it; --live-takeover-port <port>: this\n"
      "                            simulating player's game port, where a carried player whose key the\n"
      "                            match's MatchSeatKeys gives may ask for the seat kept for it;\n"
      "                            --live-takeover-from <uid@ip:port,...>: this player is a carried player\n"
      "                            and becomes a simulating one: it asks those simulating players for its\n"
      "                            seat (the first sends a save) with the key in /rejoinkeyfile (issue #725);\n"
      "                            --live-takeover-seconds <s>: a carried player that was given its seat and\n"
      "                            holds the game up that long is ejected from it and stays carried (default\n"
      "                            120, 0: never); --live-parent <pid>, not on Windows: this program ends when\n"
      "                            that process, which started it, does (issue #720)\n"
      "  --make-seat-key           no game: makes a seat key in the file /rejoinkeyfile names and prints its\n"
      "                            public half, for a match file's MatchSeatKeys (issue #725)\n"
      "  --play-missing-fixes      play a recording that needs sim fixes this build doesn't have, and desyncs\n"
      "  --checksum-period <n>     sim_ChecksumPeriod for this run (default: "
      "the game's, 50)\n  --lead <n>                beats the sim may run ahead (sim_ReplayLead, default 10)\n  --pace "
      "<ms>               one beat per this many ms, as a live game plays (100 is speed 0); time a late\n              "
      "              beat loses is not made up, and the run prints how much was lost\n  --timeout <minutes>       give "
      "up after this long (default 180)\n  --label <text>            prefix for every printed line\n  engine flags as "
      "in the game: /log <file>, /synclog <dir>, /simworkers <n>,\n  /con <name=value;...>, /prefs <file>, "
      "/noversioncheck"
    );
  }

  /**
   * `/con name=value;name2=value2`, as `InitializeSessionFromCommandLine` runs it.
   */
  void RunStartupConsoleCommands()
  {
    fa::vector<fa::string> args;
    if (!moho::CFG_GetArgOption("/con", 1, &args) || args.empty()) {
      return;
    }
    std::string commands = args[0].c_str();
    std::replace(commands.begin(), commands.end(), '=', ' ');
    std::size_t begin = 0;
    while (begin <= commands.size()) {
      const std::size_t end = std::min(commands.find(';', begin), commands.size());
      if (end > begin) {
        moho::CON_Execute(commands.substr(begin, end - begin).c_str());
      }
      begin = end + 1;
    }
  }
} // namespace

int HEADLESS_Main(
  int argc,
  char** argv
)
{
  (void)argc;
  (void)argv;
  (void)scfa::diag::DiagLogPath(); // made before there are other threads or a crash handler
#if SCFA_PLATFORM_WINDOWS
  ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  ::SetUnhandledExceptionFilter(&ReplayCrashFilter);
#else
  std::setvbuf(stdout, nullptr, _IOLBF, 0); // each line is out at once: a crash can't send on what waits in a buffer
  if (const int refused = platform::posix::TakeSignals(&ReplayCrashSignal, 0); refused != 0) {
    std::println("[headless] the system refused a handler for signal {}", refused);
  }
#endif
  scfa::SetDieHandler(&ReplayDieHandler);
  scfa::RefusalsEndTheProgram();

  // Issue #725: a key for the seat a match keeps for a carried player; its public half goes into the match file.
  if (moho::CFG_GetArgOption("--make-seat-key", 0, nullptr)) {
    if (!moho::REJOIN_CreateKey()) {
      return kExitBadInput;
    }
    std::string hex;
    for (const std::uint8_t byte : moho::REJOIN_PublicKey()) {
      hex += std::format("{:02x}", byte);
    }
    std::println("seat key: {}", hex);
    return 0;
  }

  scfa::headless::SReplayOptions options{};
  bool bad = false;
  (void)ReadOption("--label", gLabel);
  options.label = gLabel;
  const bool liveRejoin = ReadOption("--rejoin-peers", options.rejoinPeers);
  // Issue #529: one player of a live lockstep game (LiveLockstep.h).
  const bool liveGame = ReadOption("--live-match", options.live.matchPath);
  if (
    (!ReadPathOption("--replay", options.replayPath) && !liveRejoin && !liveGame) ||
    !moho::CFG_GetArgOption("/init", 1, nullptr)
  ) {
    PrintUsage();
    return kExitBadInput;
  }
  (void)ReadIntOption("--focus", options.focusArmy, bad);
  (void)ReadIntOption("--rejoin-source", options.rejoinSource, bad);
  (void)ReadIntOption("--rejoin-port", options.rejoinPort, bad);
  (void)ReadIntOption("--rejoin-beat", options.rejoinBeat, bad);
  if (liveGame) {
    if (!scfa::headless::LIVE_Available()) {
      std::println(stderr, "[{}] --live-match: this build has no live lockstep mode", gLabel);
      return kExitBadInput;
    }
    if (const auto read = scfa::headless::ReadLiveOptions(CommandLineArgs(), options.live, bad); !read) {
      std::println(stderr, "[{}] {}", gLabel, read.error());
      return kExitBadInput;
    }
  }
  (void)ReadOption("--digests", options.digestPath);
  (void)ReadOption("--tick-times", options.tickTimesPath);
  (void)ReadOption("--load-trace", options.loadTracePath);
  (void)ReadOption("--effect-ops", options.effectOpsPath);       // plan WP9.1
  (void)ReadOption("--effect-record", options.effectRecordPath); // plan WP9.1
  (void)ReadOption("--sync-keys", options.syncKeysPath);
  (void)ReadOption("--sync-dump", options.syncDumpPath);
  (void)ReadOption("--sync-allies", options.syncAlliesPath);
  (void)ReadOption("--lua-routing-dump", options.luaRoutingDump);
  std::string beatStep;
  if (
    ReadOption("--lua-move-view", beatStep) &&
    std::sscanf(beatStep.c_str(), "%d:%d:%d", &options.luaMoveBeat, &options.luaMoveView, &options.luaMoveArmy) != 3
  ) {
    bad = true;
  }
  if (
    ReadOption("--lua-resync", beatStep) &&
    std::sscanf(beatStep.c_str(), "%d:%d", &options.luaResyncBeat, &options.luaResyncView) != 2
  ) {
    bad = true;
  }
  if (
    ReadOption("--focus-switch", beatStep) &&
    std::sscanf(beatStep.c_str(), "%d:%d", &options.focusSwitchBeat, &options.focusSwitchArmy) != 2
  ) {
    bad = true;
  }
  (void)ReadOption("--sync-writers", options.syncWritersPath);
  (void)ReadOption("--lua-bad-calls", options.luaBadCallsPath);
  (void)ReadOption("--wire-stats", options.wireStatsPath);
  (void)ReadOption("--state-digests", options.stateDigestPath);
  (void)ReadOption("--bot-obs", options.botObsPath);
  if (ReadIntOption("--bot-obs-every", options.botObsEvery, bad) && options.botObsEvery < 1) {
    bad = true;
  }
  (void)ReadOption("--predict-trace", options.predictTracePath);
  if (ReadIntOption("--predict-trace-from", options.predictTraceFrom, bad) && options.predictTraceFrom < 0) {
    bad = true;
  }
  if (ReadIntOption("--predict-trace-to", options.predictTraceTo, bad) && options.predictTraceTo < 0) {
    bad = true;
  }
  (void)ReadOption("--lane-sizes", options.laneSizesPath);
  (void)ReadOption("--blueprint-order", options.blueprintOrderPath);
  (void)ReadOption("--lua-pairs", options.luaPairsPath);
  (void)ReadOption("--bone-stats", options.boneStatsPath);
  options.fpuReport = moho::CFG_GetArgOption("--fpu-report", 0, nullptr);
  (void)ReadIntOption("--keyframe-every", options.keyframeEvery, bad);
  (void)ReadIntOption("--keyframe-first", options.keyframeFirst, bad);
  if (!ReadPathOption("--keyframe-dir", options.keyframeDir)) {
    options.keyframeDir = "keyframes";
  }
  options.keyframeKeep = moho::CFG_GetArgOption("--keyframe-keep", 0, nullptr);
  options.keyframePrepare = moho::CFG_GetArgOption("--keyframe-prepare", 0, nullptr);
  if (options.keyframePrepare) {
    // The replay viewer's hidden copy has to stay ahead of the viewer. Two workers take about a tenth off the time of
    // its sim, and four hardly more: they wait for the next job without sleeping, so each costs a quarter of a CPU.
    moho::gSimDefaultWorkers = 2;
  }
  if (options.keyframePrepare && moho::CFG_GetArgOption("--keyframe-quiet", 0, nullptr)) {
    options.keyframeLimits.emplace(); // packed, however large
  }
  if (std::string text; ReadOption("--keyframe-limits", text)) {
    scfa::headless::SKeyframeLimits& limits = options.keyframeLimits.emplace();
    const char* const end = text.data() + text.size();
    const auto [colon, first] = std::from_chars(text.data(), end, limits.raw);
    const bool pair = first == std::errc{} && colon != end && *colon == ':';
    const auto [rest, second] =
      pair ? std::from_chars(colon + 1, end, limits.packed) : std::from_chars_result{colon, std::errc{}};
    bad = bad || !pair || second != std::errc{} || rest != end || options.keyframeEvery <= 0;
  }
#if !SCFA_PLATFORM_WINDOWS
  // The replay viewer's preparer (moho/sim/ReplayTimeline.cpp) ends with the game that started it;
  // on Windows the game's job object does that. Added in our engine implementation (issue #720): so does the
  // simulating program of a game with carried players (online/SimulatingProgram.cpp).
  if (int parent = 0; ReadIntOption("--keyframe-parent", parent, bad) || ReadIntOption("--live-parent", parent, bad)) {
    if (const std::error_code refused = platform::posix::ExitWithParent(parent)) {
      std::println(stderr, "[{}] the system can't end it with the game that started it: {}", gLabel, refused.message());
      return kExitBadInput;
    }
  }
#endif
  (void)ReadPathOption("--resume-from", options.resumeFrom);
  std::vector<int> seekPlan;
  {
    std::string seekText;
    if (ReadOption("--seek", seekText)) {
      for (std::size_t begin = 0; begin < seekText.size();) {
        const std::size_t end = std::min(seekText.find(',', begin), seekText.size());
        seekPlan.push_back(std::atoi(seekText.substr(begin, end - begin).c_str()));
        begin = end + 1;
      }
      // A session starts from an unpacked keyframe.
      bad = bad || seekPlan.empty() || options.keyframeEvery <= 0 || !options.resumeFrom.empty() ||
        options.keyframeLimits.has_value();
    }
  }
  options.loopback = moho::CFG_GetArgOption("--loopback", 0, nullptr);
  options.commandCheck = moho::CFG_GetArgOption("--command-check", 0, nullptr);
  options.seats = moho::CFG_GetArgOption("--seats", 0, nullptr);
  (void)ReadOption("--seats-listen", options.seatsListen);
  (void)ReadIntOption("--pose-budget-kbps", options.poseBudgetKbps, bad);
#if SCFA_SERVER_MODE
  // The pose switches live in src/remote, which only a server-mode build compiles.
  {
    int poseTracks = 1;
    if (ReadIntOption("--pose-tracks", poseTracks, bad)) {
      scfa::remote::SetPoseTracksSwitch(poseTracks != 0); // plan WP8.5, as the server's
    }
    int poseStillFirst = 1;
    if (ReadIntOption("--pose-still-first", poseStillFirst, bad)) {
      scfa::remote::SetPoseStillFirstSwitch(poseStillFirst != 0); // plan WP8.5, as the server's
    }
  }
#endif
  options.poseCheck = moho::CFG_GetArgOption("--pose-check", 0, nullptr);
  options.targetAudit = moho::CFG_GetArgOption("--target-audit", 0, nullptr);
  options.oracleCheck = moho::CFG_GetArgOption("--oracle-check", 0, nullptr);
  if (ReadOption("--oracle-digests", options.oracleDigestsPath)) {
    options.oracleCheck = true;
  }
  options.changeSetCheck = moho::CFG_GetArgOption("--changeset-check", 0, nullptr);
  {
    fa::vector<fa::string> viewArgs;
    if (moho::CFG_GetArgOption("--view-packets", 2, &viewArgs) && viewArgs.size() == 2) {
      options.viewPacketsArmy = std::atoi(viewArgs[0].c_str());
      options.viewPacketsPath = viewArgs[1].c_str();
    }
  }
  (void)ReadOption("--view-packets-entries", options.viewPacketsEntriesPath);
  (void)ReadOption("--view-frames", options.viewFramesPath);
  (void)ReadOption("--view-bench", options.viewBenchPath);
  options.viewIds = moho::CFG_GetArgOption("--view-ids", 0, nullptr);
  if (
    ReadIntOption("--view-loss", options.viewLossPercent, bad) &&
    (options.viewLossPercent < 0 || options.viewLossPercent > 100)
  ) {
    bad = true;
  }
  if (ReadIntOption("--view-ack-delay", options.viewAckDelay, bad) && options.viewAckDelay < 0) {
    bad = true;
  }
  options.luaRouting = moho::CFG_GetArgOption("--lua-routing", 0, nullptr);
  options.parallelViews = moho::CFG_GetArgOption("--parallel-views", 0, nullptr);
  options.viewTeams = moho::CFG_GetArgOption("--view-teams", 0, nullptr);
  if (std::string armies; ReadOption("--view-armies", armies)) {
    std::istringstream list(armies);
    for (std::string army; std::getline(list, army, ',');) {
      const int index = platform::ReadInt(army.c_str());
      if (army.empty() || army.find_first_not_of("0123456789") != std::string::npos || index > 31) {
        bad = true;
      } else {
        options.viewArmies |= std::uint32_t{1} << index;
      }
    }
    bad = bad || options.viewArmies == 0u;
  }
  options.viewTables = moho::CFG_GetArgOption("--view-tables", 0, nullptr);
  options.viewPoses = moho::CFG_GetArgOption("--view-poses", 0, nullptr);
  options.viewEffects = moho::CFG_GetArgOption("--view-effects", 0, nullptr);
  (void)ReadOption("--effect-dump", options.effectDumpPath); // plan WP9.5
  options.effectDumpCentred = moho::CFG_GetArgOption("--effect-dump-centred", 0, nullptr);
  (void)ReadOption("--pose-dump", options.poseDumpPath);                        // plan WP8.4
  options.viewCommands = moho::CFG_GetArgOption("--view-commands", 0, nullptr); // plan WP5.14
  (void)ReadOption("--command-dump", options.commandDumpPath);
  (void)ReadIntOption("--command-dump-army", options.commandDumpArmy, bad);
  if (std::string camera; ReadOption("--pose-camera", camera)) {
    if (
      std::sscanf(camera.c_str(), "%f,%f,%f", &options.poseCameraX, &options.poseCameraZ, &options.poseCameraHalf) !=
        3 ||
      options.poseCameraHalf <= 0.0f
    ) {
      bad = true;
    }
  }
  if (std::string statsEvery; ReadOption("--stats-every", statsEvery)) {
    options.statsEvery = std::atoi(statsEvery.c_str());
  }
  (void)ReadOption("--view-dump", options.viewDumpPath);
  (void)ReadOption("--view-bytes", options.viewBytesPath);
  (void)ReadIntOption("--view-lane-text", options.viewLaneTextBeat, bad);
  (void)ReadIntOption("--view-dump-every", options.viewDumpEvery, bad);
  (void)ReadIntOption("--view-dump-until", options.viewDumpUntil, bad);
  if (ReadIntOption("--view-pipeline", options.viewPipelineThreads, bad) && options.viewPipelineThreads < 0) {
    bad = true;
  }
  {
    std::string cpuList;
    bool refused = false;
    if (ReadOption("--cpus", cpuList)) {
      if (const auto assigned = moho::AssignProcessCpus(cpuList.c_str()); !assigned) {
        std::println("[{}] --cpus {}: {}", gLabel, cpuList, assigned.error());
        bad = true;
        refused = true;
      }
    }
    if (!refused) {
      moho::LockAssignedProcessCpus();
      if (moho::ProcessCpusAreLocked()) {
        DWORD_PTR processMask = 0;
        DWORD_PTR systemMask = 0;
        (void)::GetProcessAffinityMask(::GetCurrentProcess(), &processMask, &systemMask);
        std::println(
          "[{}] assigned CPU mask {:x} of {:x}; scripts cannot change it",
          gLabel,
          static_cast<unsigned long long>(processMask),
          static_cast<unsigned long long>(systemMask)
        );
      }
    }
  }
  options.viewBenchCheck = moho::CFG_GetArgOption("--view-bench-check", 0, nullptr);
  options.keepClientData = moho::CFG_GetArgOption("--keep-client-data", 0, nullptr);
  options.anyModVersion = moho::CFG_GetArgOption("--any-mod-version", 0, nullptr);
  options.spy = moho::CFG_GetArgOption("--spy", 0, nullptr);
  options.inboundCheck = moho::CFG_GetArgOption("--inbound-check", 0, nullptr);
  // --bot-obs: one army's view from the game's first beat, with the decoder's one message observer and the sim's one
  // sync observer to itself. --command-check, --inbound-check and --target-audit use the first too, --oracle-check,
  // --changeset-check, --loopback and the --view-* checks the second, and --seats adds decoders of its own on other
  // threads; --focus-switch hands the view to another army; --resume-from, --seek and a rejoin start in
  // the middle of the game.
  if (
    !options.botObsPath.empty() &&
    (options.focusArmy < 0 || options.commandCheck || options.inboundCheck || options.targetAudit ||
     options.oracleCheck || options.changeSetCheck || !options.viewPacketsPath.empty() ||
     !options.viewFramesPath.empty() || !options.viewBenchPath.empty() || options.loopback || options.seats ||
     !options.seatsListen.empty() || options.focusSwitchBeat >= 0 || !options.resumeFrom.empty() || !seekPlan.empty() ||
     options.rejoinSource >= 0 || liveRejoin)
  ) {
    std::println(
      "[{}] --bot-obs needs --focus on an army, and not --command-check, --inbound-check, --target-audit, "
      "--oracle-check, --changeset-check, --view-packets, --view-frames, --view-bench, --loopback, --seats, "
      "--focus-switch, --resume-from, --seek or a rejoin",
      gLabel
    );
    bad = true;
  }
  if (!options.predictTracePath.empty()) {
    if (
      options.predictTraceFrom >= 0 && options.predictTraceTo >= 0 && options.predictTraceFrom > options.predictTraceTo
    ) {
      std::println("[{}] --predict-trace-from must be <= --predict-trace-to", gLabel);
      bad = true;
    }
    if (
      options.focusArmy < 0 || !options.botObsPath.empty() || options.commandCheck || options.inboundCheck ||
      options.targetAudit || options.oracleCheck || options.changeSetCheck || !options.viewPacketsPath.empty() ||
      !options.viewFramesPath.empty() || !options.viewBenchPath.empty() || options.loopback || options.seats ||
      !options.seatsListen.empty() || options.focusSwitchBeat >= 0 || !options.resumeFrom.empty() ||
      !seekPlan.empty() || options.rejoinSource >= 0 || liveRejoin
    ) {
      std::println(
        "[{}] --predict-trace needs --focus on an army, and not --bot-obs, --command-check, --inbound-check, "
        "--target-audit, --oracle-check, --changeset-check, --view-packets, --view-frames, --view-bench, --loopback, "
        "--seats, --focus-switch, --resume-from, --seek or a rejoin",
        gLabel
      );
      bad = true;
    }
  }
  if (options.inboundCheck && (!options.viewIds || options.commandCheck)) {
    std::println("[{}] --inbound-check needs --view-frames and --view-ids, and not --command-check", gLabel);
    bad = true;
  }
  if (
    (options.oracleCheck ? 1 : 0) + (options.changeSetCheck ? 1 : 0) + (options.viewPacketsPath.empty() ? 0 : 1) +
      (options.viewFramesPath.empty() ? 0 : 1) + (options.viewBenchPath.empty() ? 0 : 1) + (options.loopback ? 1 : 0) >
    1
  ) {
    std::println(
      "[{}] --oracle-check, --changeset-check, --view-packets, --view-frames, --view-bench and --loopback (its grid "
      "copies) all observe the sync walk: one at a time",
      gLabel
    );
    return kExitBadInput;
  }
  (void)ReadIntOption("--loopback-dr", options.loopbackDeadReckoning, bad);
  (void)ReadIntOption("--loopback-turns", options.loopbackTurnTolerance, bad);
  (void)ReadIntOption("--checksum-period", options.checksumPeriod, bad);
  options.playMissingFixes = moho::CFG_GetArgOption("--play-missing-fixes", 0, nullptr);
  (void)ReadIntOption("--lead", options.replayLead, bad);
  (void)ReadIntOption("--pace", options.paceMs, bad);
  (void)ReadIntOption("--timeout", options.timeoutMinutes, bad);
  if (
    ReadIntOption("--view-packets-entries-every", options.viewPacketsEntriesEvery, bad) &&
    options.viewPacketsEntriesEvery < 1
  ) {
    bad = true;
  }
  if (bad) {
    PrintUsage();
    return kExitBadInput;
  }
#if !SCFA_SERVER_MODE
  // The wire format and the remote client (src/remote) are built only with SCFA_SERVER_MODE.
  if (
    !options.wireStatsPath.empty() || options.loopback || options.commandCheck || options.seats ||
    options.oracleCheck || options.changeSetCheck || !options.viewPacketsPath.empty() ||
    !options.viewFramesPath.empty() || !options.viewBenchPath.empty() || !options.predictTracePath.empty() ||
    !options.botObsPath.empty()
  ) {
    std::println(
      "[{}] --wire-stats, --loopback, --command-check, --seats, --oracle-check, --changeset-check, --view-packets, "
      "--view-frames, --view-bench, --predict-trace and --bot-obs need a server-mode build (SCFA_SERVER_MODE, on "
      "unless built without it)",
      gLabel
    );
    return kExitBadInput;
  }
#else
  // `--sync-policy <file>`: the Lua routing answers from a policy file (scfa_replays sync-rules) instead of the
  // compiled table, so a generated policy runs through the spy without a rebuild.
  if (std::string policyPath; ReadOption("--sync-policy", policyPath)) {
    if (auto used = scfa::remote::UseSyncPolicyFile(policyPath); !used) {
      std::printf("[%s] --sync-policy: %s\n", gLabel.c_str(), used.error().c_str());
      return kExitBadInput;
    }
    std::printf(
      "[%s] sync policy %s: %zu keys, FAF game version %s\n",
      gLabel.c_str(),
      policyPath.c_str(),
      scfa::remote::SyncKeyRoutes().size(),
      scfa::remote::SyncPolicyGameVersionsText().c_str()
    );
  }
  // `--view-audit` (plan WP6.9): `srv_ViewAudit 1`, as `/con srv_ViewAudit=1` sets it, for the views a run builds.
  if (moho::CFG_GetArgOption("--view-audit", 0, nullptr)) {
    scfa::remote::SetViewAuditSwitch(true);
  }
#endif
  std::println("[{}] replay {}", gLabel, options.replayPath);
  std::fflush(stdout);

  // From the first mount on, so the trace holds everything the run needs.
  std::string diskTracePath;
  if (ReadOption("--disk-trace", diskTracePath)) {
    std::FILE* const diskTrace = std::fopen(diskTracePath.c_str(), "w");
    if (diskTrace == nullptr) {
      std::println("[{}] --disk-trace: cannot write {}", gLabel, diskTracePath);
      return kExitBadInput;
    }
    moho::DISK_SetAccessTrace(diskTrace);
  }
#if !SCFA_PLATFORM_WINDOWS
  std::string pathSpellingPath;
  if (ReadOption("--path-spelling", pathSpellingPath)) {
    std::FILE* const pathSpelling = std::fopen(pathSpellingPath.c_str(), "w");
    if (pathSpelling == nullptr) {
      std::printf("[%s] --path-spelling: cannot write %s\n", gLabel.c_str(), pathSpellingPath.c_str());
      return kExitBadInput;
    }
    SCFA_SetPathSpellingTrace(pathSpelling);
  }
#endif

  // Nothing here draws or runs a UI: models keep what the sim reads (`RScmResource::DropGeometry`),
  // and the session's Lua state gets no copy of the blueprints.
  const bool keepClientData = moho::CFG_GetArgOption("--keep-client-data", 0, nullptr);
  moho::RScmResource::SetKeepGeometry(keepClientData);
  moho::WLD_SetSessionKeepsBlueprints(keepClientData);
  moho::CZipFile::SetKeepEntryData(keepClientData);
  moho::EFFECT_SetLifetimeOnly(!keepClientData);
  // `--bone-stats` reads the poses in the sim's packets.
  moho::POSE_SetKeepClientHandles(keepClientData || moho::CFG_GetArgOption("--bone-stats", 0, nullptr));

  // `WinMain` / `CScApp::CScApp`.
  moho::APP_InitializeIdentity();

  // `WIN_AppExecute` builds the window library's application object here; headless links only the
  // simulation and has no window shell.
#if SCFA_PLATFORM_WINDOWS
  (void)::CoInitialize(nullptr);
#endif
  moho::PLAT_Init();

  // `CScApp::Init`, without the splash, fonts, UI manager and device.
  platform::UseBaselineCrtMath(); // the same C runtime math results on every processor
  ReplayApp app;
  if (!app.Init()) {
    std::println("[{}] VERDICT ended=False mismatches=0 crash=True", gLabel);
    EndProcess(kExitCrash);
  }
  fa::vector<fa::string> preferenceArgs;
  if (moho::CFG_GetArgOption("/prefs", 1, &preferenceArgs) && !preferenceArgs.empty()) {
    moho::USER_LoadPreferences(preferenceArgs[0]);
  } else {
    moho::USER_LoadPreferences(fa::string("Game.prefs"));
  }
  // The game runs /lua/userInit.lua in the user Lua state here; headless has no user state
  // (headless/ReplayLuaState.h).

  // `WIN_AppExecute`, before its frame loop.
  platform::SetX87PrecisionControl(_PC_24);

  // `InitializeSessionFromCommandLine`, up to the `/replay` path.
  RunStartupConsoleCommands();
  moho::PlaceCurrentThread(moho::EThreadRole::Main);

  if (moho::CFG_GetArgOption("--launch-check", 0, nullptr)) {
    // Plan WP2.10: the header against `BuildLaunchInfo`; plays nothing.
    std::string expectPath;
    (void)ReadOption("--launch-expect", expectPath);
    const scfa::headless::SLaunchCheckResult check = scfa::headless::RunLaunchCheck(options.replayPath, expectPath);
    if (!check.ran) {
      std::println("[{}] LAUNCHCHECK error: {}", gLabel, check.error);
      std::fflush(stdout);
      EndProcess(kExitBadInput);
    }
    std::println("[{}] {}", gLabel, check.report);
    std::fflush(stdout);
    EndProcess(check.differences == 0 ? 0 : 1);
  }

  scfa::headless::InstallChecksumWatch(gLabel);
  const scfa::headless::SReplayResult result =
    seekPlan.empty() ? scfa::headless::RunReplay(options) : scfa::headless::RunSeekPlan(options, seekPlan);

  const char* const label = gLabel.c_str();
  if (!result.error.empty()) {
    std::println("[{}] ERROR {}", label, result.error);
  }
  if (!result.wireSummary.empty()) {
    std::println("[{}] {}", label, result.wireSummary);
  }
  if (!result.syncWritersSummary.empty()) {
    std::println("[{}] {}", label, result.syncWritersSummary);
  }
  if (!result.loopbackSummary.empty()) {
    std::string summary = result.loopbackSummary;
    for (std::size_t at = 0; (at = summary.find('\n', at)) != std::string::npos; at += 2 + gLabel.size() + 1) {
      summary.replace(at, 1, "\n[" + gLabel + "] ");
    }
    std::println("[{}] {}", label, summary);
  }
  if (!result.inboundSummary.empty()) {
    std::println("[{}] {}", label, result.inboundSummary);
  }
  if (!result.commandSummary.empty()) {
    std::println("[{}] {}", label, result.commandSummary);
  }
  if (!result.oracleSummary.empty()) {
    std::println("[{}] {}", label, result.oracleSummary);
  }
  if (!result.changeSetSummary.empty()) {
    std::println("[{}] {}", label, result.changeSetSummary);
  }
  if (!result.viewPacketsSummary.empty()) {
    std::println("[{}] {}", label, result.viewPacketsSummary);
  }
  if (!result.viewFramesSummary.empty()) {
    std::println("[{}] {}", label, result.viewFramesSummary);
  }
  if (!result.viewBenchSummary.empty()) {
    std::println("[{}] {}", label, result.viewBenchSummary);
  }
  if (!result.boneSummary.empty()) {
    std::println("[{}] {}", label, result.boneSummary);
  }
  if (!result.botObsSummary.empty()) {
    std::println("[{}] {}", label, result.botObsSummary);
  }
  if (!result.predictTraceSummary.empty()) {
    std::println("[{}] {}", label, result.predictTraceSummary);
  }
  if (!result.keyframeSummary.empty()) {
    std::println("[{}] {}", label, result.keyframeSummary);
  }
  if (!result.fpuReport.empty()) {
    std::print("[{}] floating-point state at beat 1, busiest thread first:\n{}", label, result.fpuReport);
  }
  std::println(
    "[{}] beats={} last-beat={} game-over={} desync-reports={} digests={} load={:.1f}s play={:.1f}s",
    label,
    result.beats,
    result.lastBeat,
    result.gameOver ? "True" : "False",
    result.desyncReports,
    static_cast<unsigned long long>(result.digestsWritten),
    result.loadSeconds,
    result.playSeconds
  );
#if defined(SCFA_WORKER_ORDER_CHECK)
  if (moho::sim_WorkerOrderCheck > 0) {
    std::println("[{}] {}", label, moho::worker_order::Report());
  }
#endif
  // What the path queues did (moho/path/FlowField.h): headless exits without tearing the sim down.
  moho::FLOW_LogStats("replay end");
  // The players' clients recorded their checksums at the game's period; any other period
  // digests different spans of hashed data, so those comparisons say nothing.
  const bool recordedChecksumsComparable =
    options.checksumPeriod <= 0 || options.checksumPeriod == kRecordedChecksumPeriod;
  if (!result.started && !result.crashed && !result.error.empty() && result.beats == 0) {
    // Refused before its first beat, with the ERROR line above saying why: no checksum was compared, so the line
    // carries no count that a reader could take for a game played in sync.
    std::println("[{}] VERDICT ended=False not-played crash=False", label);
  } else if (recordedChecksumsComparable) {
    std::println(
      "[{}] VERDICT ended={} mismatches={} crash={}{}",
      label,
      result.gameEnded ? "True" : "False",
      result.mismatches,
      result.crashed ? "True" : "False",
      result.timedOut ? " timeout=True" : ""
    );
  } else {
    std::println(
      "[{}] VERDICT ended={} recorded-checksum check skipped (checksum period {}, recorded at {}) crash={}{}",
      label,
      result.gameEnded ? "True" : "False",
      options.checksumPeriod,
      kRecordedChecksumPeriod,
      result.crashed ? "True" : "False",
      result.timedOut ? " timeout=True" : ""
    );
  }

  int exitCode = kExitMatched;
  if (!result.started && !result.crashed) {
    exitCode = kExitBadInput;
  } else if (result.crashed) {
    exitCode = kExitCrash;
  } else if (
    (recordedChecksumsComparable && result.mismatches > 0) || result.loopbackFailures > 0 ||
    result.commandFailures > 0 || result.oracleFailures > 0 || result.inboundFailures > 0 ||
    result.changeSetFailures > 0 || result.viewFramesFailures > 0 || result.viewBenchFailures > 0 ||
    result.keyframeFailures > 0
  ) {
    exitCode = kExitMismatch;
  } else if (!result.gameOver) {
    exitCode = kExitIncomplete;
  }
  EndProcess(exitCode);
}
