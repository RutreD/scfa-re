// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Engine addition: https://github.com/Draiget/scfa-re/issues/940
#include "Commands.h"
#include "Options.h"
#include "Recording.h"
#include "SyncRules.h"
#include "SyncWriters.h"

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace scfa::replays
{
  namespace
  {
    constexpr auto kWord = Option::Takes::Word;
    constexpr auto kWords = Option::Takes::Words;
    constexpr auto kNothing = Option::Takes::Nothing;

    /**
     * A policy file; Failure says which line can't be read.
     */
    [[nodiscard]] SSyncPolicy PolicyIn(
      const fs::path& path
    )
    {
      std::expected<SSyncPolicy, std::string> policy = remote::ParseSyncPolicy(Load(path));
      if (!policy) {
        throw Failure(std::format("{}: {}", TextOf(path), policy.error()));
      }
      return std::move(*policy);
    }

    [[nodiscard]] std::vector<GameSeen> SummariesIn(
      const Words& paths
    )
    {
      std::vector<fs::path> files;
      for (const std::string& word : paths) {
        const fs::path path = PathOf(word);
        if (!fs::is_directory(path)) {
          files.push_back(path);
          continue;
        }
        const std::size_t before = files.size();
        for (const fs::directory_entry& entry : fs::directory_iterator(path)) {
          if (entry.path().extension() == ".json") {
            files.push_back(entry.path());
          }
        }
        if (files.size() == before) {
          throw Failure(std::format("{}: no .json file in it", word));
        }
        std::sort(files.begin() + static_cast<std::ptrdiff_t>(before), files.end());
      }
      std::vector<GameSeen> games;
      for (const fs::path& file : files) {
        try {
          games.push_back(GameSeenOf(LoadJson(file)));
        } catch (const Failure& why) {
          throw Failure(std::format("{}: {}", TextOf(file), why.what()));
        }
      }
      return games;
    }

    /**
     * FAF's game version behind the last point of the engine's own, `Supreme Commander v1.50.3841`.
     */
    [[nodiscard]] int GameVersionOf(
      const fs::path& replay
    )
    {
      try {
        const std::string version = ReadHead(StreamOf(Load(replay))).version;
        return static_cast<int>(WholeOf(std::string_view(version).substr(version.rfind('.') + 1)));
      } catch (const Failure& why) {
        throw Failure(std::format("{}: {}", TextOf(replay), why.what()));
      }
    }

    int ObserveCommand(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--nobody", kWord, true, "--sync-dump of the run with --focus -1"},
        Option{"--armies", kWords, true, "--sync-dump of the run for each army, army 0 first"},
        Option{"--allies", kWord, false, "--sync-allies of any of the runs"},
        Option{"--game", kWord, true, "the game's id: two recordings of one game count once"},
        Option{"--replay", kWord, false, "the recording, which tells the game version"},
        Option{"--game-version", kWord, false, "the game version, in place of --replay"},
        Option{"--release-keys", kWords, false, "the keys that tell of a unit's end (UnitData ReleaseIds)"},
        Option{"--out", kWord, true, "the summary, for sync-rules generate"},
      };
      const Options options(
        "sync-rules observe",
        "Compares what a run of a recording for nobody and a run for each army wrote into Sync.",
        kOptions,
        words
      );
      if (options.Has("--replay") == options.Has("--game-version")) {
        options.Refuse("it needs either --replay or --game-version");
      }
      SyncDump nobody(PathOf(options.Get("--nobody")));
      std::vector<SyncDump> armies;
      for (const std::string& path : options.All("--armies")) {
        armies.emplace_back(PathOf(path));
      }
      if (armies.empty()) {
        options.Refuse("--armies names no file");
      }
      Words releases = options.All("--release-keys");
      if (!options.Has("--release-keys")) {
        releases.assign(kReleaseKeys.begin(), kReleaseKeys.end());
      }
      const std::string allies = options.Has("--allies") ? Load(PathOf(options.Get("--allies"))) : "";
      const int version = options.Has("--replay") ? GameVersionOf(PathOf(options.Get("--replay")))
                                                  : static_cast<int>(options.Whole("--game-version"));

      GameSeen seen = Observe(nobody, armies, Allies(allies), releases);
      if (seen.beats == 0) {
        throw Failure("the runs have no beat in common");
      }
      seen.game = options.Get("--game");
      seen.gameVersion = version;
      Save(PathOf(options.Get("--out")), Written(ToJson(seen), 1));
      Say(
        std::format(
          "observed game {} (version {}): {} beats, {} armies, {} keys",
          seen.game,
          seen.gameVersion,
          seen.beats,
          seen.armies,
          seen.keys.size()
        )
      );
      return 0;
    }

    int GenerateCommand(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--summaries", kWords, true, "what sync-rules observe wrote: the files, or a folder of them"},
        Option{"--game-version", kWord, true, "only games of it count"},
        Option{"--accepted", kWord, false, "the accepted policy: of that version, or of the one before it"},
        Option{"--min-games", kWord, false, "in how many games a route has to fit (5)"},
        Option{"--accept", kNothing, false, "changes accepted rules too: after somebody read the review"},
        Option{"--out-generated", kWord, true, "the policy from the games alone"},
        Option{"--out-merged", kWord, true, "the accepted policy with what the games add"},
        Option{"--report", kWord, true, "the review"},
      };
      const Options options(
        "sync-rules generate",
        "Makes a policy of what the games show, and a review. Ends with 2 when the review has something to look at.",
        kOptions,
        words
      );
      const int version = static_cast<int>(options.Whole("--game-version"));
      const int games = static_cast<int>(options.Whole("--min-games", kGamesForARule));
      SSyncPolicy accepted;
      if (options.Has("--accepted")) {
        accepted = PolicyIn(PathOf(options.Get("--accepted")));
        if (accepted.gameVersion > version) {
          throw Failure(
            std::format(
              "the accepted policy is for game version {}, which is newer than {}", accepted.gameVersion, version
            )
          );
        }
      }
      const Seen seen = Together(SummariesIn(options.All("--summaries")), version);
      if (seen.games.empty()) {
        throw Failure(std::format("none of the summaries is of a game of version {}", version));
      }
      const Rules rules = Generate(seen, accepted, version, games, options.Has("--accept"));

      const std::string about =
        std::format("Generated by scfa_replays sync-rules from {} games, K={}.", seen.games.size(), games);
      Save(PathOf(options.Get("--out-generated")), remote::WriteSyncPolicy(rules.generated, about));
      Save(
        PathOf(options.Get("--out-merged")),
        remote::WriteSyncPolicy(rules.merged, about + " Accepted rules kept unless --accept.")
      );
      Save(PathOf(options.Get("--report")), ReviewText(rules, seen, version, games));
      const auto changes = std::ranges::count_if(rules.review, &ReviewLine::changes);
      Say(
        std::format(
          "{} games, {} keys generated; review: {}; {} changes, {} held",
          seen.games.size(),
          rules.generated.rules.size(),
          options.Get("--report"),
          changes,
          rules.held
        )
      );
      return changes == 0 ? 0 : 2;
    }

    int CompareCommand(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--lockstep", kWord, true, "--sync-dump of the run for the player's army"},
        Option{"--routed", kWord, true, "that player's --lua-routing-dump"},
        Option{"--army", kWord, false, "the player's army, from 0: the ends of others' units don't count"},
        Option{"--from-beat", kWord, false, "the first beat to compare (0)"},
        Option{"--examples", kWord, false, "how many to show for each key (1)"},
      };
      const Options options(
        "sync-rules compare",
        "Compares what a server sent one player with what the player's own game would have had. Ends with 1 for a "
        "difference.",
        kOptions,
        words
      );
      SyncDump lockstep(PathOf(options.Get("--lockstep")));
      SyncDump routed(PathOf(options.Get("--routed")));
      const Difference difference = Compare(
        lockstep,
        routed,
        options.Has("--army") ? std::optional(static_cast<int>(options.Whole("--army"))) : std::nullopt,
        options.Whole("--from-beat"),
        static_cast<std::size_t>(std::max(options.Whole("--examples", 1), 0ll))
      );
      Say(difference.text);
      return difference.any ? 1 : 0;
    }

    /**
     * The places of each key in the files of headless --sync-writers, with how often each wrote.
     */
    [[nodiscard]] std::map<std::string, std::map<std::string, long long>> WritersIn(
      const Words& paths
    )
    {
      std::map<std::string, std::map<std::string, long long>> writers;
      for (const std::string& path : paths) {
        const std::string text = Load(PathOf(path));
        for (const std::string_view line : Lines(text)) {
          if (Strip(line).empty() || line.starts_with('#')) {
            continue;
          }
          const Words columns = Split(line, '\t');
          if (columns.size() != 3) {
            throw Failure(std::format("{}: no line of --sync-writers: {}", path, line));
          }
          writers[columns[0]][columns[2]] += WholeOf(columns[1]);
        }
      }
      return writers;
    }

    int WritersCommand(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--summaries", kWords, true, "what sync-rules observe wrote: the files, or a folder of them"},
        Option{"--game-version", kWord, true, "only games of it count"},
        Option{"--writers", kWords, false, "--sync-writers of runs for an army; without, --lua is searched"},
        Option{"--lua", kWord, false, "FAF's Lua: a folder or lua.nx2"},
        Option{"--policy", kWord, false, "a policy file, for the route of each key"},
      };
      const Options options(
        "sync-rules writers",
        "Lists the functions that write the keys that no route explains, and how the router covers each.",
        kOptions,
        words
      );
      const int version = static_cast<int>(options.Whole("--game-version"));
      const Seen seen = Together(SummariesIn(options.All("--summaries")), version);
      std::map<std::string, ESyncRoute, std::less<>> routes;
      if (options.Has("--policy")) {
        for (const SSyncPolicyRule& rule : PolicyIn(PathOf(options.Get("--policy"))).rules) {
          routes.emplace(rule.key, rule.route);
        }
      }
      const LuaSource lua(options.Has("--lua") ? ReadLua(PathOf(options.Get("--lua"))) : LuaSource::Texts{});
      auto writers = WritersIn(options.All("--writers"));
      if (writers.empty()) {
        std::set<std::string> names;
        for (const auto& [name, key] : seen.keys) {
          names.insert(name);
        }
        for (const auto& [name, places] : lua.WritersOf(names)) {
          for (const LuaPlace& place : places) {
            writers[name][TextOf(place)] = 0; // a place, not a run
          }
        }
      }
      const Covered covered = CoveredByTheRouter();

      constexpr std::string_view kLine = "{:<26} {:<12} {:<46} {:<36} {:>7} {}";
      Say(
        std::format(
          "Focus-dependent Sync keys of game version {} over {} games and the functions that write them",
          version,
          seen.games.size()
        )
      );
      Say(std::format(kLine, "key", "route", "call site", "function", "writes", "coverage"));
      for (const auto& [name, key] : seen.keys) {
        const bool explained = !key.games.empty() && std::ranges::contains(key.against, 0);
        if ((key.focusDependent == 0 || explained) && key.contextGames.empty()) {
          continue;
        }
        const auto route = routes.find(name);
        const std::string routeName = route == routes.end() ? "-" : std::string(remote::SyncRouteName(route->second));
        std::map<std::string, long long> places = writers[name];
        if (places.empty()) {
          places["(no call site recorded)"] = 0;
        }
        for (const auto& [place, count] : places) {
          std::string function = "?";
          const std::size_t colon = place.rfind(':');
          if (!lua.Empty() && colon != std::string::npos) {
            const long long line = WholeOf(std::string_view(place).substr(colon + 1));
            function = lua.FunctionAt({place.substr(0, colon), static_cast<std::size_t>(line)});
          }
          std::string how = CoverageOf(lua, covered, function);
          if (how.empty()) {
            how = route != routes.end() && !IsGeneric(route->second) ? std::format("a route of its own ({})", routeName)
                                                                     : "not covered";
          }
          Say(std::format(kLine, name, routeName, place, function, count, how));
        }
      }
      return 0;
    }

    int ExportCommand(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--game-version", kWord, true, "the game version that the file says it is for"},
        Option{"--out", kWord, true, "the policy file"},
      };
      const Options options(
        "sync-rules export", "Writes the policy that is compiled into the server as a policy file.", kOptions, words
      );
      SSyncPolicy policy;
      policy.gameVersion = static_cast<int>(options.Whole("--game-version"));
      for (const remote::SSyncKeyRoute& entry : remote::CompiledSyncKeyRoutes()) {
        policy.rules.push_back(
          {.key = std::string(entry.key),
           .route = entry.route,
           .source = IsGeneric(entry.route) ? "hand" : "special",
           .games = 0,
           .note = ""}
        );
      }
      Save(PathOf(options.Get("--out")), remote::WriteSyncPolicy(policy, "Exported from the compiled table."));
      Say(std::format("{} keys", policy.rules.size()));
      return 0;
    }

    int EmitCommand(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--policy", kWord, true, "the policy file"},
      };
      const Options options(
        "sync-rules emit",
        "Prints a policy file as the lines of the compiled table (kRoutes in src/remote/SyncPolicy.cpp).",
        kOptions,
        words
      );
      for (const SSyncPolicyRule& rule : PolicyIn(PathOf(options.Get("--policy"))).rules) {
        Say(std::format("      {{\"{}\", ESyncRoute::{}}},", rule.key, remote::SyncRouteName(rule.route)));
      }
      return 0;
    }
  } // namespace

  int SyncRulesCommand(
    const Words& words
  )
  {
    constexpr std::array<std::pair<std::string_view, int (*)(const Words&)>, 6> kKinds = {{
      {"observe", ObserveCommand},
      {"generate", GenerateCommand},
      {"compare", CompareCommand},
      {"writers", WritersCommand},
      {"export", ExportCommand},
      {"emit", EmitCommand},
    }};
    const std::string kind = words.empty() ? "" : words.front();
    for (const auto& [name, run] : kKinds) {
      if (name == kind) {
        return run({words.begin() + 1, words.end()});
      }
    }
    throw Usage(
      "usage: scfa_replays sync-rules observe|generate|compare|writers|export|emit [options]\n\n"
      "Which player a game server sends which key of the sim's Sync table (tools/replays/SyncRules.h). Each of the six "
      "has a --help of its own.\n",
      kind == "--help" ? 0 : 2
    );
  }
} // namespace scfa::replays
