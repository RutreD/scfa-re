// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A player joins a lobby (issue #805): the messages of a join between two real connections, over two real peer links in
// this process, on a path that loses, delays, reorders and repeats datagrams. Each of the three ways that a game's
// datagrams can take: the shipped packets, the game channel and the redundant lane, with the switch onto the lane
// before, between and after the joiner's two messages. And what becomes of each datagram that never reaches the lobby.
//
// Build: cmake --build --preset clang-x64-release --target scfa_lobby_join_tests
// Run:   build\clang-x64-release\tests\scfa_lobby_join_tests.exe   (SCFA_LOBBY_JOINS: how many joins of each kind)

#include "NetTestSupport.h"

#include "moho/net/CMessage.h"
#include "moho/net/CNetUDPConnection.h"
#include "moho/net/CNetUDPConnector.h"
#include "moho/net/Common.h"
#include "moho/net/IMessageReceiver.h"
#include "moho/net/INetConnection.h"
#include "moho/net/INetConnector.h"
#include "moho/net/NetConVars.h"
#include "moho/net/NetPeerTransport.h"
#include "netlink/Link.h"
#include "remote/net/Datagram.h"
#include "remote/net/DatagramCounts.h"
#include "scfa/core/utils/Logging.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace moho;

namespace
{
  namespace nl = scfa::netlink;
  using Clock = std::chrono::steady_clock;

  constexpr unsigned kMessageType = 100;
  constexpr int kAtOnce = 24;

  std::atomic<bool> gPathImpaired{false}; // a link said that the path's losses and delays are on

  enum class Way : std::uint8_t
  {
    Shipped,
    GameChannel,
    LaneBefore,
    LaneBetween,
    LaneAfter,
  };

  /**
   * The path between every two links of this program: 2 ms and up to 20 ms more, which reorders, and a tenth lost.
   * netlink reads the file's name once, at its first datagram.
   */
  void ImpairThePath()
  {
    static const bool done = [] {
      const std::string file = (std::filesystem::path(::testing::TempDir()) / "scfa_lobby_join_path.txt").string();
      std::ofstream(file) << "2000 20000 0.10 0";
#if SCFA_PLATFORM_WINDOWS
      (void)_putenv_s("SCFA_NETLINK_TEST_SHAPING", file.c_str());
#else
      (void)setenv("SCFA_NETLINK_TEST_SHAPING", file.c_str(), 1);
#endif
      return true;
    }();
    (void)done;
  }

  struct Inbox final : IMessageReceiver
  {
    std::mutex mutex;
    std::vector<std::string> got;

    void ReceiveMessage(
      CMessage* const message,
      CMessageDispatcher*
    ) override
    {
      if (static_cast<std::uint8_t>(message->mBuff[0]) != kMessageType) {
        return; // the connection's own: made, lost
      }
      const std::lock_guard lock(mutex);
      got.emplace_back(reinterpret_cast<const char*>(&message->mBuff[3]), message->GetSize() - 3);
    }

    [[nodiscard]] std::vector<std::string> All()
    {
      const std::lock_guard lock(mutex);
      return got;
    }
  };

  struct LinkTransport final : INetPeerTransport
  {
    std::shared_ptr<nl::Link> link;

    void SendDatagram(
      const void* const data,
      const std::size_t size
    ) override
    {
      (void)link->Send(data, size);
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
   * One player's end: the connector of its game and its link to the other.
   */
  struct Player
  {
    std::uint32_t address = 0; // what the other one's game calls it
    CNetUDPConnector* connector = nullptr;
    INetConnection* connection = nullptr;
    std::shared_ptr<nl::Link> link;
    Inbox inbox;

    void Say(
      const std::string& body
    ) const
    {
      CMessage message(MessageType(static_cast<std::uint8_t>(kMessageType)));
      message.Append(body.data(), body.size());
      connection->Write(message);
      connector->Push();
    }
  };

  /**
   * One join between a host and a joiner of their own.
   */
  class Join
  {
  public:
    Join(
      const Way way,
      const int number
    )
      : mWay(way)
      , mRandom(static_cast<unsigned>(number) + 1)
    {
      static std::atomic<std::uint32_t> sNext{0x7F010001u}; // 127.1.0.1 and on: each player another
      mHost.address = sNext.fetch_add(2);
      mJoiner.address = mHost.address + 1;
      const auto lane = way == Way::LaneBefore || way == Way::LaneBetween || way == Way::LaneAfter;
      nl::LinkOptions options;
      options.bindAddress = "127.0.0.1";
      options.ufragPrefix = nl::kOurUfragPrefix;
      options.redundancy = lane ? 2 : 0;
      options.gameChannel = way == Way::GameChannel;
      options.duplicateGapMs = lane ? -1 : number % 3 - 1; // once, twice at once, twice 1 ms apart
      options.localId = 1;
      options.remoteId = 2;
      options.offerer = true;
      mHost.link = Open(options, mJoiner);
      std::swap(options.localId, options.remoteId);
      options.offerer = false;
      mJoiner.link = Open(options, mHost);
    }

    ~Join()
    {
      for (Player* const player : {&mHost, &mJoiner}) {
        if (player->connection != nullptr) {
          player->connection->RemoveReceiver(kMessageType, kMessageType + 1, &player->inbox);
          player->connection->RemoveReceiver(200, 210, &player->inbox);
        }
      }
      if (mHost.connection != nullptr && mJoiner.connection != nullptr) {
        mHost.connection->Close();
        mJoiner.connection->Close();
        (void)Until([&] {
          return Acknowledged(mHost) && Acknowledged(mJoiner);
        });
      }
      for (Player* const player : {&mHost, &mJoiner}) {
        if (player->connector != nullptr) {
          const std::uint16_t port = player->connector->GetLocalPort();
          player->connector->Destroy();
          const Clock::time_point end = Clock::now() + net_test::kConnectorGoneWithin;
          while (!net_test::PortFree(port) && Clock::now() < end) {
            Tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
        }
      }
      for (Player* const player : {&mHost, &mJoiner}) {
        player->link->Close();
        NET_SetPeerTransport(nullptr, player->address, kPort, nullptr);
      }
    }

    Join(const Join&) = delete;
    Join& operator=(const Join&) = delete;

    /**
     * Empty: the joiner has a slot, and each message came once and in order.
     */
    [[nodiscard]] std::string Run()
    {
      mHost.link->Start();
      mJoiner.link->Start();
      if (!Until([&] {
        return mHost.link->IsConnected() && mJoiner.link->IsConnected();
      })) {
        return "the links did not connect";
      }
      mHoldLane = mWay == Way::LaneBetween || mWay == Way::LaneAfter;
      if (mWay == Way::LaneBefore && !OnLane()) {
        return "the links did not move onto the lane";
      }
      mHost.connector = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
      mJoiner.connector = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
      if (mHost.connector == nullptr || mJoiner.connector == nullptr) {
        return "no connector";
      }
      mJoiner.connection = mJoiner.connector->Connect(mHost.address, kPort);
      mHost.connection = mHost.connector->Accept(mJoiner.address, kPort);
      for (Player* const player : {&mHost, &mJoiner}) {
        player->connection->PushReceiver(kMessageType, kMessageType + 1, &player->inbox);
        player->connection->PushReceiver(200, 210, &player->inbox);
      }

      const std::string mods = "SetAvailableMods " + Letters(3000); // more than one datagram holds
      const std::string player = "AddPlayer " + Letters(400);
      mJoiner.Say("Join");
      if (!Until([&] {
        return !mHost.inbox.All().empty();
      })) {
        return Failed("no Join");
      }
      mHost.Say("Welcome");
      if (!Until([&] {
        return !mJoiner.inbox.All().empty();
      })) {
        return Failed("no Welcome");
      }
      mJoiner.Say(mods);
      if (mWay == Way::LaneBetween && !OnLane()) {
        return Failed("the links did not move onto the lane");
      }
      mJoiner.Say(player);
      if (mWay == Way::LaneAfter && !OnLane()) {
        return Failed("the links did not move onto the lane");
      }
      if (!Until([&] {
        return mHost.inbox.All().size() >= 3;
      })) {
        return Failed("no slot");
      }
      mHost.Say("SlotAssigned");
      if (!Until([&] {
        return mJoiner.inbox.All().size() >= 2;
      })) {
        return Failed("the joiner does not hear of the slot");
      }
      if (
        mHost.inbox.All() != std::vector<std::string>{"Join", mods, player} ||
        mJoiner.inbox.All() != std::vector<std::string>{"Welcome", "SlotAssigned"}
      ) {
        return Failed("a message came twice, changed or out of order");
      }
      for (const Player* const player : {&mHost, &mJoiner}) {
        const fa::recursive_mutex::scoped_lock lock{player->connector->lock_};
        if (static_cast<CNetUDPConnection*>(player->connection)->InGameChannel() != (mWay == Way::GameChannel)) {
          return "the join took another way";
        }
      }
      const bool lane = mWay != Way::Shipped && mWay != Way::GameChannel;
      if (lane && !Until([&] {
        return LaneTook(mHost) && LaneTook(mJoiner);
      })) {
        return "the lane counts nothing";
      }
      return {};
    }

  private:
    [[nodiscard]] std::string Letters(
      const std::size_t count
    )
    {
      std::string text(count, '\0');
      for (char& letter : text) {
        letter = static_cast<char>('a' + mRandom() % 26);
      }
      return text;
    }

    [[nodiscard]] static bool LaneTook(
      const Player& player
    )
    {
      return player.link->GetStats().laneReceived[scfa::remote::net::DatagramFate::Accepted] != 0;
    }

    [[nodiscard]] static bool Acknowledged(
      const Player& player
    )
    {
      const fa::recursive_mutex::scoped_lock lock{player.connector->lock_};
      auto* const connection = static_cast<CNetUDPConnection*>(player.connection);
      return net_test::StreamAcknowledged(player.connector, connection) &&
        (!connection->InGameChannel() ||
         connection->GameChannelReceiveSummary().find(", 0 bytes not acknowledged") != std::string::npos);
    }

    static constexpr std::uint16_t kPort = 1000;

    static std::shared_ptr<nl::Link> Open(
      const nl::LinkOptions& options,
      Player& other
    )
    {
      nl::LinkCallbacks callbacks;
      callbacks.onSignal = [&other](const nl::CandidatesMessage& message) {
        if (other.link) {
          other.link->OnSignal(message);
        }
      };
      callbacks.onData = [from = other.address](const std::uint8_t* const data, const std::size_t size) {
        NET_DeliverFromPeerTransport(nullptr, from, kPort, data, size); // as NetlinkPeers.cpp does
      };
      callbacks.onLog = [](const std::string& text) {
        if (text.starts_with("test shaping")) {
          gPathImpaired = true;
        }
      };
      auto transport = std::make_shared<LinkTransport>();
      transport->link = std::make_shared<nl::Link>(options, std::move(callbacks));
      NET_SetPeerTransport(nullptr, other.address, kPort, transport);
      return transport->link;
    }

    [[nodiscard]] std::string Failed(
      const std::string& what
    ) const
    {
      std::string text = what;
      for (const Player* const player : {&mHost, &mJoiner}) {
        const fa::recursive_mutex::scoped_lock lock{player->connector->lock_};
        text += std::format(
          "; {}: {}",
          player == &mHost ? "host" : "joiner",
          static_cast<CNetUDPConnection*>(player->connection)->GameChannelReceiveSummary()
        );
        text += "; " + static_cast<CNetUDPConnection*>(player->connection)->StreamLeftSummary();
      }
      return text;
    }

    void Tick()
    {
      for (const Player* const player : {&mHost, &mJoiner}) {
        // A link moves onto the lane at the first tick after the peer proved to be ours.
        if (!mHoldLane || !player->link->IsOurPeer()) {
          player->link->Tick();
        }
      }
    }

    template <class Done>
    bool Until(
      const Done& done
    )
    {
      const Clock::time_point end = Clock::now() + std::chrono::seconds(20);
      while (!done()) {
        if (Clock::now() >= end) {
          return false;
        }
        Tick();
        for (const Player* const player : {&mHost, &mJoiner}) {
          if (player->connector != nullptr) {
            player->connector->Pull();
            player->connector->Push();
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      return true;
    }

    [[nodiscard]] bool OnLane()
    {
      mHoldLane = false;
      return Until([&] {
        return mHost.link->GetStats().onLane && mJoiner.link->GetStats().onLane;
      });
    }

    Way mWay;
    std::minstd_rand mRandom;
    bool mHoldLane = false;
    Player mHost;
    Player mJoiner;
  };

  class Net_LobbyJoin : public ::testing::TestWithParam<Way>
  {};

  TEST_P(
    Net_LobbyJoin,
    EveryMessageOfAJoinArrivesOnceAndInOrder
  )
  {
    ImpairThePath();
    ASSERT_TRUE(NET_Init());
    net_GameChannel = 1;
    const char* const asked = std::getenv("SCFA_LOBBY_JOINS");
    const int joins = asked != nullptr ? std::atoi(asked) : 200;
    std::atomic<int> next{0};
    std::mutex mutex;
    std::vector<std::string> failed;
    {
      std::vector<std::jthread> threads;
      for (int thread = 0; thread < std::min(kAtOnce, joins); ++thread) {
        threads.emplace_back([&] {
          for (int number = next++; number < joins; number = next++) {
            const std::string why = Join(GetParam(), number).Run();
            if (!why.empty()) {
              const std::lock_guard lock(mutex);
              failed.push_back(std::format("join {}: {}", number, why));
            }
          }
        });
      }
    }
    EXPECT_TRUE(failed.empty()) << failed.size() << " of " << joins << " joins failed, the first: " << failed.front();
    EXPECT_TRUE(gPathImpaired);
  }

  INSTANTIATE_TEST_SUITE_P(
    Ways,
    Net_LobbyJoin,
    ::testing::Values(Way::Shipped, Way::GameChannel, Way::LaneBefore, Way::LaneBetween, Way::LaneAfter),
    [](const ::testing::TestParamInfo<Way>& way) -> std::string {
      switch (way.param) {
      case Way::Shipped:
        return "Shipped";
      case Way::GameChannel:
        return "GameChannel";
      case Way::LaneBefore:
        return "LaneBefore";
      case Way::LaneBetween:
        return "LaneBetween";
      case Way::LaneAfter:
        return "LaneAfter";
      }
      return "Unknown";
    }
  );

  struct LogLines final : scfa::LogTarget
  {
    std::mutex mutex;
    std::vector<std::string> lines;

    LogLines()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      const std::lock_guard lock(mutex);
      lines.emplace_back(message.c_str());
    }

    [[nodiscard]] std::string Find(
      const std::string& part
    )
    {
      const std::lock_guard lock(mutex);
      for (const std::string& line : lines) {
        if (line.find(part) != std::string::npos) {
          return line;
        }
      }
      return {};
    }
  };

  /**
   * To the other connector at once, as from `from`; the game channel without keys.
   */
  struct Wire final : INetPeerTransport
  {
    bool offersChannel = true;
    std::atomic<bool> cut{false};
    CNetUDPConnector* to = nullptr;
    std::uint32_t from = 0;
    std::mutex mutex;
    std::vector<std::uint8_t> lastOnChannel;

    void SendDatagram(
      const void* const data,
      const std::size_t size
    ) override
    {
      const auto* const bytes = static_cast<const std::uint8_t*>(data);
      if (size > 0 && bytes[0] == scfa::remote::net::kDatagramTag) {
        const std::lock_guard lock(mutex);
        lastOnChannel.assign(bytes, bytes + size);
      }
      if (!cut) {
        NET_DeliverFromPeerTransport(to, from, 1, data, size);
      }
    }

    [[nodiscard]] bool OffersGameChannel(
      scfa::remote::net::ChannelKeys&,
      bool& keyed
    ) const override
    {
      keyed = false;
      return offersChannel;
    }
  };

  /**
   * A datagram of the game channel with one piece of its stream, or none.
   */
  std::vector<std::uint8_t> Forge(
    const std::uint32_t sequence,
    const std::uint8_t flags,
    const std::vector<std::uint8_t>& payload = {}
  )
  {
    scfa::remote::net::DatagramHeader header;
    header.flags = flags;
    header.sequence = sequence;
    std::vector<std::uint8_t> datagram(scfa::remote::net::kHeaderSize);
    scfa::remote::net::WriteHeader(header, datagram.data());
    datagram.insert(datagram.end(), payload.begin(), payload.end());
    return datagram;
  }

  TEST(
    Net_LobbyJoin,
    EveryDroppedDatagramHasAReason
  )
  {
    using scfa::remote::net::DatagramFate;
    constexpr std::uint32_t kHost = 0xC6336401;   // 198.51.100.1
    constexpr std::uint32_t kJoiner = 0xC6336402; // 198.51.100.2
    constexpr std::uint32_t kNobody = 0xC6336403;
    ASSERT_TRUE(NET_Init());
    net_GameChannel = 1;
    LogLines log;
    auto* const host = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    auto* const joiner = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    ASSERT_TRUE(host != nullptr && joiner != nullptr);
    const std::uint16_t hostPort = host->GetLocalPort();
    const std::uint16_t joinerPort = joiner->GetLocalPort();
    const auto toHost = std::make_shared<Wire>();
    toHost->to = host;
    toHost->from = kJoiner;
    const auto toJoiner = std::make_shared<Wire>();
    toJoiner->to = joiner;
    toJoiner->from = kHost;
    NET_SetPeerTransport(host, kJoiner, 1, toJoiner);
    NET_SetPeerTransport(joiner, kHost, 1, toHost);

    CNetUDPConnection* connection = nullptr; // the host's, to the joiner
    const auto arrives = [host](const std::uint32_t from, const std::vector<std::uint8_t>& datagram) {
      NET_DeliverFromPeerTransport(host, from, 1, datagram.data(), datagram.size());
      std::vector<SNetDeliveredDatagram> waiting;
      do {
        for (const SNetDeliveredDatagram& d : waiting) { // the connector has not looked yet: back in its queue
          NET_DeliverFromPeerTransport(host, d.addrHost, d.portHost, d.bytes.data(), d.bytes.size());
        }
        waiting.clear();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        const fa::recursive_mutex::scoped_lock lock{host->lock_}; // it counts what it took while it holds this
        NET_TakeDeliveredDatagrams(host, waiting);
      } while (!waiting.empty());
    };
    const auto summary = [&] {
      const fa::recursive_mutex::scoped_lock lock{host->lock_};
      return connection->GameChannelReceiveSummary();
    };
    const auto count = [&](const DatagramFate fate) {
      const std::string text = summary();
      const std::size_t end = text.find(std::string(" ") + DatagramFateName(fate));
      if (end == std::string::npos) {
        return -1;
      }
      const std::size_t space = text.rfind(' ', end - 1);
      return std::atoi(text.c_str() + space + 1);
    };
    const std::vector<std::uint8_t> plain = Forge(1, 0);

    arrives(kNobody, plain);
    arrives(kJoiner, plain);
    connection = static_cast<CNetUDPConnection*>(host->Connect(kJoiner, 1));
    EXPECT_EQ(summary(), ""); // nothing known of this peer's channel until one of its datagrams has a connection
    arrives(kJoiner, plain);
    EXPECT_EQ(count(DatagramFate::NoConnection), 1) << summary();
    EXPECT_EQ(count(DatagramFate::WrongState), 1) << summary();
    EXPECT_NE(summary().find("the channel never started"), std::string::npos) << summary();

    INetConnection* const back = joiner->Accept(kHost, 1);
    Inbox inbox;
    connection->PushReceiver(kMessageType, kMessageType + 1, &inbox);
    connection->PushReceiver(200, 210, &inbox);
    back->PushReceiver(200, 210, &inbox);
    CMessage message(MessageType(static_cast<std::uint8_t>(kMessageType)));
    message.Append("AddPlayer", 9);
    back->Write(message);
    joiner->Push();
    ASSERT_TRUE(net_test::Pump(host, joiner, [&] {
      return !inbox.All().empty();
    }));
    EXPECT_GE(count(DatagramFate::Accepted), 1) << summary();

    std::vector<std::uint8_t> seen;
    {
      const std::lock_guard lock(toHost->mutex);
      seen = toHost->lastOnChannel;
    }
    const std::vector<std::uint8_t> outOfRange = {1, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 1, 1, 'x'};
    const struct
    {
      DatagramFate fate;
      std::vector<std::uint8_t> datagram;
    } rows[] = {
      {DatagramFate::Duplicate, seen},
      {DatagramFate::Unauthenticated, Forge(50'000, scfa::remote::net::kFlagEncrypted)},
      {DatagramFate::Malformed, {scfa::remote::net::kDatagramTag}},
      {DatagramFate::Accepted, Forge(100'000, scfa::remote::net::kFlagAckOnly)},
      {DatagramFate::TooOld, plain},
      {DatagramFate::Malformed, Forge(100'001, 0, outOfRange)}, // ends the channel
      {DatagramFate::Closed, plain},
    };
    for (const auto& row : rows) {
      const int before = count(row.fate);
      arrives(kJoiner, row.datagram);
      EXPECT_GE(count(row.fate), before + 1) << DatagramFateName(row.fate) << ": " << summary();
    }
    EXPECT_NE(summary().find("the peer broke the protocol"), std::string::npos) << summary();
    {
      const fa::recursive_mutex::scoped_lock lock{joiner->lock_}; // it sends while it holds this
      toHost->cut = true; // what the joiner sends by itself would be counted below too
    }
    {
      const fa::recursive_mutex::scoped_lock lock{host->lock_};
      std::vector<SNetDeliveredDatagram> waiting;
      NET_TakeDeliveredDatagrams(host, waiting); // what came before the cut
      connection->mState = kNetStateErrored; // over, and another join of the same player may follow
    }
    const int before = count(DatagramFate::WrongState);
    arrives(kJoiner, plain);
    EXPECT_EQ(count(DatagramFate::WrongState), before + 1) << summary();
    {
      const fa::recursive_mutex::scoped_lock lock{host->lock_}; // the host stands still, and too much comes
      std::vector<SNetDeliveredDatagram> waiting;
      NET_TakeDeliveredDatagrams(host, waiting);
      for (int i = 0; i < 4096 + 10; ++i) {
        NET_DeliverFromPeerTransport(host, kNobody, 1, plain.data(), plain.size());
      }
    }

    const std::string last = summary();
    connection->RemoveReceiver(kMessageType, kMessageType + 1, &inbox);
    connection->RemoveReceiver(200, 210, &inbox);
    back->RemoveReceiver(200, 210, &inbox);
    host->Destroy();
    joiner->Destroy();
    EXPECT_TRUE(net_test::PortFree(hostPort, net_test::kConnectorGoneWithin));
    EXPECT_TRUE(net_test::PortFree(joinerPort, net_test::kConnectorGoneWithin));
    EXPECT_NE(log.Find("198.51.100.2:1 game channel ends: "), "") << last;
    EXPECT_NE(log.Find(" game channel datagrams came from 198.51.100.3:1 while it had no connection"), "");
    EXPECT_NE(log.Find("NET: 10 datagrams from peers were dropped"), "")
      << log.Find("datagrams from peers were dropped");
  }

  /**
   * A joiner whose AddPlayer never reaches the host, on shipped packets or on the game channel.
   */
  struct CutOff
  {
    bool onChannel;
    std::uint32_t hostAddress;
    std::uint32_t joinerAddress;
    std::string line; // what the joiner's log says at the end
    CNetUDPConnector* host = nullptr;
    CNetUDPConnector* joiner = nullptr;
    std::uint16_t hostPort = 0;
    std::uint16_t joinerPort = 0;

    void Join()
    {
      host = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
      joiner = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
      ASSERT_TRUE(host != nullptr && joiner != nullptr);
      hostPort = host->GetLocalPort();
      joinerPort = joiner->GetLocalPort();
      const auto toHost = std::make_shared<Wire>();
      toHost->to = host;
      toHost->from = joinerAddress;
      toHost->offersChannel = onChannel;
      const auto toJoiner = std::make_shared<Wire>();
      toJoiner->to = joiner;
      toJoiner->from = hostAddress;
      toJoiner->offersChannel = onChannel;
      NET_SetPeerTransport(host, joinerAddress, 1, toJoiner);
      NET_SetPeerTransport(joiner, hostAddress, 1, toHost);
      INetConnection* const toPeer = joiner->Connect(hostAddress, 1);
      INetConnection* const atHost = host->Accept(joinerAddress, 1);
      Inbox inbox;
      atHost->PushReceiver(kMessageType, kMessageType + 1, &inbox);
      for (INetConnection* const connection : {toPeer, atHost}) {
        connection->PushReceiver(200, 210, &inbox);
      }
      const auto say = [&](const std::string& text) {
        CMessage message(MessageType(static_cast<std::uint8_t>(kMessageType)));
        message.Append(text.data(), text.size());
        toPeer->Write(message);
        joiner->Push();
      };
      const auto left = [&] {
        const fa::recursive_mutex::scoped_lock lock{joiner->lock_};
        return static_cast<CNetUDPConnection*>(toPeer)->StreamLeftSummary();
      };
      say("Join");
      EXPECT_TRUE(
        net_test::Pump(
          host,
          joiner,
          [&] {
        return !inbox.All().empty() && left().empty();
      }
        )
      ) << "all of a message that arrived is acknowledged: "
        << left();
      toHost->cut = true;
      say("AddPlayer");
      EXPECT_TRUE(
        net_test::Pump(
          host,
          joiner,
          [&] {
        const std::string text = left();
        return !text.empty() && !text.starts_with("0 bytes") && text.ends_with(" 0 bytes not sent yet");
      }
        )
      ) << "sent, and not acknowledged: "
        << left();
      atHost->RemoveReceiver(kMessageType, kMessageType + 1, &inbox);
      for (INetConnection* const connection : {toPeer, atHost}) {
        connection->RemoveReceiver(200, 210, &inbox);
      }
      joiner->Destroy();
      host->Destroy();
    }
  };

  TEST(
    Net_LobbyJoin,
    TheLogSaysWhatThePeerNeverAcknowledged
  )
  {
    ASSERT_TRUE(NET_Init());
    net_GameChannel = 1;
    LogLines log;
    CutOff ways[] = {
      {false, 0xC6336405, 0xC6336406, "198.51.100.5:1 ends with "},
      {true, 0xC6336407, 0xC6336408, "198.51.100.7:1 game channel ends: "},
    };
    for (CutOff& way : ways) {
      ASSERT_NO_FATAL_FAILURE(way.Join());
    }
    for (const CutOff& way : ways) { // each gives up 10 s after the cut
      EXPECT_TRUE(net_test::PortFree(way.hostPort, net_test::kConnectorGoneWithin));
      EXPECT_TRUE(net_test::PortFree(way.joinerPort, net_test::kConnectorGoneWithin));
      const std::string line = log.Find(way.line);
      EXPECT_NE(line.find(" bytes not acknowledged, 0 bytes not sent yet"), std::string::npos) << line;
      EXPECT_EQ(line.find(" 0 bytes not acknowledged"), std::string::npos) << line;
    }
  }
} // namespace
