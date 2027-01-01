// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Faf.h"

#include "online/FafReplay.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <iterator>
#include <thread>

namespace scfa::replays
{
  namespace
  {
    /**
     * FAF refuses a program that doesn't say who it is.
     */
    constexpr const char* kUserAgent = "scfa-re-parity-data/1.0 (+https://github.com/Draiget/scfa-re)";
    constexpr int kAttempts = 3;

    std::string NameOf(
      int status
    )
    {
      switch (status) {
      case 403:
        return "Forbidden";
      case 404:
        return "Not Found";
      case 410:
        return "Gone";
      default:
        return "refused";
      }
    }
  } // namespace

  // ---- Downloads ----

  /**
   * Many folders of maps have a blank in their name.
   */
  std::string Quoted(
    std::string_view text,
    std::string_view safe
  )
  {
    std::string quoted;
    for (const char c : text) {
      const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        std::string_view("_.-~").contains(c) || safe.contains(c);
      quoted += plain ? std::string(1, c) : std::format("%{:02X}", static_cast<unsigned char>(c));
    }
    return quoted;
  }

  std::string ProgramNamed(
    std::string_view name
  )
  {
    const char* const path = std::getenv("PATH");
#if SCFA_PLATFORM_WINDOWS
    constexpr char kBetween = ';';
    const std::string file = std::string(name) + ".exe";
#else
    constexpr char kBetween = ':';
    const std::string file(name);
#endif
    for (const std::string& folder : Split(path != nullptr ? path : "", kBetween)) {
      std::error_code none;
      if (
        const fs::path program = PathOf(folder) / PathOf(file); !folder.empty() && fs::is_regular_file(program, none)
      ) {
        return TextOf(program);
      }
    }
    throw Failure(std::format("there is no program {} on this computer", name));
  }

  Faf::Faf(
    double pauseSeconds
  )
    : pause_(pauseSeconds)
  {}

  void Faf::BringReplay(
    long long id,
    const fs::path& to
  )
  {
    Bring(std::format("https://replay.faforever.com/{}", id), to);
  }

  JsonNode Faf::HeadOf(
    long long id
  )
  {
    const TemporaryFolder folder("scfa-head");
    std::string why;
    const int status =
      Ask(std::format("https://replay.faforever.com/{}", id), {"--range", "0-4095"}, folder / "head", why);
    Pause();
    if (status == 0) {
      throw Failure(why);
    }
    if (status != 200 && status != 206) {
      throw NotServed(status, std::format("HTTP {}", status));
    }
    const std::string head = Load(folder / "head");
    auto json = online::ParseJson(head.substr(0, head.find('\n')));
    if (!json) {
      throw Unreadable(json.error());
    }
    return std::move(*json);
  }

  void Faf::BringMap(
    const std::string& folder,
    const fs::path& to
  )
  {
    Bring(std::format("https://content.faforever.com/maps/{}.zip", Quoted(folder)), to);
  }

  void Faf::BringMod(
    const std::string& name,
    const fs::path& to
  )
  {
    Bring(std::format("https://content.faforever.com/mods/{}.zip", Quoted(name)), to);
  }

  void Faf::BringGameFile(
    const std::string& name,
    const fs::path& to
  )
  {
    Bring(std::format("https://content.faforever.com/faf/updaterNew/updates_faf_files/{}", Quoted(name)), to);
  }

  void Faf::Pause(
    double times
  ) const
  {
    std::this_thread::sleep_for(std::chrono::duration<double>(pause_ * times));
  }

  int Faf::Ask(
    const std::string& url,
    const Words& more,
    const fs::path& to,
    std::string& why
  )
  {
    return AskCurl(url, more, to, why);
  }

  int AskCurl(
    const std::string& url,
    const Words& more,
    const fs::path& to,
    std::string& why
  )
  {
    static const std::string curl = ProgramNamed("curl");
    // curl compares what came with the size that was announced, and gives up when nothing comes for five minutes.
    Words words = {
      "--silent",
      "--show-error",
      "--location",
      "--connect-timeout",
      "60",
      "--speed-limit",
      "1",
      "--speed-time",
      "300",
      "--user-agent",
      kUserAgent,
      "--output",
      TextOf(to),
      "--write-out",
      "%{http_code}",
    };
    words.append_range(more);
    words.push_back(url);
    const auto answer = platform::process::Run(curl, words, std::chrono::hours(2));
    if (!answer) {
      why = answer.error();
      return 0;
    }
    if (answer->exitCode != 0) {
      why = std::string(Strip(answer->err));
      return 0;
    }
    return static_cast<int>(WholeOf(Strip(answer->out)));
  }

  void Faf::Bring(
    const std::string& url,
    const fs::path& to
  )
  {
    if (to.has_parent_path()) {
      fs::create_directories(to.parent_path());
    }
    fs::path part = to;
    part += ".part";
    std::string why;
    for (int attempt = 0; attempt < kAttempts; ++attempt) {
      const int status = Ask(url, {}, part, why);
      if (status == 200) {
        Replace(part, to);
        Pause();
        return;
      }
      std::error_code none;
      fs::remove(part, none);
      if (status == 0) {
        Pause((attempt + 2) * 5);
        continue;
      }
      Pause();
      why = std::format("HTTP Error {}: {}", status, NameOf(status));
      if (status == 403 || status == 404 || status == 410) {
        throw NotServed(status, why);
      }
    }
    throw Failure(std::format("download failed: {}: {}", url, why));
  }

  // ---- Recordings ----

  Heading HeadingOf(
    const JsonNode& header
  )
  {
    Heading heading;
    heading.mod = header.String("featured_mod");
    if (const JsonNode* const versions = header.Get("featured_mod_versions")) {
      for (const auto& [name, version] : versions->members) {
        if (version.kind == JsonNode::Kind::Number) {
          heading.version = std::max(heading.version.value_or(0), static_cast<long long>(version.number));
        }
      }
    }
    if (const JsonNode* const players = header.Get("num_players"); players && players->kind == JsonNode::Kind::Number) {
      heading.players = static_cast<long long>(players->number);
    }
    if (Says(header.Get("launched_at")) && Says(header.Get("game_end"))) {
      heading.minutes = (header.Number("game_end") - header.Number("launched_at")) / 60;
    }
    const JsonNode* const complete = header.Get("complete");
    heading.cutOff = complete != nullptr && complete->kind == JsonNode::Kind::Bool && !complete->boolean;
    return heading;
  }

  Recorded LookAt(
    const std::string& file,
    long long gameVersion
  )
  {
    Recorded recorded;
    std::string featuredMod;
    try {
      auto replay = online::DecodeFafReplay(file);
      if (!replay) {
        throw Failure(replay.error());
      }
      recorded.heading = HeadingOf(replay->header);
      featuredMod = recorded.heading.mod;
      recorded.stream = std::move(replay->stream);
      recorded.head = ReadHead(recorded.stream);
    } catch (const Failure& why) {
      throw Unreadable("unreadable: " + Left(why.what(), 80));
    }
    const Head& head = recorded.head;
    if (featuredMod != "faf") {
      recorded.refused = "featured mod " + (featuredMod.empty() ? "None" : featuredMod);
      return recorded;
    }
    if (head.version != std::format("Supreme Commander v1.50.{}", gameVersion)) {
      recorded.refused = "engine version " + head.version;
      return recorded;
    }
    for (const SimMod& mod : head.mods) {
      if (Lower(mod.name) != "m28ai" || !mod.version) {
        recorded.refused = "sim mod " + mod.name;
        return recorded;
      }
      recorded.m28 = static_cast<long long>(*mod.version);
    }
    if (!head.map) {
      recorded.refused = "map path " + head.scenario;
      return recorded;
    }
    // FAF has no generated maps. The head of the file can name another map than the one that was played, so the corpus
    // may hold such a game (27989110).
    if (head.map->starts_with("neroxis_map_generator")) {
      recorded.refused = "generated map " + *head.map;
      return recorded;
    }
    try {
      recorded.beats = BeatsOf(recorded.stream);
    } catch (const Failure&) {
      // The engine is the judge of a damaged stream. Only its length isn't known.
    }
    return recorded;
  }

  Recorded GetReplay(
    Faf& faf,
    long long id,
    const fs::path& path,
    long long gameVersion
  )
  {
    if (fs::is_regular_file(path)) {
      try {
        return LookAt(Load(path), gameVersion);
      } catch (const Unreadable& why) {
        Say(std::format("{} is fetched again: {}", id, why.what()));
      }
    }
    faf.BringReplay(id, path);
    try {
      return LookAt(Load(path), gameVersion);
    } catch (const Unreadable&) {
      fs::remove(path);
      throw;
    }
  }

  // ---- Maps and mods ----

  bool HasScenario(
    const fs::path& folder
  )
  {
    return std::ranges::any_of(NamesIn(folder), [](const std::string& name) {
      return Lower(name).ends_with("_scenario.lua");
    });
  }

  fs::path UnpackMap(
    const fs::path& zip,
    const fs::path& maps,
    const std::string& folder
  )
  {
    const fs::path raw = maps / PathOf(".unzip-" + folder);
    RemoveTree(raw);
    Unzip(zip, raw);
    std::vector<fs::path> found;
    if (HasScenario(raw)) {
      found.push_back(raw);
    }
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(raw)) {
      if (entry.is_directory() && HasScenario(entry.path())) {
        found.push_back(entry.path());
      }
    }
    std::vector<fs::path> named;
    std::ranges::copy_if(found, std::back_inserter(named), [&](const fs::path& one) {
      return Lower(TextOf(one.filename())) == Lower(folder);
    });
    if (named.size() != 1 && found.size() != 1) {
      RemoveTree(raw);
      throw Failure(std::format("no one map folder {} in the map zip ({} with a scenario file)", folder, found.size()));
    }
    const fs::path to = maps / PathOf(folder);
    Replace(named.empty() ? found[0] : named[0], to);
    RemoveTree(raw);
    return to;
  }

  std::string M28Name(
    long long version
  )
  {
    return std::format("m28ai.v{:04}", version);
  }

  std::optional<fs::path> ModIn(
    const fs::path& folder
  )
  {
    std::error_code none;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder, none)) {
      if (entry.path().filename() == "mod_info.lua") {
        return entry.path().parent_path();
      }
    }
    return std::nullopt;
  }
} // namespace scfa::replays
