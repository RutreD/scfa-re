// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Export.h"

#include "Commands.h"
#include "Corpus.h"
#include "Options.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace scfa::replays
{
  namespace
  {
    constexpr long long kShortest = 3000; ///< beats: five minutes
    constexpr std::size_t kPage = 100;    ///< the most that the API gives at once

    constexpr auto kWord = Option::Takes::Word;
    constexpr Option kToken{"--token", kWord, false, "the keys of the account; tmp/claude/faf_api_token.json"};

    Api ApiOf(
      const Options& options
    )
    {
      return Api(options.Has("--token") ? PathOf(options.Get("--token")) : InCheckout("tmp/claude/faf_api_token.json"));
    }

    /**
     * The one that a game names under <name>, or null.
     */
    JsonNode Related(
      const JsonNode& game,
      const std::string& name
    )
    {
      const JsonNode* const all = game.Get("relationships");
      const JsonNode* const one = all != nullptr ? all->Get(name) : nullptr;
      const JsonNode* const data = one != nullptr ? one->Get("data") : nullptr;
      return data != nullptr ? *data : JsonNode{};
    }

    // ---- The commands ----

    int Login(
      const Words& words
    )
    {
      constexpr std::array kOptions = {kToken};
      const Options options(
        "corpus login",
        "Signs in to FAF's API: prints a link and a code to confirm in any browser, and keeps the keys of the account.",
        kOptions,
        words
      );
      ApiOf(options).SignIn();
      return 0;
    }

    int Export(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        kToken,
        Option{"--first", kWord, true, "the first replay of the game version"},
        Option{"--last", kWord, true, "the last one"},
        Option{"--out", kWord, true, "the folder for games.jsonl and maps.json"},
      };
      const Options options(
        "corpus export",
        "Asks FAF for the games of a range of replays: those of its own mod that have a recording and lasted five "
        "minutes.\nIt asks for a hundred games at a time, a second apart, and needs a sign-in (corpus login).",
        kOptions,
        words
      );
      Api api = ApiOf(options);
      ExportGames(api, options.Whole("--first"), options.Whole("--last"), PathOf(options.Get("--out")));
      return 0;
    }

    int Build(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--export", kWord, true, "the folder that `corpus export` wrote"},
        Option{"--retail-maps", kWord, true, "the game's folder of maps, which the pack has as fa/maps"},
        Option{"--top-maps", kWord, false, "how many of the most played maps the caches hold; 500"},
        Option{"--out", kWord, true, "the corpus: tools/parity-data/corpus/<version>.tsv.gz"},
      };
      const Options options(
        "corpus build",
        "Writes the list of the replays that may be played: games of two players or more on a map that can be had,\n"
        "and the core and extended sets. Each says where its map comes from: retail (the game ships it), cached (one\n"
        "of the most played) or download. FAF has no generated maps, so games on one are left out.",
        kOptions,
        words
      );
      const fs::path from = PathOf(options.Get("--export"));
      const fs::path retailMaps = PathOf(options.Get("--retail-maps"));
      if (!fs::is_directory(retailMaps)) {
        throw Failure(TextOf(retailMaps) + " is no folder");
      }
      std::set<std::string> retail;
      for (const std::string& name : NamesIn(retailMaps)) {
        retail.insert(Lower(name));
      }
      std::map<std::string, std::string> folders; // by the version of the map
      const JsonNode maps = LoadJson(from / "maps.json");
      for (const auto& [version, map] : maps.members) {
        folders[version] = Lower(Need(map, "folderName").text);
      }
      std::set<long long> named;
      named.insert_range(CoreSet());
      named.insert_range(ExtendedSet());

      std::vector<Game> games;
      std::map<std::string, std::size_t> places;
      std::vector<std::pair<std::string, long long>> plays; // of each map, in the order in which they come
      for (const JsonNode& one : LoadJsonLines(from / "games.jsonl")) {
        const auto folder = folders.find(one.String("mapVersion"));
        if (folder == folders.end() || folder->second.starts_with("neroxis_map_generator")) {
          continue;
        }
        Game game{WholeIn(one, "id"), WholeIn(one, "ticks"), WholeIn(one, "players"), folder->second, "download"};
        if (game.players < 2 && !named.contains(game.id)) {
          continue;
        }
        if (retail.contains(game.map)) {
          game.mapKind = "retail";
        } else {
          const auto [place, isNew] = places.try_emplace(game.map, plays.size());
          if (isNew) {
            plays.emplace_back(game.map, 0);
          }
          ++plays[place->second].second;
        }
        games.push_back(std::move(game));
      }
      std::ranges::stable_sort(plays, std::greater{}, &std::pair<std::string, long long>::second);
      plays.resize(std::min(plays.size(), static_cast<std::size_t>(std::max(options.Whole("--top-maps", 500), 0LL))));
      std::set<std::string> top;
      std::ranges::transform(plays, std::inserter(top, top.end()), &std::pair<std::string, long long>::first);

      std::ranges::stable_sort(games, {}, &Game::id);
      std::string text = std::format("# {}\n", kGameColumns);
      JsonNode kinds = Object({});
      for (Game& game : games) {
        if (top.contains(game.map)) {
          game.mapKind = "cached";
        }
        Set(kinds, game.mapKind, Whole(static_cast<long long>(kinds.Number(game.mapKind)) + 1));
        text += std::format("{}\t{}\t{}\t{}\t{}\n", game.id, game.ticks, game.players, game.map, game.mapKind);
        named.erase(game.id);
      }
      Save(PathOf(options.Get("--out")), Gzip(text));
      std::vector<JsonNode> missing;
      std::ranges::transform(named, std::back_inserter(missing), Whole);
      Say(
        std::format(
          "{} replays: {}; {} cached maps; core/extended not in the export: {}",
          games.size(),
          Written(kinds),
          top.size(),
          missing.empty() ? "none" : Written(online::JsonArray(std::move(missing)))
        )
      );
      return 0;
    }
  } // namespace

  void ExportGames(
    Api& api,
    long long first,
    long long last,
    const fs::path& out
  )
  {
    std::string games;
    std::size_t count = 0;
    std::set<long long> versions;
    for (long long page = 1;; ++page) {
      const JsonNode answer = api.Get(
        "game",
        {
          {"filter",
           std::format(
             "id=ge={};id=le={};featuredMod.technicalName==faf;replayAvailable==true;replayTicks=ge={}",
             first,
             last,
             kShortest
           )},
          {"fields[game]", "replayTicks,validity,mapVersion,playerStats"},
          {"sort", "id"},
          {"page[size]", std::to_string(kPage)},
          {"page[number]", std::to_string(page)},
          {"page[totals]", ""},
        }
      );
      for (const JsonNode& game : Need(answer, "data").items) {
        const JsonNode& facts = Need(game, "attributes");
        JsonNode version;
        if (const JsonNode map = Related(game, "mapVersion"); Says(&map)) {
          version = Whole(WholeOf(map.String("id")));
          versions.insert(static_cast<long long>(version.number));
        }
        const JsonNode line = Object(
          {{"id", Whole(WholeOf(game.String("id")))},
           {"ticks", Need(facts, "replayTicks")},
           {"validity", Need(facts, "validity")},
           {"players", Whole(std::ssize(Related(game, "playerStats").items))},
           {"mapVersion", version}}
        );
        games += Written(line) + "\n";
        ++count;
      }
      const long long pages = WholeIn(Need(Need(answer, "meta"), "page"), "totalPages");
      if (page % 50 == 0 || page >= pages) {
        Say(std::format("games page {}/{} ({} games)", page, pages, count));
      }
      if (page >= pages) {
        break;
      }
    }
    Save(out / "games.jsonl", games);

    JsonNode maps = Object({});
    for (auto next = versions.begin(); next != versions.end();) {
      Words some;
      for (; next != versions.end() && some.size() < kPage; ++next) {
        some.push_back(std::to_string(*next));
      }
      const JsonNode answer = api.Get(
        "mapVersion",
        {
          {"filter", std::format("id=in=({})", Join(some, ","))},
          {"fields[mapVersion]", "folderName,downloadUrl"},
          {"page[size]", std::to_string(some.size())},
        }
      );
      for (const JsonNode& map : Need(answer, "data").items) {
        maps.members.emplace_back(map.String("id"), Need(map, "attributes")); // each is asked for once
      }
    }
    Save(out / "maps.json", Written(maps, 1));
    Say(std::format("{} games, {} map versions, {} requests", count, maps.members.size(), api.Requests()));
  }

  int CorpusCommand(
    const Words& words
  )
  {
    const std::string kind = words.empty() ? "" : words.front();
    const Words rest(words.begin() + (words.empty() ? 0 : 1), words.end());
    if (kind == "login") {
      return Login(rest);
    }
    if (kind == "export") {
      return Export(rest);
    }
    if (kind == "build") {
      return Build(rest);
    }
    throw Usage(
      "usage: scfa_replays corpus login|export|build [options]\n\n"
      "Makes the list of the replays that a run may play, from FAF's API. Each of the three has a --help of its own.\n",
      kind == "--help" ? 0 : 2
    );
  }
} // namespace scfa::replays
