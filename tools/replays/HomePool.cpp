// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "HomePool.h"

#include <algorithm>
#include <format>
#include <random>

namespace scfa::replays
{
  namespace
  {
    /**
     * The settings for what a game can be played with: why <heading> is not taken; empty when it is.
     */
    std::string Refused(
      const Heading& heading,
      const HomeConfig& config
    )
    {
      if (heading.mod != "faf") {
        return heading.mod.empty() ? "no mod" : heading.mod;
      }
      if (heading.version != config.gameVersion) {
        return heading.version ? std::format("v{}", *heading.version) : "no version";
      }
      if (heading.cutOff) {
        return "incomplete";
      }
      if (heading.minutes.value_or(0) < config.leastMinutes) {
        return "short";
      }
      if (heading.players.value_or(0) < config.leastPlayers) {
        return std::format("{} player", heading.players.value_or(0));
      }
      return "";
    }

    void Count(
      JsonNode& object,
      const std::string& name
    )
    {
      Set(object, name, Whole(static_cast<long long>(object.Number(name)) + 1));
    }
  } // namespace

  std::optional<fs::path> M28At(
    const Home& home,
    long long version
  )
  {
    return ModIn(home / ("mods/" + M28Name(version)));
  }

  Filler::Filler(
    Home& home,
    Faf& faf,
    Tell tell
  )
    : home_(home)
    , faf_(faf)
    , tell_(std::move(tell))
    , config_(home.Config())
  {
    home_.Refresh();
  }

  void Filler::Show(
    const std::string& phase,
    const std::string& file,
    const fs::path& part
  )
  {
    if (shown_.kind != JsonNode::Kind::Object) {
      return; // nobody waits for a number of recordings
    }
    Set(shown_, "phase", online::JsonString(phase));
    Set(shown_, "file", online::JsonString(file));
    Set(shown_, "part", online::JsonString(TextOf(part)));
    Set(shown_, "updated_ts", Real(SecondsNow()));
    home_.Write("fetch.json", shown_);
  }

  void Filler::Came(
    const std::string& text
  )
  {
    std::vector<JsonNode> recent = Need(shown_, "recent").items;
    recent.push_back(online::JsonString(text));
    recent.erase(recent.begin(), recent.end() - std::min<std::ptrdiff_t>(4, std::ssize(recent)));
    Set(shown_, "recent", online::JsonArray(std::move(recent)));
  }

  // ---- Maps and mods ----

  bool Filler::HasMap(
    const std::string& folder
  ) const
  {
    std::vector<fs::path> parents = config_.moreMaps;
    parents.push_back(home_ / "vault/maps");
    return std::ranges::any_of(parents, [&](const fs::path& parent) {
      const std::optional<fs::path> found = FindIn(parent, folder);
      return found && HasScenario(*found); // the engine skips a folder without it too
    });
  }

  void Filler::Unpacked(
    const std::string& name,
    const std::function<void(const fs::path& to)>& bring,
    const std::function<void(const fs::path& zip)>& unpack
  )
  {
    const fs::path zip = home_ / std::format("cache/{}.zip", name);
    if (!fs::is_regular_file(zip)) {
      fs::path part = zip;
      part += ".part";
      Show("downloading", name, part);
      bring(zip);
    }
    try {
      unpack(zip);
    } catch (const Failure&) {
      fs::remove(zip);
      throw;
    }
  }

  void Filler::BringMap(
    const std::string& folder
  )
  {
    Unpacked(folder, [&](const fs::path& to) {
      faf_.BringMap(folder, to);
    }, [&](const fs::path& zip) {
      (void)UnpackMap(zip, home_ / "vault/maps", folder);
    });
  }

  void Filler::BringM28(
    long long version
  )
  {
    const std::string name = M28Name(version);
    Unpacked(name, [&](const fs::path& to) {
      faf_.BringMod(name, to);
    }, [&](const fs::path& zip) {
      Unzip(zip, home_ / ("mods/" + name));
      if (!M28At(home_, version)) {
        throw Failure("there is no mod in its file");
      }
    });
  }

  // ---- Recordings ----

  Pooled Filler::Prepare(
    long long id
  )
  {
    Pooled one;
    one.id = id;
    try {
      Recorded recorded = LookAt(Load(home_.Recording(id, "fafreplay")), config_.gameVersion);
      one.version = recorded.heading.version;
      one.mod = recorded.heading.mod;
      one.players = recorded.heading.players;
      one.minutes = recorded.heading.minutes;
      one.beats = recorded.beats;
      one.map = recorded.head.map.value_or("");
      one.m28 = recorded.m28;
      one.reason = recorded.refused.value_or("");
      if (one.reason.empty() && one.minutes && *one.minutes < config_.leastMinutes) {
        one.reason = std::format("short ({:.1f} min)", *one.minutes);
      }
      if (one.reason.empty() && one.m28 && !M28At(home_, *one.m28)) {
        try {
          BringM28(*one.m28);
        } catch (const Failure& why) {
          one.reason = std::format("M28AI v{}: {}", *one.m28, why.what());
          one.again = true;
        }
      }
      if (one.reason.empty() && !HasMap(one.map)) {
        try {
          BringMap(one.map);
        } catch (const Failure& why) {
          one.reason = std::format("map {}: {}", one.map, why.what());
          one.again = true;
        }
      }
      if (one.reason.empty()) {
        Save(home_.Recording(id, "scfareplay"), recorded.stream);
      }
    } catch (const Unreadable& why) {
      one.reason = why.what();
      one.again = true;
    }
    home_.Add(one);
    return one;
  }

  void Filler::Import(
    const fs::path& folder
  )
  {
    std::size_t added = 0;
    std::size_t ready = 0;
    for (const std::string& name : NamesIn(folder)) {
      const auto id = Match(name, "%d.fafreplay");
      if (!id || name != std::format("{}.fafreplay", id->front()) || home_.Pool().contains(WholeOf(id->front()))) {
        continue;
      }
      const long long number = WholeOf(id->front());
      if (
        const fs::path from = folder / PathOf(name), to = home_.Recording(number, "fafreplay");
        !fs::exists(to) || !fs::equivalent(from, to)
      ) {
        fs::copy_file(from, to, fs::copy_options::overwrite_existing);
      }
      const Pooled one = Prepare(number);
      ++added;
      ready += one.reason.empty() ? 1 : 0;
      tell_(std::format("{} {}", number, one.reason.empty() ? "ready" : one.reason));
    }
    tell_(std::format("imported {}, ready {}", added, ready));
  }

  void Filler::Retry()
  {
    std::vector<Pooled> failed;
    for (const auto& [id, one] : home_.Pool()) {
      if (one.again) {
        failed.push_back(one);
      }
    }
    for (const Pooled& old : failed) {
      if (old.map.empty()) { // it couldn't be read, or never came
        try {
          faf_.BringReplay(old.id, home_.Recording(old.id, "fafreplay"));
        } catch (const Failure& why) {
          tell_(std::format("{} download failed: {}", old.id, why.what()));
          continue;
        }
      }
      const Pooled one = Prepare(old.id);
      tell_(std::format("{} {}", one.id, one.reason.empty() ? "ready" : one.reason));
    }
  }

  void Filler::Fetch(
    long long count,
    const std::function<bool()>& stop
  )
  {
    const auto [first, last] = config_.scan;
    if (last <= first) {
      throw Failure(
        std::format("scan_range in config.json names no recordings of game version {}", config_.gameVersion)
      );
    }
    std::set<long long> known = home_.LookedAt();
    for (const auto& [id, one] : home_.Pool()) {
      known.insert(id);
    }
    std::mt19937_64 chance{std::random_device{}()};
    std::uniform_int_distribution<long long> any(first, last);
    // About one in five can be played. Far more without one means that the range has no others.
    const long long most = std::max(200LL, count * 40);
    long long looked = 0;
    long long ready = 0;
    shown_ = Object({
      {"active", online::JsonBool(true)},
      {"target", Whole(count)},
      {"ready", Whole(0)},
      {"heads", Whole(0)},
      {"candidates", Whole(0)},
      {"skipped", Object({})},
      {"recent", online::JsonArray({})},
      {"started_ts", Real(SecondsNow())},
    });
    try {
      while (ready < count && !stop()) {
        if (looked >= most || std::cmp_greater(known.size(), last - first)) {
          tell_(std::format("gave up after {} recordings; look at scan_range and game_version in config.json", looked));
          Came(std::format("gave up after {} recordings", looked));
          break;
        }
        const long long id = any(chance);
        if (!known.insert(id).second) {
          continue;
        }
        ++looked;
        Set(shown_, "heads", Whole(looked));
        Show("searching");
        std::string refused;
        try {
          refused = Refused(HeadingOf(faf_.HeadOf(id)), config_);
          home_.Looked(id, refused.empty() ? "candidate" : refused);
        } catch (const NotServed& why) {
          refused = why.what();
          home_.Looked(id, refused);
        } catch (const Failure& why) {
          refused = "error"; // it may answer another day
          tell_(std::format("{}: {}", id, why.what()));
        }
        if (!refused.empty()) {
          JsonNode skipped = Need(shown_, "skipped");
          Count(skipped, refused);
          Set(shown_, "skipped", skipped);
          continue;
        }
        Count(shown_, "candidates");
        const fs::path to = home_.Recording(id, "fafreplay");
        fs::path part = to;
        part += ".part";
        Show("downloading", std::format("replay {}", id), part);
        try {
          faf_.BringReplay(id, to);
        } catch (const Failure& why) {
          Pooled lost;
          lost.id = id;
          lost.reason = std::format("unreadable: {}", why.what());
          lost.again = true;
          home_.Add(lost);
          tell_(std::format("{} download failed: {}", id, why.what()));
          Came(std::format("{} download failed", id));
          continue;
        }
        Show("preparing", std::format("replay {}", id));
        const Pooled one = Prepare(id);
        const std::string said =
          one.reason.empty() ? std::format("ready, {:.1f} min", one.minutes.value_or(0)) : one.reason;
        ready += one.reason.empty() ? 1 : 0;
        Set(shown_, "ready", Whole(ready));
        tell_(std::format("{} {}", id, said));
        Came(std::format("{} {}", id, said));
      }
      tell_(std::format("{} new recordings can be played, of {} looked at", ready, looked));
    } catch (...) {
      Set(shown_, "active", online::JsonBool(false));
      Show("failed");
      throw;
    }
    Set(shown_, "active", online::JsonBool(false));
    Show("done");
    shown_ = {};
  }
} // namespace scfa::replays
