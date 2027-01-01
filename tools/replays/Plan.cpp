// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Plan.h"

#include "Commands.h"
#include "Options.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <iterator>
#include <set>

namespace scfa::replays
{
  namespace
  {
    constexpr long long kAnyBucket = -1; ///< a job whose replays come from many buckets: it fetches them itself

    constexpr std::string_view kAbout =
      R"(Splits a run into shards, one job each, packed to the job's time.

Every shard holds replays of one bucket of ids, so that its job restores one cache of replays. The core and the extended
set share shards (bucket -1), and their jobs fetch the replays. The replays' estimated times fill --slots parallel
players for --budget-minutes. A set that fills fewer than --jobs shards is split further, down to --slots replays a
shard, so that it ends as soon as the jobs that run at once allow.

The core set comes first, then the extended set, then (nightly) the --desynced list, then the rest in a seeded order. What
would pass --max-shards is left out from the end, but for what fits into the room of the shards that stay. A replay that
the prewarm found unplayable is listed as unsupported. One that it has not seen yet is planned, and its job checks it.

--after leaves out what an earlier run played to a verdict, so a second run finishes what the first had no time for.
--replays-of keeps only what an earlier plan holds: with --after on the same run it resumes one that was cancelled.
--batch K/N plays the K-th of N equal ranges of ids: GitHub cancels a job that waits a day for a runner.

Writes the plan and, for GitHub Actions, `matrix` (the shards) and `shards` to GITHUB_OUTPUT.)";

    constexpr std::array kOptions = {
      Option{"--corpus", Option::Takes::Word, true, "the replays of a game version, <version>.tsv.gz"},
      Option{"--index", Option::Takes::Word, true, "the folder with the buckets' index.jsonl"},
      Option{"--set", Option::Takes::Word, false, "core (without this option), extended, sample, nightly or all"},
      Option{"--sample", Option::Takes::Word, false, "how many replays the sets sample and nightly have; 1000"},
      Option{"--desynced", Option::Takes::Word, false, "for nightly: a file with the ids that desynced before"},
      Option{"--seed", Option::Takes::Word, false, "decides which others the sample has; 1"},
      Option{"--slots", Option::Takes::Word, false, "how many a job plays at once; 4"},
      Option{"--budget-minutes", Option::Takes::Word, false, "how long a job plays; 300"},
      Option{"--fill", Option::Takes::Word, false, "the share of that time a shard is packed to; 0.85"},
      Option{"--max-shards", Option::Takes::Word, false, "256"},
      Option{"--jobs", Option::Takes::Word, false, "how many jobs run at once, a small set is spread over them; 20"},
      Option{"--after", Option::Takes::Word, false, "an earlier run's results: what it played is left out"},
      Option{"--replays-of", Option::Takes::Word, false, "an earlier plan: only its replays"},
      Option{"--batch", Option::Takes::Word, false, "K/N: the K-th of N equal ranges of the ids"},
      Option{"--only", Option::Takes::Words, false, "only these ids of the set"},
      Option{"--reach", Option::Takes::Word, false, "writes nothing, and fails when a replay ends before this beat"},
      Option{"--out", Option::Takes::Word, false, "the plan; needed without --reach"},
    };

    /**
     * The generator of Python's `random` (MT19937), seeded as `random.Random(<whole number>)` seeds it.
     */
    class PythonRandom
    {
    public:
      explicit PythonRandom(
        std::uint64_t seed
      )
      {
        const std::array<std::uint32_t, 2> key = {
          static_cast<std::uint32_t>(seed), static_cast<std::uint32_t>(seed >> 32)
        };
        const std::uint32_t keys = key[1] == 0 ? 1 : 2;
        state_[0] = 19650218u;
        for (std::uint32_t n = 1; n < kSize; ++n) {
          state_[n] = 1812433253u * (state_[n - 1] ^ (state_[n - 1] >> 30)) + n;
        }
        std::uint32_t i = 1;
        const auto mixed = [&](std::uint32_t factor) {
          return state_[i] ^ ((state_[i - 1] ^ (state_[i - 1] >> 30)) * factor);
        };
        const auto step = [&] {
          if (++i == kSize) {
            state_[0] = state_[kSize - 1];
            i = 1;
          }
        };
        for (std::uint32_t n = 0; n < kSize; ++n) {
          state_[i] = mixed(1664525u) + key[n % keys] + n % keys;
          step();
        }
        for (std::uint32_t n = 1; n < kSize; ++n) {
          state_[i] = mixed(1566083941u) - i;
          step();
        }
        state_[0] = 0x80000000u;
      }

      /**
       * One of 0 to <count> - 1.
       */
      std::uint32_t Below(
        std::uint32_t count
      )
      {
        const int bits = std::bit_width(count);
        for (;;) {
          const std::uint32_t value = Next() >> (32 - bits);
          if (value < count) {
            return value;
          }
        }
      }

    private:
      static constexpr std::uint32_t kSize = 624;

      std::uint32_t Next()
      {
        if (at_ == kSize) {
          for (std::uint32_t n = 0; n < kSize; ++n) {
            const std::uint32_t both = (state_[n] & 0x80000000u) | (state_[(n + 1) % kSize] & 0x7fffffffu);
            state_[n] = state_[(n + 397) % kSize] ^ (both >> 1) ^ ((both & 1u) != 0 ? 0x9908b0dfu : 0u);
          }
          at_ = 0;
        }
        std::uint32_t value = state_[at_++];
        value ^= value >> 11;
        value ^= (value << 7) & 0x9d2c5680u;
        value ^= (value << 15) & 0xefc60000u;
        return value ^ (value >> 18);
      }

      std::array<std::uint32_t, kSize> state_{};
      std::uint32_t at_ = kSize;
    };

    /**
     * The ids in a text file, one a line; # begins a comment.
     */
    std::vector<long long> ReadIds(
      const fs::path& path
    )
    {
      std::vector<long long> ids;
      const std::string text = Load(path);
      for (const std::string_view line : Lines(text)) {
        if (const std::string_view id = Strip(line.substr(0, line.find('#'))); !id.empty()) {
          ids.push_back(WholeOf(id));
        }
      }
      return ids;
    }

    /**
     * What an earlier run played to a verdict. Played again: what did not run, what could not be got ready, and a
     * timeout or a crash, which results from before 2026-10-30 say of a job that ran out of time and of a map cached by
     * halves.
     */
    std::set<long long> SettledIn(
      const fs::path& results
    )
    {
      std::set<long long> settled;
      for (const fs::path& path : FilesNamed(results, "results.jsonl")) {
        for (const JsonNode& one : LoadJsonLines(path)) {
          const std::string verdict = one.String("verdict");
          if (verdict != "not-run" && verdict != "error" && verdict != "timeout" && verdict != "crash") {
            settled.insert(WholeIn(one, "id"));
          }
        }
      }
      return settled;
    }

    std::vector<Bin> ShardsFor(
      const std::vector<Planned>& replays,
      bool mixed,
      double capacity
    )
    {
      std::map<long long, std::vector<Planned>> buckets;
      for (const Planned& one : replays) {
        buckets[mixed ? kAnyBucket : BucketOf(one.game.id)].push_back(one);
      }
      std::vector<Bin> shards;
      for (auto& [bucket, own] : buckets) {
        std::ranges::move(Pack(std::move(own), capacity, bucket), std::back_inserter(shards));
      }
      return shards;
    }

    JsonNode Shown(
      const Planned& one
    )
    {
      return Object(
        {{"id", Whole(one.game.id)},
         {"ticks", Whole(one.game.ticks)},
         {"players", Whole(one.game.players)},
         {"map", online::JsonString(one.game.map)},
         {"map_kind", online::JsonString(one.game.mapKind)},
         {"m28", one.m28},
         {"indexed", online::JsonBool(one.indexed)},
         {"est", Whole(one.seconds)}}
      );
    }

    constexpr auto kLongestFirst = [](const Planned& a, const Planned& b) {
      return a.seconds > b.seconds;
    };
  } // namespace

  void Shuffle(
    std::vector<long long>& ids,
    std::uint64_t seed
  )
  {
    PythonRandom random(seed);
    for (std::size_t n = ids.size(); n > 1; --n) {
      std::swap(ids[n - 1], ids[random.Below(static_cast<std::uint32_t>(n))]);
    }
  }

  std::vector<long long> Select(
    const Corpus& corpus,
    const std::string& which,
    long long sample,
    std::uint64_t seed,
    std::span<const long long> desynced
  )
  {
    std::vector<long long> named;
    std::set<long long> taken;
    const auto take = [&](std::span<const long long> ids) {
      for (const long long id : ids) {
        if (corpus.contains(id) && taken.insert(id).second) {
          named.push_back(id);
        }
      }
    };
    take(CoreSet());
    if (which != "core") {
      take(ExtendedSet());
    }
    if (which == "core" || which == "extended") {
      return named;
    }
    if (which == "nightly") {
      take(desynced);
    }
    std::vector<long long> rest;
    for (const auto& [id, _] : corpus) {
      if (!taken.contains(id)) {
        rest.push_back(id);
      }
    }
    Shuffle(rest, seed);
    if (which != "all") {
      const long long room = std::max(0LL, sample - std::ssize(named));
      rest.resize(static_cast<std::size_t>(std::min(room, static_cast<long long>(rest.size()))));
    }
    named.insert(named.end(), rest.begin(), rest.end());
    return named;
  }

  std::vector<Bin> Pack(
    std::vector<Planned> replays,
    double capacity,
    long long bucket
  )
  {
    std::ranges::stable_sort(replays, kLongestFirst);
    std::vector<Bin> bins;
    for (Planned& one : replays) {
      const auto roomy = [&](const Bin& bin) {
        return static_cast<double>(bin.seconds + one.seconds) <= capacity;
      };
      auto bin = std::ranges::find_if(bins, roomy);
      if (bin == bins.end()) {
        bin = bins.insert(bin, Bin{bucket, {}, 0});
      }
      bin->seconds += one.seconds;
      bin->replays.push_back(std::move(one));
    }
    return bins;
  }

  void Spread(
    std::vector<Bin>& bins,
    std::size_t want,
    std::size_t slots
  )
  {
    while (bins.size() < want) {
      auto big = bins.end();
      for (auto bin = bins.begin(); bin != bins.end(); ++bin) {
        if (bin->replays.size() > slots && (big == bins.end() || bin->seconds > big->seconds)) {
          big = bin;
        }
      }
      if (big == bins.end()) {
        return;
      }
      std::vector<Planned> replays = std::move(big->replays);
      std::ranges::stable_sort(replays, kLongestFirst);
      std::array<Bin, 2> halves = {Bin{big->bucket, {}, 0}, Bin{big->bucket, {}, 0}};
      for (Planned& one : replays) {
        Bin& lighter = halves[1].seconds < halves[0].seconds ? halves[1] : halves[0];
        lighter.seconds += one.seconds;
        lighter.replays.push_back(std::move(one));
      }
      *big = std::move(halves[0]);
      bins.insert(std::next(big), std::move(halves[1]));
    }
  }

  std::string GameTime(
    long long beats
  )
  {
    const long long hours = beats / 36000;
    const long long minutes = beats / 600 % 60;
    const std::string text = hours != 0 ? std::format("{}:{:02}", hours, minutes) : std::to_string(minutes);
    const std::string tenth = beats % 10 != 0 ? std::format(".{}", beats % 10) : "";
    return std::format("{}:{:02}{}", text, beats % 600 / 10, tenth);
  }

  int PlanCommand(
    const Words& words
  )
  {
    const Options options("plan", kAbout, kOptions, words);
    const std::string which = options.Get("--set", "core");
    const long long sample = options.Whole("--sample", 1000);
    const long long seed = options.Whole("--seed", 1);
    const long long slots = options.Whole("--slots", 4);
    const double minutes = options.Number("--budget-minutes", 300);
    const double fill = options.Number("--fill", 0.85);
    const auto maxShards = static_cast<std::size_t>(options.Whole("--max-shards", 256));
    const std::string batch = options.Get("--batch", "1/1");
    if (!std::ranges::contains(std::array{"core", "extended", "sample", "nightly", "all"}, which)) {
      options.Refuse(std::format("there is no set {}", which));
    }
    if (!options.Has("--out") && !options.Has("--reach")) {
      options.Refuse("--out or --reach is missing");
    }

    const fs::path corpusPath = PathOf(options.Get("--corpus"));
    const Corpus corpus = ReadCorpus(corpusPath);
    const Index index = ReadIndexes(PathOf(options.Get("--index")));
    const std::set<long long> settled =
      options.Has("--after") ? SettledIn(PathOf(options.Get("--after"))) : std::set<long long>{};
    const std::vector<long long> desynced =
      which == "nightly" ? ReadIds(PathOf(options.Get("--desynced"))) : std::vector<long long>{};

    std::vector<long long> left =
      Select(corpus, which, sample, static_cast<std::uint64_t>(seed < 0 ? -seed : seed), desynced);
    std::erase_if(left, [&](long long id) {
      return settled.contains(id);
    });
    if (options.Has("--replays-of")) {
      std::set<long long> planned;
      const JsonNode earlier = LoadJson(PathOf(options.Get("--replays-of")));
      for (const JsonNode& shard : Need(earlier, "shards").items) {
        for (const JsonNode& one : Need(shard, "replays").items) {
          planned.insert(WholeIn(one, "id"));
        }
      }
      std::erase_if(left, [&](long long id) {
        return !planned.contains(id);
      });
    }
    if (options.Has("--only")) {
      std::set<long long> only;
      for (const std::string& id : options.All("--only")) {
        only.insert(WholeOf(id));
      }
      bool missing = false;
      for (const long long id : only) {
        if (!std::ranges::contains(left, id)) {
          Say(std::format("There is no replay {} in the set {}.", id, which));
          missing = true;
        }
      }
      if (missing) {
        return 1;
      }
      std::erase_if(left, [&](long long id) {
        return !only.contains(id);
      });
    }
    if (options.Has("--reach")) {
      const long long reach = options.Whole("--reach");
      bool ends = false;
      for (const long long id : left) {
        if (const long long ticks = corpus.at(id).ticks; ticks < reach) {
          Say(
            std::format("Replay {} ends at beat {}, game time {}, before beat {}.", id, ticks, GameTime(ticks), reach)
          );
          ends = true;
        }
      }
      return ends ? 1 : 0;
    }

    // The ranges are cut before the index is looked at: batches that are planned on different days, all with the same
    // --after, then neither overlap nor leave a gap.
    const std::string whole = batch + ".";
    const auto parts = Match(whole, "%d/%d.");
    const long long part = parts ? WholeOf((*parts)[0]) : 0;
    const long long count = parts ? WholeOf((*parts)[1]) : 0;
    if (part < 1 || part > count) {
      options.Refuse("--batch wants K/N with 1 <= K <= N");
    }
    std::vector<long long> ordered = left;
    std::ranges::sort(ordered);
    const std::set<long long> own(
      ordered.begin() + std::ssize(ordered) * (part - 1) / count, ordered.begin() + std::ssize(ordered) * part / count
    );

    std::vector<JsonNode> unsupported;
    std::vector<JsonNode> notScheduled;
    std::vector<Planned> chosen;
    const double longest = minutes * 60 * 0.9; // one replay plays in one slot
    for (const long long id : left) {
      if (!own.contains(id)) {
        continue;
      }
      const auto known = index.find(id);
      const bool indexed = known != index.end();
      if (indexed && known->second.String("state") != "ready") {
        unsupported.push_back(Object({{"id", Whole(id)}, {"reason", Need(known->second, "reason")}}));
        continue;
      }
      const JsonNode* const m28 = indexed ? known->second.Get("m28") : nullptr;
      Planned one{corpus.at(id), m28 != nullptr ? *m28 : JsonNode{}, indexed, 0};
      one.seconds = std::llrint(SecondsFor(one.game, Says(m28)));
      if (static_cast<double>(one.seconds) > longest) {
        notScheduled.push_back(Object({{"id", Whole(id)}, {"why", online::JsonString("too long for one job")}}));
      } else {
        chosen.push_back(std::move(one));
      }
    }

    // One shard a bucket would leave most of each job idle for the few replays of these sets.
    const bool mixed = which == "core" || which == "extended";
    const double capacity = static_cast<double>(slots) * minutes * 60 * fill;
    std::vector<Planned> dropped;
    std::vector<Bin> shards = ShardsFor(chosen, mixed, capacity);
    while (shards.size() > maxShards) {
      const std::ptrdiff_t cut = std::max<std::ptrdiff_t>(1, std::ssize(chosen) / 50); // the last ones matter least
      dropped.insert(dropped.begin(), chosen.end() - cut, chosen.end());
      chosen.erase(chosen.end() - cut, chosen.end());
      shards = ShardsFor(chosen, mixed, capacity);
    }
    // Every bucket's last shard has room left, and its job's time is paid for either way.
    for (Planned& one : dropped) {
      const auto room = std::ranges::find_if(shards, [&](const Bin& bin) {
        return bin.bucket == (mixed ? kAnyBucket : BucketOf(one.game.id)) &&
          static_cast<double>(bin.seconds + one.seconds) <= capacity;
      });
      if (room == shards.end()) {
        notScheduled.push_back(Object({{"id", Whole(one.game.id)}, {"why", online::JsonString("past --max-shards")}}));
      } else {
        room->seconds += one.seconds;
        room->replays.push_back(std::move(one));
      }
    }
    Spread(
      shards,
      std::min(static_cast<std::size_t>(options.Whole("--jobs", 20)), maxShards),
      static_cast<std::size_t>(slots)
    );

    std::vector<JsonNode> shown;
    std::vector<JsonNode> matrix;
    std::size_t scheduled = 0;
    long long load = 0;
    for (Bin& shard : shards) {
      std::ranges::stable_sort(shard.replays, kLongestFirst);
      std::vector<JsonNode> replays;
      std::ranges::transform(shard.replays, std::back_inserter(replays), Shown);
      scheduled += replays.size();
      load += shard.seconds;
      const JsonNode number = Whole(std::ssize(shown));
      matrix.push_back(Object({{"shard", number}, {"bucket", Whole(shard.bucket)}}));
      shown.push_back(Object(
        {{"shard", number},
         {"bucket", Whole(shard.bucket)},
         {"load_s", Whole(shard.seconds)},
         {"replays", online::JsonArray(std::move(replays))}}
      ));
    }
    const std::string corpusName = TextOf(corpusPath.filename());
    const std::string replaysOf = options.Get("--replays-of");
    // The release says which version of the game it was tested with: tools/release/check/Manifest.h reads game_version.
    const JsonNode settings = Object(
      {{"which", online::JsonString(which)},
       {"sample", Whole(sample)},
       {"seed", Whole(seed)},
       {"slots", Whole(slots)},
       {"budget_minutes", Real(minutes)},
       {"fill", Real(fill)},
       {"batch", online::JsonString(batch)},
       {"replays_of", replaysOf.empty() ? JsonNode{} : online::JsonString(replaysOf)},
       {"after", Whole(std::ssize(settled))},
       {"game_version", online::JsonString(corpusName.substr(0, corpusName.find('.')))}}
    );
    const std::size_t skipped = unsupported.size();
    const std::size_t outside = notScheduled.size();
    Save(
      PathOf(options.Get("--out")),
      Written(
        Object(
          {{"settings", settings},
           {"shards", online::JsonArray(std::move(shown))},
           {"unsupported", online::JsonArray(std::move(unsupported))},
           {"not_scheduled", online::JsonArray(std::move(notScheduled))}}
        ),
        1
      )
    );

    if (!settled.empty()) {
      Say(std::format("left out {} replays the earlier run played", settled.size()));
    }
    Say(
      std::format(
        "set {}, batch {}: {} replays in {} shards ({:.0f}% full on average), {} unsupported, {} not scheduled",
        which,
        batch,
        scheduled,
        shards.size(),
        100.0 * static_cast<double>(load) / std::max(1.0, static_cast<double>(shards.size()) * capacity / fill),
        skipped,
        outside
      )
    );
    TellGitHub(
      "GITHUB_OUTPUT",
      std::format(
        "matrix={}\nshards={}\n",
        online::ToJson(Object({{"include", online::JsonArray(std::move(matrix))}})),
        shards.size()
      )
    );
    return 0;
  }
} // namespace scfa::replays
