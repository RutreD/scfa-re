// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "server/HostedLaunch.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <map>
#include <system_error>
#include <utility>

#include "lua/LuaTableIterator.h"
#include "moho/lua/SCR_String.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/LaunchInfoBuilder.h"
#include "moho/sim/CWldSession.h"
#include "remote/net/RoomSignals.h"
#include "update/Utf8Path.h"
#include "platform/NumberText.h"

// Added in our engine implementation, dedicated server: see HostedLaunch.h.

namespace scfa::server
{
  namespace
  {
    /**
     * What `folder` has under `name`, case aside as in the game's file system; empty when there is nothing.
     */
    [[nodiscard]] std::filesystem::path FindIn(
      const std::filesystem::path& folder,
      const std::string& name
    )
    {
      std::error_code error;
      for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        if (SameMap(moho::PathToUtf8(it->path().filename()), name)) {
          return it->path();
        }
      }
      return {};
    }

    /**
     * Mounts the map `folder` of `mapsFolder` as the game that got it did (LauncherLibrary.cpp's MountFinishedJob).
     * Only when the scenario `file`, which the game's file system doesn't have, is there: each mount builds that file
     * system anew and keeps the one before, and the host may be another player than the one this server runs beside.
     */
    void MountNewMap(
      const std::filesystem::path& mapsFolder,
      const std::string& folder,
      const std::string& file,
      std::vector<std::string>& news
    )
    {
      const std::filesystem::path map = FindIn(mapsFolder, folder);
      if (map.empty() || FindIn(map, file).empty()) {
        return;
      }
      const std::string name = moho::PathToUtf8(map.filename());
      const std::string mountpoint = "/maps/" + name;
      (void)moho::DISK_UnmountNow(mountpoint.c_str()); // the folder as it was before this file came
      if (moho::DISK_MountDirectoryNow(map, mountpoint.c_str())) {
        news.push_back("the map " + name + " is new since this server started; mounted");
      }
    }

    /**
     * A `PlayerOptions` or `Observers` entry's `OwnerID` as a uid; -1 when it has none.
     */
    [[nodiscard]] std::int32_t OwnerUid(
      const LuaPlus::LuaObject& entry
    )
    {
      const LuaPlus::LuaObject owner = entry["OwnerID"];
      return owner.IsString() ? platform::ReadInt(owner.GetString())
                              : (owner.IsNumber() ? static_cast<std::int32_t>(owner.GetNumber()) : -1);
    }
  } // namespace

  namespace
  {
    /**
     * A lobby option of 0 to 86400 seconds, as text or a number; nothing for any other value.
     */
    [[nodiscard]] std::optional<double> SecondsOption(
      const LuaPlus::LuaObject& gameOptions,
      const char* const key
    )
    {
      double seconds = -1.0;
      if (gameOptions.IsTable()) {
        const LuaPlus::LuaObject value = gameOptions[key];
        if (value.IsNumber()) {
          seconds = value.GetNumber();
        } else if (value.IsString()) {
          const char* const text = value.GetString();
          char* end = nullptr;
          seconds = std::strtod(text, &end);
          if (end == text || *end != '\0') {
            seconds = -1.0;
          }
        }
      }
      return seconds >= 0.0 && seconds <= 86400.0 ? std::optional(seconds) : std::nullopt;
    }
  } // namespace

  double SpectatorDelaySeconds(
    const LuaPlus::LuaObject& gameOptions,
    const std::optional<double> matchRule
  )
  {
    return matchRule ? *matchRule
                     : SecondsOption(gameOptions, kSpectatorDelayOption).value_or(kDefaultSpectatorDelaySeconds);
  }

  double RejoinWaitSeconds(
    const LuaPlus::LuaObject& gameOptions,
    const std::optional<double> matchRule
  )
  {
    if (matchRule) {
      return *matchRule;
    }
    const double wait = SecondsOption(gameOptions, kRejoinWaitOption).value_or(kDefaultRejoinWaitSeconds);
    return wait > 0.0 ? wait : SecondsOption(gameOptions, "DisconnectionDelay02").value_or(90.0);
  }

  void TakeRecordedSpectatorDelay(
    const std::string& scenarioInfo,
    LuaPlus::LuaObject& gameOptions
  )
  {
    if (!gameOptions.IsTable()) {
      return;
    }
    try {
      LuaPlus::LuaObject scenario;
      (void)moho::SCR_FromString(
        &scenario, fa::string(scenarioInfo.data(), scenarioInfo.size()), gameOptions.GetActiveState()
      );
      const LuaPlus::LuaObject options = scenario.IsTable() ? scenario["Options"] : LuaPlus::LuaObject{};
      if (options.IsTable()) {
        gameOptions.SetObject(kSpectatorDelayOption, options[kSpectatorDelayOption]);
      }
    } catch (const std::exception&) {
      // Not a scenario: the match's own option stays.
    }
  }

  std::string ScenarioName(
    const LuaPlus::LuaObject& scenario,
    const std::string& otherwise
  )
  {
    const LuaPlus::LuaObject name = scenario["name"];
    if (!name.IsString()) {
      return otherwise;
    }
    std::string text = name.GetString();
    if (text.starts_with("<LOC")) {
      const std::size_t close = text.find('>');
      if (close != std::string::npos) {
        text.erase(0, close + 1);
      }
    }
    return text;
  }

  SMapFacts ReadMapFacts(
    const std::string& scenario,
    const std::filesystem::path& mapsFolder,
    LuaPlus::LuaState* const state,
    std::vector<std::string>& news
  )
  {
    SMapFacts facts;
    const std::string folder = remote::net::MapFolderOf(scenario);
    if (folder.empty()) {
      facts.name = scenario; // not a map's: nothing there is run
      return facts;
    }
    facts.name = folder;
    if (!moho::FILE_GetFileInfo(scenario.c_str(), nullptr, false)) {
      MountNewMap(mapsFolder, folder, scenario.substr(scenario.rfind('/') + 1u), news);
    }
    try {
      const LuaPlus::LuaObject info = moho::WLD_LoadScenarioInfo(fa::string(scenario.c_str()), state);
      if (!info.IsTable()) {
        return facts;
      }
      facts.name = ScenarioName(info, folder);
      if (const LuaPlus::LuaObject type = info["type"]; type.IsString()) {
        facts.type = type.GetString();
      }
      facts.startSpots = static_cast<int>(moho::ScenarioArmies(info).size());
      facts.found = std::ranges::all_of(std::array{"map", "save", "script"}, [&info](const char* const file) {
        const LuaPlus::LuaObject path = info[file];
        return path.IsString() && moho::FILE_GetFileInfo(path.GetString(), nullptr, false);
      });
    } catch (const std::exception& error) {
      const std::string why = error.what(); // its first line; the rest is where in the script
      news.push_back("the scenario " + scenario + " can't be read: " + why.substr(0, why.find('\n')));
    }
    return facts;
  }

  void SeatThePlayers(
    LuaPlus::LuaState* const state,
    LuaPlus::LuaObject& config,
    const LuaPlus::LuaObject* const hostLaunch,
    const std::set<std::int32_t>& playing,
    const bool firstSlots
  )
  {
    LuaPlus::LuaObject matchPlayers = config["PlayerOptions"];
    LuaPlus::LuaObject from = hostLaunch != nullptr ? (*hostLaunch)["PlayerOptions"] : matchPlayers;
    if (!from.IsTable() || !matchPlayers.IsTable()) {
      return; // the launch check refuses such a launch before this
    }
    LuaPlus::LuaObject players;
    players.AssignNewTable(state, 0, 0u);
    std::map<int, LuaPlus::LuaObject> inOrder;
    for (LuaPlus::LuaTableIterator it(&from, 1); !it.m_isDone; it.Next()) {
      LuaPlus::LuaObject player = it.GetValue();
      if (!player.IsTable()) {
        continue;
      }
      const LuaPlus::LuaObject human = player["Human"];
      if (human.IsBoolean() && human.GetBoolean() && !playing.contains(OwnerUid(player))) {
        continue;
      }
      if (firstSlots) {
        inOrder.emplace(it.GetKey().GetInteger(), player);
      } else {
        players.SetObject(it.GetKey(), player);
      }
    }
    int slot = 1;
    for (const auto& [seat, player] : inOrder) {
      // A copy with the slot as its start spot, which a save of this game seats its players by (restore.lua): the
      // match's own entry stays as it was, for when this can't be played.
      LuaPlus::LuaObject seated;
      seated.AssignNewTable(state, 0, 0u);
      for (LuaPlus::LuaTableIterator it(player, 1); !it.m_isDone; it.Next()) {
        seated.SetObject(it.GetKey(), it.GetValue());
      }
      seated.SetInteger("StartSpot", slot);
      players.SetObject(slot++, seated);
    }
    LuaPlus::LuaObject observers;
    observers.AssignNewTable(state, 0, 0u);
    int next = 1;
    for (LuaPlus::LuaTableIterator it(&matchPlayers, 1); !it.m_isDone; it.Next()) {
      LuaPlus::LuaObject player = it.GetValue();
      const LuaPlus::LuaObject human = player.IsTable() ? player["Human"] : LuaPlus::LuaObject{};
      if (!human.IsBoolean() || !human.GetBoolean() || playing.contains(OwnerUid(player))) {
        continue;
      }
      LuaPlus::LuaObject watcher;
      watcher.AssignNewTable(state, 0, 2u);
      watcher.SetObject("OwnerID", player["OwnerID"]);
      watcher.SetObject("PlayerName", player["PlayerName"]);
      observers.SetObject(next++, watcher);
    }
    LuaPlus::LuaObject before = config["Observers"];
    if (before.IsTable()) {
      for (int i = 1; i <= before.GetN(); ++i) {
        observers.SetObject(next++, before[i]);
      }
    }
    config.SetObject("PlayerOptions", players);
    config.SetObject("Observers", observers);
  }
} // namespace scfa::server
