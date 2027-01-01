// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Prepare.h"

#include <algorithm>
#include <format>

namespace scfa::replays
{
  namespace
  {
    constexpr std::string_view kVault = "custom_vault_path = ";
    /**
     * FAF's init file mounts the player's folder of preferences.
     */
    constexpr std::string_view kPrefsMount =
      "MountDirectory(SHGetFolderPath('LOCAL_APPDATA') .. 'Gas Powered Games/Supreme Commander Forged Alliance', "
      "'/preferences')";
  } // namespace

  std::string PrefsFor(
    const std::string& map,
    bool matchmaker
  )
  {
    // The game loads a map's own blueprints only when the preferences name the map. The custom lobby writes that at the
    // start of a game: without it such a map differs from beat 0 on (26830688). The matchmaker's lobby never does, so
    // its games ran without them, and with them they would differ (issue #377).
    const std::string named = matchmaker ? "" : std::format("    CurrentMapDir = '/maps/{}',\n", map);
    return std::format("PreGameData = {{\n{}    IconReplacements = {{ }}\n}}\n", named);
  }

  Preparer::Preparer(
    Places places,
    Faf& faf
  )
    : places_(std::move(places))
    , faf_(faf)
  {
    init_ = Load(places_.pack / "bin" / "init_ci.lua");
    std::erase(init_, '\r');
    if (!std::ranges::contains(Lines(init_), kPrefsMount)) {
      throw Failure("init_ci.lua has no /preferences mount to point at a replay's own Game.prefs");
    }
  }

  fs::path Preparer::WriteInit(
    const std::string& name,
    const fs::path& vault,
    const fs::path& prefs
  ) const
  {
    std::string init;
    bool vaultLeft = true;
    bool prefsLeft = true;
    for (const std::string_view line : Lines(init_)) {
      if (vaultLeft && line.starts_with(kVault)) {
        init += std::format("{}'{}'\n", kVault, TextOf(vault));
        vaultLeft = false;
      } else if (prefsLeft && line == kPrefsMount) {
        init += std::format("MountDirectory('{}', '/preferences')\n", TextOf(prefs));
        prefsLeft = false;
      } else {
        init += std::string(line) + '\n';
      }
    }
    const fs::path path = places_.pack / "bin" / PathOf(std::format("init_{}.lua", name));
    Save(path, init);
    return path;
  }

  Recorded Preparer::Look(
    long long id,
    bool& downloaded
  )
  {
    const std::string name = std::format("{}.fafreplay", id);
    if (const fs::path cached = places_.replays / PathOf(name); fs::is_regular_file(cached)) {
      try {
        return LookAt(Load(cached), places_.gameVersion);
      } catch (const Unreadable& why) {
        Say(std::format("{} is damaged in the cache and fetched again: {}", id, why.what()));
      }
    }
    downloaded = true;
    return GetReplay(faf_, id, places_.work / "dl" / PathOf(name), places_.gameVersion);
  }

  std::optional<fs::path> Preparer::PackedMap(
    const std::string& folder
  ) const
  {
    return FindIn(places_.pack / "fa" / "maps", folder);
  }

  std::optional<fs::path> Preparer::MapFolder(
    const std::string& folder
  )
  {
    if (PackedMap(folder)) {
      return std::nullopt; // the pack mounts it by itself
    }
    const fs::path own = places_.work / "maps";
    for (const fs::path& parent : {places_.maps, own}) {
      // One without its scenario came from a zip whose map was not at the top (caches from before 2026-10-30).
      if (const std::optional<fs::path> found = FindIn(parent, folder); found && HasScenario(*found)) {
        return found;
      }
    }
    const fs::path zip = places_.work / "dl" / PathOf(folder + ".zip");
    faf_.BringMap(folder, zip);
    return UnpackMap(zip, own, folder);
  }

  fs::path Preparer::M28Folder(
    long long version
  )
  {
    const std::string name = M28Name(version);
    const fs::path own = places_.work / "m28" / PathOf(name);
    for (const fs::path& folder : {places_.m28 / PathOf(name), own}) {
      if (const std::optional<fs::path> mod = ModIn(folder)) {
        return *mod;
      }
    }
    const fs::path zip = places_.work / "dl" / PathOf(name + ".zip");
    faf_.BringMod(name, zip);
    Unzip(zip, own);
    if (const std::optional<fs::path> mod = ModIn(own)) {
      return *mod;
    }
    throw Failure(std::format("M28AI v{} not found", version));
  }

  Prepared Preparer::Prepare(
    long long id
  )
  {
    Prepared made;
    made.id = id;
    made.recorded = Look(id, made.downloaded);
    if (made.recorded.refused) {
      return made;
    }
    const std::string& map = *made.recorded.head.map;
    made.run = places_.work / "run" / std::to_string(id);
    RemoveTree(made.run);
    const fs::path vault = made.run / "vault";
    fs::create_directories(vault / "maps");
    fs::create_directories(vault / "mods");
    made.scfa = made.run / "replay.scfareplay";
    Save(made.scfa, made.recorded.stream);
    made.map = MapFolder(map);
    if (made.map) {
      LinkTree(*made.map, vault / "maps" / PathOf(map));
    }
    if (made.recorded.m28) {
      LinkTree(M28Folder(*made.recorded.m28), vault / "mods" / "m28ai");
    }
    const fs::path prefs = made.run / "prefs";
    Save(prefs / "Game.prefs", PrefsFor(map, made.recorded.head.matchmaker));
    made.init = WriteInit(std::to_string(id), vault, prefs);
    return made;
  }

  void Preparer::Forget(
    const Prepared& prepared
  ) const
  {
    std::error_code ignored;
    fs::remove(prepared.init, ignored);
    RemoveTree(prepared.run);
  }
} // namespace scfa::replays
