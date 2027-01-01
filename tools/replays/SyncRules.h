// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/940

// Which player a game server sends which key of the sim's `Sync` table, worked out from what players really had. In a
// game between players each computer builds the table for its own army. A server builds one for all and splits it by a
// policy, a route for each key (src/remote/SyncPolicy.h). So a recording is played once for nobody and once for each
// army (headless --focus, --sync-dump), and a route is right for a key when it gives each army just what its own run
// had.

#include "SyncTable.h"

#include "remote/SyncPolicy.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::replays
{
  using remote::ESyncRoute;
  using remote::SSyncPolicy;
  using remote::SSyncPolicyRule;

  /**
   * The routes that only say who gets a key or an entry of it, the narrowest first: of those that fit, the first is
   * right. The others have code of their own, and no comparison can find them.
   */
  constexpr std::array kGenericRoutes =
    {ESyncRoute::Observers, ESyncRoute::EntityOwner, ESyncRoute::EntityAllies, ESyncRoute::Everyone};
  [[nodiscard]] bool IsGeneric(ESyncRoute route);

  /**
   * In how many games a route has to fit before it is a rule.
   */
  constexpr int kGamesForARule = 5;

  /**
   * The keys whose entries end with a unit: a player's own game hears of every unit's end, seen or not. One that never
   * had the unit has nothing to forget, so the server tells only its owner.
   */
  constexpr std::array<std::string_view, 2> kReleaseKeys = {"UnitData", "ReleaseIds"};

  /**
   * The id of a unit or another thing on the map that a key names: a text of digits, or a whole number that is too
   * large for a list's.
   */
  [[nodiscard]] std::optional<std::uint32_t> EntityIdOf(const SyncValue& key);
  /**
   * The army of a unit by its id; -1 for anything else on the map.
   */
  [[nodiscard]] int UnitOwner(std::uint32_t id);

  /**
   * Who is whose ally, by army, from each beat on at which that changed: the file of headless --sync-allies.
   */
  class Allies
  {
  public:
    Allies() = default;
    explicit Allies(std::string_view text);
    /**
     * Goes on to <beat>, which is later than the last one.
     */
    void Reach(long long beat);
    [[nodiscard]] bool Allied(int army, int other) const;

  private:
    using Table = std::map<int, std::uint64_t>; // a bit for each ally
    std::vector<std::pair<long long, Table>> changes_;
    std::size_t next_ = 0;
    Table now_;
  };

  struct Counterexample
  {
    long long beat = 0;
    int army = 0;
    std::string lockstep;
    std::string routed;
    std::string game;
  };

  /**
   * What was seen of a key, in one game or in many. The arrays are in the order of kGenericRoutes.
   */
  struct KeySeen
  {
    long long beats = 0;                                     ///< with a value in the run for nobody
    long long contextBeats = 0;                              ///< with one only in the run for an army
    long long focusDependent = 0;                            ///< on which an army had another value than nobody
    std::array<long long, kGenericRoutes.size()> against{};  ///< on which the route gives an army something else
    std::array<long long, kGenericRoutes.size()> narrower{}; ///< on which the route differs from Everyone
    std::array<std::optional<Counterexample>, kGenericRoutes.size()> example;
    std::set<std::string> games;
    std::set<std::string> contextGames;
  };
  using KeysSeen = std::map<std::string, KeySeen, std::less<>>;

  struct GameSeen
  {
    std::string game;
    int gameVersion = 0;
    int armies = 0;
    long long beats = 0;
    KeysSeen keys;
  };

  /**
   * @brief Compares the runs of one recording, beat by beat.
   *
   * @param nobody The run for nobody.
   * @param armies The run for each army, army 0 first.
   * @param releases The keys that kReleaseKeys tells of.
   */
  [[nodiscard]] GameSeen
  Observe(SyncDump& nobody, std::span<SyncDump> armies, Allies allies, std::span<const std::string> releases);

  /**
   * The file of `observe`, which `generate` and `writers` read. Its number goes up when it means something else.
   */
  constexpr int kSummaryFormat = 1;
  [[nodiscard]] JsonNode ToJson(const GameSeen& seen);
  [[nodiscard]] GameSeen GameSeenOf(const JsonNode& json);

  /**
   * The games of <version> together. Two recordings of one game count once.
   */
  struct Seen
  {
    KeysSeen keys;
    std::set<std::string> games;
    std::set<int> otherVersions; ///< whose games are left out
  };
  [[nodiscard]] Seen Together(std::span<const GameSeen> games, int version);

  struct ReviewLine
  {
    std::string status;
    std::string key;
    std::string accepted;
    std::string generated;
    std::string note;
    bool changes = false; ///< a person has to look at it
  };
  struct Rules
  {
    SSyncPolicy generated; ///< from the games alone, with the routes that no comparison finds
    SSyncPolicy merged;    ///< the accepted rules, with what the games add
    std::vector<ReviewLine> review;
    int held = 0;        ///< accepted rules that the games speak against, and that stay
    int startedFrom = 0; ///< the game version of the accepted rules; 0: there were none
  };
  /**
   * @brief The rules that the games show.
   *
   * A key gets a rule when the narrowest route that nothing speaks against was seen in enough games. An accepted rule
   * is never changed without <accept>: it is a leak when a server sends too much, so a person looks first.
   */
  [[nodiscard]] Rules
  Generate(const Seen& seen, const SSyncPolicy& accepted, int version, int gamesForARule, bool accept);

  /**
   * The review as text, with the games it is made of.
   */
  [[nodiscard]] std::string ReviewText(const Rules& rules, const Seen& seen, int version, int gamesForARule);

  /**
   * How the table that a server sent one player differs from the one of a run for that player's army.
   */
  struct Difference
  {
    std::string text;
    bool any = false;
  };
  /**
   * @param army The player's army, to leave out the ends of others' units; nothing: they count.
   * @param from The first beat to compare.
   * @param examples How many to show for each key.
   */
  [[nodiscard]] Difference
  Compare(SyncDump& lockstep, SyncDump& routed, std::optional<int> army, long long from, std::size_t examples);
} // namespace scfa::replays
