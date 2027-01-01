// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/LiveLockstep.h"
#include "headless/GameWindow.h"
#include "platform/EnvNames.h"
#include "platform/ProgramWatch.h"
#include "moho/core/ThreadPlacement.h"

#include <print>

// The setup holds a unique_ptr to it, destroyed in both builds (with and without SCFA_HEADLESS_LIVE).
#include "moho/sim/WldSessionInfo.h"
#include "platform/NumberText.h"

#if SCFA_HEADLESS_LIVE

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "headless/FirstBeatWait.h"
#include "headless/ReplayLuaState.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/ai/EAiTargetType.h"
#include "moho/audio/CSimSoundManager.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/containers/BVSet.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/CNetUDPConnector.h"
#include "moho/net/CRejoinFeed.h"
#include "moho/net/Common.h"
#include "moho/net/INetConnector.h"
#include "moho/net/LaunchInfoBuilder.h"
#include "moho/net/NetConVars.h"
#include "moho/net/NetPeerTransport.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimStateVote.h"
#include "moho/net/INetConnection.h"
#include "netlink/EngineLinks.h"
#include "netlink/Json.h"
#include "netlink/Link.h"
#include "netlink/Signal.h"
#include "netlink/WebRtc.h"
#include "remote/CarriedSeat.h"
#include "remote/ContentCheck.h"
#include "remote/FrameBuilder.h"
#include "remote/net/CarryTunnel.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "remote/net/UdpSocket.h"
#include "server/ServerNet.h"
#include "server/ServerViews.h"

#include <juice/juice.h>

namespace scfa::headless
{
  namespace
  {
    namespace nl = scfa::netlink;
    using Clock = std::chrono::steady_clock;

    /**
     * Issue #720: a player inside the game says its lines in the game's log, a program's go to its output.
     */
    std::atomic<bool> sSaysInLog{false};

    template <class... Args>
    void Say(
      const std::format_string<Args...> text,
      Args&&... args
    )
    {
      LIVE_Say(std::format(text, std::forward<Args>(args)...));
    }

    struct SHuman
    {
      std::int32_t uid = 0;
      std::string name;
    };

    /**
     * The game's datagrams to one peer go into its link (as moho/net/NetlinkPeers.cpp does it).
     */
    struct SLinkTransport final : moho::INetPeerTransport
    {
      std::shared_ptr<nl::Link> link;

      void SendDatagram(
        const void* data,
        const std::size_t size
      ) override
      {
        link->Send(data, size);
      }

      [[nodiscard]] bool OffersGameChannel(
        scfa::remote::net::ChannelKeys& keys,
        bool& keyed
      ) const override
      {
        return link->GameChannelOffer(keys, keyed);
      }
    };

    /**
     * Issue #720: the game's datagrams to one peer go to this PC's game, which carries them over its lobby's links.
     */
    struct STunnelTransport final : moho::INetPeerTransport
    {
      std::shared_ptr<scfa::remote::net::CUdpSocket> socket; // the game port's thread may outlast the player's data
      scfa::remote::net::SEndpoint game;
      std::int32_t uid = 0;
      std::shared_ptr<nl::Link> own; // --live-own-links: taken instead while it is up

      void SendDatagram(
        const void* data,
        const std::size_t size
      ) override
      {
        using namespace scfa::remote::net;
        if (own && own->IsConnected() && own->Send(data, size)) {
          return;
        }
        if (size > kCarryTunnelMost) {
          return;
        }
        std::array<std::uint8_t, kCarryTunnelHead + kCarryTunnelMost> out;
        std::memcpy(out.data(), &uid, kCarryTunnelHead);
        std::memcpy(out.data() + kCarryTunnelHead, data, size);
        (void)socket->SendTo(out.data(), kCarryTunnelHead + size, game);
      }
    };

    struct SPeer
    {
      std::int32_t uid = 0;
      std::string name;
      nl::EngineAddress address;
      std::shared_ptr<nl::Link> link;
      std::atomic<bool> connected{false};
      std::atomic<bool> tunnelled{false}; // this PC's game reaches it too, over the lobby's links
      bool onOwnLink = false;             // what the log said last of a tunnelled one
      bool unanswered = false;            // the link's thread gave up on its own link to a tunnelled one
      double connectedAfter = -1.0;       // seconds from the start of linking
      double downSince = -1.0;            // seconds of play when the link was first seen down; -1: it is up
      bool ejected = false;
      std::uint32_t outgoing = 0; // signal files written to it

      [[nodiscard]] bool Reached() const noexcept
      {
        return connected.load() || tunnelled.load();
      }
    };

    /**
     * One entry of the order schedule: at `at` seconds of play, `count` orders at once.
     */
    struct SScheduled
    {
      double at = 0.0;
      int count = 0;
    };

    struct SOrder
    {
      std::uint32_t seq = 0;
      double givenAt = 0.0; // seconds of play
      int givenBeat = -1;   // the beat shown when it was given
      int issueBeat = -1;   // the beat it was put in (`ISTIDriver::IssueCommand`)
      double shownAt = -1.0;
      int shownBeat = -1;
      int burst = 0; // orders given at the same moment
    };

    struct SUnit
    {
      float x = 0.0f;
      float z = 0.0f;
      bool placed = false;
    };

    /**
     * A player whose game doesn't simulate (issue #719). No process plays it here: the simulating player that
     * carries it gives its orders, and when that player leaves, the first simulating player still in the game does.
     */
    struct SCarried
    {
      std::int32_t uid = 0;
      std::int32_t hostUid = 0;
      std::string name;
      int hostClient = -1; // the client index of the simulating player that carries it now
      int seat = -1;       // the client seat kept for it, should it simulate later (issue #725)
      std::uint32_t source = 0;
      int army = -1;
      std::map<std::uint32_t, SUnit> units;
      std::uint32_t unitCursor = 0;
      std::uint32_t nextCommand = 1;
      std::size_t nextScheduled = 0;
      std::uint64_t ordersGiven = 0;   // by this process
      std::uint64_t ordersSkipped = 0; // due with no unit to order
      int takenOverAtBeat = -1;        // the beat shown when this process became its host; -1: never, or from the start
      double movedCarriedHere = 0.0;   // world units its units moved while this process carried it
      bool left = false;               // this process ended its source (--live-carried-leave)
      double lastLinkAt = 0.0;         // seconds of play when this process, serving it, last had a link to it
      // Issue #721, connections to this process (`SSeatState::sessions`): the last it played over from this process's
      // views; the one its count of orders is awaited for; the last it was told the count over.
      std::uint32_t playedSession = 0;
      std::uint32_t settlingSession = 0;
      std::uint32_t toldSession = 0;
      std::optional<moho::CClientManagerImpl::SOrdersSettling> settling;
      double elsewhereAt = -1.0; // issue #721: since when the game's stream has it elsewhere while it plays here
    };

    /**
     * Issue #723 (`--live-keep-ejected`): a simulating player other than this one. When it is ejected it keeps its
     * army and becomes a carried player; until then nothing is built or sent for it.
     */
    struct SStandby
    {
      SCarried player;
      std::atomic<bool> awake{false}; // the sim's thread: its army's views are built
      bool adopted = false;           // it is in `SLive::carried`
    };

    /**
     * Issue #720: the carried players' network and views on this player. The seats outlive the network's thread and
     * the views, which call them.
     */
    struct SHosting
    {
      /**
       * Issue #717: the driver is made and outlives the network, so the network's thread may ask it for beats.
       */
      std::atomic<bool> driverMade{false};
      std::vector<std::unique_ptr<remote::CCarriedSeat>> seats;
      std::unique_ptr<remote::COwnSeat> ownSeat; // --live-own-seat: this player's own game window
      std::size_t carried = 0; // the match's carried players among `seats`; the rest simulate and may become carried
      std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
      bool waitSaid = false;
      std::unique_ptr<server::CServerNet> net;
      std::unique_ptr<server::CServerViews> views;
      std::size_t expected = 0;                                // the players the match gives this player
      int speedLimit = moho::CSimDriver::kNoCarriedSpeedLimit; // the lowest a carried player here reported
      bool poseCheck = false;
      int shownSimRate = 0; // the game's speed as last printed
    };

    struct SLive
    {
      SLiveOptions options;
      std::map<std::int32_t, std::string> tokens; // the match's `MatchTokens`
      bool fogOfWar = true;
      std::vector<std::uint8_t> launchMessage; // the match's configuration, as a server sends it to a player's game
      std::unique_ptr<SHosting> hosting;
      std::unique_ptr<CGameWindow> window; // --live-window
      moho::CClientManagerImpl* manager = nullptr;
      /**
       * Until the session has it: a setup that fails drops it with this.
       */
      std::unique_ptr<moho::CClientManagerImpl> unusedManager;
      /**
       * Issue #720, inside the game: this player's game port, which its peers' transports belong to; null in a program
       * of its own, whose transports serve any port.
       */
      moho::CNetUDPConnector* port = nullptr;
      bool portUnused = false; // no client manager has it yet
      bool finished = false;
      int clientIndex = -1;   // this player's
      bool takesSeat = false; // issue #725: this player was carried and takes the seat kept for it
      std::vector<SCarried> carried;
      std::deque<SStandby> standby;
      std::vector<SScheduled> carriedSchedule;
      std::vector<std::unique_ptr<SPeer>> peers;
      Clock::time_point linkStart{};
      std::atomic<bool> tickerStop{false};
      std::thread ticker;
      std::shared_ptr<scfa::remote::net::CUdpSocket> tunnelSocket; // --live-tunnel: to this PC's game
      std::thread tunnelReader;
      std::set<std::string> signalsRead;
      std::mutex signalMutex;

      int army = -1;
      std::uint32_t source = 0;
      std::string name;
      std::vector<SScheduled> schedule;
      std::size_t nextScheduled = 0;
      std::map<std::uint32_t, SUnit> units; // this army's units, by entity id
      std::uint32_t unitCursor = 0;
      std::uint32_t nextCommand = 1;
      std::vector<SOrder> orders;
      std::size_t firstUnshown = 0;
      std::uint64_t ordersSkipped = 0; // due with no unit to order

      bool playing = false;
      Clock::time_point playStart{};
      int shownBeat = -1;
      bool done = false;
      /**
       * Issue #723: the simulating players' command sources with their uids, this player's first.
       */
      std::vector<std::pair<std::int32_t, std::int32_t>> voters;
      bool outvoted = false;
      std::FILE* beatLog = nullptr;
      std::FILE* linkLog = nullptr;
      double nextLinkLog = 0.0;
    };

    /**
     * Stopped before the end by `EndProcess` (HeadlessMain.cpp), after which nothing is destroyed.
     */
    std::unique_ptr<SLive> sLive;

    [[nodiscard]] double SecondsSince(
      const Clock::time_point start
    )
    {
      return std::chrono::duration<double>(Clock::now() - start).count();
    }

    [[nodiscard]] std::expected<std::string, std::string> ReadText(
      const std::string& path
    )
    {
      std::ifstream file(path, std::ios::binary);
      if (!file) {
        return std::unexpected("unreadable: " + path);
      }
      std::stringstream text;
      text << file.rdbuf();
      return text.str();
    }

    /**
     * A message for `to` from this player: written whole under a temporary name, then renamed, so a reader never
     * sees half of one.
     */
    void WriteSignal(
      SLive& live,
      SPeer& peer,
      const std::string& json
    )
    {
      std::lock_guard lock(live.signalMutex);
      const std::string base = live.options.signalDir + "/sig-" + std::to_string(live.options.uid) + "-" +
        std::to_string(peer.uid) + "-" + std::to_string(peer.outgoing++);
      {
        std::ofstream file(base + ".tmp", std::ios::binary | std::ios::trunc);
        file << json;
        file.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
        if (!file) {
          std::error_code ignored;
          std::filesystem::remove(base + ".tmp", ignored);
          return;
        }
      }
      std::error_code ignored;
      std::filesystem::rename(base + ".tmp", base + ".json", ignored);
    }

    void ReadSignals(
      SLive& live
    )
    {
      const std::string suffix = "-" + std::to_string(live.options.uid) + "-";
      std::error_code error;
      std::vector<std::filesystem::path> fresh;
      for (const auto& entry : std::filesystem::directory_iterator(live.options.signalDir, error)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("sig-") || !name.ends_with(".json")) {
          continue;
        }
        // sig-<from>-<to>-<n>.json
        const std::size_t fromEnd = name.find('-', 4);
        if (fromEnd == std::string::npos || name.compare(fromEnd, suffix.size(), suffix) != 0) {
          continue;
        }
        if (live.signalsRead.insert(name).second) {
          fresh.push_back(entry.path());
        }
      }
      // In the order they were written, per sender.
      std::sort(fresh.begin(), fresh.end(), [](const auto& a, const auto& b) {
        const std::string x = a.filename().string();
        const std::string y = b.filename().string();
        const std::size_t xn = x.rfind('-');
        const std::size_t yn = y.rfind('-');
        const std::string xs = x.substr(0, xn);
        const std::string ys = y.substr(0, yn);
        if (xs != ys) {
          return xs < ys;
        }
        return platform::ReadInt(x.c_str() + xn + 1) < platform::ReadInt(y.c_str() + yn + 1);
      });
      for (const auto& path : fresh) {
        const std::string name = path.filename().string();
        const std::int32_t from = platform::ReadInt(name.c_str() + 4);
        auto text = ReadText(path.string());
        if (!text) {
          continue;
        }
        for (const auto& peer : live.peers) {
          if (peer->uid != from || !peer->link) {
            continue;
          }
          if (nl::IsWebRtcSignal(*text)) {
            peer->link->OnSignalText(*text);
          } else if (auto message = nl::CandidatesMessageFromJson(*text); message) {
            peer->link->OnSignal(*message);
          } else {
            scfa::Logf("LIVE: bad signal %s (%s)", name.c_str(), message.error().c_str());
          }
        }
      }
    }

    /**
     * `--live-tunnel`: what the other simulating players' programs sent, as this PC's game hands it over.
     */
    void TunnelLoop(
      SLive* const live
    )
    {
      using namespace scfa::remote::net;
      std::array<std::uint8_t, kCarryTunnelHead + kCarryTunnelMost> in;
      SEndpoint from;
      moho::PlaceNetworkThread();
      while (!live->tickerStop.load()) {
        live->tunnelSocket->Wait(50);
        for (;;) {
          const int size = live->tunnelSocket->ReceiveFrom(in.data(), in.size(), from);
          if (size < 0) {
            break;
          }
          if (static_cast<std::size_t>(size) <= kCarryTunnelHead) {
            continue;
          }
          std::int32_t uid = 0;
          std::memcpy(&uid, in.data(), kCarryTunnelHead);
          for (const auto& peer : live->peers) {
            if (peer->uid == uid) {
              moho::NET_DeliverFromPeerTransport(
                live->port,
                peer->address.addrHost,
                peer->address.portHost,
                in.data() + kCarryTunnelHead,
                static_cast<std::size_t>(size) - kCarryTunnelHead
              );
            }
          }
        }
      }
    }

    void TickerLoop(
      SLive* const live
    )
    {
      moho::PlaceNetworkThread();
      while (!live->tickerStop.load()) {
        for (const auto& peer : live->peers) {
          if (!peer->link) {
            continue;
          }
          // A tunnelled player whose program makes no links of its own never answers.
          if (
            peer->tunnelled.load() && !peer->unanswered && peer->connectedAfter < 0.0 &&
            SecondsSince(live->linkStart) > live->options.connectSeconds
          ) {
            peer->unanswered = true;
            peer->link->Close();
          }
          if (!peer->unanswered) {
            peer->link->Tick();
          }
        }
        ReadSignals(*live);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
    }

    [[nodiscard]] std::expected<std::vector<SScheduled>, std::string> ReadSchedule(
      const std::string& path
    )
    {
      std::vector<SScheduled> schedule;
      if (path.empty()) {
        return schedule;
      }
      std::FILE* file = std::fopen(path.c_str(), "r");
      if (file == nullptr) {
        return std::unexpected("unreadable: " + path);
      }
      char line[256];
      while (std::fgets(line, sizeof(line), file) != nullptr) {
        if (line[0] == '#' || line[0] == '\n') {
          continue;
        }
        SScheduled entry;
        if (std::sscanf(line, "%lf %d", &entry.at, &entry.count) == 2 && entry.count > 0) {
          schedule.push_back(entry);
        }
      }
      std::fclose(file);
      std::sort(schedule.begin(), schedule.end(), [](const SScheduled& a, const SScheduled& b) {
        return a.at < b.at;
      });
      return schedule;
    }

    void WriteLinkLine(
      SLive& live,
      const double now
    )
    {
      if (live.linkLog == nullptr) {
        return;
      }
      // What every link of this player has sent, headers aside: its upload.
      const nl::WireTotals wire = nl::GetWireTotals();
      for (const auto& peer : live.peers) {
        if (!peer->link) {
          continue;
        }
        const nl::LinkStats stats = peer->link->GetStats();
        std::println(
          live.linkLog,
          "{:.3f},{},{},{},{},{},{},{},{:.1f},{:.1f},{},{},{},{},{},{}",
          now,
          peer->uid,
          nl::LinkStateName(peer->link->GetState()),
          stats.localType,
          stats.remoteType,
          stats.dataSent,
          stats.dataReceived,
          stats.dataDropped,
          stats.lastRttMs,
          stats.laneRttMs,
          stats.attempts,
          stats.gameChannel ? 1 : 0,
          stats.laneRepeats,
          stats.laneLost,
          wire.packets,
          wire.bytes
        );
      }
      std::fflush(live.linkLog);
    }

  } // namespace

  bool LIVE_Available() noexcept
  {
    return true;
  }

  void LIVE_Say(
    const std::string& line
  )
  {
    if (sSaysInLog.load(std::memory_order_relaxed)) {
      scfa::Logf("%s", line.c_str());
    } else {
      std::println("{}", line);
    }
  }

  namespace
  {
    void OpenLogs(
      const SLiveOptions& options
    )
    {
      if (!options.beatLogPath.empty() && (sLive->beatLog = std::fopen(options.beatLogPath.c_str(), "w")) != nullptr) {
        std::println(sLive->beatLog, "beat,shown_s");
      }
      if (!options.linkLogPath.empty() && (sLive->linkLog = std::fopen(options.linkLogPath.c_str(), "w")) != nullptr) {
        std::println(
          sLive->linkLog,
          "t_s,peer,state,local,remote,sent,received,dropped,rtt_ms,lane_rtt_ms,attempts,channel,repeats,lost,"
          "wire_packets,wire_bytes"
        );
      }
    }

    /**
     * Issue #725: the match's `MatchSeatKeys = { [uid] = "<hex>" }`, each carried player's public key for its seat.
     */
    [[nodiscard]] std::map<std::int32_t, moho::SRejoinPublicKey> ReadSeatKeys(
      LuaPlus::LuaState* const state
    )
    {
      std::map<std::int32_t, moho::SRejoinPublicKey> keys;
      LuaPlus::LuaObject table = state->GetGlobal("MatchSeatKeys");
      if (!table.IsTable()) {
        return keys;
      }
      const auto digit = [](const char c) {
        return c >= '0' && c <= '9' ? c - '0'
          : c >= 'a' && c <= 'f'    ? c - 'a' + 10
          : c >= 'A' && c <= 'F'    ? c - 'A' + 10
                                    : -1;
      };
      for (LuaPlus::LuaTableIterator it(&table, 1); !it.m_isDone; it.Next()) {
        const LuaPlus::LuaObject key = it.GetKey();
        const LuaPlus::LuaObject value = it.GetValue();
        if (!key.IsNumber() || !value.IsString()) {
          continue;
        }
        const std::string_view hex(value.GetString());
        moho::SRejoinPublicKey bytes{};
        bool good = hex.size() == bytes.size() * 2u;
        for (std::size_t index = 0; good && index < bytes.size(); ++index) {
          const int high = digit(hex[index * 2u]);
          const int low = digit(hex[index * 2u + 1u]);
          good = high >= 0 && low >= 0;
          bytes[index] = static_cast<std::uint8_t>((high << 4) | low);
        }
        if (good) {
          keys[static_cast<std::int32_t>(key.GetNumber())] = bytes;
        }
      }
      return keys;
    }

    /**
     * Issue #725: this player is one of the match's carried players and takes the seat kept for it: it asks the
     * simulating players for it, loads the save one of them sends, and plays from the beat they name.
     */
    [[nodiscard]] std::expected<SLiveSetup, std::string> SetupTakeover(
      const SLiveOptions& options,
      LuaPlus::LuaObject& config,
      const std::int32_t seed,
      LuaPlus::LuaState* const state,
      const std::vector<moho::SLaunchCarried>& carry,
      const std::vector<SHuman>& simulating,
      const std::string& ownName
    )
    {
      // uid@ip:port, the save's sender first.
      std::vector<std::pair<std::int32_t, std::string>> from;
      for (std::size_t begin = 0; begin < options.takeoverFrom.size();) {
        const std::size_t end = std::min(options.takeoverFrom.find(',', begin), options.takeoverFrom.size());
        const std::string entry = options.takeoverFrom.substr(begin, end - begin);
        const std::size_t at = entry.find('@');
        if (at == std::string::npos) {
          return std::unexpected("--live-takeover-from is written uid@ip:port,...");
        }
        from.emplace_back(platform::ReadInt(entry.substr(0, at).c_str()), entry.substr(at + 1));
        begin = end + 1;
      }
      if (from.empty()) {
        return std::unexpected("--live-takeover-from names no simulating player");
      }
      const auto nameOf = [&simulating](const std::int32_t uid) -> const std::string* {
        for (const SHuman& human : simulating) {
          if (human.uid == uid) {
            return &human.name;
          }
        }
        return nullptr;
      };
      const std::string* const senderName = nameOf(from.front().first);
      if (senderName == nullptr) {
        return std::unexpected("player " + std::to_string(from.front().first) + " does not simulate in the match");
      }

      // The seats, as the save's sender built them at the launch: the simulating players', then the kept ones.
      moho::CLaunchRoster roster(from.front().first, fa::string(senderName->c_str()), {});
      moho::SLaunchBuild build = moho::BuildLaunchInfo(config, roster, seed, true, state, carry);
      if (build.failure != nullptr) {
        return std::unexpected(std::string("the match can't launch: ") + build.failure);
      }
      std::vector<moho::STakeoverSeat> seats(static_cast<std::size_t>(build.seatCount));
      std::map<std::int32_t, int> seatOf;
      const auto seat =
        [&seats, &seatOf](
          const int index, const char* const name, const std::int32_t uid, const std::uint32_t source, const bool kept
        ) {
        if (index < 0 || static_cast<std::size_t>(index) >= seats.size()) {
          return;
        }
        seats[static_cast<std::size_t>(index)] =
          moho::STakeoverSeat{name, uid, source == 0xFFu ? -1 : static_cast<int>(source), kept};
        seatOf[uid] = index;
      };
      seat(build.localClientIndex, senderName->c_str(), from.front().first, build.localSourceId, false);
      for (const moho::SLaunchClient& client : roster.Remotes()) {
        seat(client.clientIndex, client.name.c_str(), client.uid, client.commandSource, false);
      }
      int localSeat = -1;
      int army = -1;
      std::uint32_t source = 0xFFu;
      for (const moho::SLaunchCarried& entry : build.carried) {
        seat(entry.seat, entry.name.c_str(), entry.uid, entry.commandSource, true);
        if (entry.uid == options.uid) {
          localSeat = entry.seat;
          army = entry.army;
          source = entry.commandSource;
        }
      }
      if (localSeat < 0 || army < 0) {
        return std::unexpected("the match keeps no seat with an army for player " + std::to_string(options.uid));
      }
      std::string peers;
      for (const auto& [uid, address] : from) {
        const auto found = seatOf.find(uid);
        if (found == seatOf.end() || nameOf(uid) == nullptr) {
          return std::unexpected("player " + std::to_string(uid) + " does not simulate in the match");
        }
        peers += (peers.empty() ? "" : ",") + address + "=" + std::to_string(found->second);
      }

      const Clock::time_point asked = Clock::now();
      if (const auto begun = moho::REJOIN_BeginTakeover(peers.c_str(), std::move(seats), localSeat, 0); !begun) {
        return std::unexpected(std::string("the seat can't be asked for: ") + begun.error().c_str());
      }
      fa::string reason;
      bool failed = false;
      fa::auto_ptr<moho::SWldSessionInfo> session;
      while (session.get() == nullptr) {
        session = moho::REJOIN_PollSetup(&reason, &failed);
        if (failed) {
          return std::unexpected(std::string("the seat was not given: ") + reason.c_str());
        }
        if (session.get() == nullptr) {
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
      }

      auto* const manager = static_cast<moho::CClientManagerImpl*>(session->mClientManager);
      manager->mEjectedStayCarried = options.keepEjected;
      sLive->manager = manager;
      sLive->clientIndex = localSeat;
      sLive->army = army;
      sLive->source = source;
      sLive->takesSeat = true;
      SLiveSetup setup;
      setup.army = army;
      setup.sessionInfo.reset(session.release());
      OpenLogs(options);
      Say(
        "LIVE: player {} ({}) takes seat {}: army {}, source {}, the save came {:.2f} s after it asked, {} scheduled "
        "order moments",
        options.uid,
        ownName,
        localSeat,
        army,
        source,
        SecondsSince(asked),
        sLive->schedule.size()
      );
      std::fflush(stdout);
      return setup;
    }
  } // namespace

  std::expected<SLiveSetup, std::string> LIVE_Setup(
    const SLiveOptions& options
  )
  {
    auto live = std::make_unique<SLive>();
    live->options = options;
    sSaysInLog.store(options.inGame != nullptr, std::memory_order_relaxed);
    // SCFA_JUICE_LOG=debug|info: libjuice's own log (stdout) at that level, to see why ICE drops a link.
    if (const char* level = std::getenv(SCFA_ENV("JUICE_LOG")); level != nullptr) {
      const std::string_view name(level);
      juice_set_log_level(
        name == "debug"       ? JUICE_LOG_LEVEL_DEBUG
          : name == "verbose" ? JUICE_LOG_LEVEL_VERBOSE
                              : JUICE_LOG_LEVEL_INFO
      );
    }
    if (options.signalDir.empty()) {
      return std::unexpected("--live-match needs --live-signal-dir");
    }
    if (options.window > 0) { // before the links and the load, during which it may go
      live->window = std::make_unique<CGameWindow>(static_cast<unsigned long>(options.window), options.windowStart);
    }
    if (auto schedule = ReadSchedule(options.ordersPath); schedule) {
      live->schedule = std::move(*schedule);
    } else {
      return std::unexpected(schedule.error());
    }

    // The match, as the server reads it (src/server/ServerMain.cpp `LoadMatch`), without the server's observer seat.
    LuaPlus::LuaState* const state = ReplayLuaState();
    auto text = ReadText(options.matchPath);
    if (!text) {
      return std::unexpected(text.error());
    }
    if (options.inGame != nullptr) {
      // The state outlives a player inside the game: a match that leaves one of these out would get the last game's.
      (void)moho::SCR_LuaDoString(
        "MatchConfig = nil MatchSeed = nil MatchTokens = nil MatchCarried = nil MatchSeatKeys = nil", state
      );
    }
    if (!moho::SCR_LuaDoString(text->c_str(), state)) {
      return std::unexpected(options.matchPath + " doesn't run");
    }
    LuaPlus::LuaObject config = state->GetGlobal("MatchConfig");
    if (!config.IsTable()) {
      return std::unexpected(options.matchPath + " sets no MatchConfig");
    }
    const LuaPlus::LuaObject seedObject = state->GetGlobal("MatchSeed");
    const std::int32_t seed = seedObject.IsNumber() ? static_cast<std::int32_t>(seedObject.GetNumber()) : 1;

    if (LuaPlus::LuaObject tokenTable = state->GetGlobal("MatchTokens"); tokenTable.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&tokenTable, 1); !it.m_isDone; it.Next()) {
        const LuaPlus::LuaObject key = it.GetKey();
        const LuaPlus::LuaObject value = it.GetValue();
        if (key.IsString() && value.IsString()) {
          live->tokens[platform::ReadInt(key.GetString())] = value.GetString();
        }
      }
    }
    // As each army decides it: fog unless the game option FogOfWar is "none".
    {
      const LuaPlus::LuaObject fogOption = config["GameOptions"]["FogOfWar"];
      live->fogOfWar = !(fogOption.IsString() && std::string_view(fogOption.GetString()) == "none");
    }

    // Issue #719: who doesn't simulate, and who carries each.
    std::vector<moho::SLaunchCarried> carry;
    if (LuaPlus::LuaObject carriedTable = state->GetGlobal("MatchCarried"); carriedTable.IsTable()) {
      for (LuaPlus::LuaTableIterator it(&carriedTable, 1); !it.m_isDone; it.Next()) {
        moho::SLaunchCarried entry;
        entry.uid = static_cast<std::int32_t>(it.GetKey().GetNumber());
        entry.hostUid = static_cast<std::int32_t>(it.GetValue().GetNumber());
        carry.push_back(entry);
      }
      std::sort(carry.begin(), carry.end(), [](const moho::SLaunchCarried& a, const moho::SLaunchCarried& b) {
        return a.uid < b.uid;
      });
    }
    const auto isCarried = [&carry](const std::int32_t uid) {
      return std::ranges::any_of(carry, [uid](const moho::SLaunchCarried& entry) {
        return entry.uid == uid;
      });
    };
    const bool takeover = !options.takeoverFrom.empty();
    if (isCarried(options.uid) != takeover) {
      return std::unexpected(
        takeover ? "--live-takeover-from is for a player the match's MatchCarried names"
                 : "player " + std::to_string(options.uid) + " is carried: its host plays it"
      );
    }
    if (auto schedule = ReadSchedule(options.carriedOrdersPath); schedule) {
      live->carriedSchedule = std::move(*schedule);
    } else {
      return std::unexpected(schedule.error());
    }

    std::vector<SHuman> humans;
    std::string ownName;
    LuaPlus::LuaObject players = config["PlayerOptions"];
    for (LuaPlus::LuaTableIterator it(&players, 1); !it.m_isDone; it.Next()) {
      LuaPlus::LuaObject player = it.GetValue();
      if (!player.IsTable() || !player["Human"].IsBoolean() || !player["Human"].GetBoolean()) {
        continue;
      }
      const LuaPlus::LuaObject owner = player["OwnerID"];
      const LuaPlus::LuaObject name = player["PlayerName"];
      SHuman human;
      human.uid =
        owner.IsString() ? platform::ReadInt(owner.GetString()) : static_cast<std::int32_t>(owner.GetNumber());
      human.name = name.IsString() ? name.GetString() : std::to_string(human.uid);
      if (human.uid == options.uid) {
        ownName = human.name;
      } else if (!isCarried(human.uid)) {
        humans.push_back(human);
      }
    }
    if (ownName.empty()) {
      return std::unexpected("the match has no human player with OwnerID " + std::to_string(options.uid));
    }

    moho::INetConnector* connector = nullptr;
    {
      // Links to every other player, as native mode makes them (NetlinkPeers.cpp `AddPeer`): the lower id offers.
      std::vector<nl::IceServer> iceServers;
      if (!options.iceServersPath.empty()) {
        auto iceText = ReadText(options.iceServersPath);
        if (!iceText) {
          return std::unexpected(iceText.error());
        }
        auto parsed = nl::ParseJson(*iceText);
        if (!parsed) {
          return std::unexpected(options.iceServersPath + ": " + parsed.error());
        }
        if (const nl::JsonValue* const list = nl::IceServerList(*parsed); list != nullptr) {
          iceServers = nl::ParseIceServers(*list);
        }
      }
      std::error_code ignored;
      std::filesystem::create_directories(options.signalDir, ignored);
      live->linkStart = Clock::now();
      SLive* const raw = live.get();
      // Issue #725: a player that takes its seat mid-game links the simulating players over plain UDP instead.
      const std::vector<SHuman> linked = takeover ? std::vector<SHuman>{} : humans;
      // Issue #720: with `--live-tunnel` this PC's game carries the datagrams over the links its lobby had.
      const bool tunnelled = !options.tunnel.empty() && !takeover;
      scfa::remote::net::SEndpoint tunnelGame;
      if (tunnelled) {
        if (!scfa::remote::net::ParseEndpoint(options.tunnel, tunnelGame)) {
          return std::unexpected("--live-tunnel is written address:port");
        }
        live->tunnelSocket = std::make_shared<scfa::remote::net::CUdpSocket>();
        if (auto opened = live->tunnelSocket->Open(scfa::remote::net::SEndpoint(tunnelGame.address, 0)); !opened) {
          return std::unexpected("--live-tunnel: " + opened.error());
        }
      }
      if (options.inGame != nullptr) {
        // The lobby's links keep their transports for any port, under the same peer addresses. A transport of this
        // player's own port comes first for it and for nothing else.
        connector = moho::NET_MakeUDPConnector(
          static_cast<unsigned short>(options.takeoverPort), std::weak_ptr<moho::INetNATTraversalProvider>{}
        );
        if (connector == nullptr) {
          return std::unexpected("the game port could not be opened");
        }
        live->port = static_cast<moho::CNetUDPConnector*>(connector);
        live->portUnused = true;
      }
      moho::CNetUDPConnector* const port = live->port;
      const auto makeLink = [&](SPeer& peer, const SHuman& human) {
        nl::LinkOptions linkOptions;
        linkOptions.localId = options.uid;
        linkOptions.remoteId = human.uid;
        linkOptions.offerer = options.uid < human.uid;
        linkOptions.iceServers = iceServers;
        linkOptions.forceRelay = options.forceRelay;
        linkOptions.bindAddress = options.bindAddress;
        linkOptions.webrtc = moho::net_NativeNetWebRtc != 0;
        linkOptions.redundancy = moho::net_NativeNetRedundancy;
        linkOptions.encrypt = moho::net_NativeNetEncrypt != 0;
        // A tunnelled player's connection was begun without the game channel, whichever way its datagrams take.
        linkOptions.gameChannel = !tunnelled && moho::net_GameChannel != 0;
        linkOptions.consentFromRequests = moho::net_NativeNetConsent != 0;
        linkOptions.aliveFromData = moho::net_NativeNetAlive != 0;
        linkOptions.ufragPrefix = nl::kOurUfragPrefix;

        SPeer* const peerRaw = &peer;
        nl::LinkCallbacks callbacks;
        callbacks.onSignal = [raw, peerRaw](const nl::CandidatesMessage& message) {
          WriteSignal(*raw, *peerRaw, nl::ToJson(message));
        };
        callbacks.onSignalText = [raw, peerRaw](const std::string& json) {
          WriteSignal(*raw, *peerRaw, json);
        };
        callbacks.onConnected = [raw, peerRaw](const bool connected) {
          if (connected && peerRaw->connectedAfter < 0.0) {
            peerRaw->connectedAfter = SecondsSince(raw->linkStart);
          }
          peerRaw->connected.store(connected);
        };
        const nl::EngineAddress address = peer.address;
        callbacks.onData = [address, port](const std::uint8_t* data, const std::size_t size) {
          moho::NET_DeliverFromPeerTransport(port, address.addrHost, address.portHost, data, size);
        };
        const std::string prefix = "NETLINK: peer " + human.name + "(" + std::to_string(human.uid) + "): ";
        callbacks.placeThisThread = [] {
          moho::PlaceNetworkThread();
        };
        callbacks.onLog = [prefix](const std::string& line) {
          scfa::Logf("%s%s", prefix.c_str(), line.c_str());
        };
        return std::make_shared<nl::Link>(linkOptions, std::move(callbacks));
      };
      for (const SHuman& human : linked) {
        auto peer = std::make_unique<SPeer>();
        peer->uid = human.uid;
        peer->name = human.name;
        peer->address = nl::EngineAddressFor(human.uid);
        if (tunnelled) {
          auto transport = std::make_shared<STunnelTransport>();
          transport->socket = raw->tunnelSocket;
          transport->game = tunnelGame;
          transport->uid = human.uid;
          if (options.ownLinks) {
            peer->link = makeLink(*peer, human);
            transport->own = peer->link;
          }
          moho::NET_SetPeerTransport(port, peer->address.addrHost, peer->address.portHost, std::move(transport));
          peer->tunnelled.store(true);
          live->peers.push_back(std::move(peer));
          continue;
        }
        peer->link = makeLink(*peer, human);
        auto transport = std::make_shared<SLinkTransport>();
        transport->link = peer->link;
        moho::NET_SetPeerTransport(port, peer->address.addrHost, peer->address.portHost, std::move(transport));
        live->peers.push_back(std::move(peer));
      }
      for (const auto& peer : live->peers) {
        if (peer->link) {
          peer->link->Start();
        }
      }
      if (tunnelled && live->window) {
        // A window that crashes while this program loads, before anything looks at it, shows its crash dialog.
        platform::process::WatchedProgram::SayEndsWithWatched(true);
      }
      live->ticker = std::thread(TickerLoop, raw);
      if (tunnelled) {
        live->tunnelReader = std::thread(TunnelLoop, raw);
      }
      sLive = std::move(live);

      // Every link up before the game starts, as a lobby waits for every peer to be established.
      const Clock::time_point deadline = Clock::now() +
        std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(options.connectSeconds));
      for (;;) {
        bool all = true;
        for (const auto& peer : sLive->peers) {
          all = all && peer->Reached();
        }
        if (all) {
          break;
        }
        if (options.inGame != nullptr && options.inGame->stop.load(std::memory_order_relaxed)) {
          return std::unexpected("stopped while the links came up");
        }
        if (Clock::now() >= deadline) {
          std::string missing;
          for (const auto& peer : sLive->peers) {
            if (!peer->Reached()) {
              missing += (missing.empty() ? "" : ", ") + std::to_string(peer->uid);
            }
          }
          return std::unexpected("no link to " + missing + " after " + std::to_string(options.connectSeconds) + " s");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      for (const auto& peer : sLive->peers) {
        if (peer->tunnelled.load()) {
          Say("LIVE: link to {} goes through this PC's game at {}", peer->uid, options.tunnel);
          continue;
        }
        const nl::LinkStats stats = peer->link->GetStats();
        Say(
          "LIVE: link to {} up after {:.2f} s ({} to {}, {} attempt(s){})",
          peer->uid,
          peer->connectedAfter,
          stats.localType,
          stats.remoteType,
          stats.attempts,
          stats.gameChannel ? ", game channel" : ""
        );
      }
    }

    if (takeover) {
      return SetupTakeover(options, config, seed, state, carry, humans, ownName);
    }

    // The launch, as every player of a lobby builds it from the same config: indices and sources in naming order.
    moho::CLaunchRoster roster(options.uid, fa::string(ownName.c_str()), {});
    moho::SLaunchBuild build = moho::BuildLaunchInfo(config, roster, seed, true, state, carry);
    if (build.failure != nullptr) {
      return std::unexpected(std::string("the match can't launch: ") + build.failure);
    }
    if (connector == nullptr) {
      connector = moho::NET_MakeUDPConnector(
        static_cast<unsigned short>(options.takeoverPort), std::weak_ptr<moho::INetNATTraversalProvider>{}
      );
    }
    if (connector == nullptr) {
      return std::unexpected("the game port could not be opened");
    }
    const LuaPlus::LuaObject gameOptions = config["GameOptions"];
    const moho::SLaunchSpeed speed = moho::ReadLaunchSpeed(gameOptions);
    moho::CClientManagerImpl* const manager = moho::CLIENT_CreateClientManager(
      static_cast<std::size_t>(build.seatCount), connector, speed.speed, speed.adjustable
    );
    sLive->portUnused = false; // the manager closes it
    sLive->unusedManager.reset(manager);
    manager->CreateLocalClient(ownName.c_str(), build.localClientIndex, options.uid, build.localSourceId);
    // Issue #725: each carried player has a seat it can take when it starts to simulate.
    const std::map<std::int32_t, moho::SRejoinPublicKey> seatKeys = ReadSeatKeys(state);
    for (const moho::SLaunchCarried& entry : build.carried) {
      if (entry.seat >= 0) {
        manager->CreateAbsentClient(
          entry.name.c_str(), entry.seat, entry.uid, static_cast<std::int32_t>(entry.commandSource)
        );
        if (const auto key = seatKeys.find(entry.uid); key != seatKeys.end()) {
          manager->mPeerFeatures->SetSeatKey(entry.seat, key->second);
        }
      }
    }
    if (!seatKeys.empty()) {
      Say(
        "LIVE: {} carried player(s) can take the seat kept for them through UDP port {}",
        seatKeys.size(),
        connector->GetLocalPort()
      );
    }
    for (const moho::SLaunchClient& client : roster.Remotes()) {
      SPeer* peer = nullptr;
      for (const auto& entry : sLive->peers) {
        if (entry->uid == client.uid) {
          peer = entry.get();
        }
      }
      if (peer == nullptr || client.clientIndex < 0) {
        continue;
      }
      moho::INetConnection* const connection = connector->Connect(peer->address.addrHost, peer->address.portHost);
      manager->CreateNetClient(client.name.c_str(), client.clientIndex, client.uid, client.commandSource, connection);
    }
    sLive->manager = manager;
    sLive->clientIndex = build.localClientIndex;
    // Issue #723: three or more simulating players vote on the game's state.
    sLive->voters.emplace_back(static_cast<std::int32_t>(build.localSourceId), options.uid);
    for (const moho::SLaunchClient& client : roster.Remotes()) {
      if (client.clientIndex >= 0) {
        sLive->voters.emplace_back(static_cast<std::int32_t>(client.commandSource), client.uid);
      }
    }
    {
      std::vector<std::int32_t> sources;
      for (const auto& [source, uid] : sLive->voters) {
        sources.push_back(source);
      }
      moho::SIM_StartStateVote(sources);
      if (moho::SIM_StateVoteOn()) {
        Say(
          "LIVE: {} simulating players: the state most of them hold is the game, and a player whose state differs "
          "is ejected",
          sources.size()
        );
      }
    }
    moho::gSimTestAlterBeat.store(options.alterStateBeat > 0 ? options.alterStateBeat : -1);
    if (!build.carried.empty()) {
      moho::BVIntSet carriedSources{};
      for (const moho::SLaunchCarried& entry : build.carried) {
        SCarried carried;
        carried.uid = entry.uid;
        carried.hostUid = entry.hostUid;
        carried.name = entry.name.c_str();
        carried.source = entry.commandSource;
        carried.army = entry.army;
        carried.seat = entry.seat;
        carried.hostClient = build.localClientIndex;
        for (const moho::SLaunchClient& client : roster.Remotes()) {
          if (client.uid == entry.hostUid) {
            carried.hostClient = client.clientIndex;
          }
        }
        // Ids of a carried player's orders are its own; each simulating player numbers the ones it gives apart.
        carried.nextCommand = (static_cast<std::uint32_t>(build.localClientIndex) << 20u) + 1u;
        if (entry.army >= 0) {
          (void)carriedSources.Add(entry.commandSource);
          sLive->carried.push_back(std::move(carried));
        }
      }
      manager->SetCarriedSources(carriedSources);
    }

    SLiveSetup setup;
    for (std::size_t army = 0; army < build.launchInfo->mArmyLaunchInfo.size(); ++army) {
      if (build.launchInfo->mArmyLaunchInfo[army].mUnitSources.Contains(build.localSourceId)) {
        setup.army = static_cast<int>(army);
        break;
      }
    }
    if (setup.army < 0) {
      return std::unexpected("this player has no army in the launch");
    }
    sLive->army = setup.army;
    sLive->source = build.localSourceId;
    if (options.keepEjected) {
      for (const moho::SLaunchClient& client : roster.Remotes()) {
        if (client.clientIndex < 0) {
          continue;
        }
        SStandby& standby = sLive->standby.emplace_back();
        standby.player.uid = client.uid;
        standby.player.hostUid = client.uid;
        standby.player.name = client.name.c_str();
        standby.player.source = client.commandSource;
        standby.player.hostClient = client.clientIndex;
        standby.player.nextCommand = (static_cast<std::uint32_t>(build.localClientIndex) << 20u) + 1u;
        for (std::size_t army = 0; army < build.launchInfo->mArmyLaunchInfo.size(); ++army) {
          if (build.launchInfo->mArmyLaunchInfo[army].mUnitSources.Contains(client.commandSource)) {
            standby.player.army = static_cast<int>(army);
            break;
          }
        }
        if (standby.player.army < 0) {
          sLive->standby.pop_back(); // an observer has no army to keep
        }
      }
      manager->mEjectedStayCarried = true;
    }
    // A player that carries others looks at the whole game, as a replay's viewer does: it gives the carried players'
    // orders to their own units, which its own army's view would show only as what that army sees of them.
    build.launchInfo->mCommandSources.mOriginalSource =
      sLive->carried.empty() && sLive->standby.empty() && !options.ownSeat ? setup.army : -1;
    sLive->name = ownName;

    if (!options.hostListen.empty()) {
      sLive->launchMessage = server::MakeLaunchInfo(config);
      if (sLive->launchMessage.empty()) {
        return std::unexpected("the match's configuration doesn't fit one launch message");
      }
    }

    setup.sessionInfo = std::make_unique<moho::SWldSessionInfo>();
    setup.sessionInfo->mReplayWanted = true;
    setup.sessionInfo->mIsReplay = false;
    setup.sessionInfo->mIsMultiplayer = true;
    setup.sessionInfo->mSourceId = build.localSourceId;
    setup.sessionInfo->mMapName = build.mapName;
    setup.sessionInfo->mLaunchInfo = std::static_pointer_cast<moho::LaunchInfoBase>(build.launchInfo);
    setup.sessionInfo->mClientManager = sLive->unusedManager.release();

    OpenLogs(options);
    Say(
      "LIVE: player {} ({}), army {}, source {}, {} peer(s), {} scheduled order moments",
      options.uid,
      ownName,
      setup.army,
      build.localSourceId,
      sLive->peers.size(),
      sLive->schedule.size()
    );
    for (const SCarried& carried : sLive->carried) {
      Say(
        "LIVE: carried player {}: army {}, source {}, seat {}, carried by client {}{}",
        carried.uid,
        carried.army,
        carried.source,
        carried.seat,
        carried.hostClient,
        carried.hostClient == sLive->clientIndex ? " (this player)" : ""
      );
    }
    return setup;
  }

  std::expected<void, std::string> LIVE_HostCarried(
    const remote::wire::SContentTables& tables,
    moho::RRuleGameRules& rules,
    const float mapSizeX,
    const float mapSizeZ,
    const int viewThreads,
    const bool poseCheck,
    const bool parallelViews
  )
  {
    if (
      !sLive || sLive->options.hostListen.empty() ||
      (sLive->carried.empty() && sLive->standby.empty() && !sLive->options.ownSeat)
    ) {
      return {};
    }
    SLive& live = *sLive;
    server::SServerNetConfig netConfig;
    if (!remote::net::ParseEndpoint(live.options.hostListen, netConfig.listen)) {
      return std::unexpected("--live-host-listen takes <ip:port>");
    }
    // A carried player is out of the game when it says so, never for staying away: it may be with another host.
    netConfig.joinSeconds = 1.0e9;
    netConfig.reconnectSeconds = 1.0e9;
    netConfig.viewCompression = server::ViewCompressionSwitch();
    // Issue #721: ten seconds of every carried player's views are kept, so one whose host is gone goes on from them.
    netConfig.resumeBeats = 100;

    auto hosting = std::make_unique<SHosting>();
    hosting->net = std::make_unique<server::CServerNet>(netConfig);
    // A paused game issues no beats of its own, and its players' commands are taken at a beat.
    hosting->net->Intake().SetBeatRequest([manager = live.manager, &driverMade = hosting->driverMade] {
      if (driverMade.load(std::memory_order_acquire)) {
        manager->RequestBeat();
      }
    });
    std::map<std::size_t, std::int32_t> viewPlayers;
    // The carried players, then the simulating players that may become carried ones (issue #723).
    std::vector<const SCarried*> served;
    for (const SCarried& carried : live.carried) {
      served.push_back(&carried);
      hosting->carried += carried.army >= 0 ? 1u : 0u;
    }
    for (const SStandby& standby : live.standby) {
      served.push_back(&standby.player);
    }
    // This player's own game window, served as the carried players are; its orders are this player's own.
    SCarried own;
    if (live.options.ownSeat) {
      own.uid = live.options.uid;
      own.hostUid = live.options.uid;
      own.name = live.name;
      own.source = live.source;
      own.army = live.army;
      own.hostClient = live.clientIndex;
      served.push_back(&own);
    }
    for (const SCarried* const player : served) {
      const SCarried& carried = *player;
      if (carried.army < 0) {
        continue; // a carried observer has no army's view; not served yet
      }
      const auto token = live.tokens.find(carried.uid);
      if (token == live.tokens.end() || token->second.empty()) {
        return std::unexpected("MatchTokens has no token for player " + std::to_string(carried.uid));
      }
      if (player == &own) {
        hosting->ownSeat = std::make_unique<remote::COwnSeat>(*live.manager, carried.source);
        hosting->net->AddSeat(carried.uid, carried.name.c_str(), token->second, *hosting->ownSeat);
      } else {
        hosting->seats.push_back(std::make_unique<remote::CCarriedSeat>(*live.manager, carried.source));
        hosting->net->AddSeat(carried.uid, carried.name.c_str(), token->second, *hosting->seats.back());
      }
      viewPlayers[static_cast<std::size_t>(carried.army)] = carried.uid;
      hosting->expected += carried.hostUid != carried.uid && carried.hostClient == live.clientIndex ? 1u : 0u;
    }
    if (viewPlayers.empty()) {
      return {};
    }
    // Every seat starts as a player who was in the game and is away: whoever comes gets the start messages and a
    // whole view then, whether it is this player's from the first beat or another host's that lost its host.
    hosting->net->PrepareRecovery();
    if (auto started = hosting->net->Start(); !started) {
      return std::unexpected("--live-host-listen " + live.options.hostListen + ": " + started.error());
    }
    // The sim's sounds go to the carried players (the views' sounds lane); this process plays none itself.
    moho::sSimSoundsForClients = true;
    const std::vector<std::uint8_t> contentNames = remote::EncodeContentNames(tables);
    for (const SCarried* const player : served) {
      const SCarried& carried = *player;
      if (carried.army < 0) {
        continue;
      }
      // The launch first, as a server sends it: a player's game makes its session from it, then reads the rest.
      hosting->net->QueueView(carried.uid, live.launchMessage);
      hosting->net->QueueView(carried.uid, contentNames);
      hosting->net->QueueView(
        carried.uid, server::MakeGameInfo(mapSizeX, mapSizeZ, carried.army, carried.source, live.fogOfWar)
      );
      hosting->net->SetFocusRule(carried.uid, carried.army);
    }
    hosting->views = std::make_unique<server::CServerViews>(
      tables,
      rules,
      mapSizeX,
      mapSizeZ,
      *hosting->net,
      std::move(viewPlayers),
      static_cast<unsigned int>(std::max(viewThreads, 1)),
      false
    );
    // Every simulating player must build the same bytes for one army's view, so a carried player can change hosts and
    // check one host against another. Views built on the sim's workers number new names in the workers' order, which
    // differs from host to host, and a unit's stats go to a client in that order (`ReadUnitStats`): one after another
    // here, unless a test asks otherwise.
    hosting->views->SetParallel(parallelViews);
    // Issue #723: a simulating player's army gets no view until that player has become a carried one. Its views start
    // two beats after the beat that made it one, which is the same beat on every simulating player, so they build the
    // same bytes for it as for the players carried from the start.
    for (const SStandby& standby : live.standby) {
      hosting->views->SleepArmy(static_cast<std::size_t>(standby.player.army));
    }
    if (!live.standby.empty()) {
      hosting->views->SetBeatHook([&live, views = hosting->views.get()](const std::uint32_t beat) {
        for (SStandby& standby : live.standby) {
          if (standby.awake.load(std::memory_order_relaxed)) {
            continue;
          }
          const std::int32_t since =
            live.manager->mBecameCarriedAtBeat[standby.player.source & 0xFFu].load(std::memory_order_relaxed);
          if (since > 0 && beat >= static_cast<std::uint32_t>(since) + 2u) {
            views->WakeArmy(static_cast<std::size_t>(standby.player.army));
            standby.awake.store(true, std::memory_order_relaxed);
          }
        }
      });
    }
    hosting->views->EnableEffectOps(true);
    hosting->views->EnableCommandRecords();
    hosting->views->CheckEvery(remote::kCarriedCheckEveryBeats);
    if (live.options.hostBeatClock) {
      hosting->views->UseBeatClock();
    }
    if (!live.options.hostDigests.empty() && !hosting->views->WriteViewDigests(live.options.hostDigests)) {
      return std::unexpected("--live-host-digests: cannot write " + live.options.hostDigests);
    }
    if (poseCheck) {
      hosting->views->EnablePoseCheck();
      hosting->poseCheck = true;
    }
    hosting->views->Install();
    Say(
      "LIVE: hosting {} carried player(s) at {}, {} of them this player's from the start{}",
      hosting->carried,
      hosting->net->Local().Text(),
      hosting->expected,
      hosting->ownSeat ? ", and this player's own game" : ""
    );
    std::fflush(stdout);
    live.hosting = std::move(hosting);
    if (live.options.inGame != nullptr) {
      live.options.inGame->serving.store(true, std::memory_order_release);
    }
    return {};
  }

  namespace
  {
    /**
     * Issue #723: a settled vote of the simulating players that found a differing state.
     */
    void ActOnStateVote(
      SLive& live,
      const moho::SStateVoteNews& news
    )
    {
      const auto uidOf = [&live](const std::int32_t source) {
        for (const auto& [voterSource, uid] : live.voters) {
          if (voterSource == source) {
            return uid;
          }
        }
        return -1;
      };
      if (news.outcome == moho::EStateVote::MajorityOurs) {
        for (const std::int32_t source : news.odd) {
          const std::int32_t uid = uidOf(source);
          for (const auto& peer : live.peers) {
            if (peer->uid != uid || peer->ejected) {
              continue;
            }
            Say(
              "LIVE: ejecting player {} at beat {}: its state at beat {} differs from the one {} of {} simulating "
              "players hold",
              uid,
              live.shownBeat,
              news.beat,
              news.majority,
              news.reports
            );
            if (moho::IClient* const client = live.manager->GetClientWithData(uid); client != nullptr) {
              live.manager->EjectWithBeat(*client);
            }
            peer->ejected = true;
          }
        }
      } else if (news.outcome == moho::EStateVote::Outvoted && !live.outvoted) {
        live.outvoted = true;
        Say(
          "LIVE: leaving the game at beat {}: this player's state at beat {} differs from the one {} of {} simulating "
          "players hold",
          live.shownBeat,
          news.beat,
          news.majority,
          news.reports
        );
        live.done = true;
      } else if (news.outcome == moho::EStateVote::NoMajority) {
        Say(
          "LIVE: beat {}: the simulating players' states differ and none is held by most of them ({} of {} at most)",
          news.beat,
          news.majority,
          news.reports
        );
      }
      std::fflush(stdout);
    }

    /**
     * `--live-eject-seconds`: what a player's vote does in the game, for a player whose link stays down or who has
     * held the game up that long (the game offers the vote then; a killed process's link takes far longer to fail).
     */
    void EjectSilentPlayers(
      SLive& live,
      const double now
    )
    {
      const moho::SClientBottleneckInfo waiting = live.manager->GetBottleneckInfo();
      const bool held =
        (waiting.mType == moho::SClientBottleneckInfo::Data || waiting.mType == moho::SClientBottleneckInfo::Ack) &&
        static_cast<double>(waiting.mFloat) >= live.options.ejectSeconds * 1000.0;
      for (const auto& peer : live.peers) {
        if (held && !peer->ejected) {
          moho::IClient* const client = live.manager->GetClientWithData(peer->uid);
          if (client != nullptr && waiting.mSubobj.Contains(static_cast<unsigned int>(client->GetIndex()))) {
            Say(
              "LIVE: ejecting player {} at beat {}: the game has waited {:.1f} s for it",
              peer->uid,
              live.shownBeat,
              static_cast<double>(waiting.mFloat) / 1000.0
            );
            live.manager->EjectWithBeat(*client);
            peer->ejected = true;
            continue;
          }
        }
        if (peer->Reached()) {
          peer->downSince = -1.0;
          continue;
        }
        if (peer->downSince < 0.0) {
          peer->downSince = now;
        }
        if (peer->ejected || now - peer->downSince < live.options.ejectSeconds) {
          continue;
        }
        if (moho::IClient* const client = live.manager->GetClientWithData(peer->uid); client != nullptr) {
          Say(
            "LIVE: ejecting player {} at beat {}: its link has been down {:.1f} s",
            peer->uid,
            live.shownBeat,
            now - peer->downSince
          );
          live.manager->EjectWithBeat(*client);
        }
        peer->ejected = true;
      }
    }

    /**
     * Issue #725 (`--live-takeover-seconds`): a kept seat whose player doesn't play it is ejected here, when the game
     * has waited that long for it or another simulating player has asked to eject it.
     */
    void EjectStuckSeats(
      SLive& live
    )
    {
      const moho::SClientBottleneckInfo waiting = live.manager->GetBottleneckInfo();
      const bool waits =
        waiting.mType == moho::SClientBottleneckInfo::Data || waiting.mType == moho::SClientBottleneckInfo::Ack;
      const double waited = waits ? static_cast<double>(waiting.mFloat) / 1000.0 : 0.0;
      bool held = false;
      std::vector<moho::CClientBase*> stuck;
      {
        std::scoped_lock lock(live.manager->mLock);
        for (std::size_t index = 0; index < live.manager->mClients.size(); ++index) {
          moho::CClientBase* const seat = live.manager->mClients[index];
          if (
            seat == nullptr || live.manager->mSeatSource[index] < 0 || seat->mEjected || seat->mEjectPending ||
            seat == live.manager->mLocalClient
          ) {
            continue;
          }
          // Until its first beat the seat's player is loading the save; after it, it is a player like any other.
          const bool loading = live.manager->mAdmission.seat == static_cast<std::int32_t>(index);
          const double limit =
            loading || live.options.ejectSeconds <= 0.0 ? live.options.takeoverSeconds : live.options.ejectSeconds;
          const bool late =
            limit > 0.0 && waited >= limit && waiting.mSubobj.Contains(static_cast<unsigned int>(index));
          if (late || !seat->mEjectRequests.empty()) {
            held = held || late;
            stuck.push_back(seat);
          }
        }
      }
      for (moho::CClientBase* const seat : stuck) {
        Say(
          "LIVE: ejecting the player on seat {} ({}) at beat {}: {}",
          seat->GetIndex(),
          seat->GetNickname().c_str(),
          live.shownBeat,
          held ? "the game has waited too long for it" : "another simulating player ejects it"
        );
        live.manager->EjectWithBeat(*seat);
      }
      if (!stuck.empty()) {
        std::fflush(stdout);
      }
    }

    /**
     * Issue #723 (`--live-keep-ejected`): a simulating player that was ejected is a carried player from here on. It
     * has no host yet: `MoveCarriedPlayers` gives it the first simulating player still in the game, which ends its
     * source if it doesn't come to anyone in time.
     */
    void AdoptEjectedPlayers(
      SLive& live,
      const double now
    )
    {
      for (SStandby& standby : live.standby) {
        if (standby.adopted) {
          continue;
        }
        const std::int32_t since =
          live.manager->mBecameCarriedAtBeat[standby.player.source & 0xFFu].load(std::memory_order_relaxed);
        if (since <= 0) {
          continue;
        }
        standby.adopted = true;
        standby.player.lastLinkAt = now;
        moho::SIM_StateVoteVoterGone(static_cast<std::int32_t>(standby.player.source));
        Say(
          "LIVE: player {} was ejected at beat {} and keeps its army: it is a carried player from here on",
          standby.player.uid,
          since
        );
        live.carried.push_back(standby.player);
      }
    }

    /**
     * A carried player whose host has left goes to the first simulating player still in the game. Every simulating
     * player works this out the same way, so exactly one of them gives its orders from then on.
     */
    void MoveCarriedPlayers(
      SLive& live,
      const double now
    )
    {
      for (SCarried& carried : live.carried) {
        moho::IClient* const host = live.manager->GetClient(carried.hostClient);
        if (host != nullptr && host->NoEjectionPending()) {
          continue;
        }
        const int count = static_cast<int>(live.manager->NumberOfClients());
        for (int index = 0; index < count; ++index) {
          moho::IClient* const client = live.manager->GetClient(index);
          if (client == nullptr || !client->NoEjectionPending()) {
            continue;
          }
          // Issue #725: a player that took its kept seat serves nobody yet.
          if (live.manager->mSeatSource[static_cast<std::size_t>(index)] >= 0) {
            continue;
          }
          Say(
            "LIVE: carried player {} moves from client {} to client {}{} at beat {}",
            carried.uid,
            carried.hostClient,
            index,
            index == live.clientIndex ? " (this player)" : "",
            live.shownBeat
          );
          carried.hostClient = index;
          carried.lastLinkAt = now; // the time it gets to come starts here
          if (index == live.clientIndex) {
            carried.takenOverAtBeat = live.shownBeat;
          }
          break;
        }
      }
    }

    /**
     * Issue #721: tells a player that came over connection `session` how many of its orders are in the game, once no
     * other can come in from here or from another host, so it gives the rest again.
     */
    void TellOrdersIn(
      SLive& live,
      SCarried& carried,
      const std::uint32_t session
    )
    {
      const auto source = static_cast<moho::CommandSourceId>(carried.source);
      if (carried.settlingSession != session) {
        carried.settlingSession = session;
        carried.settling.reset();
      }
      if (!carried.settling) {
        // What it sent over an earlier connection to this process goes in first.
        if (!live.hosting->net->Intake().AllTaken(carried.uid)) {
          return;
        }
        carried.settling = live.manager->BeginOrdersSettling();
      }
      const std::optional<std::int64_t> orders = live.manager->CarriedOrdersSettled(source, *carried.settling);
      if (!orders) {
        return;
      }
      carried.toldSession = session;
      carried.settling.reset();
      if (*orders < 0) {
        Say(
          "LIVE: carried player {} came at beat {}, and this player doesn't know how many of its orders are in the "
          "game",
          carried.uid,
          live.shownBeat
        );
        return;
      }
      std::vector<std::uint8_t> message;
      remote::net::ByteWriter writer(message);
      writer.Byte(static_cast<std::uint8_t>(remote::net::ESeatMessage::OrdersIn));
      writer.Varint(static_cast<std::uint64_t>(*orders));
      live.hosting->net->QueueForSession(carried.uid, session, std::move(message));
      Say(
        "LIVE: carried player {} is told at beat {} that {} of its orders are in the game",
        carried.uid,
        live.shownBeat,
        *orders
      );
    }

    /**
     * Issue #720: the simulating player that last spoke for a carried player serves it. A player that takes one in says
     * so in the stream at once, and the one that serves a player it has had no link to for
     * `--live-carried-gone-seconds` ends its command source, as a lockstep player that stays away is ejected.
     */
    void ServeCarriedPlayers(
      SLive& live,
      const double now
    )
    {
      const std::vector<server::CServerNet::SSeatState> seats = live.hosting->net->Seats();
      // The players of a running game that this player takes its seat in have loaded long ago.
      const bool waitOver =
        live.takesSeat || SecondsSince(live.hosting->since) >= std::max(live.options.waitPlayersSeconds, 0.0);
      for (SCarried& carried : live.carried) {
        if (carried.left) {
          continue;
        }
        const int speaker = live.manager->mCarriedSpeaker[carried.source & 0xFFu].load(std::memory_order_relaxed);
        if (speaker >= 0 && speaker != carried.hostClient) {
          if (
            moho::IClient* const client = live.manager->GetClient(speaker);
            client != nullptr && client->NoEjectionPending()
          ) {
            Say(
              "LIVE: carried player {} is served by client {}{} from beat {} (it was client {})",
              carried.uid,
              speaker,
              speaker == live.clientIndex ? " (this player)" : "",
              live.shownBeat,
              carried.hostClient
            );
            carried.hostClient = speaker;
            carried.lastLinkAt = now;
          }
        }
        bool playsHere = false;
        bool linked = false;
        bool absenceCounts = true;
        std::uint32_t session = 0;
        double silentSeconds = 0.0;
        for (const server::CServerNet::SSeatState& seat : seats) {
          if (seat.uid == carried.uid) {
            playsHere = seat.playsHere;
            session = seat.sessions;
            silentSeconds = seat.silentSeconds;
            linked = seat.joined && !seat.lost && !seat.gone;
            absenceCounts = AbsenceCounts(seat, live.shownBeat, waitOver);
          }
        }
        // Only on arriving: a link that went quiet still counts as playing here until it times out, and by then the
        // player may be served elsewhere.
        const bool newSession = playsHere && carried.playedSession != session;
        carried.playedSession = playsHere ? session : carried.playedSession;
        // Issue #721: two hosts' words in one beat can leave the game with the other one, though the player is here.
        const bool elsewhere =
          live.manager->CarriedElsewhere(static_cast<moho::CommandSourceId>(carried.source)) && !newSession;
        if (!elsewhere || !playsHere) {
          carried.elsewhereAt = -1.0;
        } else if (carried.elsewhereAt < 0.0) {
          carried.elsewhereAt = now;
        }
        constexpr double kElsewhereSeconds = 1.0;
        constexpr double kStillHeardSeconds = 0.6; // its game says something every quarter second
        const bool stillHere = carried.elsewhereAt >= 0.0 && now - carried.elsewhereAt >= kElsewhereSeconds &&
          silentSeconds < kStillHeardSeconds;
        if (elsewhere && !playsHere) {
          // What it sent here last goes to the host it is at now, from its own game.
          live.hosting->net->Intake().Forget(carried.uid);
        }
        if (stillHere || (newSession && carried.hostClient != live.clientIndex)) {
          carried.elsewhereAt = -1.0;
          // It came to this player: an empty turn under its source says so to every simulating player.
          const moho::CClientManagerImpl::CarriedOrders scope(
            *live.manager,
            static_cast<moho::CommandSourceId>(carried.source),
            moho::CClientManagerImpl::CarriedOrders::EPurpose::Arrival
          );
          Say(
            "LIVE: carried player {} plays from this player's views at beat {}: this player speaks for it",
            carried.uid,
            live.shownBeat
          );
        }
        if (playsHere && carried.toldSession != session) {
          TellOrdersIn(live, carried, session);
        }
        if (carried.hostClient != live.clientIndex) {
          continue;
        }
        // Issue #725: a player on its way to its own seat is not gone.
        if (
          linked || !absenceCounts || live.manager->TakeoverPending(static_cast<moho::CommandSourceId>(carried.source))
        ) {
          carried.lastLinkAt = now;
          continue;
        }
        if (live.options.carriedGoneSeconds > 0.0 && now - carried.lastLinkAt >= live.options.carriedGoneSeconds) {
          moho::CClientManagerImpl::CarriedOrders scope(
            *live.manager, static_cast<moho::CommandSourceId>(carried.source)
          );
          scope.Terminate();
          carried.left = true;
          Say(
            "LIVE: carried player {} has had no link to this player for {:.0f} s: this player ends its source at beat "
            "{}{}",
            carried.uid,
            now - carried.lastLinkAt,
            live.shownBeat,
            scope.Active() ? "" : " (it had ended already)"
          );
        }
      }
      std::fflush(stdout);
    }

    /**
     * The carried players' orders that are due, for those this player carries: one unit moved per order, each order
     * in place of the unit's earlier ones, so a unit walks for as long as orders for it arrive.
     */
    void GiveCarriedOrders(
      SLive& live,
      const double now
    )
    {
      moho::CMarshaller marshaller(live.manager);
      for (SCarried& carried : live.carried) {
        if (carried.hostClient != live.clientIndex) {
          // Its schedule runs on with the game, so a later host doesn't give the orders an earlier one gave.
          while (carried.nextScheduled < live.carriedSchedule.size() &&
                 live.carriedSchedule[carried.nextScheduled].at <= now) {
            ++carried.nextScheduled;
          }
          continue;
        }
        if (
          !carried.left && live.options.carriedLeaveBeat > 0 && carried.uid == live.options.carriedLeaveUid &&
          live.shownBeat >= live.options.carriedLeaveBeat
        ) {
          // The carried player leaves: its host ends its source, as an ejected client's own source is ended.
          moho::CClientManagerImpl::CarriedOrders scope(
            *live.manager, static_cast<moho::CommandSourceId>(carried.source)
          );
          scope.Terminate();
          carried.left = true;
          Say(
            "LIVE: carried player {} leaves at beat {}: this player ends its source{}",
            carried.uid,
            live.shownBeat,
            scope.Active() ? "" : " (it had ended already)"
          );
        }
        while (carried.nextScheduled < live.carriedSchedule.size() &&
               live.carriedSchedule[carried.nextScheduled].at <= now) {
          const SScheduled& due = live.carriedSchedule[carried.nextScheduled++];
          moho::CClientManagerImpl::CarriedOrders scope(
            *live.manager, static_cast<moho::CommandSourceId>(carried.source)
          );
          for (int i = 0; i < due.count; ++i) {
            if (carried.units.empty() || !scope.Active()) {
              ++carried.ordersSkipped;
              continue;
            }
            auto it = carried.units.upper_bound(carried.unitCursor);
            if (it == carried.units.end()) {
              it = carried.units.begin();
            }
            carried.unitCursor = it->first;
            const SUnit& unit = it->second;
            moho::BVSet<moho::EntId, moho::EntIdUniverse> entities{};
            (void)entities.Bits().Add(it->first);
            moho::SSTICommandIssueData data(moho::EUnitCommandType::UNITCOMMAND_Move);
            data.nextCommandId =
              static_cast<std::int32_t>((carried.source << 24u) | (carried.nextCommand++ & 0x00FFFFFFu));
            data.mTarget.mType = moho::EAiTargetType::AITARGET_Ground;
            const float step = (carried.ordersGiven % 2u) == 0u ? 8.0f : -8.0f;
            data.mTarget.mPos =
              moho::math::Vector3f(unit.placed ? unit.x + step : 256.0f, 0.0f, unit.placed ? unit.z : 256.0f);
            marshaller.IssueCommand(entities, data, true);
            ++carried.ordersGiven;
          }
        }
      }
    }
  } // namespace

  namespace
  {
    [[nodiscard]] bool StillPlays(
      SLive& live,
      const SPeer& peer
    )
    {
      if (peer.ejected || live.manager == nullptr) {
        return !peer.ejected; // before the game everybody does
      }
      moho::IClient* const client = live.manager->GetClientWithData(peer.uid);
      return client != nullptr && client->NoEjectionPending();
    }

    /**
     * This player's own window: a new one for one that crashed, and the end of the game for one that was closed.
     */
    void LookAtWindow(
      SLive& live
    )
    {
      if (!live.window || live.done) {
        return;
      }
      std::string cantGoOn;
      for (const auto& peer : live.peers) {
        const bool onOwnLink = peer->connected.load();
        if (peer->tunnelled.load() && peer->link && onOwnLink != peer->onOwnLink) {
          peer->onOwnLink = onOwnLink;
          Say(
            "LIVE: player {} is reached {} (beat {})",
            peer->uid,
            onOwnLink ? "over a link of this program's own" : "through this PC's game again",
            live.shownBeat
          );
        }
        if (peer->tunnelled.load() && !onOwnLink && StillPlays(live, *peer)) {
          cantGoOn = std::format("player {} was reached through it only", peer->uid);
        }
      }
      const CGameWindow::SNews news = live.window->Look(cantGoOn);
      if (news.what == CGameWindow::ENews::None) {
        return;
      }
      for (const auto& peer : live.peers) {
        peer->tunnelled.store(false); // the lobby's links went with the window
      }
      Say("LIVE: {} (beat {})", news.text, live.shownBeat);
      std::fflush(stdout);
      if (news.what == CGameWindow::ENews::Gone) {
        live.done = true;
      }
    }
  } // namespace

  void LIVE_OnFrame(
    moho::ISTIDriver& driver
  )
  {
    if (!sLive || !sLive->playing) {
      return;
    }
    SLive& live = *sLive;
    if (live.hosting) {
      live.hosting->driverMade.store(true, std::memory_order_release);
    }
    LookAtWindow(live);
    const double now = SecondsSince(live.playStart);
    if (now >= live.nextLinkLog) {
      WriteLinkLine(live, now);
      live.nextLinkLog = now + 1.0;
    }
    if (live.options.ejectSeconds > 0.0) {
      EjectSilentPlayers(live, now);
    }
    EjectStuckSeats(live);
    if (live.hosting && live.hosting->ownSeat && !live.done) {
      if (live.hosting->ownSeat->Left()) {
        Say("LIVE: this player's own game left: leaving the game at beat {}", live.shownBeat);
        std::fflush(stdout);
        live.done = true;
      }
      // A window that only went quiet (minimised, hung, its link cut) leaves this program in the game: it is this
      // PC's part of the simulation. It ends with the game's process (platform::process::Child), or, with
      // --live-window, when that was closed; for one that crashed it starts another (`LookAtWindow`).
    }
    if (live.hosting) {
      // The carried players' speed limits go into this player's own speed report, so the lockstep game paces to them.
      const auto slowest = live.hosting->net->SlowestSpeedLimit();
      const int limit = slowest ? slowest->first : moho::CSimDriver::kNoCarriedSpeedLimit;
      if (limit != live.hosting->speedLimit) {
        live.hosting->speedLimit = limit;
        static_cast<moho::CSimDriver&>(driver).SetCarriedSpeedLimit(limit);
        if (slowest) {
          Say(
            "LIVE: host: beat {}: carried player {} shows the game at speed {:+d} at most; this player reports no more",
            live.shownBeat,
            slowest->second,
            limit
          );
        } else {
          Say("LIVE: host: beat {}: no carried player limits the speed any more", live.shownBeat);
        }
        std::fflush(stdout);
      }
    }
    AdoptEjectedPlayers(live, now);
    // Issue #725: a carried player that has its own seat now is nobody's to carry.
    for (SCarried& carried : live.carried) {
      const int since = live.manager->mBecameSimulatingAtBeat[carried.source & 0xFFu].load(std::memory_order_relaxed);
      if (since > 0 && !carried.left) {
        carried.left = true;
        Say(
          "LIVE: carried player {} simulates from beat {} on seat {}: its orders come in its own stream (beat {} shown "
          "here)",
          carried.uid,
          since,
          carried.seat,
          live.shownBeat
        );
        std::fflush(stdout);
      }
    }
    if (!live.carried.empty()) {
      MoveCarriedPlayers(live, now);
      if (live.hosting) {
        ServeCarriedPlayers(live, now);
      }
      GiveCarriedOrders(live, now);
    }
    // Issue #725: a player taking its seat gives no orders before its game plays live.
    if (live.takesSeat && live.manager->RejoinCatchingUp()) {
      return;
    }
    while (live.nextScheduled < live.schedule.size() && live.schedule[live.nextScheduled].at <= now) {
      const SScheduled& due = live.schedule[live.nextScheduled++];
      for (int i = 0; i < due.count; ++i) {
        if (live.units.empty()) {
          ++live.ordersSkipped;
          continue;
        }
        // The units in turn; each order moves one 8 world units east or west of where it was last seen, as the
        // server's test player orders its units.
        auto it = live.units.upper_bound(live.unitCursor);
        if (it == live.units.end()) {
          it = live.units.begin();
        }
        live.unitCursor = it->first;
        const SUnit& unit = it->second;
        moho::BVSet<moho::EntId, moho::EntIdUniverse> entities{};
        (void)entities.Bits().Add(it->first);
        moho::SSTICommandIssueData data(moho::EUnitCommandType::UNITCOMMAND_Move);
        data.nextCommandId = static_cast<std::int32_t>((live.source << 24u) | (live.nextCommand++ & 0x00FFFFFFu));
        data.mTarget.mType = moho::EAiTargetType::AITARGET_Ground;
        const float step = (live.orders.size() % 2u) == 0u ? 8.0f : -8.0f;
        data.mTarget.mPos =
          moho::math::Vector3f(unit.placed ? unit.x + step : 256.0f, 0.0f, unit.placed ? unit.z : 256.0f);
        SOrder order;
        order.seq = static_cast<std::uint32_t>(live.orders.size());
        order.givenAt = SecondsSince(live.playStart);
        order.givenBeat = live.shownBeat;
        order.issueBeat = static_cast<int>(driver.IssueCommand(entities, data, false));
        order.burst = due.count;
        live.orders.push_back(order);
      }
    }
  }

  void LIVE_OnSync(
    const moho::SSyncData& packet
  )
  {
    if (!sLive) {
      return;
    }
    SLive& live = *sLive;
    if (!live.playing) {
      live.playing = true;
      live.playStart = Clock::now();
    }
    const double now = SecondsSince(live.playStart);
    live.shownBeat = packet.mCurBeat;
    if (live.beatLog != nullptr) {
      std::println(live.beatLog, "{},{:.4f}", packet.mCurBeat, now);
    }
    if (live.options.beatWorkMs > 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(live.options.beatWorkMs));
    }
    if (live.hosting) {
      live.hosting->net->NoteBeat(packet.mCurBeat);
      const int simRate = live.manager->GetSimRate();
      live.hosting->views->SetFrameSimRate(simRate); // the carried players' display paces by it
      if (simRate != live.hosting->shownSimRate) {
        Say(
          "LIVE: host: beat {}: the game's speed is {} (was {})", packet.mCurBeat, simRate, live.hosting->shownSimRate
        );
        live.hosting->shownSimRate = simRate;
      }
      for (const std::string& line : live.hosting->net->TakeNews()) {
        Say("LIVE: host: beat {}: {}", packet.mCurBeat, line);
        std::fflush(stdout);
      }
    }
    for (const moho::SCreateUnitParams& unit : packet.mNewUnits) {
      const std::uint32_t id = unit.mEntityId;
      if ((id >> 28u) == 0u && static_cast<int>((id >> 20u) & 0xFFu) == live.army) {
        live.units.emplace(id, SUnit{});
      }
      for (SCarried& carried : live.carried) {
        if ((id >> 28u) == 0u && static_cast<int>((id >> 20u) & 0xFFu) == carried.army) {
          carried.units.emplace(id, SUnit{});
        }
      }
    }
    for (const moho::SEntityVariableUpdateEntry& update : packet.mEntityUpdates) {
      if (auto it = live.units.find(update.mEntityId); it != live.units.end()) {
        it->second.x = update.mVariableData.mCurTransform.pos_.x;
        it->second.z = update.mVariableData.mCurTransform.pos_.z;
        it->second.placed = true;
      }
      for (SCarried& carried : live.carried) {
        if (auto it = carried.units.find(update.mEntityId); it != carried.units.end()) {
          if (it->second.placed && carried.hostClient == live.clientIndex) {
            const float dx = update.mVariableData.mCurTransform.pos_.x - it->second.x;
            const float dz = update.mVariableData.mCurTransform.pos_.z - it->second.z;
            carried.movedCarriedHere += std::sqrt(dx * dx + dz * dz);
          }
          it->second.x = update.mVariableData.mCurTransform.pos_.x;
          it->second.z = update.mVariableData.mCurTransform.pos_.z;
          it->second.placed = true;
        }
      }
    }
    for (const moho::EntId id : packet.mDeleteIds) {
      live.units.erase(static_cast<std::uint32_t>(id));
      for (SCarried& carried : live.carried) {
        carried.units.erase(static_cast<std::uint32_t>(id));
      }
    }
    // Orders whose beat is now shown.
    for (std::size_t i = live.firstUnshown; i < live.orders.size(); ++i) {
      SOrder& order = live.orders[i];
      if (order.shownAt < 0.0 && order.issueBeat >= 0 && packet.mCurBeat >= order.issueBeat) {
        order.shownAt = now;
        order.shownBeat = packet.mCurBeat;
      }
    }
    while (live.firstUnshown < live.orders.size() && live.orders[live.firstUnshown].shownAt >= 0.0) {
      ++live.firstUnshown;
    }
    if (live.options.stopBeat > 0 && packet.mCurBeat >= live.options.stopBeat) {
      live.done = true;
    }
    for (const moho::SStateVoteNews& news : moho::SIM_TakeStateVoteNews()) {
      ActOnStateVote(live, news);
    }
    if (
      live.hosting && live.options.hostAlterBeat > 0 && packet.mCurBeat >= live.options.hostAlterBeat &&
      !remote::gTestAlterViews.exchange(true)
    ) {
      Say(
        "LIVE: host: beat {}: this host's views carry altered values from here (--live-host-alter-beat)",
        packet.mCurBeat
      );
      std::fflush(stdout);
    }
    if (live.options.quitBeat > 0 && packet.mCurBeat >= live.options.quitBeat) {
      // As a crash: nothing is sent, no link is closed, and the others find out from the silence.
      Say("LIVE: quitting at beat {} without leaving the game (--live-quit-beat)", packet.mCurBeat);
      std::fflush(stdout);
      std::_Exit(0);
    }
  }

  bool LIVE_PlayersLoaded()
  {
    // A player that takes its seat in a running game has no first beat to hold.
    if (!sLive || !sLive->hosting || sLive->takesSeat || sLive->options.waitPlayersSeconds <= 0.0) {
      return true;
    }
    SLive& live = *sLive;
    LookAtWindow(live);
    SHosting& hosting = *live.hosting;
    const double waited = SecondsSince(hosting.since);
    std::string missing;
    const std::vector<server::CServerNet::SSeatState> seats = hosting.net->Seats();
    if (seats.empty() && waited < live.options.waitPlayersSeconds) {
      return false; // its thread hasn't looked at them yet
    }
    for (const server::CServerNet::SSeatState& seat : seats) {
      bool mine = hosting.ownSeat && seat.uid == live.options.uid;
      for (const SCarried& carried : live.carried) {
        mine = mine || (carried.uid == seat.uid && carried.hostClient == live.clientIndex && !carried.left);
      }
      if (mine && FirstBeatWaitsFor(seat)) {
        missing += (missing.empty() ? "" : ", ") + std::to_string(seat.uid);
      }
    }
    if (missing.empty()) {
      Say("LIVE: this player's players have loaded after {:.1f} s: ready for the first beat", waited);
      std::fflush(stdout);
      return true;
    }
    if (waited >= live.options.waitPlayersSeconds) {
      Say("LIVE: ready for the first beat without player(s) {}: waited {:.0f} s for them", missing, waited);
      std::fflush(stdout);
      return true;
    }
    if (!hosting.waitSaid) {
      hosting.waitSaid = true;
      Say("LIVE: the first beat waits for player(s) {} to load", missing);
      std::fflush(stdout);
    }
    return false;
  }

  bool LIVE_Done() noexcept
  {
    return sLive && sLive->done;
  }

  void LIVE_Finish()
  {
    if (!sLive || sLive->finished) {
      return;
    }
    SLive& live = *sLive;
    live.finished = true;
    if (!live.options.orderLogPath.empty()) {
      if (std::FILE* file = std::fopen(live.options.orderLogPath.c_str(), "w"); file != nullptr) {
        std::println(file, "seq,given_s,given_beat,issue_beat,shown_s,shown_beat,burst");
        for (const SOrder& order : live.orders) {
          std::println(
            file,
            "{},{:.4f},{},{},{:.4f},{},{}",
            order.seq,
            order.givenAt,
            order.givenBeat,
            order.issueBeat,
            order.shownAt,
            order.shownBeat,
            order.burst
          );
        }
        std::fclose(file);
      }
    }
    std::size_t shown = 0;
    for (const SOrder& order : live.orders) {
      shown += order.shownAt >= 0.0 ? 1u : 0u;
    }
    Say(
      "LIVE: {} orders given, {} shown, {} due with no unit; last beat shown {}",
      live.orders.size(),
      shown,
      live.ordersSkipped,
      live.shownBeat
    );
    for (const SCarried& carried : live.carried) {
      Say(
        "LIVE: carried player {}: {} orders given by this player, {} due with no unit, {} unit(s) at the end, "
        "carried by client {} at the end, taken over at beat {}, its units moved {:.1f} while this player carried it, "
        "{} orders of its own in the game",
        carried.uid,
        carried.ordersGiven,
        carried.ordersSkipped,
        carried.units.size(),
        carried.hostClient,
        carried.takenOverAtBeat,
        carried.movedCarriedHere,
        live.manager->mCarriedOrdersIn[carried.source & 0xFFu].load(std::memory_order_relaxed)
      );
    }
    if (live.takesSeat) { // it hosts no carried player, but the save told it how many of their orders are in
      for (unsigned int source = 0; source < 255u; ++source) {
        if (live.manager->mCarriedSources.Contains(source)) {
          Say(
            "LIVE: carried player of command source {}: {} orders of its own in the game",
            source,
            live.manager->mCarriedOrdersIn[source].load(std::memory_order_relaxed)
          );
        }
      }
    }
    if (live.beatLog != nullptr) {
      std::fclose(live.beatLog);
      live.beatLog = nullptr;
    }
    if (live.linkLog != nullptr) {
      WriteLinkLine(live, SecondsSince(live.playStart));
      std::fclose(live.linkLog);
      live.linkLog = nullptr;
    }
    if (live.hosting) {
      // The runner has taken the views off the sim's sync walk already.
      SHosting& hosting = *live.hosting;
      hosting.net->Stop(); // its counters are the network thread's
      hosting.views->Uninstall();
      Say(
        "LIVE: hosted {} carried player(s){}: {:.1f} MB sent, {} view lanes failed",
        hosting.carried,
        hosting.ownSeat ? " and this player's own game" : "",
        static_cast<double>(hosting.net->BytesSent()) / 1048576.0,
        hosting.views->Failures()
      );
      // What hosting costs this player's game: the sim's thread builds the carried armies' views after each beat.
      Say(
        "LIVE: host: the views of the carried armies took {:.2f} s to build over {} beats ({:.2f} ms a beat); this "
        "process used {:.1f} s of CPU",
        hosting.views->BuildSeconds(),
        live.shownBeat,
        live.shownBeat > 0 ? hosting.views->BuildSeconds() * 1000.0 / static_cast<double>(live.shownBeat) : 0.0,
        static_cast<double>(std::clock()) / static_cast<double>(CLOCKS_PER_SEC)
      );
      Say("LIVE: host: {}", hosting.net->Intake().Report());
      Say("LIVE: host: {}", hosting.views->LaneReport());
      Say("LIVE: host: {}", hosting.net->LinkReport());
      if (hosting.poseCheck) {
        Say(
          "LIVE: host: pose check: {}; {} units owed at the end",
          hosting.views->PoseCheckReport(),
          hosting.views->OwedPoses()
        );
      }
      for (const server::CServerNet::SSeatState& seat : hosting.net->Seats()) {
        Say(
          "LIVE: host: carried player {} {}: joined {}, loaded {}, gone {}, from {}",
          seat.uid,
          seat.name,
          seat.joined,
          seat.loaded,
          seat.gone,
          seat.address.empty() ? "nowhere" : seat.address
        );
      }
      hosting.views.reset();
      hosting.net.reset();
      live.hosting.reset();
    }
    live.tickerStop.store(true);
    if (live.ticker.joinable()) {
      live.ticker.join();
    }
    if (live.tunnelReader.joinable()) {
      live.tunnelReader.join();
    }
    for (const auto& peer : live.peers) {
      // Inside the game they stay until the port closes: what it still sends would take the lobby's links instead.
      if (live.port == nullptr) {
        moho::NET_SetPeerTransport(nullptr, peer->address.addrHost, peer->address.portHost, nullptr);
      }
      if (peer->link) {
        peer->link->Close();
      }
    }
  }

  void LIVE_Forget()
  {
    LIVE_Finish();
    if (sLive && sLive->portUnused) {
      sLive->port->Destroy();
    }
    sLive.reset();
    // What the setup turned on for this game alone.
    moho::SIM_StartStateVote(std::span<const std::int32_t>{});
    moho::gSimTestAlterBeat.store(-1);
    moho::sSimSoundsForClients = false;
    sSaysInLog.store(false, std::memory_order_relaxed);
  }
} // namespace scfa::headless

#else // !SCFA_HEADLESS_LIVE

namespace scfa::headless
{
  bool LIVE_Available() noexcept
  {
    return false;
  }

  void LIVE_Say(
    const std::string& line
  )
  {
    std::println("{}", line);
  }

  std::expected<SLiveSetup, std::string> LIVE_Setup(
    const SLiveOptions&
  )
  {
    return std::unexpected("this headless has no live lockstep mode (built without SCFA_HEADLESS_LIVE)");
  }

  std::expected<void, std::string> LIVE_HostCarried(
    const remote::wire::SContentTables&,
    moho::RRuleGameRules&,
    float,
    float,
    int,
    bool,
    bool
  )
  {
    return {};
  }

  void LIVE_OnFrame(
    moho::ISTIDriver&
  )
  {}

  void LIVE_OnSync(
    const moho::SSyncData&
  )
  {}

  bool LIVE_PlayersLoaded()
  {
    return true;
  }

  bool LIVE_Done() noexcept
  {
    return false;
  }

  void LIVE_Finish() {}

  void LIVE_Forget() {}
} // namespace scfa::headless

#endif
