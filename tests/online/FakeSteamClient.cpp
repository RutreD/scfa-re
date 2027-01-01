// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The stand-in steamclient of SteamLinkTests.cpp (FakeSteamClient.h).

#include "FakeSteamClient.h"
#include "FakeSteamNetworking.h"

#include "online/SteamInterfaces.h"
#include "platform/PlatformDefines.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#if SCFA_PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#define FAKE_STEAM_EXPORT extern "C" __declspec(dllexport)
#else
#define FAKE_STEAM_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace
{
  using namespace scfa::online::steamapi;

  FakeSteamControl gControl;
  bool gOutstanding = false;
  alignas(8) std::uint8_t gParam[sizeof(GameJoinRequested)] = {};

  void ReadEnv(
    const char* const name,
    char (&out)[32]
  )
  {
    std::memset(out, 0, sizeof(out));
#if SCFA_PLATFORM_WINDOWS
    // The process's block, as the real steamclient reads it (this library may have a CRT of its own).
    (void)::GetEnvironmentVariableA(name, out, sizeof(out) - 1);
#else
    if (const char* const value = std::getenv(name)) {
      std::strncpy(out, value, sizeof(out) - 1);
    }
#endif
  }

  class FakeApps final : public ISteamApps
  {
  public:
    bool BIsSubscribed() override
    {
      return gControl.owned;
    }
    bool BIsLowViolence() override
    {
      return false;
    }
    bool BIsCybercafe() override
    {
      return false;
    }
    bool BIsVACBanned() override
    {
      return false;
    }
    const char* GetCurrentGameLanguage() override
    {
      return "english";
    }
    const char* GetAvailableGameLanguages() override
    {
      return "english";
    }
    bool BIsSubscribedApp(
      const AppId app
    ) override
    {
      gControl.askedApp = app;
      return gControl.owned;
    }
  };

  FakeApps gApps;

  /**
   * The networking of the account SCFA_FAKE_STEAM_ID names (1 to 99), or the first free one with "auto"; null without
   * it.
   */
  fakesteam::Networking* Net()
  {
    static fakesteam::Networking* const net = []() -> fakesteam::Networking* {
      char number[32];
      ReadEnv("SCFA_FAKE_STEAM_ID", number);
      // For the process, as Steam's own.
      if (std::strcmp(number, "auto") != 0) {
        const int account = std::atoi(number);
        if (account <= 0) {
          return nullptr;
        }
        auto* const networking = new fakesteam::Networking(account);
        networking->hasty = false; // for whole games, which stand still for seconds while they load
        return networking;
      }
      for (int account = 1; account < 100; ++account) {
        auto* const networking = new fakesteam::Networking(account);
        if (networking->Bound()) {
          networking->hasty = false;
          return networking;
        }
        delete networking;
      }
      return nullptr;
    }();
    return net;
  }

  // Invites between two running games (FakeSteamClient.h).

  std::uint64_t OwnAccount()
  {
    fakesteam::Networking* const net = Net();
    return net != nullptr ? net->Account() : 0;
  }

  const std::string& InviteFolder()
  {
    static const std::string folder = [] {
      char text[1024] = {};
#if SCFA_PLATFORM_WINDOWS
      (void)::GetEnvironmentVariableA("SCFA_FAKE_STEAM_INVITES", text, sizeof(text) - 1);
#else
      if (const char* const value = std::getenv("SCFA_FAKE_STEAM_INVITES")) {
        std::strncpy(text, value, sizeof(text) - 1);
      }
#endif
      return std::string(text);
    }();
    return folder;
  }

  std::filesystem::path InviteFile(
    const std::uint64_t account
  )
  {
    return std::filesystem::path(InviteFolder()) / (std::to_string(account) + ".invite");
  }

  std::filesystem::path OnlineFile(
    const std::uint64_t account
  )
  {
    return std::filesystem::path(InviteFolder()) / (std::to_string(account) + ".online");
  }

  /**
   * An invite another game's stand-in left for this account, as Steam's message.
   */
  void PickUpInvite()
  {
    if (InviteFolder()[0] == 0 || gControl.queuedCount != 0) {
      return;
    }
    std::error_code ignored;
    if (!std::filesystem::exists(OnlineFile(OwnAccount()), ignored)) {
      std::ofstream(OnlineFile(OwnAccount())) << "online";
    }
    const std::filesystem::path file = InviteFile(OwnAccount());
    std::string from;
    std::string text;
    {
      std::ifstream in(file, std::ios::binary);
      if (!std::getline(in, from) || !std::getline(in, text)) {
        return;
      }
    }
    std::filesystem::remove(file, ignored);
    gControl.joinFriend = std::strtoull(from.c_str(), nullptr, 10);
    std::memset(gControl.joinText, 0, sizeof(gControl.joinText));
    std::strncpy(gControl.joinText, text.c_str(), sizeof(gControl.joinText) - 1);
    gControl.queued[0] = kGameJoinRequested;
    gControl.queuedCount = 1;
  }

  class FakeFriends final : public ISteamFriends
  {
  public:
    const char* GetPersonaName() override
    {
      return "me";
    }
    std::uint64_t SetPersonaName(
      const char*
    ) override
    {
      return 0;
    }
    int GetPersonaState() override
    {
      return 0;
    }
    int GetFriendCount(
      int flags
    ) override
    {
      if (InviteFolder()[0] != 0) {
        return 9;
      }
      return flags == kFriendsOnly ? gControl.friendCount : 0;
    }
    SteamId GetFriendByIndex(
      int index,
      int flags
    ) override
    {
      if (InviteFolder()[0] != 0) {
        return SteamId(fakesteam::Networking::kFirstAccount + static_cast<std::uint64_t>(index) + 1);
      }
      return SteamId(flags == kFriendsOnly && index >= 0 && index < 8 ? gControl.friends[index] : 0);
    }
    int GetFriendRelationship(
      SteamId
    ) override
    {
      return 0;
    }
    int GetFriendPersonaState(
      SteamId person
    ) override
    {
      if (InviteFolder()[0] != 0) {
        return person.value != OwnAccount() && std::filesystem::exists(OnlineFile(person.value)) ? 1 : 0;
      }
      const int i = Find(person);
      return i >= 0 ? gControl.friendStates[i] : 0;
    }
    const char* GetFriendPersonaName(
      SteamId person
    ) override
    {
      if (InviteFolder()[0] != 0) {
        name_ = "Steam friend " + std::to_string(person.value - fakesteam::Networking::kFirstAccount);
        return name_.c_str();
      }
      const int i = Find(person);
      return i >= 0 && gControl.friendNames[i] != nullptr ? gControl.friendNames[i] : "[unknown]";
    }
    bool GetFriendGamePlayed(
      SteamId person,
      FriendGame* game
    ) override
    {
      if (InviteFolder()[0] != 0) {
        game->game = 9420;
        return GetFriendPersonaState(person) != 0;
      }
      const int i = Find(person);
      game->game = i >= 0 ? gControl.friendGames[i] : 0;
      return game->game != 0;
    }
    const char* GetFriendPersonaNameHistory(
      SteamId,
      int
    ) override
    {
      return nullptr;
    }
    int GetFriendSteamLevel(
      SteamId
    ) override
    {
      return 0;
    }
    const char* GetPlayerNickname(
      SteamId
    ) override
    {
      return nullptr;
    }
    int GetFriendsGroupCount() override
    {
      return 0;
    }
    std::int16_t GetFriendsGroupIDByIndex(
      int
    ) override
    {
      return 0;
    }
    const char* GetFriendsGroupName(
      std::int16_t
    ) override
    {
      return nullptr;
    }
    int GetFriendsGroupMembersCount(
      std::int16_t
    ) override
    {
      return 0;
    }
    void GetFriendsGroupMembersList(
      std::int16_t,
      SteamId*,
      int
    ) override
    {}
    bool HasFriend(
      SteamId,
      int
    ) override
    {
      return false;
    }
    int GetClanCount() override
    {
      return 0;
    }
    SteamId GetClanByIndex(
      int
    ) override
    {
      return SteamId();
    }
    const char* GetClanName(
      SteamId
    ) override
    {
      return nullptr;
    }
    const char* GetClanTag(
      SteamId
    ) override
    {
      return nullptr;
    }
    bool GetClanActivityCounts(
      SteamId,
      int*,
      int*,
      int*
    ) override
    {
      return false;
    }
    std::uint64_t DownloadClanActivityCounts(
      SteamId*,
      int
    ) override
    {
      return 0;
    }
    int GetFriendCountFromSource(
      SteamId
    ) override
    {
      return 0;
    }
    SteamId GetFriendFromSourceByIndex(
      SteamId,
      int
    ) override
    {
      return SteamId();
    }
    bool IsUserInSource(
      SteamId,
      SteamId
    ) override
    {
      return false;
    }
    void SetInGameVoiceSpeaking(
      SteamId,
      bool
    ) override
    {}
    void ActivateGameOverlay(
      const char*
    ) override
    {}
    void ActivateGameOverlayToUser(
      const char*,
      SteamId
    ) override
    {}
    void ActivateGameOverlayToWebPage(
      const char*,
      int
    ) override
    {}
    void ActivateGameOverlayToStore(
      AppId,
      int
    ) override
    {}
    void SetPlayedWith(
      SteamId
    ) override
    {}
    void ActivateGameOverlayInviteDialog(
      SteamId
    ) override
    {}
    int GetSmallFriendAvatar(
      SteamId
    ) override
    {
      return 0;
    }
    int GetMediumFriendAvatar(
      SteamId
    ) override
    {
      return 0;
    }
    int GetLargeFriendAvatar(
      SteamId
    ) override
    {
      return 0;
    }
    bool RequestUserInformation(
      SteamId,
      bool
    ) override
    {
      return false;
    }
    std::uint64_t RequestClanOfficerList(
      SteamId
    ) override
    {
      return 0;
    }
    SteamId GetClanOwner(
      SteamId
    ) override
    {
      return SteamId();
    }
    int GetClanOfficerCount(
      SteamId
    ) override
    {
      return 0;
    }
    SteamId GetClanOfficerByIndex(
      SteamId,
      int
    ) override
    {
      return SteamId();
    }
    std::uint32_t GetUserRestrictions() override
    {
      return 0;
    }
    bool SetRichPresence(
      const char* key,
      const char* value
    ) override
    {
      ++gControl.presenceCalls;
      int free = -1;
      for (int i = 0; i < 8; ++i) {
        if (std::strcmp(gControl.presence[i][0], key) == 0) {
          free = i;
          break;
        }
        free = free < 0 && gControl.presence[i][0][0] == 0 ? i : free;
      }
      if (free < 0 || (value != nullptr && std::strlen(value) >= 256)) {
        return false;
      }
      std::memset(gControl.presence[free], 0, sizeof(gControl.presence[free]));
      if (value != nullptr && *value != 0) {
        std::strcpy(gControl.presence[free][0], key);
        std::strcpy(gControl.presence[free][1], value);
      }
      if (InviteFolder()[0] != 0) { // what this account's friends see, one line for each change
        std::ofstream(
          std::filesystem::path(InviteFolder()) / (std::to_string(OwnAccount()) + ".presence"), std::ios::app
        ) << key
          << '=' << (value != nullptr ? value : "") << '\n';
      }
      return true;
    }
    void ClearRichPresence() override {}
    const char* GetFriendRichPresence(
      SteamId,
      const char*
    ) override
    {
      return nullptr;
    }
    int GetFriendRichPresenceKeyCount(
      SteamId
    ) override
    {
      return 0;
    }
    const char* GetFriendRichPresenceKeyByIndex(
      SteamId,
      int
    ) override
    {
      return nullptr;
    }
    void RequestFriendRichPresence(
      SteamId
    ) override
    {}
    bool InviteUserToGame(
      SteamId person,
      const char* text
    ) override
    {
      if (gControl.refuseInvite || std::strlen(text) >= 256) {
        return false;
      }
      ++gControl.invites;
      gControl.invited = person.value;
      std::strcpy(gControl.inviteText, text);
      if (InviteFolder()[0] != 0) {
        const std::filesystem::path file = InviteFile(person.value);
        std::ofstream(file.string() + ".new", std::ios::binary) << OwnAccount() << '\n' << text;
        std::error_code ignored;
        std::filesystem::rename(file.string() + ".new", file, ignored);
      }
      return true;
    }

  private:
    int Find(
      const SteamId person
    ) const
    {
      for (int i = 0; i < gControl.friendCount && i < 8; ++i) {
        if (gControl.friends[i] == person.value) {
          return i;
        }
      }
      return -1;
    }

    std::string name_; ///< good until the next one is asked for, as Steam's
  };

  FakeFriends gFriends;

  class FakeClient final : public ISteamClient
  {
  public:
    HSteamPipe CreateSteamPipe() override
    {
      if (gControl.refusePipe) {
        ++gControl.pipesRefused;
        return 0;
      }
      ReadEnv("SteamAppId", gControl.appIdAtPipe);
      ReadEnv("SteamGameId", gControl.gameIdAtPipe);
      ++gControl.pipesCreated;
      ++gControl.pipesOpen;
      return gControl.pipesCreated;
    }
    bool BReleaseSteamPipe(
      HSteamPipe
    ) override
    {
      --gControl.pipesOpen;
      return true;
    }
    HSteamUser ConnectToGlobalUser(
      HSteamPipe
    ) override
    {
      if (gControl.noUser) {
        return 0;
      }
      ++gControl.usersConnected;
      return 1;
    }
    HSteamUser CreateLocalUser(
      HSteamPipe*,
      int
    ) override
    {
      return 0;
    }
    void ReleaseUser(
      HSteamPipe,
      HSteamUser
    ) override
    {
      ++gControl.usersReleased;
    }
    void* GetISteamUser(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamGameServer(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void SetLocalIPBinding(
      const void*,
      std::uint16_t
    ) override
    {}
    void* GetISteamFriends(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamUtils(
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamMatchmaking(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamMatchmakingServers(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamGenericInterface(
      HSteamUser,
      HSteamPipe,
      const char* const version
    ) override
    {
      if (std::strcmp(version, kNetworkingSocketsVersion) == 0) {
        return static_cast<ISteamNetworkingSockets*>(Net());
      }
      if (std::strcmp(version, kNetworkingUtilsVersion) == 0) {
        return static_cast<ISteamNetworkingUtils*>(Net());
      }
      if (std::strcmp(version, kFriendsVersion) == 0) {
        return static_cast<ISteamFriends*>(&gFriends);
      }
      return nullptr;
    }
    void* GetISteamUserStats(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamGameServerStats(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamApps(
      HSteamUser,
      HSteamPipe,
      const char* const version
    ) override
    {
      return !gControl.noApps && std::strcmp(version, kAppsVersion) == 0 ? &gApps : nullptr;
    }
    void* GetISteamNetworking(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamRemoteStorage(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamScreenshots(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void* GetISteamGameSearch(
      HSteamUser,
      HSteamPipe,
      const char*
    ) override
    {
      return nullptr;
    }
    void RunFrame() override {}
    std::uint32_t GetIPCCallCount() override
    {
      return 0;
    }
    void SetWarningMessageHook(
      void*
    ) override
    {}
    bool BShutdownIfAllPipesClosed() override
    {
      ++gControl.shutdownChecks;
      return gControl.pipesOpen == 0;
    }
  };

  FakeClient gClient;
} // namespace

FAKE_STEAM_EXPORT void* SCFA_STEAM_CALL CreateInterface(
  const char* const version,
  int* const returnCode
)
{
  const bool known = std::strcmp(version, kClientVersion) == 0;
  if (returnCode != nullptr) {
    *returnCode = known ? 0 : 1;
  }
  return known ? static_cast<ISteamClient*>(&gClient) : nullptr;
}

FAKE_STEAM_EXPORT bool SCFA_STEAM_CALL Steam_BGetCallback(
  const HSteamPipe pipe,
  CallbackMsg* const message,
  std::int32_t*
)
{
  PickUpInvite();
  if (pipe == 0 || gControl.queuedCount == 0) {
    return false;
  }
  if (gOutstanding) {
    gControl.takenWithoutFree = true;
  }
  gOutstanding = true;
  ++gControl.callbacksTaken;
  gParam[0] = gControl.queuedFirstByte[0];
  message->user = 1;
  message->callback = gControl.queued[0];
  message->param = gParam;
  message->paramSize = 8;
  if (message->callback == kGameJoinRequested) {
    GameJoinRequested join{};
    join.person = gControl.joinFriend;
    std::memcpy(join.text, gControl.joinText, sizeof(join.text));
    std::memcpy(gParam, &join, sizeof(join));
    message->paramSize = gControl.joinSize;
  }
  return true;
}

FAKE_STEAM_EXPORT bool SCFA_STEAM_CALL Steam_FreeLastCallback(
  const HSteamPipe
)
{
  if (!gOutstanding) {
    return false;
  }
  gOutstanding = false;
  ++gControl.callbacksFreed;
  --gControl.queuedCount;
  std::memmove(gControl.queued, gControl.queued + 1, sizeof(int) * static_cast<std::size_t>(gControl.queuedCount));
  std::memmove(gControl.queuedFirstByte, gControl.queuedFirstByte + 1, static_cast<std::size_t>(gControl.queuedCount));
  return true;
}

FAKE_STEAM_EXPORT FakeSteamControl* FakeSteam_Control()
{
  return &gControl;
}
