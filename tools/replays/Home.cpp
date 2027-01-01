// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Home.h"

#include "Corpus.h"

#include "platform/PlatformDefines.h"
#include "platform/Process.h"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <tuple>

namespace scfa::replays
{
  namespace
  {
    using namespace std::chrono_literals;

#if SCFA_PLATFORM_WINDOWS
    constexpr std::string_view kFaf = "C:/ProgramData/FAForever";
    constexpr std::string_view kGame = "C:/ProgramData/FAForever/bin_x64/main_x64.exe";
    constexpr std::string_view kHeadless = "C:/ProgramData/FAForever/bin_x64/headless_x64.exe";
#else
    constexpr std::string_view kFaf = "";
    constexpr std::string_view kGame = "";
    constexpr std::string_view kHeadless = "";
#endif

    JsonNode ListOf(
      const Words& words
    )
    {
      std::vector<JsonNode> items;
      std::ranges::transform(words, std::back_inserter(items), online::JsonString);
      return online::JsonArray(std::move(items));
    }

    Words WordsIn(
      const JsonNode& object,
      const std::string& name
    )
    {
      Words words;
      if (const JsonNode* const list = object.Get(name)) {
        std::ranges::transform(list->items, std::back_inserter(words), &JsonNode::text);
      }
      return words;
    }

    /**
     * config.json as it is made. README.md says what each is for.
     */
    JsonNode FirstConfig()
    {
      const JsonNode size = online::JsonArray({Whole(1024), Whole(576)});
      return Object({
        {"mode", online::JsonString("headless")},
        {"exe", online::JsonString(std::string(kGame))},
        {"headless_exe", online::JsonString(std::string(kHeadless))},
        {"follow_exe", online::JsonBool(true)},
        {"args", ListOf({"/simworkers", "8"})},
        {"headless_args", ListOf({"/simworkers", "8"})},
        {"window", size},
        {"window_mode", online::JsonString("hidden")},
        {"stall_seconds", Whole(45)},
        {"startup_seconds", Whole(240)},
        {"max_wall_minutes", Whole(120)},
        {"game_version", JsonNode{}},
        {"min_minutes", Whole(5)},
        {"min_players", Whole(2)},
        {"scan_range", JsonNode{}},
        {"request_delay", Real(0.25)},
        {"auto_fetch", Whole(10)},
        {"extra_map_dirs", ListOf({})},
        {"launch_gap_seconds", Whole(8)},
      });
    }

    JsonNode NodeOf(
      const Control& control
    )
    {
      return Object({
        {"instances", Whole(control.instances)},
        {"paused", online::JsonBool(control.paused)},
        {"stop", online::JsonBool(control.stop)},
        {"stop_now", online::JsonBool(control.stopNow)},
        {"auto_fetch", online::JsonBool(control.autoFetch)},
      });
    }

    /**
     * What FAF's client wrote for the game's init file, such as fa_path and GameVersion.
     */
    std::string FafValue(
      std::string_view name
    )
    {
      const std::string text = LoadIfThere(PathOf(kFaf) / "fa_path.lua").value_or("");
      for (const std::string_view line : Lines(text)) {
        if (const auto found = Match(line, "%w = \"%s\""); found && found->front() == name) {
          return std::string(found->back());
        }
      }
      return "";
    }

    std::optional<long long> WholeOrNone(
      const JsonNode& object,
      const std::string& name
    )
    {
      const JsonNode* const node = object.Get(name);
      return node && node->kind == JsonNode::Kind::Number ? std::optional(static_cast<long long>(node->number))
                                                          : std::nullopt;
    }

    JsonNode OrNull(
      const std::optional<long long>& value
    )
    {
      return value ? Whole(*value) : JsonNode{};
    }

    /**
     * Does <what>, and again for two seconds: Windows refuses a file that another program has open just now.
     */
    void Insist(
      const std::function<void()>& what
    )
    {
      for (int attempt = 0; attempt < 40; ++attempt) {
        try {
          what();
          return;
        } catch (const fs::filesystem_error&) {
          std::this_thread::sleep_for(50ms);
        }
      }
      what();
    }
  } // namespace

  bool IsFinal(
    std::string_view verdict
  )
  {
    return std::ranges::contains(
      std::initializer_list<std::string_view>{"pass", "desync", "incomplete", "crash", "timeout"}, verdict
    );
  }

  std::string LocalTime()
  {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if SCFA_PLATFORM_WINDOWS
    (void)::localtime_s(&local, &now);
#else
    (void)::localtime_r(&now, &local);
#endif
    char text[32];
    return {text, std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local)};
  }

  double SecondsNow()
  {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
  }

  // ---- A journal ----

  Journal::Journal(
    fs::path path
  )
    : path_(std::move(path))
  {}

  void Journal::Add(
    const JsonNode& entry
  ) const
  {
    Append(path_, replays::Written(entry) + '\n');
  }

  std::vector<JsonNode> Journal::More()
  {
    std::vector<JsonNode> entries;
    std::ifstream in(path_, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(read_));
    if (!in) {
      return entries;
    }
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    text.resize(text.rfind('\n') + 1); // the last line may not be whole yet
    read_ += text.size();
    for (const std::string_view line : Lines(text)) {
      if (auto entry = online::ParseJson(std::string(line))) { // a line that a power cut left has no meaning
        entries.push_back(std::move(*entry));
      }
    }
    return entries;
  }

  // ---- The folder ----

  Home::Home(
    fs::path data,
    fs::path checkout
  )
    : data_(std::move(data))
    , checkout_(std::move(checkout))
    , poolFile_(data_ / "pool.jsonl")
    , gamesFile_(data_ / "games.jsonl")
    , buildsFile_(data_ / "builds.jsonl")
    , lookedFile_(data_ / "looked.jsonl")
  {}

  fs::path Home::operator/(
    std::string_view name
  ) const
  {
    return data_ / PathOf(name);
  }

  fs::path Home::Recording(
    long long id,
    std::string_view ending
  ) const
  {
    return *this / std::format("pool/{}.{}", id, ending);
  }

  fs::path Home::InTree(
    std::string_view name
  ) const
  {
    return checkout_ / PathOf(name);
  }

  void Home::Make() const
  {
    fs::create_directories(*this / "pool");
    if (!fs::exists(*this / "config.json")) {
      Write("config.json", FirstConfig());
    }
    if (!fs::exists(*this / "control.json")) {
      Write("control.json", NodeOf(Control{}));
    }
  }

  JsonNode Home::Read(
    std::string_view name
  ) const
  {
    for (int attempt = 0; attempt < 20; ++attempt) {
      if (const std::optional<std::string> text = LoadIfThere(*this / name)) {
        // PowerShell begins a file with a mark of its encoding.
        if (auto value = online::ParseJson(text->starts_with("\xEF\xBB\xBF") ? text->substr(3) : *text)) {
          return std::move(*value);
        }
      } else if (std::error_code none; !fs::exists(*this / name, none)) {
        return Object({});
      }
      std::this_thread::sleep_for(50ms);
    }
    throw Failure(std::format("{} is no JSON", TextOf(*this / name)));
  }

  void Home::Write(
    std::string_view name,
    const JsonNode& value
  ) const
  {
    const fs::path part = *this / std::format("{}.{}.part", name, platform::process::CurrentProcessId());
    Save(part, replays::Written(value, 2) + '\n');
    Insist([&] {
      fs::rename(part, *this / name);
    });
  }

  HomeConfig Home::Config() const
  {
    JsonNode all = FirstConfig();
    for (const auto& [name, value] : Read("config.json").members) {
      Set(all, name, value);
    }
    HomeConfig config;
    config.headless = all.String("mode") != "gui";
    config.game = PathOf(all.String("exe"));
    config.headlessExe = PathOf(all.String("headless_exe"));
    config.followExe = all.Bool("follow_exe");
    config.args = WordsIn(all, "args");
    config.headlessArgs = WordsIn(all, "headless_args");
    if (const std::vector<JsonNode>& size = Need(all, "window").items; size.size() == 2) {
      config.width = static_cast<long long>(size[0].number);
      config.height = static_cast<long long>(size[1].number);
    }
    config.windowMode = all.String("window_mode");
    config.stallSeconds = all.Number("stall_seconds");
    config.startupSeconds = all.Number("startup_seconds");
    config.mostMinutes = all.Number("max_wall_minutes");
    config.gameVersion = static_cast<long long>(all.Number("game_version"));
    if (config.gameVersion == 0) {
      const std::string version = FafValue("GameVersion");
      config.gameVersion = version.empty() ? 3841 : WholeOf(version);
    }
    config.leastMinutes = all.Number("min_minutes");
    config.leastPlayers = static_cast<long long>(all.Number("min_players"));
    if (const std::vector<JsonNode>& range = Need(all, "scan_range").items; range.size() == 2) {
      config.scan = {static_cast<long long>(range[0].number), static_cast<long long>(range[1].number)};
    } else if (
      const fs::path known = InTree(std::format("tools/parity-data/corpus/{}.tsv.gz", config.gameVersion));
      fs::exists(known)
    ) {
      const Corpus corpus = ReadCorpus(known);
      config.scan = corpus.empty() ? config.scan : std::pair(corpus.begin()->first, corpus.rbegin()->first);
    }
    config.pause = all.Number("request_delay");
    config.autoFetch = static_cast<long long>(all.Number("auto_fetch"));
    for (const std::string& folder : WordsIn(all, "extra_map_dirs")) {
      config.moreMaps.push_back(PathOf(folder));
    }
    if (const std::string game = FafValue("fa_path"); !game.empty()) {
      config.moreMaps.push_back(PathOf(game) / "maps");
    }
    config.launchGapSeconds = all.Number("launch_gap_seconds");
    return config;
  }

  void Home::SetHeadless(
    bool headless
  ) const
  {
    JsonNode config = Read("config.json"); // the rest of it stays as its user wrote it
    Set(config, "mode", online::JsonString(headless ? "headless" : "gui"));
    Write("config.json", config);
  }

  Control Home::Told() const
  {
    Control control;
    const JsonNode told = Read("control.json");
    control.instances = std::max(0LL, static_cast<long long>(told.Number("instances", 4)));
    control.paused = told.Bool("paused");
    control.stop = told.Bool("stop");
    control.stopNow = told.Bool("stop_now");
    control.autoFetch = told.Get("auto_fetch") == nullptr || told.Bool("auto_fetch");
    return control;
  }

  Control Home::Tell(
    const std::function<void(Control&)>& change
  ) const
  {
    Control control = Told();
    change(control);
    Write("control.json", NodeOf(control));
    return control;
  }

  void Home::Log(
    const std::string& text,
    bool aloud
  ) const
  {
    static std::mutex one; // the runner and what it fetches
    const std::lock_guard lock(one);
    const std::string line = LocalTime() + ' ' + text;
    Append(*this / "runner.log", line + '\n');
    if (aloud) {
      Say(line);
    }
  }

  std::optional<long long> Home::Runner() const
  {
    const JsonNode state = Read("state.json");
    return state.Bool("running") && SecondsNow() - state.Number("updated_ts") < 15 ? WholeOrNone(state, "pid")
                                                                                   : std::nullopt;
  }

  bool Home::Fetches() const
  {
    const JsonNode state = Read("fetch.json");
    return state.Bool("active") && SecondsNow() - state.Number("updated_ts") < 300;
  }

  // ---- What was found ----

  void Home::Refresh()
  {
    for (const JsonNode& entry : poolFile_.More()) {
      Pooled one;
      one.id = WholeIn(entry, "id");
      one.version = WholeOrNone(entry, "version");
      one.mod = entry.String("mod");
      one.players = WholeOrNone(entry, "players");
      if (const JsonNode* const minutes = entry.Get("minutes"); minutes && minutes->kind == JsonNode::Kind::Number) {
        one.minutes = minutes->number;
      }
      one.beats = WholeOrNone(entry, "beats");
      one.map = entry.String("map");
      one.m28 = WholeOrNone(entry, "m28");
      one.reason = entry.String("reason");
      one.again = entry.Bool("again");
      pool_[one.id] = std::move(one);
    }
    for (const JsonNode& entry : gamesFile_.More()) {
      games_.push_back({
        .replay = WholeIn(entry, "replay"),
        .build = entry.String("build"),
        .finished = entry.String("finished"),
        .verdict = entry.String("verdict"),
        .firstBeat = WholeOrNone(entry, "first_beat"),
        .gameSeconds = entry.Number("game_s"),
        .wallSeconds = entry.Number("wall_s"),
        .note = entry.String("note"),
      });
    }
    for (const JsonNode& entry : buildsFile_.More()) {
      builds_.push_back({
        .name = entry.String("build"),
        .exe = PathOf(entry.String("exe")),
        .headless = entry.String("mode") != "gui",
        .commit = entry.String("commit"),
        .made = entry.String("made"),
      });
    }
    for (const JsonNode& entry : lookedFile_.More()) {
      looked_.insert(WholeIn(entry, "id"));
    }
  }

  void Home::Add(
    const Pooled& one
  )
  {
    poolFile_.Add(Object({
      {"id", Whole(one.id)},
      {"version", OrNull(one.version)},
      {"mod", online::JsonString(one.mod)},
      {"players", OrNull(one.players)},
      {"minutes", one.minutes ? Rounded(*one.minutes, 1) : JsonNode{}},
      {"beats", OrNull(one.beats)},
      {"map", online::JsonString(one.map)},
      {"m28", OrNull(one.m28)},
      {"reason", online::JsonString(one.reason)},
      {"again", online::JsonBool(one.again)},
      {"added", online::JsonString(LocalTime())},
    }));
    Refresh();
  }

  void Home::Add(
    const Ran& game,
    JsonNode more
  )
  {
    JsonNode entry = Object({
      {"replay", Whole(game.replay)},
      {"build", online::JsonString(game.build)},
      {"finished", online::JsonString(game.finished)},
      {"verdict", online::JsonString(game.verdict)},
      {"first_beat", OrNull(game.firstBeat)},
      {"game_s", Rounded(game.gameSeconds, 1)},
      {"wall_s", Rounded(game.wallSeconds, 1)},
      {"note", online::JsonString(game.note)},
    });
    for (auto& [name, value] : more.members) {
      Set(entry, name, std::move(value));
    }
    gamesFile_.Add(entry);
    Refresh();
  }

  void Home::Add(
    const Build& build
  )
  {
    buildsFile_.Add(Object({
      {"build", online::JsonString(build.name)},
      {"exe", online::JsonString(TextOf(build.exe))},
      {"mode", online::JsonString(build.headless ? "headless" : "gui")},
      {"commit", online::JsonString(build.commit)},
      {"made", online::JsonString(build.made)},
    }));
    Refresh();
  }

  void Home::Looked(
    long long id,
    const std::string& found
  )
  {
    lookedFile_.Add(Object({{"id", Whole(id)}, {"found", online::JsonString(found)}}));
    Refresh();
  }

  const Build* Home::BuildNamed(
    std::string_view name
  ) const
  {
    const auto found = std::ranges::find(builds_, name, &Build::name);
    return found == builds_.end() ? nullptr : &*found;
  }

  std::size_t Home::Ready() const
  {
    return static_cast<std::size_t>(std::ranges::count_if(pool_, [](const auto& one) {
      return one.second.reason.empty();
    }));
  }

  std::vector<const Pooled*> Home::Waiting(
    std::string_view build
  ) const
  {
    std::set<long long> played;
    for (const Ran& game : games_) {
      if (game.build == build && IsFinal(game.verdict)) {
        played.insert(game.replay);
      }
    }
    std::vector<const Pooled*> waiting;
    for (const auto& [id, one] : pool_) {
      if (one.reason.empty() && !played.contains(id)) {
        waiting.push_back(&one);
      }
    }
    const auto place = [](const Pooled* one) {
      const int set = std::ranges::contains(CoreSet(), one->id) ? 0
        : std::ranges::contains(ExtendedSet(), one->id)         ? 1
                                                                : 2;
      return std::tuple(set, one->players.value_or(0) < 2, one->id);
    };
    std::ranges::sort(waiting, {}, place);
    return waiting;
  }

  std::map<std::string, std::size_t> Home::Verdicts(
    std::string_view build
  ) const
  {
    std::set<std::pair<std::string, long long>> each;
    for (const Ran& game : games_) {
      if (game.build == build) {
        each.emplace(game.verdict, game.replay);
      }
    }
    std::map<std::string, std::size_t> counts;
    for (const auto& [verdict, replay] : each) {
      ++counts[verdict];
    }
    return counts;
  }
} // namespace scfa::replays
