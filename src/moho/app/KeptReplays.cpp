// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/KeptReplays.h"

#include <cstddef>
#include <system_error>
#include <utility>
#include <vector>

#include "moho/app/FetchedFiles.h"
#include "online/FafReplay.h"
#include "online/Json.h"

namespace
{
  using scfa::online::JsonNode;
  using scfa::online::JsonNumber;
  using scfa::online::JsonObject;
  using scfa::online::JsonString;
  using Members = std::vector<std::pair<std::string, JsonNode>>;

  /**
   * The largest head of a recording worth reading: the launcher's list reads as much of a file.
   */
  constexpr std::size_t kHeadBytes = 4u * 1024u * 1024u;

  /**
   * The highest number a name gets when the ones before are taken.
   */
  constexpr int kMostCopies = 999;

  /**
   * Whether `text` is a whole number as JSON writes one: digits, and no zero in front.
   */
  [[nodiscard]] bool IsNumber(
    const std::string& text
  )
  {
    return !text.empty() && text.front() != '0' && text.find_first_not_of("0123456789") == std::string::npos;
  }

  /**
   * `login` as a part of a file name. FAF's logins have only these characters; any other could leave the folder.
   */
  [[nodiscard]] std::string NamePart(
    const std::string& login
  )
  {
    const bool plain = !login.empty() &&
      login.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
    return plain ? "-" + login : std::string();
  }

  [[nodiscard]] JsonNode Names(
    const std::vector<std::string>& names
  )
  {
    std::vector<JsonNode> items;
    for (const std::string& name : names) {
      items.push_back(JsonString(name));
    }
    return scfa::online::JsonArray(std::move(items));
  }

  /**
   * The map, the mods and, without the lobby, the players are what the recording says. Title, host, teams and times are
   * the lobby's; it also stands in for a map or mods that the recording doesn't name.
   */
  [[nodiscard]] JsonNode Header(
    const moho::kept::Game& game,
    const std::string_view recording
  )
  {
    std::string map;
    std::size_t players = 0;
    Members mods;
    bool modsKnown = false;
    Members teams;
    if (const auto summary = scfa::online::ReadGameReplaySummary(std::string(recording.substr(0, kHeadBytes)))) {
      map = scfa::online::MapFolderOf(summary->map);
      players = summary->players.size();
      teams.emplace_back("1", Names(summary->players)); // team 1 is "no team"
      modsKnown = summary->mods.size() == summary->modUids.size();
      if (modsKnown) {
        for (std::size_t i = 0; i < summary->mods.size(); ++i) {
          mods.emplace_back(summary->modUids[i], JsonString(summary->mods[i]));
        }
      }
    }
    Members header{
      {"uid", scfa::online::JsonDigits(game.uid)},
      {"recorder", JsonString(game.login)},
      {"featured_mod", JsonString(game.featuredMod)},
      {"complete", scfa::online::JsonBool(game.whole)},
    };
    if (game.listed) {
      const scfa::online::FafGame& listed = *game.listed;
      if (map.empty()) {
        map = listed.mapname;
      }
      header.emplace_back("title", JsonString(listed.title));
      header.emplace_back("host", JsonString(listed.host));
      if (listed.launchedAt) {
        header.emplace_back("launched_at", JsonNumber(*listed.launchedAt));
        if (listed.playingSeconds) {
          header.emplace_back("game_end", JsonNumber(*listed.launchedAt + *listed.playingSeconds));
        }
      }
      if (!modsKnown) {
        for (const auto& [uid, name] : listed.simMods) {
          mods.emplace_back(uid, JsonString(name));
        }
      }
      if (!listed.teams.empty()) {
        teams.clear();
        players = 0;
        for (const auto& [team, logins] : listed.teams) {
          teams.emplace_back(team, Names(logins));
          players += team == "-1" ? 0u : logins.size(); // team -1 are the observers
        }
      }
    }
    header.emplace_back("mapname", JsonString(std::move(map)));
    header.emplace_back("num_players", JsonNumber(static_cast<double>(players)));
    header.emplace_back("sim_mods", JsonObject(std::move(mods)));
    header.emplace_back("teams", JsonObject(std::move(teams)));
    return JsonObject(std::move(header));
  }
} // namespace

std::expected<std::filesystem::path, std::string> moho::kept::Keep(
  const std::filesystem::path& folder,
  const Game& game,
  const std::string_view recording
)
{
  if (!IsNumber(game.uid)) {
    return std::unexpected("\"" + game.uid + "\" is no FAF game number");
  }
  const auto packed = scfa::online::EncodeFafReplay(Header(game, recording), recording);
  if (!packed) {
    return std::unexpected(packed.error());
  }
  const std::string name = game.uid + NamePart(game.login);
  auto written = fetched::WriteNew(folder, *packed);
  if (!written) {
    return std::unexpected(written.error());
  }
  // Tried, not looked up: another save, also one of another game, may take the same name at this moment.
  for (int copy = 1; copy <= kMostCopies; ++copy) {
    std::filesystem::path file =
      folder / (name + (copy == 1 ? std::string() : " (" + std::to_string(copy) + ")") + ".fafreplay");
    const auto named = written->Publish(file);
    if (!named) {
      return std::unexpected(fetched::Unwritable(file, named.error().message()));
    }
    if (*named) {
      return file;
    }
  }
  return std::unexpected(fetched::Unwritable(folder, "all names for " + name + " are taken"));
}
