// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Added in our engine implementation, server mode: which player gets which key of the sim's `Sync` table, and which
// functions the router (SyncRouting.h) runs for each player. It needs no other part of the engine, so that the program
// that works the policies out of recorded games (tools/replays/SyncRules.h) has the same rules and reads the same
// files.

namespace scfa::remote
{
  /**
   * How a top-level `Sync` key of the focus -1 table reaches the players.
   */
  enum class ESyncRoute : std::uint8_t
  {
    Everyone,     // written the same under every focus
    Reclaim,      // a table by prop id: the map's first ones to all, then for views that see the spot
    EntityOwner,  // a table by entity id: the unit's owner (`Unit:UpdateUnitData`, `lua/sim/Unit.lua:77`)
    EntityAllies, // a table by entity id: the unit's owner and allies (`SyncUnitEnhancements`)
    ReleasedIds,  // a table by entity id: whoever got that id's unit data
    Score,        // by army: the view and its allies whole, others their score (`lua/sim/score.lua:283`)
    ScoreAccum,   // everyone, with the view's own `focusArmyIndex` (`lua/sim/score.lua:284`)
    NukeLaunch,   // a list: allies whole, enemies without the location (`DefaultProjectileWeapon.lua:1078`)
    Chat,         // a list of chat messages, each to whom `ChatUtils.IsLocalRecipient` lets it (game version 3840)
    ArmyEntries,  // a list whose entries name their army (`army`, 1-based): each to that army's views and observers
    Observers,    // nothing for a player: debug data, or written at focus -1 for observers alone
  };

  struct SSyncKeyRoute
  {
    std::string_view key;
    ESyncRoute route;
  };

  /**
   * The FAF game versions `SyncKeyRoutes` was validated on (plan WPR.5: their Lua's `Sync` keys audited, then the spy
   * over fresh replays of the version). 3835 was the first; 3840 writes its keys and one more, `ChatMessages`
   * (`ESyncRoute::Chat`), checked on 20 of its replays. 3841 writes no key 3840 doesn't, with the same routes
   * (`tools/sync-routing/policy/3841.review.txt`, 27 games), and relays Notify lines through `ChatMessages`
   * (`ChatToOfText`). On any other version a key the table doesn't know goes to observers only, so the dedicated
   * server refuses one (plan WPR.32) unless told otherwise.
   */
  inline constexpr int kSyncPolicyGameVersions[] = {3835, 3840, 3841};
  [[nodiscard]] constexpr bool SyncPolicyValidatedFor(
    const int gameVersion
  ) noexcept
  {
    for (const int version : kSyncPolicyGameVersions) {
      if (version == gameVersion) {
        return true;
      }
    }
    return false;
  }
  /**
   * "3835, 3840, 3841": the validated versions, for messages; with a policy file in use, that file's version.
   */
  [[nodiscard]] std::string SyncPolicyGameVersionsText();
  /**
   * Whether the policy in use (the compiled one, or a policy file's) is for `gameVersion`.
   */
  [[nodiscard]] bool ActiveSyncPolicyCovers(int gameVersion) noexcept;
  /**
   * The keys of the policy in use, sorted: the compiled table, or a policy file's (`UseSyncPolicy`).
   */
  [[nodiscard]] std::span<const SSyncKeyRoute> SyncKeyRoutes() noexcept;
  /**
   * The compiled table, whatever is in use.
   */
  [[nodiscard]] std::span<const SSyncKeyRoute> CompiledSyncKeyRoutes() noexcept;
  /**
   * The route of `key`, or `ESyncRoute::Observers` with `known` false.
   */
  [[nodiscard]] ESyncRoute RouteOfSyncKey(std::string_view key, bool& known) noexcept;

  /**
   * "Everyone", "EntityOwner", ...: the enumerator's own name, as policy files write it.
   */
  [[nodiscard]] std::string_view SyncRouteName(ESyncRoute route) noexcept;
  [[nodiscard]] bool ParseSyncRouteName(std::string_view name, ESyncRoute& route) noexcept;

  /**
   * A routing policy read from a file (`scfa_replays sync-rules` writes them, one per FAF game version):
   * `# game-version: <n>` once, then one `<key>\t<route>[\t...]` line per key; `#` lines and blank lines are skipped,
   * and columns after the route (where the rule came from, how often it was seen) are for the people who review it.
   */
  struct SSyncPolicyRule
  {
    std::string key;
    ESyncRoute route = ESyncRoute::Observers;
    std::string source = "hand"; ///< `generated`, `hand`, `special`, `unclassified` or `context`
    int games = 0;               ///< in how many it was seen
    std::string note;

    bool operator==(const SSyncPolicyRule&) const = default;
  };
  struct SSyncPolicy
  {
    int gameVersion = 0;
    std::vector<SSyncPolicyRule> rules; // sorted by key
  };
  /**
   * Reads a policy file's text; the error if a line is bad, a key repeats or the version is missing.
   */
  [[nodiscard]] std::expected<SSyncPolicy, std::string> ParseSyncPolicy(std::string_view text);
  /**
   * The text of such a file, which ParseSyncPolicy reads back; `about` says in its first line where it is from.
   */
  [[nodiscard]] std::string WriteSyncPolicy(const SSyncPolicy& policy, std::string_view about);
  /**
   * From now on `SyncKeyRoutes` and `RouteOfSyncKey` answer from `policy` (`--sync-policy`); call before routing.
   */
  void UseSyncPolicy(SSyncPolicy policy);
  /**
   * Back to the compiled table (tests).
   */
  void UseCompiledSyncPolicy();
  /**
   * `--sync-policy <file>`, if given: read and put in use. The error if the file can't be used.
   */
  [[nodiscard]] std::expected<void, std::string> UseSyncPolicyFile(const std::string& path);

  /**
   * What the router does with a call of a function that writes `Sync` (the thunks of SyncRouting.cpp).
   */
  enum class ESyncWrap : std::uint8_t
  {
    FanOut,
    ActionTarget,
    Owner,
    DoCallback,
    SimOwn,
    RecallTeam,
    RecallClose,
    RecallStatus,
    RecallResync,
    RecallDefeat,
  };
  struct SSyncWriter
  {
    const char* module;    // null: a global
    const char* className; // null: a function of the module
    const char* name;
    ESyncWrap wrap;
    /**
     * Its module is missing in some game versions, and importing a missing one would leave a broken module behind: it
     * is wrapped only when the game has loaded the module. 3840's `lua/aibrain.lua` loads `ChatUtils` (through its chat
     * component) before the first beat; 3835 has none.
     */
    bool onlyIfLoaded = false;
  };
  inline constexpr SSyncWriter kSyncWriters[] = {
    {"/lua/SimPing.lua", nullptr, "SendData", ESyncWrap::FanOut},
    {nullptr, nullptr, "FloatingEntityText", ESyncWrap::FanOut},
    {nullptr, nullptr, "StartCountdown", ESyncWrap::FanOut},
    {nullptr, nullptr, "CancelCountdown", ESyncWrap::FanOut},
    {"/lua/SimDiplomacy.lua", nullptr, "DiplomacyHandler", ESyncWrap::ActionTarget},
    {"/lua/sim/Unit.lua", "Unit", "SendNotifyMessage", ESyncWrap::Owner},
    {"/lua/SimCallbacks.lua", nullptr, "DoCallback", ESyncWrap::DoCallback},
    {"/lua/SimUtils.lua", nullptr, "SendChatToReplay", ESyncWrap::SimOwn},
    {"/lua/sim/recall.lua", nullptr, "SyncRecallVote", ESyncWrap::RecallTeam},
    {"/lua/sim/recall.lua", nullptr, "SyncOpenRecallVote", ESyncWrap::RecallTeam},
    {"/lua/sim/recall.lua", nullptr, "SyncCancelRecallVote", ESyncWrap::RecallTeam},
    {"/lua/sim/recall.lua", nullptr, "SyncCloseRecallVote", ESyncWrap::RecallClose},
    {"/lua/sim/recall.lua", nullptr, "SyncRecallStatus", ESyncWrap::RecallStatus},
    {"/lua/sim/recall.lua", nullptr, "ResyncRecallVoting", ESyncWrap::RecallResync},
    {"/lua/aibrain.lua", "AIBrain", "SetDefeatStatus", ESyncWrap::RecallDefeat},
    {"/lua/chatutils.lua", nullptr, "RelayChatMessage", ESyncWrap::SimOwn, true},
  };

  /**
   * Threads that act only for their brain's player, once they start: what they write depends on
   * that player's focus alone. `lua/aibrain.lua:286` tells the player of a voice-over only when the
   * brain is the player's. A brain's `EnergyExcessThread`
   * (`lua/aibrains/components/EnergyManagerBrainComponent.lua:80`) starts before a server's routing
   * does, so it's found by its field when the routing starts.
   */
  struct SOwnedThread
  {
    const char* module;
    const char* className;
    const char* function;
  };
  inline constexpr SOwnedThread kOwnedThreads[] = {
    {"/lua/aibrain.lua", "AIBrain", "PlayVOSoundThread"},
  };
  inline constexpr const char* kOwnedThreadFields[] = {"EnergyExcessThread"};

  /**
   * Callbacks of a player's command (`DoCallback`) that write for others than that player.
   */
  inline constexpr const char* kRecallVoteCallback = "SetRecallVote";
  inline constexpr const char* kPaintingCallback = "SharePaintingBrushStroke";
  /**
   * What the router calls itself, for one player each time: after a focus moved, for a player that is back, and for the
   * state of a recall vote.
   */
  inline constexpr const char* kNoteFocusArmyChanged = "NoteFocusArmyChanged";
  inline constexpr const char* kOnPostLoad = "OnPostLoad";
  inline constexpr const char* kRecallCooldown = "ArmyRecallRequestCooldown";
  inline constexpr const char* kRecallCannot = "SyncCannotRequestRecall";

  /**
   * Each function of the game's Lua that the router runs with a player's focus, by name (a callback as
   * `Callbacks.<name>`), and how: for whoever looks for writers of `Sync` that nobody covers.
   */
  [[nodiscard]] std::vector<std::pair<std::string, std::string>> CoveredSyncWriters();
} // namespace scfa::remote
