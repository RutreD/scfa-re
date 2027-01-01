// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/SyncPolicy.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <optional>

// Added in our engine implementation, server mode: see SyncPolicy.h.

namespace scfa::remote
{
  namespace
  {
    constexpr SSyncKeyRoute kRoutes[] = {
      {"AIBrainData", ESyncRoute::Everyone},
      {"AIChat", ESyncRoute::Everyone},
      {"AIPlatoonInfo", ESyncRoute::Observers},
      {"Abilities", ESyncRoute::Everyone},
      {"AddCameraMarkers", ESyncRoute::Everyone},
      {"AddPingGroups", ESyncRoute::Everyone},
      {"AddTransmissions", ESyncRoute::Everyone},
      {"ArmyTransfer", ESyncRoute::Everyone},
      {"BenchmarkInfo", ESyncRoute::Observers},
      {"BenchmarkModules", ESyncRoute::Observers},
      {"BenchmarkOutput", ESyncRoute::Observers},
      {"BrokenAlliances", ESyncRoute::Everyone},
      {"Buffs", ESyncRoute::Everyone},
      {"CameraRequests", ESyncRoute::Everyone},
      {"CampaignMode", ESyncRoute::Everyone},
      {"CancelCountdown", ESyncRoute::Everyone},
      {"ChangeCameraZoom", ESyncRoute::Everyone},
      {"ChatMessages", ESyncRoute::Chat},
      {"Cheaters", ESyncRoute::Everyone},
      {"CreateSimDialogue", ESyncRoute::Everyone},
      {"DestroyDialogue", ESyncRoute::Everyone},
      {"DiplomacyAction", ESyncRoute::Everyone},
      {"DiplomacyAnnouncement", ESyncRoute::Everyone},
      {"EndDemo", ESyncRoute::Everyone},
      {"EndGameMovie", ESyncRoute::Everyone},
      {"EnforceRating", ESyncRoute::Everyone},
      {"EnhanceMessage", ESyncRoute::ArmyEntries},
      {"EnhanceRestrict", ESyncRoute::Everyone},
      {"Events", ESyncRoute::Everyone},
      {"FloatingEntityText", ESyncRoute::Everyone},
      {"FocusArmyChanged", ESyncRoute::Everyone},
      {"FormedAlliances", ESyncRoute::Everyone},
      {"GameEnded", ESyncRoute::Everyone},
      {"GameHasAIs", ESyncRoute::Everyone},
      {"GameResult", ESyncRoute::Everyone},
      {"GridPresenceUIDebugCell", ESyncRoute::Observers},
      {"GridPresenceUIDebugUpdate", ESyncRoute::Observers},
      {"GridReclaimUIDebugCell", ESyncRoute::Observers},
      {"GridReclaimUIDebugUpdate", ESyncRoute::Observers},
      {"GridReconUIDebugCell", ESyncRoute::Observers},
      {"GridReconUIDebugUpdate", ESyncRoute::Observers},
      {"HelpPrompt", ESyncRoute::Everyone},
      {"HighlightUIPanel", ESyncRoute::Everyone},
      {"IsSavedGame", ESyncRoute::Everyone},
      {"LockInput", ESyncRoute::Everyone},
      {"MPTaunt", ESyncRoute::Everyone},
      {"MassFabs", ESyncRoute::Observers},
      {"MaxPingMarkers", ESyncRoute::Everyone},
      {"MissionText", ESyncRoute::Everyone},
      {"NISMode", ESyncRoute::Everyone},
      {"NISVideo", ESyncRoute::Everyone},
      {"NavCanPathToDebug", ESyncRoute::Observers},
      {"NavDebugGetLabel", ESyncRoute::Observers},
      {"NavDebugGetLabelMetadata", ESyncRoute::Observers},
      {"NavLayerData", ESyncRoute::Everyone},
      {"NewPlayableArea", ESyncRoute::Everyone},
      {"NewTech", ESyncRoute::Everyone},
      {"NukeLaunchData", ESyncRoute::NukeLaunch},
      {"ObjectiveTimer", ESyncRoute::Everyone},
      {"ObjectivesTable", ESyncRoute::Everyone},
      {"ObjectivesUpdateTable", ESyncRoute::Everyone},
      {"OperationComplete", ESyncRoute::Everyone},
      {"Paused", ESyncRoute::Everyone},
      {"PausedBy", ESyncRoute::Everyone},
      {"Ping", ESyncRoute::Everyone},
      {"PlayMFDMovie", ESyncRoute::Everyone},
      {"PlayerQueries", ESyncRoute::Everyone},
      {"PrintText", ESyncRoute::Everyone},
      {"ProfilerData", ESyncRoute::Observers},
      {"QueryResults", ESyncRoute::Everyone},
      {"RecallRequest", ESyncRoute::Observers},
      {"Reclaim", ESyncRoute::Reclaim},
      {"ReleaseIds", ESyncRoute::ReleasedIds},
      {"RemoveCameraMarkers", ESyncRoute::Everyone},
      {"RemovePingGroups", ESyncRoute::Everyone},
      {"RequestPlayerFaction", ESyncRoute::Everyone},
      {"RequestingExit", ESyncRoute::Everyone},
      {"Restrictions", ESyncRoute::Everyone},
      {"Score", ESyncRoute::Score},
      {"ScoreAccum", ESyncRoute::ScoreAccum},
      {"SetAlliedVictory", ESyncRoute::Observers},
      {"SetButtonDisabled", ESyncRoute::Everyone},
      {"SetDialogueText", ESyncRoute::Everyone},
      {"SharePaintingBrushStroke", ESyncRoute::Everyone},
      {"Sounds", ESyncRoute::Everyone},
      {"StartCountdown", ESyncRoute::Everyone},
      {"StartPositions", ESyncRoute::Everyone},
      {"StatsToSend", ESyncRoute::Everyone},
      {"Teamkill", ESyncRoute::Everyone},
      {"TimeoutsRemaining", ESyncRoute::Everyone},
      {"ToggleGamePanels", ESyncRoute::Everyone},
      {"ToggleLifeBarsOff", ESyncRoute::Everyone},
      {"ToggleLifeBarsOn", ESyncRoute::Everyone},
      {"UnitData", ESyncRoute::EntityOwner},
      {"UnlockInput", ESyncRoute::Everyone},
      {"UpdateButtonText", ESyncRoute::Everyone},
      {"UpdatePosition", ESyncRoute::Everyone},
      {"UserConRequests", ESyncRoute::Everyone},
      {"UserUnitEnhancements", ESyncRoute::EntityAllies},
      {"VideoText", ESyncRoute::Everyone},
      {"Voice", ESyncRoute::Everyone},
      {"WepPriority", ESyncRoute::Observers},
      {"__ArmyStats", ESyncRoute::Observers},
    };

    /**
     * `--sync-policy`'s table, and views of its keys for `SyncKeyRoutes`. Set once before any routing.
     */
    std::optional<SSyncPolicy> sLoadedPolicy;
    std::vector<SSyncKeyRoute> sLoadedRoutes;

    constexpr std::pair<std::string_view, ESyncRoute> kRouteNames[] = {
      {"Everyone", ESyncRoute::Everyone},
      {"Reclaim", ESyncRoute::Reclaim},
      {"EntityOwner", ESyncRoute::EntityOwner},
      {"EntityAllies", ESyncRoute::EntityAllies},
      {"ReleasedIds", ESyncRoute::ReleasedIds},
      {"Score", ESyncRoute::Score},
      {"ScoreAccum", ESyncRoute::ScoreAccum},
      {"NukeLaunch", ESyncRoute::NukeLaunch},
      {"Chat", ESyncRoute::Chat},
      {"ArmyEntries", ESyncRoute::ArmyEntries},
      {"Observers", ESyncRoute::Observers},
    };

    [[nodiscard]] std::string_view TrimSpace(
      std::string_view text
    ) noexcept
    {
      while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
      }
      while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
      }
      return text;
    }

    /**
     * The text up to the next tab, which `columns` then begins behind.
     */
    [[nodiscard]] std::string_view NextColumn(
      std::string_view& columns
    ) noexcept
    {
      const std::size_t tab = columns.find('\t');
      const std::string_view column = columns.substr(0, tab);
      columns = tab == std::string_view::npos ? std::string_view{} : columns.substr(tab + 1);
      return column;
    }

    /**
     * The columns behind the route. A file without them is as good: a server needs only keys and routes.
     */
    void ReadReviewColumns(
      std::string_view columns,
      SSyncPolicyRule& rule
    )
    {
      if (const std::string_view source = TrimSpace(NextColumn(columns)); !source.empty()) {
        rule.source = source;
      }
      const std::string_view games = TrimSpace(NextColumn(columns));
      int count = 0;
      if (std::from_chars(games.data(), games.data() + games.size(), count).ptr == games.data() + games.size()) {
        rule.games = count;
      }
      rule.note = TrimSpace(columns);
    }

    [[nodiscard]] std::string_view WrapName(
      const ESyncWrap wrap
    ) noexcept
    {
      switch (wrap) {
      case ESyncWrap::FanOut:
        return "FanOut";
      case ESyncWrap::ActionTarget:
        return "ActionTarget";
      case ESyncWrap::Owner:
        return "Owner";
      case ESyncWrap::DoCallback:
        return "DoCallback";
      case ESyncWrap::SimOwn:
        return "SimOwn";
      case ESyncWrap::RecallTeam:
        return "RecallTeam";
      case ESyncWrap::RecallClose:
        return "RecallClose";
      case ESyncWrap::RecallStatus:
        return "RecallStatus";
      case ESyncWrap::RecallResync:
        return "RecallResync";
      case ESyncWrap::RecallDefeat:
        return "RecallDefeat";
      }
      return "?";
    }
  } // namespace

  std::span<const SSyncKeyRoute> SyncKeyRoutes() noexcept
  {
    if (sLoadedPolicy.has_value()) {
      return sLoadedRoutes;
    }
    return kRoutes;
  }

  std::span<const SSyncKeyRoute> CompiledSyncKeyRoutes() noexcept
  {
    return kRoutes;
  }

  bool ActiveSyncPolicyCovers(
    const int gameVersion
  ) noexcept
  {
    return sLoadedPolicy.has_value() ? sLoadedPolicy->gameVersion == gameVersion : SyncPolicyValidatedFor(gameVersion);
  }

  ESyncRoute RouteOfSyncKey(
    const std::string_view key,
    bool& known
  ) noexcept
  {
    const std::span<const SSyncKeyRoute> routes = SyncKeyRoutes();
    const auto found =
      std::lower_bound(routes.begin(), routes.end(), key, [](const SSyncKeyRoute& entry, const std::string_view value) {
      return entry.key < value;
    });
    known = found != routes.end() && found->key == key;
    return known ? found->route : ESyncRoute::Observers;
  }

  std::string_view SyncRouteName(
    const ESyncRoute route
  ) noexcept
  {
    for (const auto& [name, value] : kRouteNames) {
      if (value == route) {
        return name;
      }
    }
    return "?";
  }

  bool ParseSyncRouteName(
    const std::string_view name,
    ESyncRoute& route
  ) noexcept
  {
    for (const auto& [text, value] : kRouteNames) {
      if (text == name) {
        route = value;
        return true;
      }
    }
    return false;
  }

  std::expected<SSyncPolicy, std::string> ParseSyncPolicy(
    std::string_view text
  )
  {
    SSyncPolicy policy;
    constexpr std::string_view kVersionTag = "# game-version:";
    int lineNumber = 0;
    while (!text.empty()) {
      const std::size_t end = text.find('\n');
      std::string_view line = text.substr(0, end);
      text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
      ++lineNumber;
      line = TrimSpace(line);
      if (line.substr(0, kVersionTag.size()) == kVersionTag) {
        const std::string_view number = TrimSpace(line.substr(kVersionTag.size()));
        if (
          std::from_chars(number.data(), number.data() + number.size(), policy.gameVersion).ptr !=
            number.data() + number.size() ||
          policy.gameVersion <= 0
        ) {
          return std::unexpected("line " + std::to_string(lineNumber) + ": bad game version");
        }
        continue;
      }
      if (line.empty() || line.front() == '#') {
        continue;
      }
      const std::size_t tab = line.find('\t');
      if (tab == std::string_view::npos) {
        return std::unexpected("line " + std::to_string(lineNumber) + ": no route after the key");
      }
      const std::string_view key = TrimSpace(line.substr(0, tab));
      std::string_view columns = line.substr(tab + 1);
      const std::string_view routeText = TrimSpace(NextColumn(columns));
      ESyncRoute route = ESyncRoute::Observers;
      if (key.empty() || !ParseSyncRouteName(routeText, route)) {
        return std::unexpected(
          "line " + std::to_string(lineNumber) + ": bad key or route '" + std::string(routeText) + "'"
        );
      }
      SSyncPolicyRule& rule = policy.rules.emplace_back();
      rule.key = key;
      rule.route = route;
      ReadReviewColumns(columns, rule);
    }
    if (policy.gameVersion == 0) {
      return std::unexpected("no '# game-version: <n>' line");
    }
    std::ranges::sort(policy.rules, {}, &SSyncPolicyRule::key);
    for (std::size_t index = 1; index < policy.rules.size(); ++index) {
      if (policy.rules[index].key == policy.rules[index - 1].key) {
        return std::unexpected("key '" + policy.rules[index].key + "' is listed twice");
      }
    }
    return policy;
  }

  std::string WriteSyncPolicy(
    const SSyncPolicy& policy,
    const std::string_view about
  )
  {
    std::string text = "# Lua Sync routing policy (src/remote/SyncPolicy.h). ";
    text.append(about).append("\n# key\troute\tsource\tgames\tnote\n# game-version: ");
    text.append(std::to_string(policy.gameVersion)).append("\n");
    for (const SSyncPolicyRule& rule : policy.rules) {
      text.append(rule.key).append("\t").append(SyncRouteName(rule.route)).append("\t");
      text.append(rule.source).append("\t").append(std::to_string(rule.games));
      if (!rule.note.empty()) {
        text.append("\t").append(rule.note);
      }
      text.append("\n");
    }
    return text;
  }

  void UseSyncPolicy(
    SSyncPolicy policy
  )
  {
    sLoadedPolicy = std::move(policy);
    sLoadedRoutes.clear();
    sLoadedRoutes.reserve(sLoadedPolicy->rules.size());
    for (const SSyncPolicyRule& rule : sLoadedPolicy->rules) {
      sLoadedRoutes.push_back(SSyncKeyRoute{rule.key, rule.route});
    }
  }

  void UseCompiledSyncPolicy()
  {
    sLoadedPolicy.reset();
    sLoadedRoutes.clear();
  }

  std::expected<void, std::string> UseSyncPolicyFile(
    const std::string& path
  )
  {
    std::FILE* const file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
      return std::unexpected("can't open " + path);
    }
    std::string text;
    char buffer[4096];
    for (std::size_t read = std::fread(buffer, 1u, sizeof(buffer), file); read != 0u;
         read = std::fread(buffer, 1u, sizeof(buffer), file)) {
      text.append(buffer, read);
    }
    std::fclose(file);
    std::expected<SSyncPolicy, std::string> policy = ParseSyncPolicy(text);
    if (!policy) {
      return std::unexpected(path + ": " + policy.error());
    }
    UseSyncPolicy(std::move(*policy));
    return {};
  }

  std::string SyncPolicyGameVersionsText()
  {
    if (sLoadedPolicy.has_value()) {
      return std::to_string(sLoadedPolicy->gameVersion);
    }
    std::string text;
    for (const int version : kSyncPolicyGameVersions) {
      text += (text.empty() ? "" : ", ") + std::to_string(version);
    }
    return text;
  }

  std::vector<std::pair<std::string, std::string>> CoveredSyncWriters()
  {
    std::vector<std::pair<std::string, std::string>> out;
    for (const SSyncWriter& writer : kSyncWriters) {
      std::string how = "wrapped (" + std::string(WrapName(writer.wrap));
      if (writer.className != nullptr) {
        how.append(", ").append(writer.className);
      }
      out.emplace_back(writer.name, how + ")");
    }
    for (const SOwnedThread& owned : kOwnedThreads) {
      out.emplace_back(owned.function, "owned thread (" + std::string(owned.className) + ")");
    }
    for (const char* const field : kOwnedThreadFields) {
      out.emplace_back(field, "owned thread (the brain's " + std::string(field) + " field)");
    }
    for (const char* const callback : {kRecallVoteCallback, kPaintingCallback}) {
      out.emplace_back("Callbacks." + std::string(callback), "callback run by DoCallback's wrapper for each view");
    }
    for (const char* const name : {kNoteFocusArmyChanged, kOnPostLoad}) {
      out.emplace_back(name, "run per view by the router (" + std::string(name) + ")");
    }
    for (const char* const name : {kRecallCooldown, kRecallCannot}) {
      out.emplace_back(name, "run per view by the router (RunRecallStatus)");
    }
    return out;
  }
} // namespace scfa::remote
