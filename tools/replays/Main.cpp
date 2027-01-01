// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * scfa_replays: plays recorded games with headless and compares each beat with what the players recorded. It plans a
 * run, brings what the replays need, plays them, and says what came of it. It has no part of the engine: a change of
 * that doesn't build this program again, and a change of this one needs no build of the game (tools/replays/README.md).
 */
#include "Commands.h"
#include "Options.h"
#include "platform/Process.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>

namespace
{
  using namespace scfa::replays;

  struct Command
  {
    std::string_view name;
    int (*run)(const Words& words);
    std::string_view about;
  };

  constexpr std::array kCommands = {
    Command{"plan", PlanCommand, "splits a run into shards, one job each"},
    Command{"prewarm", PrewarmCommand, "fills the caches with recordings, maps, mods and the game's files"},
    Command{"pack", PackCommand, "cuts the game's data down to what headless reads"},
    Command{"stage", StageCommand, "gathers what a plan needs into one folder"},
    Command{"sets", SetsCommand, "makes the replays of tests/replay_sets ready"},
    Command{"shard", ShardCommand, "plays the replays of one shard"},
    Command{"views", ViewsCommand, "plays replays once for each army and compares them with a server's game"},
    Command{"server-game", ServerGameCommand, "plays the recording of a server's game again and compares each beat"},
    Command{"server-watch", ServerWatchCommand, "plays a server's game while it runs, and compares the checksums"},
    Command{"runner", RunnerCommand, "plays recordings on this computer day and night, with a live console"},
    Command{"report", ReportCommand, "merges the results of the shards and judges the run"},
    Command{"perf-report", PerfReportCommand, "shows how fast the replays of a timed run were"},
    Command{"charts", ChartsCommand, "draws the charts of a whole run for the README"},
    Command{"corpus", CorpusCommand, "lists the replays of a game version that may be played, by FAF's API"},
    Command{"sync-rules", SyncRulesCommand, "works out what a game server may tell which player"},
    Command{"unpack", UnpackCommand, "unpacks a recording for the original game"},
    Command{"manifest", ManifestCommand, "lists recorded games for the training of a computer player"},
    Command{"probe", ProbeCommand, "writes the recording that measures how fast a computer simulates"},
  };

  void Explain()
  {
    std::fputs("usage: scfa_replays <command> [options], and <command> --help for its options\n\n", stderr);
    for (const Command& command : kCommands) {
      std::fprintf(stderr, "  %-14s %s\n", std::string(command.name).c_str(), std::string(command.about).c_str());
    }
  }
} // namespace

int main()
{
  const Words words = platform::process::CurrentArgs(); // in UTF-8 on each system
  const auto command = words.empty() ? kCommands.end() : std::ranges::find(kCommands, words[0], &Command::name);
  if (command == kCommands.end()) {
    Explain();
    return 2;
  }
  try {
    return command->run({words.begin() + 1, words.end()});
  } catch (const Usage& usage) {
    std::fputs(usage.what(), usage.status == 0 ? stdout : stderr);
    return usage.status;
  } catch (const std::exception& why) {
    std::fprintf(stderr, "%s: %s\n", words[0].c_str(), why.what());
    return 1;
  }
}
