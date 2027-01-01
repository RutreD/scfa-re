// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/net/NetlinkPeers.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <memory>
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Logging.h"
#include "moho/app/NetworkTray.h"
#include "moho/app/SteamStatus.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/LauncherLink.h"
#include "moho/net/NetConVars.h"
#include "moho/net/NetGameChannel.h"
#include "moho/net/NetPeerTransport.h"
#include "netlink/EngineLinks.h"
#include "netlink/GameCounters.h"
#include "netlink/Json.h"
#include "netlink/Link.h"
#include "netlink/WebRtc.h"

namespace moho
{
  namespace
  {
    namespace nl = scfa::netlink;

    /**
     * Issue #799: the clock the game packets' round trips are timed with.
     */
    std::int64_t SteadyMicros()
    {
      return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
    }

    /**
     * Issue #322: the game protocol's counts on one link, for the network panel.
     * Sends count on the game's thread, arrivals on libjuice's.
     */
    struct PeerCounters
    {
      std::mutex mutex;
      nl::GameCounters counts;
    };

    /**
     * The game's datagrams to one peer go into its link.
     */
    struct LinkTransport final : INetPeerTransport
    {
      std::shared_ptr<nl::Link> link;
      std::shared_ptr<PeerCounters> counters;

      void SendDatagram(
        const void* data,
        const std::size_t size
      ) override
      {
        {
          std::lock_guard lock(counters->mutex);
          counters->counts.OnSent(static_cast<const unsigned char*>(data), size, SteadyMicros());
        }
        link->Send(data, size);
      }

      /**
       * Game channel (net_GameChannel): the link says whether both ends offered it.
       */
      [[nodiscard]] bool OffersGameChannel(
        scfa::remote::net::ChannelKeys& keys,
        bool& keyed
      ) const override
      {
        return link->GameChannelOffer(keys, keyed);
      }
    };

    struct EnginePeer
    {
      std::int64_t id = 0;
      std::string login;
      nl::EngineAddress address;
      std::shared_ptr<nl::Link> link;
      std::shared_ptr<PeerCounters> counters;
    };

    /**
     * Issue #322: the latest network log lines, for the network panel.
     */
    class NetLogLines final : public scfa::LogTarget
    {
    public:
      static constexpr std::size_t kKeep = 200; // the panel's log tab scrolls through them

      NetLogLines()
        : scfa::LogTarget(true)
      {}

      void OnMessage(
        scfa::LogSeverity,
        const fa::string& message,
        const fa::vector<fa::string>&,
        int
      ) override
      {
        const std::string_view text(message.c_str(), message.size());
        if (!text.starts_with("NETLINK:") && !text.starts_with("NET:")) {
          return;
        }
        std::lock_guard lock(mMutex);
        mLines.emplace_back(text);
        if (mLines.size() > kKeep) {
          mLines.pop_front();
        }
      }

      [[nodiscard]] std::vector<std::string> Lines()
      {
        std::lock_guard lock(mMutex);
        return {mLines.begin(), mLines.end()};
      }

    private:
      std::mutex mMutex;
      std::deque<std::string> mLines;
    };

    std::mutex gLogLinesMutex;
    NetLogLines* gLogLines = nullptr; // lives to the end of the process, as the log does

    class EngineLinks
    {
    public:
      ~EngineLinks()
      {
        Shutdown();
      }

      void SetLauncherLink(
        const std::weak_ptr<CLauncherLink>& gpgnet
      )
      {
        std::lock_guard lock(mMutex);
        mLauncherLink = gpgnet;
      }

      /**
       * Issue #274: native mode, the launcher talks to the game directly. Link
       * options come from the command line and the launcher's messages.
       */
      void StartNative(
        const std::weak_ptr<CLauncherLink>& gpgnet,
        const std::string& bindAddress,
        const bool forceRelay,
        const bool webrtc,
        const int redundancy,
        const bool encrypt
      )
      {
        std::lock_guard lock(mMutex);
        mNative = true;
        mLauncherLink = gpgnet;
        mBindAddress = bindAddress;
        mForceRelay = forceRelay;
        mWebRtc = webrtc;
        mRedundancy = redundancy;
        mEncrypt = encrypt;
        StartTickerLocked();
        NETTRAY_Start(); // issue #321
      }

      [[nodiscard]] std::optional<SNativeNetSetup> Setup()
      {
        std::lock_guard lock(mMutex);
        if (!mNative) {
          return std::nullopt;
        }
        return SNativeNetSetup{mIceServersText, mBindAddress, mForceRelay};
      }

      [[nodiscard]] bool IsNative()
      {
        std::lock_guard lock(mMutex);
        return mNative;
      }

      /**
       * Issue #322: what the network panel shows. Statistics are read with the
       * links' own locks, outside mMutex.
       */
      [[nodiscard]] SNetlinkSnapshot Snapshot()
      {
        SNetlinkSnapshot out;
        struct Entry
        {
          std::int64_t id;
          std::string login;
          std::shared_ptr<nl::Link> link;
          std::shared_ptr<PeerCounters> counters;
          nl::EngineAddress address;
        };
        std::vector<Entry> entries;
        {
          std::lock_guard lock(mMutex);
          out.mode = mNative ? "native" : "";
          out.forceRelay = mForceRelay;
          out.steamGame = mSteamGame;
          for (const nl::IceServer& s : mIceServers) {
            (s.kind == nl::IceServer::Kind::Turn ? out.turnServers : out.stunServers).push_back(nl::IceServerName(s));
          }
          for (const auto& [id, peer] : mPeers) {
            entries.push_back({id, peer->login, peer->link, peer->counters, peer->address});
          }
        }
        for (const Entry& e : entries) {
          const nl::LinkStats stats = e.link->GetStats();
          SNetlinkPeerInfo info;
          info.id = e.id;
          info.login = e.login;
          info.state = nl::LinkStateName(e.link->GetState());
          info.connected = e.link->IsConnected();
          info.onSteam = stats.onSteam;
          info.steamRelayed = stats.steamRelayed;
          if (info.onSteam) {
            info.state = nl::LinkStateName(nl::LinkState::Connected); // whatever the spare link does
          }
          info.localType = stats.localType;
          info.remoteType = stats.remoteType;
          // The offerer's echo, else the lane's own RTT (the answerer sends no echo), else the game channel's, else the
          // game packets' own (issue #799: an answerer off the lane had none).
          info.rttMs = stats.lastRttMs >= 0 ? stats.lastRttMs : stats.onLane ? stats.laneRttMs : -1;
          if (info.rttMs < 0 && stats.gameChannel) {
            info.rttMs = NET_GameChannelRoundTripMs(e.address.addrHost, e.address.portHost);
          }
          info.onLane = stats.onLane;
          info.laneEncrypted = stats.laneEncrypted;
          info.gameChannel = stats.gameChannel;
          info.gameChannelEncrypted = stats.gameChannelEncrypted;
          info.attempts = stats.attempts;
          info.choice = stats.choice;
          {
            std::lock_guard lock(e.counters->mutex);
            const nl::GameCounters& c = e.counters->counts;
            info.sent = c.sent;
            info.resends = c.dataResends;
            info.copies = c.dataCopies;
            info.received = c.received;
            info.lost = c.lost;
            info.lossPercent = c.LossPercent();
            if (info.rttMs < 0) {
              info.rttMs = c.RoundTripMs();
            }
          }
          out.peers.push_back(std::move(info));
        }
        return out;
      }

      bool Reconnect(
        const std::int64_t id,
        const nl::PathChoice* choice
      )
      {
        const std::shared_ptr<nl::Link> link = Find(id);
        if (!link) {
          return false;
        }
        scfa::Logf(
          "NETLINK: peer %lld reconnect asked%s%s",
          static_cast<long long>(id),
          choice ? ", path " : "",
          choice ? nl::PathChoiceText(*choice).c_str() : ""
        );
        link->Reconnect(choice ? std::optional<nl::PathChoice>(*choice) : std::nullopt);
        return true;
      }

      void HostOnSteam(
        const bool steam
      )
      {
        std::lock_guard lock(mMutex);
        mHostOnSteam = steam;
      }

      /**
       * A new game session begins: over Steam when this player hosts it so. A joiner learns it from the host's link.
       */
      void BeginGame(
        const bool hosting,
        const std::int64_t host = 0
      )
      {
        const bool always = net_Steam >= 2 || CFG_GetArgOption("/steamlinks", 0u, nullptr);
        std::lock_guard lock(mMutex);
        mSteamGame = net_Steam != 0 && (always || (hosting && mHostOnSteam));
        mHostOnSteam = false; // for this game only: the next may be a matchmaker's
        mHostId = host;
        if (mSteamGame) {
          scfa::Logf("NETLINK: this game runs over Steam where both players have it");
        }
      }

      /**
       * A peer's game runs over Steam: so do this player's links to the others.
       */
      void OnSteamGame()
      {
        std::vector<std::shared_ptr<nl::Link>> links;
        {
          std::lock_guard lock(mMutex);
          mSteamGame = true;
          for (const auto& [id, peer] : mPeers) {
            links.push_back(peer->link);
          }
        }
        for (const std::shared_ptr<nl::Link>& link : links) {
          link->WantSteam();
        }
      }

      /**
       * The launcher's IceServers: a list of {urls, username, credential}, or
       * the API's session object holding one under "servers" or "iceServers".
       */
      void SetIceServers(
        const std::string& json
      )
      {
        const std::expected<nl::JsonValue, std::string> parsed = nl::ParseJson(json);
        if (!parsed) {
          scfa::Logf("NETLINK: bad IceServers (%s)", parsed.error().c_str());
          return;
        }
        const nl::JsonValue* const list = nl::IceServerList(*parsed);
        if (list == nullptr) {
          scfa::Logf("NETLINK: IceServers holds no server list");
          return;
        }
        std::lock_guard lock(mMutex);
        mIceServers = nl::ParseIceServers(*list);
        mIceServersText = json;
        scfa::Logf("NETLINK: %d ICE server addresses for new links", static_cast<int>(mIceServers.size()));
      }

      void RemoveAll()
      {
        std::vector<std::int64_t> ids;
        {
          std::lock_guard lock(mMutex);
          for (const auto& [id, peer] : mPeers) {
            ids.push_back(id);
          }
          mGameEnded = false;
        }
        for (const std::int64_t id : ids) {
          RemovePeer(id);
        }
      }

      void AddPeer(
        const std::int64_t id,
        const std::string& login,
        const bool offerer,
        const bool comingBack = false
      )
      {
        RemovePeer(id);
        nl::LinkOptions options;
        {
          std::lock_guard lock(mMutex);
          options.localId = NETLINK_LocalId();
          options.iceServers = mIceServers;
          options.forceRelay = mForceRelay;
          options.bindAddress = mBindAddress;
          options.duplicateGapMs = mDuplicateGapMs;
          options.webrtc = mWebRtc;
          options.redundancy = mRedundancy;
          options.encrypt = mEncrypt;
          options.testDropPercent = mTestDropPercent;
          // Game channel: only where this game ends the link itself (native mode), read per link.
          options.gameChannel = mNative && net_GameChannel != 0;
          options.consentFromRequests = mNative && net_NativeNetConsent != 0;
          options.aliveFromData = mNative && net_NativeNetAlive != 0;
          options.steamWanted = mSteamGame;
          // A host coming back told every player its Steam account before, so it takes the game's mode from any of
          // them.
          options.steamFromPeer = id == mHostId || (comingBack && mHostId == 0);
        }
        options.steam = STEAM_Network();
        options.remoteId = id;
        options.offerer = offerer;
        options.ufragPrefix = nl::kOurUfragPrefix;

        const nl::EngineAddress address = nl::EngineAddressFor(id);
        nl::LinkCallbacks cb;
        cb.onSignal = [this, id](const nl::CandidatesMessage& m) {
          SNetCommandArg remote(static_cast<std::int32_t>(id));
          SNetCommandArg text(fa::string(nl::ToJson(m).c_str()));
          Write(nl::kCmdNativeIceMsg, &remote, &text);
        };
        cb.onSignalText = [this, id](const std::string& text) {
          SNetCommandArg remote(static_cast<std::int32_t>(id));
          SNetCommandArg body(fa::string(text.c_str()));
          Write(nl::kCmdNativeIceMsg, &remote, &body);
        };
        // The placer netlink calls once on each libjuice/libdatachannel thread (netlink/ThreadPlacer.h).
        cb.placeThisThread = [] {
          PlaceNetworkThread();
        };
        cb.onSteamGame = [this] {
          OnSteamGame();
        };
        cb.onState = [this, id](const nl::LinkState) {
          ReportState(id);
        };
        cb.onConnected = [this, id](const bool) {
          ReportState(id);
        };
        auto counters = std::make_shared<PeerCounters>();
        // libjuice's thread: to the connector that talks to this address.
        cb.onData = [address, counters](const std::uint8_t* data, const std::size_t size) {
          {
            std::lock_guard lock(counters->mutex);
            counters->counts.OnReceived(data, size, SteadyMicros());
          }
          NET_DeliverFromPeerTransport(nullptr, address.addrHost, address.portHost, data, size);
        };
        const std::string prefix = "NETLINK: peer " + login + "(" + std::to_string(id) + "): ";
        cb.onLog = [prefix](const std::string& text) {
          scfa::Logf("%s%s", prefix.c_str(), text.c_str());
        };

        auto peer = std::make_unique<EnginePeer>();
        peer->id = id;
        peer->login = login;
        peer->address = address;
        peer->link = std::make_shared<nl::Link>(options, std::move(cb));
        peer->counters = counters;
        auto transport = std::make_shared<LinkTransport>();
        transport->link = peer->link;
        transport->counters = counters;
        NET_SetPeerTransport(nullptr, address.addrHost, address.portHost, std::move(transport));
        scfa::Logf(
          "NETLINK: peer %s(%lld) %s at %s",
          login.c_str(),
          static_cast<long long>(id),
          offerer ? "offerer" : "answerer",
          nl::EngineAddressText(id).c_str()
        );

        std::shared_ptr<nl::Link> link = peer->link;
        {
          std::lock_guard lock(mMutex);
          if (mGameEnded) {
            link->SetGameEnded();
          }
          mPeers[id] = std::move(peer);
          StartTickerLocked();
        }
        link->Start();
      }

      void OnIceMsg(
        const std::int64_t id,
        const std::string& json
      )
      {
        std::shared_ptr<nl::Link> link = Find(id);
        if (!link) {
          scfa::Logf("NETLINK: ICE message for unknown peer %lld", static_cast<long long>(id));
          return;
        }
        if (const std::optional<nl::SteamSignal> steam = nl::SteamSignalFromJson(json)) {
          link->OnSteamSignal(*steam);
          return;
        }
        if (nl::IsWebRtcSignal(json)) {
          link->OnSignalText(json); // issue #239
          return;
        }
        const std::expected<nl::CandidatesMessage, std::string> m = nl::CandidatesMessageFromJson(json);
        if (!m) {
          scfa::Logf("NETLINK: bad ICE message from peer %lld (%s)", static_cast<long long>(id), m.error().c_str());
          return;
        }
        link->OnSignal(*m);
      }

      void RemovePeer(
        const std::int64_t id
      )
      {
        std::unique_ptr<EnginePeer> peer;
        {
          std::lock_guard lock(mMutex);
          const auto it = mPeers.find(id);
          if (it == mPeers.end()) {
            return;
          }
          peer = std::move(it->second);
          mPeers.erase(it);
        }
        NET_SetPeerTransport(nullptr, peer->address.addrHost, peer->address.portHost, nullptr);
        peer->link->Close();
        scfa::Logf("NETLINK: peer %s(%lld) closed", peer->login.c_str(), static_cast<long long>(id));
      }

      void SetGameEnded()
      {
        std::lock_guard lock(mMutex);
        mGameEnded = true;
        for (auto& [id, peer] : mPeers) {
          peer->link->SetGameEnded();
        }
      }

      void Shutdown()
      {
        std::vector<std::int64_t> ids;
        {
          std::lock_guard lock(mMutex);
          for (const auto& [id, peer] : mPeers) {
            ids.push_back(id);
          }
          mStop = true;
        }
        for (const std::int64_t id : ids) {
          RemovePeer(id);
        }
        mWake.notify_all();
        if (mTicker.joinable()) {
          mTicker.join();
        }
        std::lock_guard lock(mMutex);
        mStop = false;
        mGameEnded = false;
        mNative = false;
      }

    private:
      std::shared_ptr<nl::Link> Find(
        const std::int64_t id
      )
      {
        std::lock_guard lock(mMutex);
        const auto it = mPeers.find(id);
        return it == mPeers.end() ? nullptr : it->second->link;
      }

      void ReportState(
        const std::int64_t id
      )
      {
        std::shared_ptr<nl::Link> link = Find(id);
        if (!link) {
          return;
        }
        // The lobby server has no message for it; the log keeps it.
        scfa::Logf(
          "NETLINK: peer %lld %s%s%s",
          static_cast<long long>(id),
          nl::LinkStateName(link->GetState()),
          link->IsConnected() ? ", connected" : "",
          link->GetStats().onSteam ? " over Steam" : ""
        );
      }

      void Write(
        const char* name,
        const SNetCommandArg* a,
        const SNetCommandArg* b
      )
      {
        std::shared_ptr<CLauncherLink> gpgnet = GpgNet();
        if (!gpgnet) {
          return;
        }
        try {
          gpgnet->WriteCommandWith2Args(name, a, b);
        } catch (const std::exception& ex) {
          scfa::Logf("NETLINK: %s not sent: %s", name, ex.what());
        }
      }

      std::shared_ptr<CLauncherLink> GpgNet()
      {
        std::lock_guard lock(mMutex);
        return mLauncherLink.lock();
      }

      /**
       * mMutex held.
       */
      void StartTickerLocked()
      {
        if (mTicker.joinable()) {
          return;
        }
        mTicker = std::thread([this] {
          TickLoop();
        });
      }

      /**
       * Link timers, restarts and every callback but onData run here.
       */
      void TickLoop()
      {
        PlaceNetworkThread();
        std::unique_lock lock(mMutex);
        while (!mStop) {
          std::vector<std::shared_ptr<nl::Link>> links;
          for (const auto& [id, peer] : mPeers) {
            links.push_back(peer->link);
          }
          lock.unlock();
          for (const std::shared_ptr<nl::Link>& link : links) {
            link->Tick();
          }
          lock.lock();
          mWake.wait_for(lock, std::chrono::milliseconds(50), [this] {
            return mStop;
          });
        }
      }

      std::mutex mMutex;
      std::condition_variable mWake;
      std::thread mTicker;
      bool mStop = false;
      std::weak_ptr<CLauncherLink> mLauncherLink;
      std::vector<nl::IceServer> mIceServers;
      std::string mIceServersText; // as the launcher sent them
      bool mForceRelay = false;
      std::string mBindAddress;
      int mDuplicateGapMs = -1;
      bool mWebRtc = false;
      int mRedundancy = 0;
      bool mEncrypt = false;
      int mTestDropPercent = 0;
      bool mGameEnded = false;
      bool mNative = false;
      bool mHostOnSteam = false; // the next game this player hosts
      bool mSteamGame = false;   // the current game
      std::int64_t mHostId = 0;  // who hosts it, when another player does
      std::map<std::int64_t, std::unique_ptr<EnginePeer>> mPeers;
    };

    /**
     * net_LogTraffic: what actually goes to ICE, with the lane's copies.
     */
    void LogLinkTraffic(
      const int beat
    )
    {
      const scfa::netlink::WireTotals wire = scfa::netlink::GetWireTotals();
      scfa::Logf(
        "NET: links at beat %d: %llu packets, %llu bytes",
        beat,
        static_cast<unsigned long long>(wire.packets),
        static_cast<unsigned long long>(wire.bytes)
      );
    }

    EngineLinks& Links()
    {
      gNetLinkTrafficLog = LogLinkTraffic;
      // Stopped before the end by `NETLINK_Shutdown`.
      static EngineLinks links;
      return links;
    }

    std::int64_t IntArg(
      const SNetCommandArg& arg
    )
    {
      if (arg.mType != SNetCommandArg::NETARG_Num) {
        throw std::runtime_error("expected an integer argument");
      }
      return arg.mNum;
    }

    std::string StrArg(
      const SNetCommandArg& arg
    )
    {
      if (arg.mType != SNetCommandArg::NETARG_String) {
        throw std::runtime_error("expected a string argument");
      }
      return std::string(arg.mStr.c_str(), arg.mStr.size());
    }
  } // namespace

  void NETLINK_Shutdown()
  {
    NETTRAY_Stop(); // issue #321: the icon goes with the game's links
    Links().Shutdown();
  }

  void NETLINK_EndLibrary()
  {
    scfa::netlink::EndWebRtcLibrary();
  }

  bool NETLINK_ReconnectPeer(
    const std::int64_t id,
    const scfa::netlink::PathChoice* const choice
  )
  {
    return Links().Reconnect(id, choice);
  }

  SNetlinkSnapshot NETLINK_GetSnapshot()
  {
    SNetlinkSnapshot out = Links().Snapshot();
    out.adapterLinks = out.mode.empty() && LAUNCHLINK_Active();
    std::lock_guard lock(gLogLinesMutex);
    if (gLogLines != nullptr) {
      out.log = gLogLines->Lines();
    }
    return out;
  }

  void NETLINK_KeepLogLines()
  {
    std::lock_guard lock(gLogLinesMutex);
    if (gLogLines == nullptr) {
      gLogLines = new NetLogLines(); // never deleted: the log may write to it until exit
    }
  }

  void NETLINK_HostOnSteam(
    const bool steam
  )
  {
    Links().HostOnSteam(steam);
  }

  std::optional<SNativeNetSetup> NATIVENET_GetSetup()
  {
    return Links().Setup();
  }

  void NATIVENET_Start()
  {
    if (!NATIVENET_Enabled()) {
      return;
    }
    // Ours, for test hosts and players who pin an interface: the address ICE
    // host candidates bind to (empty: every interface).
    std::string bindAddress;
    fa::vector<fa::string> bindArgs;
    if (CFG_GetArgOption("/nativenetbind", 1u, &bindArgs) && !bindArgs.empty()) {
      bindAddress.assign(bindArgs[0].c_str(), bindArgs[0].size());
    }
    // The client's "force relay" setting: only TURN-relayed candidates.
    const bool forceRelay = CFG_GetArgOption("/nativenetrelay", 0u, nullptr);
    std::weak_ptr<CLauncherLink> weak;
    weak = LAUNCHLINK_GetPtr();
    NETLINK_KeepLogLines(); // issue #322: the panel's log lines
    const bool encrypt = net_NativeNetEncrypt != 0;
    Links().StartNative(weak, bindAddress, forceRelay, net_NativeNetWebRtc != 0, net_NativeNetRedundancy, encrypt);
    scfa::Logf(
      "NETLINK: native mode, the game links every peer itself%s%s%s, redundancy %d%s",
      forceRelay ? ", relay only" : "",
      bindAddress.empty() ? "" : ", bound to ",
      bindAddress.c_str(),
      static_cast<int>(net_NativeNetRedundancy),
      encrypt && net_NativeNetRedundancy > 0 ? ", lane encrypted with peers that offer it" : ""
    );
  }

  bool NATIVENET_HandleCommand(
    const fa::string& name,
    fa::vector<SNetCommandArg>& args
  )
  {
    namespace nl = scfa::netlink;
    if (!Links().IsNative()) {
      return false;
    }
    // Issue #275: a game coming back has no lobby. These messages only set up its links. Read each time: a match
    // the in-game launcher starts has its own switches (CFG_SetLaunchArgs).
    const bool comingBack = CFG_GetArgOption("/rejoin", 0u, nullptr);
    const auto command = name.view();
    const auto isString = [&](const std::size_t i) {
      return args.size() > i && args[i].mType == SNetCommandArg::NETARG_String;
    };
    const auto isNumber = [&](const std::size_t i) {
      return args.size() > i && args[i].mType == SNetCommandArg::NETARG_Num;
    };
    // The shipped form with the peer's engine address, for PullTask's handler.
    const auto toShipped = [&](const std::int64_t id, const std::string& login) {
      fa::vector<SNetCommandArg> shipped;
      shipped.push_back(SNetCommandArg(fa::string(nl::EngineAddressText(id).c_str())));
      shipped.push_back(SNetCommandArg(fa::string(login.c_str())));
      shipped.push_back(SNetCommandArg(static_cast<std::int32_t>(id)));
      args = shipped;
    };

    if (command == nl::kCmdIceServers && isString(0)) {
      Links().SetIceServers(StrArg(args[0]));
      return true;
    }
    if (command == nl::kCmdNativeIceMsg && args.size() == 2 && isNumber(0) && isString(1)) {
      Links().OnIceMsg(IntArg(args[0]), StrArg(args[1]));
      return true;
    }
    if (command == "CreateLobby" && isNumber(3)) {
      NETLINK_SetLocalId(IntArg(args[3]));
      if (comingBack) {
        Links().BeginGame(false); // whoever hosts: a host coming back gets no HostGame
      }
      return comingBack;
    }
    if (command == "HostGame") {
      Links().RemoveAll(); // a new game session, as the adapter's createGameSession
      Links().BeginGame(true);
      return comingBack;
    }
    // The lobby server's JoinGame [login, id]: link to the host as answerer.
    if (command == "JoinGame" && args.size() == 2 && isString(0) && isNumber(1)) {
      Links().RemoveAll();
      const std::int64_t id = IntArg(args[1]);
      Links().BeginGame(false, id);
      const std::string login = StrArg(args[0]);
      Links().AddPeer(id, login, false);
      toShipped(id, login);
      return comingBack;
    }
    // ConnectToPeer [login, id, offer]: the shipped form has a string second.
    if (command == "ConnectToPeer" && args.size() == 3 && isString(0) && isNumber(1) && isNumber(2)) {
      const std::int64_t id = IntArg(args[1]);
      const std::string login = StrArg(args[0]);
      Links().AddPeer(id, login, IntArg(args[2]) != 0, comingBack);
      toShipped(id, login);
      return comingBack;
    }
    if (command == "DisconnectFromPeer" && isNumber(0)) {
      Links().RemovePeer(IntArg(args[0]));
      return comingBack;
    }
    if (command.starts_with("Netlink")) {
      scfa::Logf("NETLINK: %s ignored in native mode", name.c_str());
      return true;
    }
    return false;
  }

  void NATIVENET_OnGameMessage(
    const char* const name
  )
  {
    if (name != nullptr && std::string_view(name) == "GameEnded" && Links().IsNative()) {
      Links().SetGameEnded();
    }
  }
} // namespace moho
