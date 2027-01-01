// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher plan, WP5/WP6, the launcher's Replays and Mods pages): FAF's
// replay vault and mod vault as its clients search them (the Rust client's infra/replay/vault.rs and infra/mods.rs;
// notes in the plan's working folder): the JSON:API query for a page of games or mods, and that page read into plain
// rows.

#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "online/Json.h"

namespace scfa::online
{
  struct VaultPage
  {
    int totalPages = 0;
    int totalRecords = 0;
  };

  /**
   * What a replay search asks for; empty fields and unset bounds don't filter. The filters are those of FAF's Java
   * client (its GAME_PROPERTY_MAPPING) and the Rust client (replay_query.rs) that FAF's API answers in one request.
   */
  struct ReplayQuery
  {
    /**
     * A whole login (a player's games). Never matched as part of a name: `login=="*x*"` over every game's players
     * can't use an index and runs past the HTTP timeout (issue #634). Part of a name goes through PlayerSearchUrl
     * first, and its players' ids into `playerIds`.
     */
    std::string player;
    std::vector<std::string> playerIds; ///< games any of these players (ids) were in; used instead of `player`
    std::string map;                    ///< a map's display name or folder, anywhere in it
    std::string mapAuthor;              ///< the map author's login, anywhere in it
    std::string title;                  ///< the game's title, anywhere in it
    std::string host;                   ///< the host's login, anywhere in it
    std::string featuredMod;            ///< a technical name: faf, ladder1v1, coop, nomads...
    std::string leaderboard;            ///< a technical name: global, ladder_1v1, tmm_2v2...
    std::string faction;                ///< a player took it: UEF, AEON, CYBRAN, SERAPHIM or NOMAD
    std::string victoryCondition;       ///< DEMORALIZATION, DOMINATION, ERADICATION or SANDBOX
    std::string id;                     ///< one game, by its id (a FAF replay's uid); the dates don't apply then
    bool ratedOnly = false;             ///< games that counted for rating (validity VALID)
    bool rankedMapOnly = false;
    /**
     * A player's displayed rating before the game, as both FAF clients read it: the API keeps only the mean, so the
     * bound is on mean - 300 (a deviation of about 100 assumed).
     */
    std::optional<int> minRating;
    std::optional<int> maxRating;
    std::optional<int> minMinutes; ///< game time (the replay's ticks, 600 a minute)
    std::optional<int> maxMinutes;
    std::optional<double> minReviewScore; ///< the average of its reviews, 0 to 5
    std::optional<int> mapMinPlayers;     ///< the map's slots
    std::optional<int> mapMaxPlayers;
    std::string after;               ///< games started from then on: ISO 8601 UTC or YYYY-MM-DD (that day's start)
    std::string before;              ///< games started until then: ISO 8601 UTC or YYYY-MM-DD (that day's end)
    std::string sort = "-startTime"; ///< one of ReplaySorts(); anything else is newest first
    int page = 1;                    ///< from 1
    int pageSize = 30;               ///< 1 to 100 (the API caps at 100)
  };

  /**
   * The orders a replay search may ask for: -startTime, startTime, -replayTicks, replayTicks, ...
   */
  [[nodiscard]] const std::vector<std::string>& ReplaySorts();

  /**
   * `/data/player?...`: up to `limit` players whose login has `text` anywhere in it, ids and logins only, by login.
   * One table on its own answers this quickly, where the same match over every game's players doesn't.
   */
  [[nodiscard]] std::string PlayerSearchUrl(const std::string& apiBase, const std::string& text, int limit);

  struct VaultPlayer
  {
    std::string id;
    std::string login;
  };

  /**
   * A /data/player answer read into ids and logins; the error when it isn't one.
   */
  [[nodiscard]] std::expected<std::vector<VaultPlayer>, std::string>
  ReadPlayerPage(const std::string& body, VaultPage* page = nullptr);

  struct VaultReplayPlayer
  {
    std::string login;
    int team = -1;
    std::string faction;  ///< as the API names it, or its number
    int rating = 0;       ///< mean - 3 deviations before the game, 0 when unknown
    bool rated = false;   ///< a rating before the game was known
    int ratingAfter = 0;  ///< the same after the game, when the leaderboard's journal has it
    bool changed = false; ///< ratingAfter is known
    std::string result;
    double score = 0;
  };

  struct VaultReplay
  {
    std::string id;
    std::string title;
    std::string mapFolder; ///< empty for a generated map
    std::string mapName;
    std::string featuredMod;
    std::string startTime; ///< as the API writes it (ISO 8601)
    std::string endTime;
    double wallSeconds = 0; ///< from start to end as the clock on the wall went (0 when unknown)
    double seconds = 0;     ///< game length from the replay's ticks
    bool replayAvailable = false;
    std::string validity;
    double reviewScore = 0;
    int reviews = 0;
    std::vector<VaultReplayPlayer> players;
  };

  /**
   * `/data/game?...` for the query, on `apiBase` (https://api.faforever.com).
   */
  [[nodiscard]] std::string ReplaySearchUrl(const std::string& apiBase, const ReplayQuery& query);

  /**
   * A /data/game answer read into rows, newest first as the API sorted them; the error when it isn't one.
   */
  [[nodiscard]] std::expected<std::vector<VaultReplay>, std::string>
  ReadReplayPage(const std::string& body, VaultPage* page = nullptr);

  /**
   * Where a replay downloads from: the replay host follows on to the file (no sign-in).
   */
  [[nodiscard]] std::string ReplayDownloadUrl(const std::string& replayBase, const std::string& id);

  /**
   * The same replay's file on FAF's content server, where the replay host leads: replays/0/28/26/16/28261612.fafreplay
   * for game 28261612. Empty for an id that is no number.
   */
  [[nodiscard]] std::string ReplayFileUrl(const std::string& contentBase, const std::string& id);

  /**
   * A map's file on FAF's content server by its folder name: <contentBase>/maps/<subfolder><folder, lower case,
   * escaped><extension>.
   */
  [[nodiscard]] std::string MapContentUrl(
    const std::string& contentBase,
    const std::string& folder,
    const std::string& subfolder,
    const std::string& extension
  );

  /**
   * What a mod search asks for.
   */
  struct ModQuery
  {
    std::string name;   ///< each word must be in the mod's name, or in its author's or uploader's
    std::string author; ///< the author or the uploader, anywhere in the name
    std::string type;   ///< "UI", "SIM" or empty for both
    bool recommendedOnly = false;
    std::string sort = "-reviewsSummary.lowerBound";
    int page = 1;
    int pageSize = 36;
  };

  struct VaultMod
  {
    std::string id;
    std::string name;
    std::string author;
    std::string uploader;
    bool recommended = false;
    std::string uid; ///< the latest version's
    std::string version;
    std::string description;
    std::string type; ///< "UI" or "SIM"
    bool ranked = false;
    std::string downloadUrl;
    std::string thumbnailUrl;
    std::string updateTime;
    double reviewScore = 0;
    int reviews = 0;
  };

  /**
   * <apiBase><path>?key=value&... with every key and value URL-encoded (FAF's API takes RSQL filters with quotes and
   * page[size] with brackets); a key with an empty value stands alone.
   */
  [[nodiscard]] std::string ApiUrl(
    const std::string& apiBase,
    const std::string& path,
    const std::vector<std::pair<std::string, std::string>>& parameters
  );

  /**
   * `/data/mod?...` for the query.
   */
  [[nodiscard]] std::string ModSearchUrl(const std::string& apiBase, const ModQuery& query);

  /**
   * A /data/mod answer read into rows; the error when it isn't one.
   */
  [[nodiscard]] std::expected<std::vector<VaultMod>, std::string>
  ReadModPage(const std::string& body, VaultPage* page = nullptr);

  /**
   * An ISO 8601 UTC time as FAF's API writes it ("2026-11-27T10:05:00Z") in seconds since 1970; 0 when it isn't one.
   */
  [[nodiscard]] double IsoSeconds(const std::string& text);

  /**
   * Seconds since 1970 as FAF's API writes a UTC time: "2026-11-27T10:05:00Z".
   */
  [[nodiscard]] std::string IsoTime(double seconds);

  /**
   * Text as it may go into an RSQL value: the characters that would end or widen it ("\*;(),') taken out.
   */
  [[nodiscard]] std::string RsqlSafe(const std::string& text);
} // namespace scfa::online
