// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Engine addition: https://github.com/Draiget/scfa-re/issues/940
#include "Commands.h"
#include "Files.h"
#include "Options.h"
#include "Recording.h"
#include "Text.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <exception>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
  using namespace scfa::replays;

  /**
   * One game: its line for the list, or why there is none.
   */
  struct Row
  {
    std::string line;
    std::string wrong;
  };

  [[nodiscard]] bool IsWhole(
    const std::string_view text
  )
  {
    return !text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos;
  }

  [[nodiscard]] JsonNode NumberOr(
    const JsonNode& army,
    const char* const name
  )
  {
    const JsonNode* const value = army.Get(name);
    return value != nullptr && value->kind == JsonNode::Kind::Number ? Rounded(value->number, 2) : JsonNode{};
  }

  /**
   * What the lobby put into the recording about each player when the game began, without names.
   */
  [[nodiscard]] JsonNode PlayersOf(
    const std::string& stream
  )
  {
    std::vector<JsonNode> players;
    const std::vector<JsonNode> armies = ReadStart(stream).armies;
    for (std::size_t army = 0; army < armies.size(); ++army) {
      const JsonNode& options = armies[army];
      if (options.kind != JsonNode::Kind::Object) {
        throw Failure(std::format("the options of army {} can't be read", army));
      }
      if (Says(options.Get("Civilian"))) {
        continue;
      }
      players.push_back(Object(
        {{"army", Whole(static_cast<long long>(army))},
         {"team", NumberOr(options, "Team")},
         {"faction", NumberOr(options, "Faction")},
         {"start", NumberOr(options, "StartSpot")},
         {"mean", NumberOr(options, "MEAN")},
         {"dev", NumberOr(options, "DEV")},
         {"rating", NumberOr(options, "PL")},
         {"games", NumberOr(options, "NG")},
         {"human", scfa::online::JsonBool(Says(options.Get("Human")))}}
      ));
    }
    return scfa::online::JsonArray(std::move(players));
  }

  [[nodiscard]] Row RowOf(
    const fs::path& file
  )
  {
    Row row;
    try {
      const std::string stream = StreamOf(Load(file));
      row.line = Written(Object(
                   {{"id", Whole(WholeOf(TextOf(file.stem())))},
                    {"map", scfa::online::JsonString(ReadHead(stream).scenario)},
                    {"beats", Whole(BeatsOf(stream))},
                    {"armies", PlayersOf(stream)}}
                 )) +
        "\n";
    } catch (const std::exception& why) {
      row.wrong = std::format("{}: {}", TextOf(file.filename()), why.what());
    }
    return row;
  }

  /**
   * The games that <folder> has training data of: its files are named <game>_<army>.jsonl, packed or not.
   */
  [[nodiscard]] std::set<std::string> Observed(
    const fs::path& folder
  )
  {
    std::set<std::string> games;
    for (const std::string& name : NamesIn(folder)) {
      if (std::string game = name.substr(0, name.find('_')); IsWhole(game)) {
        games.insert(std::move(game));
      }
    }
    return games;
  }
} // namespace

namespace scfa::replays
{
  int ManifestCommand(
    const Words& words
  )
  {
    constexpr auto kWord = Option::Takes::Word;
    constexpr std::array kOptions = {
      Option{"--replays", kWord, true, "the folder of the recordings, <game>.fafreplay or <game>.scfareplay"},
      Option{"--out", kWord, true, "the list to write"},
      Option{"--obs", kWord, false, "a folder of training data (<game>_<army>.jsonl): only the games it has"},
    };
    const Options options(
      "manifest",
      "Lists recorded games for the training data of a computer player (tools/neural-bot): one line of JSON for each, "
      "with its map, its length in beats and each player's team, faction, start and rating as the game began.",
      kOptions,
      words
    );
    const fs::path folder = PathOf(options.Get("--replays"));
    const bool all = !options.Has("--obs");
    const std::set<std::string> observed = all ? std::set<std::string>{} : Observed(PathOf(options.Get("--obs")));
    for (const char* const name : {"--replays", "--obs"}) {
      if (options.Has(name) && !fs::is_directory(PathOf(options.Get(name)))) {
        options.Refuse(std::format("{} names no folder", name));
      }
    }
    std::vector<fs::path> files;
    for (const std::string& name : NamesIn(folder)) {
      const fs::path file = folder / PathOf(name);
      const std::string kind = TextOf(file.extension());
      const std::string game = TextOf(file.stem());
      if ((kind == ".fafreplay" || kind == ".scfareplay") && IsWhole(game) && (all || observed.contains(game))) {
        files.push_back(file);
      }
    }

    // Each game's row has its place, so how many read them changes nothing in the list.
    std::vector<Row> rows(files.size());
    std::atomic<std::size_t> next{0};
    {
      std::vector<std::jthread> readers(
        std::min<std::size_t>(files.size(), std::max(1u, std::thread::hardware_concurrency()))
      );
      for (std::jthread& reader : readers) {
        reader = std::jthread([&] {
          for (std::size_t n = next++; n < files.size(); n = next++) {
            rows[n] = RowOf(files[n]);
          }
        });
      }
    }

    std::string list;
    std::size_t failed = 0;
    for (const Row& row : rows) {
      list += row.line;
      if (!row.wrong.empty()) {
        std::fprintf(stderr, "%s\n", row.wrong.c_str());
        ++failed;
      }
    }
    const fs::path out = PathOf(options.Get("--out"));
    Save(out, list);
    Say(std::format("{} games written, {} failed -> {}", rows.size() - failed, failed, TextOf(out)));
    return 0;
  }
} // namespace scfa::replays
