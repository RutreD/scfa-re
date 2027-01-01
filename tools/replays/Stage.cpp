// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Stage.h"

#include "Commands.h"
#include "Faf.h"
#include "Options.h"

#include <algorithm>
#include <array>
#include <format>
#include <set>

namespace scfa::replays
{
  namespace
  {
    constexpr auto kWord = Option::Takes::Word;

    /**
     * Brings the map or the mod that the replay needs into <out>, from the cache when that has it whole.
     */
    void Gather(
      const Recorded& recorded,
      const fs::path& maps,
      const fs::path& m28,
      const fs::path& out,
      Faf& faf
    )
    {
      const std::string& map = *recorded.head.map;
      if (!FindIn(out / "maps", map)) {
        if (const std::optional<fs::path> cached = FindIn(maps, map); cached && HasScenario(*cached)) {
          CopyTree(*cached, out / "maps" / PathOf(map));
        } else {
          const fs::path zip = out / "dl" / PathOf(map + ".zip");
          faf.BringMap(map, zip);
          UnpackMap(zip, out / "maps", map);
        }
      }
      if (!recorded.m28) {
        return;
      }
      const std::string name = M28Name(*recorded.m28);
      const fs::path to = out / "m28" / PathOf(name);
      if (fs::is_directory(to)) {
        return;
      }
      if (ModIn(m28 / PathOf(name))) {
        CopyTree(m28 / PathOf(name), to);
      } else {
        const fs::path zip = out / "dl" / PathOf(name + ".zip");
        faf.BringMod(name, zip);
        Unzip(zip, to);
      }
    }
  } // namespace

  bool ReadySets(
    const fs::path& sets,
    const fs::path& pool,
    Preparer& preparer
  )
  {
    const std::string table = Load(sets / "replays.tsv");
    const std::vector<std::string_view> lines = Lines(table);
    const Words head = lines.empty() ? Words{} : Split(lines.front(), '\t');
    const auto column = static_cast<std::size_t>(std::ranges::find(head, "replay") - head.begin());
    bool failed = false;
    for (std::size_t row = 1; row < lines.size(); ++row) {
      const Words values = Split(lines[row], '\t');
      if (column >= values.size()) {
        throw Failure(std::format("replays.tsv: '{}' names no replay", lines[row]));
      }
      const long long id = WholeOf(values[column]);
      try {
        const Prepared prepared = preparer.Prepare(id);
        if (prepared.recorded.refused) {
          throw Failure(*prepared.recorded.refused);
        }
        Save(pool / std::format("{}.scfareplay", id), prepared.recorded.stream);
        Say(std::format("{}: ready, map {}", id, *prepared.recorded.head.map));
      } catch (const std::exception& why) { // the others are made ready all the same
        Say(std::format("{}: {}", id, why.what()));
        failed = true;
      }
    }
    return !failed;
  }

  int StageCommand(
    const Words& words
  )
  {
    constexpr std::array kOptions = {
      Option{"--plan", kWord, true, "the run's plan"},
      Option{"--maps", kWord, true, "the cached maps"},
      Option{"--m28", kWord, true, "the cached versions of M28AI"},
      Option{"--out", kWord, true, "gets replays, maps and m28"},
      Option{"--game-version", kWord, false, "3841"},
      Option{"--delay", kWord, false, "seconds between two requests to FAF; 1"},
    };
    const Options options(
      "stage",
      "Gathers what a plan's replays need into one folder, for jobs that can't restore the caches: one that was saved "
      "on\n"
      "Linux doesn't restore on Windows. FAF is asked once for a run and not by every job.",
      kOptions,
      words
    );
    const JsonNode plan = LoadJson(PathOf(options.Get("--plan")));
    const fs::path out = PathOf(options.Get("--out"));
    for (const char* const folder : {"replays", "maps", "m28"}) {
      fs::create_directories(out / folder);
    }
    std::set<long long> ids;
    for (const JsonNode& shard : Need(plan, "shards").items) {
      for (const JsonNode& one : Need(shard, "replays").items) {
        ids.insert(WholeIn(one, "id"));
      }
    }
    Faf faf(options.Number("--delay", 1));
    int failed = 0;
    for (const long long id : ids) {
      try {
        const fs::path path = out / "replays" / std::format("{}.fafreplay", id);
        const Recorded recorded = GetReplay(faf, id, path, options.Whole("--game-version", 3841));
        if (recorded.refused) { // its job calls it unsupported
          Say(std::format("{} {}", id, *recorded.refused));
          continue;
        }
        Gather(recorded, PathOf(options.Get("--maps")), PathOf(options.Get("--m28")), out, faf);
        const std::string m28 = recorded.m28 ? std::format(", M28AI v{}", *recorded.m28) : "";
        Say(std::format("{} map {}{}", id, *recorded.head.map, m28));
      } catch (const std::exception& why) { // its job tries again
        ++failed;
        Say(std::format("{} not staged: {}", id, Left(why.what(), 160)));
      }
    }
    RemoveTree(out / "dl");
    Say(std::format("staged {} replays, {} failed", NamesIn(out / "replays").size(), failed));
    return 0;
  }

  int SetsCommand(
    const Words& words
  )
  {
    constexpr std::array kOptions = {
      Option{"--sets", kWord, true, "tests/replay_sets"},
      Option{"--pack", kWord, true, "the game's files"},
      Option{"--replays", kWord, true, "the cached recordings"},
      Option{"--maps", kWord, true, "the cached maps"},
      Option{"--m28", kWord, true, "the cached versions of M28AI"},
      Option{"--work", kWord, true, "a folder for the replays' maps and mods"},
      Option{"--pool", kWord, true, "gets the .scfareplay files"},
      Option{"--game-version", kWord, false, "3835"},
      Option{"--delay", kWord, false, "seconds between two requests to FAF; 1"},
    };
    const Options options(
      "sets",
      "Makes the replays of tests/replay_sets ready for tools/retail-recorder/check_replay_sets.ps1: their "
      ".scfareplay,\n"
      "a vault with the map and the mod of each, and bin/init_<id>.lua in the pack. Fails when one could not be got "
      "ready,\n"
      "after all the others.",
      kOptions,
      words
    );
    // The init files name these folders, and the engine doesn't start in this one.
    const auto folder = [&](const char* name) {
      return fs::absolute(PathOf(options.Get(name)));
    };
    Faf faf(options.Number("--delay", 1));
    Preparer preparer(
      {folder("--pack"),
       folder("--replays"),
       folder("--maps"),
       folder("--m28"),
       folder("--work"),
       options.Whole("--game-version", 3835)},
      faf
    );
    return ReadySets(PathOf(options.Get("--sets")), folder("--pool"), preparer) ? 0 : 1;
  }
} // namespace scfa::replays
