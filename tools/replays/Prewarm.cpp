// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Prewarm.h"

#include "Commands.h"
#include "Options.h"
#include "Pack.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <iterator>
#include <set>

namespace scfa::replays
{
  namespace
  {
    /**
     * The packages that FAF's init file mounts. Not every version has every one: 3835 has no mods.
     */
    constexpr std::array kPackages =
      {"effects", "env", "etc", "loc", "lua", "meshes", "mods", "projectiles", "textures", "units"};
    /**
     * A map or a mod is unpacked under this and renamed when it is whole: a run that is stopped leaves no half of one.
     */
    const std::string kPartial = ".partial-";
    constexpr double kProgressSeconds = 30;

    /**
     * The time since a run began, and when to say how far it is.
     */
    class Watch
    {
    public:
      [[nodiscard]] double Seconds() const
      {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - began_).count();
      }
      [[nodiscard]] bool IsProgressDue()
      {
        if (Seconds() - said_ < kProgressSeconds) {
          return false;
        }
        said_ = Seconds();
        return true;
      }

    private:
      std::chrono::steady_clock::time_point began_ = std::chrono::steady_clock::now();
      double said_ = 0;
    };

    /**
     * Prints them, and hands them to the next steps of a job at GitHub.
     */
    void TellCounts(
      const std::vector<std::pair<std::string, std::size_t>>& counts
    )
    {
      std::string lines;
      for (const auto& [name, count] : counts) {
        lines += std::format("{}={}\n", name, count);
      }
      Say(std::string(Strip(lines)));
      TellGitHub("GITHUB_OUTPUT", lines);
    }

    std::size_t ReadyIn(
      const Index& index
    )
    {
      return static_cast<std::size_t>(std::ranges::count_if(index, [](const auto& one) {
        return one.second.String("state") == "ready";
      }));
    }

    void RemovePartials(
      const fs::path& folder
    )
    {
      for (const std::string& name : NamesIn(folder)) {
        if (name.starts_with(kPartial)) {
          RemoveTree(folder / PathOf(name));
        }
      }
    }

    void FillM28(
      const Index& index,
      const fs::path& folder,
      double minutes,
      const Watch& watch,
      Faf& faf
    )
    {
      const TemporaryFolder work("m28");
      std::set<long long> versions;
      for (const auto& [_, entry] : index) {
        if (entry.String("state") == "ready" && Says(entry.Get("m28"))) {
          versions.insert(WholeIn(entry, "m28"));
        }
      }
      for (const long long version : versions) {
        const std::string name = M28Name(version);
        if (ModIn(folder / PathOf(name)) || watch.Seconds() > minutes * 60) {
          continue;
        }
        faf.BringMod(name, work / "mod.zip");
        Unzip(work / "mod.zip", folder / PathOf(kPartial + name));
        Replace(folder / PathOf(kPartial + name), folder / PathOf(name));
        Say(std::format("M28AI v{}", version));
      }
    }
  } // namespace

  void FillReplays(
    const Corpus& corpus,
    const ReplayCache& cache,
    Faf& faf
  )
  {
    const fs::path indexPath = cache.folder / "index.jsonl";
    Index index;
    ReadIndex(indexPath, index);
    const auto fileOf = [&](long long id) {
      return cache.folder / std::format("{}.fafreplay", id);
    };
    std::size_t all = 0;
    std::vector<const Game*> todo;
    for (const auto& [id, game] : corpus) {
      if (BucketOf(id) == cache.bucket) {
        ++all;
        if (!index.contains(id)) {
          todo.push_back(&game);
        }
      }
    }
    // Those that are here already come first: they cost no request, and a slow network can't keep them out.
    std::ranges::stable_partition(todo, [&](const Game* game) {
      return fs::is_regular_file(fileOf(game->id));
    });
    Say(
      std::format(
        "bucket {}: {} corpus replays, {} indexed before this run, {} to fetch, {} minutes",
        cache.bucket,
        all,
        index.size(),
        todo.size(),
        cache.minutes
      )
    );

    Watch watch;
    std::size_t done = 0;
    std::size_t ready = 0;
    const auto progress = [&](bool last) {
      const double each = done != 0 ? watch.Seconds() / static_cast<double>(done) : 0;
      const std::size_t left = todo.size() - done;
      const std::string rest = !last
        ? std::format("about {:.0f} min to finish the bucket", static_cast<double>(left) * each / 60)
        : left == 0 ? "bucket complete"
                    : std::format("stopped at the time limit, {} left", left);
      Say(
        std::format(
          "bucket {}: {}/{} done this run ({} ready, {} not playable), {:.1f} s a replay, {}",
          cache.bucket,
          done,
          todo.size(),
          ready,
          done - ready,
          each,
          rest
        )
      );
    };
    Append(indexPath, "");
    for (const Game* const game : todo) {
      if (watch.Seconds() > cache.minutes * 60) {
        break;
      }
      if (watch.IsProgressDue()) {
        progress(false);
      }
      Recorded recorded;
      try {
        recorded = GetReplay(faf, game->id, fileOf(game->id), cache.gameVersion);
      } catch (const Unreadable& why) {
        Say(std::format("{} is damaged at FAF too, so the replay check will name it: {}", game->id, why.what()));
        continue;
      } catch (const NotServed& why) {
        if (why.status != 404) {
          continue;
        }
        recorded.refused = std::format("download: {}", why.what());
      } catch (const Failure&) {
        continue; // the network, for a moment: not recorded, and tried again by the next run
      }
      const bool playable = !recorded.refused;
      const auto orNull = [](const std::optional<long long>& value) {
        return value ? Whole(*value) : JsonNode{};
      };
      const JsonNode entry = Object(
        {{"id", Whole(game->id)},
         {"state", online::JsonString(playable ? "ready" : "unsupported")},
         {"reason", TextOrNull(recorded.refused)},
         {"map", TextOrNull(recorded.head.map)},
         {"m28", orNull(recorded.m28)},
         {"beats", orNull(recorded.beats)},
         {"players", Whole(game->players)}}
      );
      if (!playable) {
        std::error_code none;
        fs::remove(fileOf(game->id), none);
      }
      Append(indexPath, Written(entry) + "\n");
      ++done;
      ready += playable ? 1 : 0;
    }
    progress(true);
    index.clear();
    ReadIndex(indexPath, index);
    Say(
      std::format(
        "bucket {}: {} of {} corpus replays indexed ({} ready), {} new this run, {} left",
        cache.bucket,
        index.size(),
        all,
        ReadyIn(index),
        done,
        all - index.size()
      )
    );
    TellCounts({{"count", index.size()}, {"left", all - index.size()}});
  }

  void FillAssets(
    const Corpus& corpus,
    const Index& index,
    const AssetCache& cache,
    Faf& faf
  )
  {
    Watch watch;
    for (const fs::path& folder : {cache.maps, cache.m28}) {
      fs::create_directories(folder);
      RemovePartials(folder);
    }
    FillM28(index, cache.m28, cache.minutes, watch, faf);

    // The maps of the original game come from FAF as well: their .scmap and their Lua are the game's.
    std::set<std::string> wanted;
    for (const auto& [_, game] : corpus) {
      if (game.mapKind == "cached" || game.mapKind == "retail") {
        wanted.insert(game.map);
      }
    }
    const std::size_t all = wanted.size();
    std::size_t broken = 0; // from a zip whose map was not at the top (caches from before 2026-10-30): fetched again
    std::size_t cached = 0;
    for (const std::string& name : NamesIn(cache.maps)) {
      if (HasScenario(cache.maps / PathOf(name))) {
        ++cached;
        wanted.erase(Lower(name));
      } else {
        ++broken;
      }
    }
    Say(
      std::format(
        "maps: {} top and retail maps, {} cached before this run, {} to fetch ({} of them cached without a scenario "
        "file)",
        all,
        all - wanted.size(),
        wanted.size(),
        broken
      )
    );
    const TemporaryFolder work("maps");
    std::size_t fetched = 0;
    std::size_t failed = 0;
    const double began = watch.Seconds();
    for (const std::string& name : wanted) {
      if (watch.Seconds() > cache.minutes * 60) {
        break;
      }
      if (watch.IsProgressDue()) {
        const std::size_t done = fetched + failed;
        const double each = (watch.Seconds() - began) / static_cast<double>(std::max<std::size_t>(1, done));
        Say(
          std::format(
            "maps: {}/{} fetched ({} failed), {:.1f} s a map, about {:.0f} min left",
            fetched,
            wanted.size(),
            failed,
            each,
            static_cast<double>(wanted.size() - done) * each / 60
          )
        );
      }
      try {
        faf.BringMap(name, work / "map.zip");
        const fs::path partial = cache.maps / PathOf(kPartial + name);
        PackTree(UnpackMap(work / "map.zip", work / "raw", name), partial, ContentTypes());
        Replace(partial, cache.maps / PathOf(name));
        ++fetched;
      } catch (const std::exception& why) {
        Say(std::format("map {}: {}", name, Left(why.what(), 80)));
        ++failed;
      }
    }
    const std::size_t maps = cached + fetched;
    const std::size_t versions = NamesIn(cache.m28).size();
    Say(
      std::format(
        "maps cached: {} of {} top and retail maps ({} failed this run); M28AI versions: {}",
        maps,
        all,
        failed,
        versions
      )
    );
    TellCounts({{"maps", maps}, {"m28", versions}, {"indexed", index.size()}});
  }

  void FillGame(
    long long gameVersion,
    const fs::path& out,
    Faf& faf
  )
  {
    const std::string version = std::to_string(gameVersion);
    const fs::path manifest = out / "manifest.json";
    if (fs::is_regular_file(manifest) && LoadJson(manifest).String("game_version") == version) {
      Say(std::format("game files {} already here", version));
      return;
    }
    const TemporaryFolder work("game");
    JsonNode sources = Object({});
    for (const std::string name : kPackages) {
      const std::string remote = std::format("{}.{}.nx2", name, version);
      const fs::path from = work / remote;
      try {
        faf.BringGameFile(remote, from);
      } catch (const NotServed& why) {
        if (why.status != 404 || name == "lua" || name == "units") {
          throw;
        }
        Say(std::format("{:<28} not published for {}", remote, version));
        continue;
      }
      const fs::path to = out / "gamedata" / PathOf(name + ".nx2");
      const Kept kept = PackArchive(from, to, ContentTypes());
      Set(sources, remote, online::JsonString(FileDigest(from)));
      Say(
        std::format(
          "{:<28} {:7.1f} MB -> {:6.1f} MB  {}",
          remote,
          static_cast<double>(fs::file_size(from)) / 1048576.0,
          static_cast<double>(fs::file_size(to)) / 1048576.0,
          kept.Told()
        )
      );
      fs::remove(from);
    }
    if (const std::string found = GameVersionIn(out / "gamedata"); found != version) {
      throw Failure(std::format("lua.{}.nx2 says game version {}", version, found.empty() ? "None" : found));
    }
    const std::string init = std::format("init_faf_{}.lua", version);
    faf.BringGameFile(init, work / init);
    WriteInits(Load(work / init), version, out);
    Set(sources, init, online::JsonString(FileDigest(work / init)));
    for (const char* const folder : {"vault/maps", "vault/mods", "fa/gamedata"}) {
      fs::create_directories(out / folder);
    }
    std::vector<JsonNode> types;
    std::ranges::transform(ContentTypes(), std::back_inserter(types), online::JsonString);
    Save(
      manifest,
      Written(
        Object(
          {{"game_version", online::JsonString(version)},
           {"content_types", online::JsonArray(std::move(types))},
           {"sources", std::move(sources)}}
        ),
        2
      )
    );
    Say(std::format("game files {} ready in {}", version, TextOf(out)));
  }

  // ---- The commands ----

  namespace
  {
    constexpr auto kWord = Option::Takes::Word;

    int Replays(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--corpus", kWord, true, "the replays of a game version"},
        Option{"--bucket", kWord, true, "which ten thousand ids"},
        Option{"--cache", kWord, true, "the bucket's folder"},
        Option{"--game-version", kWord, false, "3841"},
        Option{"--minutes", kWord, false, "how long it fetches; 30"},
        Option{"--delay", kWord, false, "seconds between two requests to FAF; 1"},
      };
      const Options options(
        "prewarm replays",
        "Fetches the corpus' replays of one bucket that the cache lacks, looks at each, and writes in index.jsonl "
        "which\n"
        "can be played. One that is damaged isn't written there, so that the next run fetches it again.",
        kOptions,
        words
      );
      Faf faf(options.Number("--delay", 1));
      FillReplays(
        ReadCorpus(PathOf(options.Get("--corpus"))),
        {PathOf(options.Get("--cache")),
         options.Whole("--bucket"),
         options.Whole("--game-version", 3841),
         options.Number("--minutes", 30)},
        faf
      );
      return 0;
    }

    int Assets(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--corpus", kWord, true, "the replays of a game version"},
        Option{"--index", kWord, true, "the folder with the buckets' index.jsonl"},
        Option{"--maps", kWord, true, "the cached maps"},
        Option{"--m28", kWord, true, "the cached versions of M28AI"},
        Option{"--index-out", kWord, false, "gets the entries of every bucket in one file"},
        Option{"--minutes", kWord, false, "how long it fetches; 30"},
        Option{"--delay", kWord, false, "seconds between two requests to FAF; 1"},
      };
      const Options options(
        "prewarm assets", "Fetches the maps that many replays need, and the versions of M28AI.", kOptions, words
      );
      Faf faf(options.Number("--delay", 1));
      const Index index = ReadIndexes(PathOf(options.Get("--index")));
      FillAssets(
        ReadCorpus(PathOf(options.Get("--corpus"))),
        index,
        {PathOf(options.Get("--maps")), PathOf(options.Get("--m28")), options.Number("--minutes", 30)},
        faf
      );
      if (options.Has("--index-out")) {
        std::string lines;
        for (const auto& [_, entry] : index) {
          lines += Written(entry) + "\n";
        }
        Save(PathOf(options.Get("--index-out")), lines);
      }
      return 0;
    }

    int Buckets(
      const Words& words
    )
    {
      constexpr std::array kOptions = {Option{"--corpus", kWord, true, "the replays of a game version"}};
      const Options options(
        "prewarm buckets", "Lists the buckets of a corpus, for the jobs that each fill one.", kOptions, words
      );
      std::set<long long> buckets;
      for (const auto& [id, _] : ReadCorpus(PathOf(options.Get("--corpus")))) {
        buckets.insert(BucketOf(id));
      }
      std::vector<JsonNode> numbers;
      std::ranges::transform(buckets, std::back_inserter(numbers), Whole);
      const std::string line = "buckets=" + Written(online::JsonArray(std::move(numbers))) + "\n";
      Say(std::string(Strip(line)));
      TellGitHub("GITHUB_OUTPUT", line);
      return 0;
    }

    int GameFiles(
      const Words& words
    )
    {
      constexpr std::array kOptions = {
        Option{"--game-version", kWord, true, "such as 3841"},
        Option{"--out", kWord, true, "the pack"},
        Option{"--delay", kWord, false, "seconds between two requests to FAF; 1"},
      };
      const Options options("prewarm game", "FAF's files of a game version, cut down.", kOptions, words);
      Faf faf(options.Number("--delay", 1));
      FillGame(options.Whole("--game-version"), PathOf(options.Get("--out")), faf);
      return 0;
    }
  } // namespace

  int PrewarmCommand(
    const Words& words
  )
  {
    const std::string kind = words.empty() ? "" : words.front();
    const Words rest(words.begin() + (words.empty() ? 0 : 1), words.end());
    if (kind == "buckets") {
      return Buckets(rest);
    }
    if (kind == "replays") {
      return Replays(rest);
    }
    if (kind == "assets") {
      return Assets(rest);
    }
    if (kind == "game") {
      return GameFiles(rest);
    }
    throw Usage(
      "usage: scfa_replays prewarm buckets|replays|assets|game [options]\n\n"
      "Fills the caches of the replay checks from FAF: one request at a time, and only for what is missing. Each of "
      "the\n"
      "four has a --help of its own.\n",
      kind == "--help" ? 0 : 2
    );
  }
} // namespace scfa::replays
