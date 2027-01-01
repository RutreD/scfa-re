// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/net/LaunchInfoBuilder.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "scfa/core/containers/String.h"
#include "legacy/algorithms/Sort.h"
#include "lua/LuaTableIterator.h"
#include "moho/containers/BVIntSet.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SSTICommandSource.h"
#include "platform/NumberText.h"

// Added in our engine implementation: see LaunchInfoBuilder.h. The body is the
// launch-info half of `CMatchLobby::LaunchGame`. `CLaunchRoster` repeats the
// lobby's per-peer bookkeeping on a list.

namespace moho
{
  namespace
  {
    /**
     * Client indices (0..255) and command source ids (0..254; 0xFF is "none") are single bytes
     * on the wire.
     */
    constexpr std::int32_t kMaxLaunchClients = 0x100;
    constexpr std::size_t kMaxLaunchCommandSources = 0xFF;
    constexpr std::uint32_t kInvalidCommandSourceId = 0xFFu;

    struct LaunchPlayerOptionEntry
    {
      std::int32_t mSlotIndex{-1};
      LuaPlus::LuaObject mOptions;
    };

    [[nodiscard]] std::int32_t ParseOwnerId(
      const LuaPlus::LuaObject& ownerIdObject
    )
    {
      const char* const ownerIdStr = ownerIdObject.GetString();
      return platform::ReadInt(ownerIdStr ? ownerIdStr : "");
    }

    [[nodiscard]] SLaunchCarried* FindCarried(
      std::vector<SLaunchCarried>& carried,
      const std::int32_t uid
    ) noexcept
    {
      for (SLaunchCarried& entry : carried) {
        if (entry.uid == uid) {
          return &entry;
        }
      }
      return nullptr;
    }

    /**
     * A carried player's command source, appended to `commandSources` the first time.
     */
    [[nodiscard]] std::uint32_t AssignCarriedSource(
      SLaunchCarried& carried,
      const char* const name,
      const std::int32_t timeouts,
      fa::vector<SSTICommandSource>& commandSources
    )
    {
      if (carried.commandSource == kInvalidCommandSourceId) {
        carried.name = fa::string(name != nullptr ? name : "");
        carried.commandSource = static_cast<std::uint32_t>(commandSources.size());
        const SSTICommandSource entry{carried.commandSource, carried.name.c_str(), timeouts};
        AppendSSTICommandSource(commandSources, entry);
      }
      return carried.commandSource;
    }

    /**
     * The owner ids of the config's human players and observers.
     */
    [[nodiscard]] std::vector<std::int32_t> HumanOwners(
      const LuaPlus::LuaObject& dat
    )
    {
      std::vector<std::int32_t> owners;
      LuaPlus::LuaObject players = dat["PlayerOptions"];
      if (!players.IsNil()) {
        for (LuaPlus::LuaTableIterator it(&players, 1); !it.m_isDone; it.Next()) {
          LuaPlus::LuaObject option = it.GetValue();
          if (option["Human"].GetBoolean()) {
            owners.push_back(ParseOwnerId(option["OwnerID"]));
          }
        }
      }
      LuaPlus::LuaObject observers = dat["Observers"];
      if (!observers.IsNil()) {
        for (LuaPlus::LuaTableIterator it(&observers, 1); !it.m_isDone; it.Next()) {
          LuaPlus::LuaObject observer = it.GetValue();
          owners.push_back(ParseOwnerId(observer["OwnerID"]));
        }
      }
      return owners;
    }
  } // namespace

  bool CarryPlanFits(
    const std::span<const SLaunchCarried> carry,
    const std::span<const std::int32_t> owners,
    const std::int32_t localUid
  )
  {
    const auto carriedUid = [&carry](const std::int32_t uid) {
      return std::ranges::any_of(carry, [uid](const SLaunchCarried& entry) {
        return entry.uid == uid;
      });
    };
    for (const SLaunchCarried& entry : carry) {
      const bool inGame = std::ranges::find(owners, entry.uid) != owners.end();
      const bool hostInGame = std::ranges::find(owners, entry.hostUid) != owners.end();
      const bool once = std::ranges::count_if(carry, [&entry](const SLaunchCarried& other) {
        return other.uid == entry.uid;
      }) == 1;
      if (!inGame || !hostInGame || !once || entry.uid == localUid || carriedUid(entry.hostUid)) {
        return false;
      }
    }
    return true;
  }

  SLaunchSpeed ReadLaunchSpeed(
    const LuaPlus::LuaObject& gameOptions
  )
  {
    SLaunchSpeed launchSpeed{};
    const LuaPlus::LuaObject gameSpeedObject = gameOptions["GameSpeed"];
    if (gameSpeedObject.IsString()) {
      const char* const gameSpeedName = gameSpeedObject.GetString();
      if (gameSpeedName != nullptr) {
        if (_stricmp(gameSpeedName, "fast") == 0) {
          launchSpeed.speed = 4;
        } else if (_stricmp(gameSpeedName, "adjustable") == 0) {
          launchSpeed.adjustable = true;
        }
      }
    }
    return launchSpeed;
  }

  std::string LaunchFailureText(
    const char* const failure,
    const std::string& scenarioFile,
    const bool keysAsText
  )
  {
    const std::string key = failure != nullptr ? failure : "";
    if (key.empty()) {
      return scenarioFile.empty() ? std::string("The game names no map.")
                                  : "The map " + scenarioFile + " isn't on this computer, or can't be read.";
    }
    if (keysAsText && key == "StartSpots") {
      return "The map does not support this number of players."; // FAF's lob_0002
    }
    if (keysAsText && key == "NoConfig") {
      return "No valid game configurations found."; // FAF's lob_0003
    }
    return key;
  }

  fa::vector<fa::string> ScenarioArmies(
    const LuaPlus::LuaObject& scenarioInfo
  )
  {
    fa::vector<fa::string> armies;
    LuaPlus::LuaObject teams = scenarioInfo.Lookup("Configurations.standard.teams");
    if (teams.IsNil()) {
      return armies;
    }
    for (LuaPlus::LuaTableIterator teamIt(&teams, 1); !teamIt.m_isDone; teamIt.Next()) {
      LuaPlus::LuaObject team = teamIt.GetValue();
      const LuaPlus::LuaObject nameObject = team["name"];
      const char* const name = nameObject.GetString();
      if (name == nullptr || _stricmp(name, "FFA") != 0) {
        continue;
      }
      LuaPlus::LuaObject teamArmies = team["armies"];
      for (LuaPlus::LuaTableIterator armyIt(&teamArmies, 1); !armyIt.m_isDone; armyIt.Next()) {
        const LuaPlus::LuaObject armyObject = armyIt.GetValue();
        if (const char* const army = armyObject.GetString(); army != nullptr) {
          armies.push_back(fa::string(army));
        }
      }
      break;
    }
    return armies;
  }

  LuaPlus::LuaObject ILaunchParticipants::DefaultPlayerOptions(
    LuaPlus::LuaState* const state
  )
  {
    return RULE_GetDefaultPlayerOptions(state);
  }

  LuaPlus::LuaObject CLaunchRoster::DefaultPlayerOptions(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject options;
    options.AssignNewTable(state, 0, 10u);
    options.SetInteger("Team", 1);
    options.SetInteger("PlayerColor", 1);
    options.SetInteger("ArmyColor", 1);
    options.SetInteger("StartSpot", 1);
    options.SetBoolean("Ready", false);
    options.SetInteger("Faction", 5); // `table.getn(Factions) + 1`, the lobby's "random"
    options.SetString("PlayerName", "player");
    options.SetString("AIPersonality", "");
    options.SetBoolean("Human", true);
    options.SetBoolean("Civilian", false);
    return options;
  }

  CLaunchRoster::CLaunchRoster(
    const std::int32_t localUid,
    fa::string localName,
    std::vector<SLaunchClient> remotes
  )
    : mLocalUid(localUid)
    , mLocalName(std::move(localName))
    , mRemotes(std::move(remotes))
  {}

  SLaunchClient* CLaunchRoster::Find(
    const std::int32_t uid
  ) noexcept
  {
    for (SLaunchClient& client : mRemotes) {
      if (client.uid == uid) {
        return &client;
      }
    }
    return nullptr;
  }

  void CLaunchRoster::AssignClientIndex(
    std::int32_t& clientIndex,
    const std::int32_t ownerId,
    const char* const name,
    std::int32_t& localIndex
  )
  {
    // As `CMatchLobby::AssignClientIndex`.
    if (ownerId == mLocalUid) {
      if (localIndex == -1) {
        localIndex = clientIndex++;
      }
      return;
    }
    SLaunchClient* client = Find(ownerId);
    if (client == nullptr) {
      SLaunchClient created{};
      created.uid = ownerId;
      created.name = fa::string(name != nullptr ? name : "");
      mRemotes.push_back(created);
      client = &mRemotes.back();
    }
    if (client->clientIndex == -1) {
      client->clientIndex = clientIndex++;
    }
  }

  std::uint32_t CLaunchRoster::AssignCommandSource(
    const std::int32_t timeouts,
    const std::int32_t ownerId,
    fa::vector<SSTICommandSource>& commandSources,
    std::uint32_t& localSource
  )
  {
    // As `CMatchLobby::AssignCommandSource`.
    if (mLocalUid == ownerId) {
      if (localSource == kInvalidCommandSourceId) {
        localSource = static_cast<std::uint32_t>(commandSources.size());
        const SSTICommandSource entry{localSource, mLocalName.c_str(), timeouts};
        AppendSSTICommandSource(commandSources, entry);
      }
      return localSource;
    }
    SLaunchClient* const client = Find(ownerId);
    if (client == nullptr) {
      return kInvalidCommandSourceId; // cannot happen: AssignClientIndex added it
    }
    if (client->commandSource == kInvalidCommandSourceId) {
      client->commandSource = static_cast<std::uint32_t>(commandSources.size());
      const SSTICommandSource entry{client->commandSource, client->name.c_str(), timeouts};
      AppendSSTICommandSource(commandSources, entry);
    }
    return client->commandSource;
  }

  SLaunchBuild BuildLaunchInfo(
    const LuaPlus::LuaObject& dat,
    ILaunchParticipants& participants,
    const std::int32_t seed,
    const bool isMultiplayer,
    LuaPlus::LuaState* const state,
    const std::span<const SLaunchCarried> carry
  )
  {
    SLaunchBuild build{};
    LuaPlus::LuaObject gameOptions = dat["GameOptions"];

    // Added in our engine implementation (issue #719): the players who don't simulate get no lockstep client below.
    if (!carry.empty() && !CarryPlanFits(carry, HumanOwners(dat), participants.LocalUid())) {
      build.failure = "CarriedPlayers";
      return build;
    }
    build.carried.assign(carry.begin(), carry.end());
    for (SLaunchCarried& entry : build.carried) {
      entry.name = fa::string();
      entry.commandSource = kInvalidCommandSourceId;
      entry.army = -1;
    }

    const LuaPlus::LuaObject scenarioFileObject = gameOptions["ScenarioFile"];
    const char* const scenarioFileText = scenarioFileObject.GetString();
    const fa::string scenarioFile{scenarioFileText ? scenarioFileText : ""};

    LuaPlus::LuaObject scenarioInfo = WLD_LoadScenarioInfo(scenarioFile, state);
    if (scenarioInfo.IsNil()) {
      build.failure = "";
      return build;
    }
    scenarioInfo.SetObject("Options", gameOptions);

    std::shared_ptr<LaunchInfoNew> launchInfo(new LaunchInfoNew());
    launchInfo->mGameMods = SCR_ToString(dat["GameMods"]);
    launchInfo->mScenarioInfo = SCR_ToString(scenarioInfo);
    launchInfo->mInitSeed = seed;

    const LuaPlus::LuaObject cheatsEnabled = gameOptions["CheatsEnabled"];
    if (cheatsEnabled && cheatsEnabled.IsString()) {
      const char* const enabledStr = cheatsEnabled.GetString();
      if (enabledStr != nullptr && std::strcmp(enabledStr, "true") == 0) {
        launchInfo->mCheatsEnabled = true;
      }
    }

    if (scenarioInfo.Lookup("Configurations.standard.teams").IsNil()) {
      build.failure = "NoConfig";
      return build;
    }
    const fa::vector<fa::string> ffaArmies = ScenarioArmies(scenarioInfo);

    fa::vector<LaunchPlayerOptionEntry> playerOptions;
    LuaPlus::LuaObject playerOptionsTable = dat["PlayerOptions"];
    if (!playerOptionsTable.IsNil()) {
      LuaPlus::LuaTableIterator optionIt(&playerOptionsTable, 1);
      while (!optionIt.m_isDone) {
        LuaPlus::LuaObject keyObject = optionIt.GetKey();
        LuaPlus::LuaObject optionObject = optionIt.GetValue();
        const std::int32_t slotIndex = keyObject.GetInteger() - 1;
        if (slotIndex >= 0 && static_cast<std::size_t>(slotIndex) < ffaArmies.size()) {
          optionObject.SetString("ArmyName", ffaArmies[static_cast<std::size_t>(slotIndex)].c_str());
        }

        LaunchPlayerOptionEntry entry{};
        entry.mSlotIndex = slotIndex;
        entry.mOptions = optionObject;
        playerOptions.push_back(entry);
        optionIt.Next();
      }
    }

    if (playerOptions.size() > ffaArmies.size()) {
      build.failure = "StartSpots";
      return build;
    }

    if (!playerOptions.empty()) {
      fa::sort(
        playerOptions.data(),
        playerOptions.data() + playerOptions.size(),
        [](const LaunchPlayerOptionEntry& lhs, const LaunchPlayerOptionEntry& rhs) {
        return lhs.mSlotIndex < rhs.mSlotIndex;
      }
      );
    }

    std::uint32_t localSourceId = kInvalidCommandSourceId;
    launchInfo->mCommandSources.mOriginalSource = -1;

    std::int32_t timeouts = -1;
    if (isMultiplayer) {
      const LuaPlus::LuaObject timeoutObj = gameOptions["Timeouts"];
      if (timeoutObj.IsString()) {
        const char* const timeoutStr = timeoutObj.GetString();
        timeouts = platform::ReadInt(timeoutStr ? timeoutStr : "");
      }
    }

    if (playerOptions.empty()) {
      LuaPlus::LuaObject defaultOptions = participants.DefaultPlayerOptions(state);
      defaultOptions.SetString("PlayerName", "default");
      defaultOptions.SetString("ArmyName", "default");
      defaultOptions.SetBoolean("Human", false);

      LaunchPlayerOptionEntry entry{};
      entry.mSlotIndex = 0;
      entry.mOptions = defaultOptions;
      playerOptions.push_back(entry);
    }

    LuaPlus::LuaObject civilianAlliance = gameOptions["CivilianAlliance"];
    if (civilianAlliance && civilianAlliance.IsString()) {
      const char* const civilianText = civilianAlliance.GetString();
      if (civilianText != nullptr && _stricmp(civilianText, "none") != 0) {
        LuaPlus::LuaObject extraArmiesObject = scenarioInfo.Lookup("Configurations.standard.customprops.ExtraArmies");
        if (extraArmiesObject.IsString()) {
          const char* const extraArmiesText = extraArmiesObject.GetString();
          fa::vector<fa::string> extraArmies;
          scfa::STR_GetTokens(extraArmiesText ? extraArmiesText : "", " ", extraArmies);
          for (const fa::string& extraArmyName : extraArmies) {
            LuaPlus::LuaObject civilianOptions = participants.DefaultPlayerOptions(state);
            civilianOptions.SetString("PlayerName", "civilian");
            civilianOptions.SetString("ArmyName", extraArmyName.c_str());
            civilianOptions.SetBoolean("Civilian", true);
            civilianOptions.SetBoolean("Human", false);

            LaunchPlayerOptionEntry entry{};
            entry.mSlotIndex = -1;
            entry.mOptions = civilianOptions;
            playerOptions.push_back(entry);
          }
        }
      }
    }

    const std::int32_t localUid = participants.LocalUid();
    participants.BeginAssignments();
    std::int32_t clientIndex = 0;
    std::int32_t localClientIndex = -1;
    for (std::size_t playerIndex = 0; playerIndex < playerOptions.size(); ++playerIndex) {
      const LuaPlus::LuaObject& option = playerOptions[playerIndex].mOptions;
      BVIntSet commandSourceSet{};

      const LuaPlus::LuaObject isHumanObject = option["Human"];
      if (isHumanObject.GetBoolean()) {
        const LuaPlus::LuaObject ownerIdObject = option["OwnerID"];
        const std::int32_t ownerId = ParseOwnerId(ownerIdObject);
        if (ownerId == localUid) {
          launchInfo->mCommandSources.mOriginalSource = static_cast<std::int32_t>(playerIndex);
        }

        const LuaPlus::LuaObject playerNameObject = option["PlayerName"];
        const char* const optionPlayerName = playerNameObject.GetString();
        std::uint32_t sourceId = kInvalidCommandSourceId;
        if (SLaunchCarried* const carried = FindCarried(build.carried, ownerId); carried != nullptr) {
          sourceId = AssignCarriedSource(*carried, optionPlayerName, timeouts, launchInfo->mCommandSources.mSrcs);
          if (carried->army == -1) {
            carried->army = static_cast<std::int32_t>(playerIndex);
          }
        } else {
          participants.AssignClientIndex(
            clientIndex, ownerId, optionPlayerName ? optionPlayerName : "", localClientIndex
          );
          sourceId =
            participants.AssignCommandSource(timeouts, ownerId, launchInfo->mCommandSources.mSrcs, localSourceId);
        }
        if (sourceId != kInvalidCommandSourceId) {
          (void)commandSourceSet.Add(sourceId);
        }
      }

      launchInfo->mStrVec.push_back(SCR_ToString(option));
      ArmyLaunchInfo armySourceInfo{};
      armySourceInfo.mUnitSources = commandSourceSet;
      launchInfo->mArmyLaunchInfo.push_back(armySourceInfo);
    }

    LuaPlus::LuaObject observersTable = dat["Observers"];
    LuaPlus::LuaTableIterator observerIt(&observersTable, 1);
    while (!observerIt.m_isDone) {
      LuaPlus::LuaObject observer = observerIt.GetValue();
      const std::int32_t ownerId = ParseOwnerId(observer["OwnerID"]);
      const LuaPlus::LuaObject observerNameObject = observer["PlayerName"];
      const char* const observerName = observerNameObject.GetString();
      const std::int32_t observerTimeouts = isMultiplayer ? 0 : -1;
      if (SLaunchCarried* const carried = FindCarried(build.carried, ownerId); carried != nullptr) {
        (void)AssignCarriedSource(*carried, observerName, observerTimeouts, launchInfo->mCommandSources.mSrcs);
      } else {
        participants.AssignClientIndex(clientIndex, ownerId, observerName ? observerName : "", localClientIndex);
        (void)participants.AssignCommandSource(
          observerTimeouts, ownerId, launchInfo->mCommandSources.mSrcs, localSourceId
        );
      }
      observerIt.Next();
    }

    // Added in our engine implementation (as in the lobby): without the local participant the
    // local client index stays -1, which the client manager uses as an array index; client
    // indices and command sources each travel as one byte (0xFF being "no source").
    if (localClientIndex == -1) {
      throw std::runtime_error("LaunchGame: the local player is neither a player nor an observer.");
    }
    // Added in our engine implementation (issue #725): a seat for each carried player, in the order of their
    // command sources, which every player's launch gives alike.
    std::int32_t seatCount = clientIndex;
    {
      std::vector<SLaunchCarried*> seated;
      for (SLaunchCarried& carried : build.carried) {
        if (carried.commandSource != kInvalidCommandSourceId) {
          seated.push_back(&carried);
        }
      }
      std::ranges::sort(seated, {}, &SLaunchCarried::commandSource);
      for (SLaunchCarried* const carried : seated) {
        carried->seat = seatCount++;
      }
    }
    if (seatCount > kMaxLaunchClients || launchInfo->mCommandSources.mSrcs.size() > kMaxLaunchCommandSources) {
      throw std::runtime_error("LaunchGame: too many players and observers.");
    }

    const LuaPlus::LuaObject mapObject = scenarioInfo["map"];
    const char* const mapName = mapObject.GetString();
    build.mapName = mapName ? mapName : "";
    build.launchInfo = launchInfo;
    build.clientCount = clientIndex;
    build.seatCount = seatCount;
    build.localClientIndex = localClientIndex;
    build.localSourceId = localSourceId;
    return build;
  }
} // namespace moho
