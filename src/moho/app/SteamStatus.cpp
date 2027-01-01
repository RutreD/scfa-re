// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #560): see SteamStatus.h.

#include "moho/app/SteamStatus.h"

#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/NetConVars.h"
#include "online/SteamInterfaces.h"
#include "online/SteamInvites.h"
#include "online/SteamLink.h"
#include "online/SteamNetwork.h"
#include "platform/EnvNames.h"

#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace moho
{
  namespace
  {
    using scfa::online::SteamClientFiles;
    using scfa::online::SteamLink;
    using Clock = std::chrono::steady_clock;

    /**
     * Between tries while no Steam answers or no account is signed in.
     */
    constexpr std::chrono::seconds kRetry{30};

    struct SteamService
    {
      /**
       * Shared with the game's links, which may still hold it when this ends; made with `link`.
       */
      std::shared_ptr<scfa::online::SteamNetwork> network;
      std::mutex networkMutex; ///< `network` alone: links ask for it from their own threads
      std::unique_ptr<SteamLink> link;
      bool disabled = false; ///< /nosteam or a test run: nothing for this run
      bool overlayTried = false;
      scfa::online::SteamPresence presence;
      std::vector<std::pair<std::uint64_t, std::string>> joins; ///< whose, and the text (STEAM_TakeJoins)
      Clock::time_point checkAt{};
      Clock::time_point retryAt{};
      /**
       * A retry running on its own thread. The Steam library's CreateSteamPipe waits about 5 s when it can't reach the
       * client, and a retry from the frame froze the game and its music that long every kRetry. While one runs, only
       * that thread touches `link`.
       */
      std::future<void> retry;
    };

    SteamService& Service()
    {
      // Stopped before the end by `STEAM_Stop`.
      static SteamService service;
      return service;
    }

    std::string Setting(
      const char* const name
    )
    {
      const char* const value = std::getenv(name);
      return value != nullptr ? value : "";
    }

    /**
     * An on/off profile option; `fallback` when the profile never set it (a toggle never touched reads nil).
     */
    bool OptionOn(
      const char* const key,
      const bool fallback
    )
    {
      IUserPrefs* const prefs = USER_GetPreferences();
      if (prefs == nullptr) {
        return fallback;
      }
      const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock()); // #247
      const LuaPlus::LuaObject value = prefs->LookupCurrentOption(key);
      if (value.IsBoolean()) {
        return value.GetBoolean();
      }
      if (value.IsNumber()) {
        return value.GetNumber() != 0.0;
      }
      return fallback;
    }

    /**
     * The Steam client to use: the test's stand-in, else the one running on this computer.
     */
    std::optional<SteamClientFiles> FindSteam()
    {
      static const std::string client = Setting(SCFA_ENV("STEAM_CLIENT_LIBRARY"));
      if (!client.empty()) {
        static const std::string overlay = Setting(SCFA_ENV("STEAM_OVERLAY_LIBRARY"));
        return SteamClientFiles{client, overlay};
      }
      return scfa::online::FindRunningSteam();
    }

    void LogLine(
      const char* const line
    )
    {
      scfa::Logf("%s", line);
    }

    SteamLink& Link(
      SteamService& s
    )
    {
      if (!s.link) {
        s.link = std::make_unique<SteamLink>(scfa::online::kForgedAllianceSteamAppId);
        s.link->SetLog(&LogLine);
        auto network = std::make_shared<scfa::online::SteamNetwork>();
        network->SetCallbacks(&LogLine, [] {
          PlaceNetworkThread();
        });
        s.link->SetBeforeRelease([network, &s] {
          network->Detach();
          s.presence.Forget(); // the next connection starts without any
        });
        // From Poll, on the main thread.
        s.link->SetOnJoin([&s](const std::uint64_t person, std::string text) {
          if (s.joins.size() < 8) {
            s.joins.emplace_back(person, std::move(text));
          }
        });
        const std::lock_guard lock(s.networkMutex);
        s.network = std::move(network);
      }
      return *s.link;
    }

    /**
     * Steam's networking of a connected client, for the game's links.
     */
    void AttachNetwork(
      SteamLink& link,
      scfa::online::SteamNetwork& network
    )
    {
      namespace steamapi = scfa::online::steamapi;
      (void)network.Attach(
        static_cast<steamapi::ISteamNetworkingSockets*>(link.Interface(steamapi::kNetworkingSocketsVersion)),
        static_cast<steamapi::ISteamNetworkingUtils*>(link.Interface(steamapi::kNetworkingUtilsVersion))
      );
    }

    /**
     * One try at the connection; the overlay with the first that works, while no device exists.
     */
    void TryConnect(
      SteamService& s,
      const bool loadOverlay
    )
    {
      s.retryAt = Clock::now() + kRetry;
      const std::optional<SteamClientFiles> files = FindSteam();
      SteamLink& link = Link(s);
      if (!files.has_value()) {
        return;
      }
      if (link.Connect(*files) != SteamLink::State::Connected) {
        return;
      }
      AttachNetwork(link, *s.network);
      if (loadOverlay && !s.overlayTried) {
        s.overlayTried = true;
        (void)link.LoadOverlay(*files);
      }
    }

    /**
     * A later try (no overlay then: the device exists), on its own thread; the frame goes on meanwhile.
     */
    void StartRetry(
      SteamService& s
    )
    {
      s.retryAt = Clock::now() + kRetry;
      const std::optional<SteamClientFiles> files = FindSteam();
      if (!files.has_value()) {
        return; // no Steam running: nothing that could wait
      }
      SteamLink& link = Link(s);
      if (link.GaveUpOn(*files)) {
        return;
      }
      s.retry = std::async(std::launch::async, [&link, network = s.network, files = *files] {
        if (link.Connect(files) == SteamLink::State::Connected) {
          AttachNetwork(link, *network);
        }
      });
    }

    /**
     * True while a retry still runs; a finished one is collected.
     */
    bool RetryRunning(
      SteamService& s
    )
    {
      if (!s.retry.valid()) {
        return false;
      }
      if (s.retry.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return true;
      }
      s.retry.get();
      return false;
    }

    /**
     * Waits for a running retry, before the link is changed from this thread.
     */
    void FinishRetry(
      SteamService& s
    )
    {
      if (s.retry.valid()) {
        s.retry.get();
      }
    }
  } // namespace

  void STEAM_Disable()
  {
    SteamService& s = Service();
    FinishRetry(s);
    if (s.link) {
      s.link->Disconnect();
    }
    s.disabled = true;
  }

  void STEAM_Start()
  {
    SteamService& s = Service();
    if (s.disabled) {
      return;
    }
    // Test runs, as the Discord status tells them (OnlineLauncher.cpp UpdateDiscord): an autotest, or a fixed token.
    const bool testRun =
      !Setting(SCFA_ENV("ONLINE_AUTOTEST")).empty() || !Setting(SCFA_ENV("ONLINE_ACCESS_TOKEN_FILE")).empty();
    const bool standIn = !Setting(SCFA_ENV("STEAM_CLIENT_LIBRARY")).empty();
    if (CFG_GetArgOption("/nosteam", 0, nullptr) || (testRun && !standIn)) {
      s.disabled = true;
      scfa::Logf("steam: left alone for this run");
      return;
    }
    if (!OptionOn("scfa_steam_status", true)) {
      scfa::Logf("steam: turned off in the options");
      return;
    }
    const bool overlay = OptionOn("scfa_steam_overlay", true);
    Link(s).PrepareEnvironment(overlay);
    TryConnect(s, overlay);
    if (s.link->GetState() != SteamLink::State::Connected) {
      scfa::Logf(
        "steam: not connected (%s); tried again every %d s",
        scfa::online::SteamStateName(s.link->GetState()),
        static_cast<int>(kRetry.count())
      );
    }
  }

  void STEAM_Frame()
  {
    SteamService& s = Service();
    if (s.disabled) {
      return;
    }
    const Clock::time_point now = Clock::now();
    if (now < s.checkAt) {
      return;
    }
    s.checkAt = now + std::chrono::seconds(1);
    if (RetryRunning(s)) {
      return;
    }

    if (!OptionOn("scfa_steam_status", true)) {
      if (s.link && s.link->GetState() == SteamLink::State::Connected) {
        scfa::Logf("steam: turned off in the options");
        s.link->Disconnect();
      }
      return;
    }
    SteamLink& link = Link(s);
    switch (link.GetState()) {
    case SteamLink::State::Connected:
      link.Poll();
      return;
    case SteamLink::State::NotOwned:
      return; // the account won't own it later in this run
    case SteamLink::State::Off:
      if (s.retryAt == Clock::time_point{}) {
        // Turned on after the start: the ids the start leaves out.
        link.PrepareEnvironment(false);
      }
      break;
    default:
      break;
    }
    if (now >= s.retryAt) {
      StartRetry(s); // the device exists: too late for the overlay
    }
  }

  std::shared_ptr<scfa::netlink::ISidePathSource> STEAM_Network()
  {
    if (net_Steam == 0) {
      return nullptr;
    }
    SteamService& s = Service();
    const std::lock_guard lock(s.networkMutex);
    return s.network;
  }

  std::string STEAM_NetworkState()
  {
    using scfa::online::SteamNetwork;
    std::shared_ptr<SteamNetwork> network;
    if (net_Steam != 0) {
      SteamService& s = Service();
      const std::lock_guard lock(s.networkMutex);
      network = s.network;
    }
    return scfa::online::SteamNetworkStateName(network ? network->GetState() : SteamNetwork::State::Off);
  }

  namespace
  {
    /**
     * The connected client's friends, for the main thread; null without one, or while a retry has the link.
     */
    scfa::online::steamapi::ISteamFriends* Friends()
    {
      SteamService& s = Service();
      if (s.disabled || !s.link || RetryRunning(s) || s.link->GetState() != SteamLink::State::Connected) {
        return nullptr;
      }
      return static_cast<scfa::online::steamapi::ISteamFriends*>(
        s.link->Interface(scfa::online::steamapi::kFriendsVersion)
      );
    }
  } // namespace

  bool STEAM_Connected()
  {
    return Friends() != nullptr;
  }

  std::optional<std::vector<scfa::online::SteamFriend>> STEAM_Friends()
  {
    auto* const friends = Friends();
    if (friends == nullptr) {
      return std::nullopt;
    }
    return scfa::online::OnlineSteamFriends(*friends, scfa::online::kForgedAllianceSteamAppId);
  }

  bool STEAM_InviteFriend(
    const std::uint64_t person,
    const std::string& text
  )
  {
    auto* const friends = Friends();
    return friends != nullptr && friends->InviteUserToGame(scfa::online::steamapi::SteamId(person), text.c_str());
  }

  void STEAM_ShowGame(
    const std::map<std::string, std::string>& values
  )
  {
    if (auto* const friends = Friends()) {
      Service().presence.Show(*friends, values);
    }
  }

  std::vector<SteamJoin> STEAM_TakeJoins()
  {
    std::vector<SteamJoin> joins;
    for (auto& [person, text] : std::exchange(Service().joins, {})) {
      auto* const friends = person != 0 ? Friends() : nullptr;
      const char* const name =
        friends != nullptr ? friends->GetFriendPersonaName(scfa::online::steamapi::SteamId(person)) : nullptr;
      joins.push_back({name != nullptr ? name : "", std::move(text)});
    }
    return joins;
  }

  void STEAM_Stop()
  {
    SteamService& s = Service();
    FinishRetry(s);
    if (s.link) {
      s.link->Disconnect();
    }
    s.disabled = true; // no reconnect from a frame after this
    s.link.reset();
    std::shared_ptr<scfa::online::SteamNetwork> network; // ends its thread, unless a link still holds it
    {
      const std::lock_guard lock(s.networkMutex);
      network = std::move(s.network);
    }
  }
} // namespace moho
