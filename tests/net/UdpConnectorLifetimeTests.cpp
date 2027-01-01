// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The end of a UDP connector (moho/net/CNetUDPConnector.cpp). Destroy hands it to its own thread, which says goodbye
// on every connection; the thread then lets go of the connector's last owner, which deletes it, and the destructor
// closes its socket and its event. Real connectors in this process, on 127.0.0.1; a port that can be bound again
// shows a connector that is gone, and a connector made on it then is what the next lobby on that port makes.

#include "NetTestSupport.h"
#include "../core/CommitLimit.h"

#include "moho/net/CMessage.h"
#include "moho/net/CNetUDPConnector.h"
#include "moho/net/Common.h"
#include "moho/net/MatchLobbyMsg.h"
#include "moho/net/IMessageReceiver.h"
#include "moho/net/INetConnection.h"
#include "moho/net/INetConnector.h"
#include "moho/net/INetDatagramSocket.h"
#include "moho/net/INetTCPServer.h"
#include "moho/net/INetTCPSocket.h"
#include "moho/net/SNetPacket.h"

#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Logging.h"

#include "platform/Net.h"
#include "platform/PlatformDefines.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <system_error>
#include <thread>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#else
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#endif

using namespace moho;
using net_test::Clock;
using net_test::kConnectorGoneWithin;
using net_test::PortFree;
using net_test::Pump;

namespace
{
  constexpr u_long kLoopback = 0x7F000001; // host order, as the engine passes addresses
  constexpr unsigned kMessageType = 100;   // outside the connection events, 200..209

  struct Inbox final : IMessageReceiver
  {
    std::vector<unsigned> types;

    void ReceiveMessage(
      CMessage* const message,
      CMessageDispatcher*
    ) override
    {
      types.push_back(message->GetType().raw());
    }
  };

  /**
   * Destroys its connector from a message, inside the connector's own Pull, as a lobby's Lua can destroy the lobby,
   * and the connector with it, from a callback. It lets go of its connection first: from Destroy on, the connector's
   * thread deletes the connection, and with it the connection's linkage to this receiver.
   */
  struct DestroysItsConnector final : IMessageReceiver
  {
    INetConnector* connector = nullptr;

    void ReceiveMessage(
      CMessage* const message,
      CMessageDispatcher* const dispatcher
    ) override
    {
      if (connector == nullptr || message->GetType().raw() != kMessageType) {
        return;
      }
      dispatcher->RemoveReceiver(kMessageType, kMessageType + 1, this);
      connector->Destroy();
      connector = nullptr;
    }
  };

  /**
   * The next lobby on `port`: InternalCreateLobby makes its connector there (NET_MakeUDPConnector). That connector is
   * destroyed again and gone before the test goes on.
   */
  void ExpectANewConnectorOn(
    const u_short port
  )
  {
    INetConnector* const next = NET_MakeUDPConnector(port, {});
    ASSERT_NE(next, nullptr) << "no connector can be made on port " << port;
    next->Destroy();
    EXPECT_TRUE(PortFree(port, kConnectorGoneWithin)) << "port " << port << " is still bound after the next connector";
  }
} // namespace

namespace
{
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  constexpr bool kOwnBlocks = false;
#else
  constexpr bool kOwnBlocks = true;
#endif

  /**
   * Counts the log's lines that tell of a refused request to connect.
   */
  struct RefusedLines final : scfa::LogTarget
  {
    int count = 0;

    RefusedLines()
      : LogTarget(true)
    {}

    void OnMessage(
      scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      int
    ) override
    {
      count += message.view().contains("ignoring CONNECT from 127.0.0.1:9. The system gave no memory") ? 1 : 0;
    }
  };

  /**
   * How many files and sockets the process has open; -1 where the system does not say.
   */
  int OpenHandles()
  {
#if SCFA_PLATFORM_WINDOWS
    DWORD count = 0;
    return ::GetProcessHandleCount(::GetCurrentProcess(), &count) != FALSE ? static_cast<int>(count) : -1;
#else
    int count = 0;
    for (int file = 0; file < 1024; ++file) {
      count += ::fcntl(file, F_GETFD) != -1 ? 1 : 0;
    }
    return count;
#endif
  }
} // namespace

/**
 * Anyone who can reach the port can ask to connect. Without memory only that request is refused; who is connected
 * stays so, and the same computer gets its connection once there is memory.
 */
TEST(
  UdpConnector,
  ARefusedConnectionLeavesTheOthers
)
{
  ASSERT_TRUE(NET_Init());
  auto* const host = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
  INetConnector* const guest = NET_MakeUDPConnector(0, {});
  ASSERT_TRUE(host != nullptr && guest != nullptr);
  INetConnection* const toHost = guest->Connect(kLoopback, host->GetLocalPort());
  u_long address = 0;
  u_short from = 0;
  const auto knocked = [&] {
    return host->FindNextAddress(address, from);
  };
  ASSERT_TRUE(Pump(host, guest, knocked)) << "no CONNECT arrived";
  INetConnection* const toGuest = host->Accept(address, from);
  Inbox atHost;
  toGuest->PushReceiver(0, 256, &atHost);
  const auto made = [&] {
    return !atHost.types.empty();
  };
  ASSERT_TRUE(Pump(host, guest, made)) << "no connection made";

  // A stranger's request, as the connector's thread hands it on.
  constexpr u_short kStranger = 9;
  SNetPacket request;
  request.header.mType = PT_Connect;
  request.mSize = kNetPacketHeaderSize + static_cast<int>(sizeof(SPacketBodyConnect));
  request.As<SPacketBodyConnect>() = SPacketBodyConnect{.time = 1};
  const auto connections = [host] {
    std::ptrdiff_t count = 0;
    for ([[maybe_unused]] auto* connection : host->mConnections.owners()) {
      ++count;
    }
    return count;
  };
  const auto refusedBefore = scfa::RefusedCount(scfa::RefusableRequest::PeerConnection);
  RefusedLines lines;
  bool held = kOwnBlocks;
  std::ptrdiff_t before = 0;
  std::ptrdiff_t after = 0;
  // First with memory for the log's line, then with next to none, where a line may be left out: as in the game, whose
  // rule would end it.
  for (const std::size_t smallest : {std::size_t{1024}, sizeof(void*)}) {
    if (held) {
      const fa::recursive_mutex::scoped_lock lock{host->lock_};
      const scfa::WithRefusalRule game(scfa::RefusalRule(&scfa::EndGameForRefusedMemory, scfa::RefusalRule::kLarge));
      const NoMemoryLeft none(smallest);
      held = none.Holds();
      if (held) {
        before = connections();
        host->ProcessConnect(&request, kLoopback, kStranger);
        after = connections();
      }
    }
  }
  // Then with one block more each time, so that every request on the way is the refused one once: the connection
  // itself, its buffers, and what it packs its bytes with, when it stands in the list already.
  std::ptrdiff_t left = 0;
  std::uint32_t refusals = 0;
  if (held) {
    const fa::recursive_mutex::scoped_lock lock{host->lock_};
    const auto refused = [] {
      return scfa::RefusedCount(scfa::RefusableRequest::PeerConnection);
    };
    NoMemoryLeft none(sizeof(void*));
    held = none.Holds();
    for (std::uint32_t last = refused(); held; last = refused()) {
      try {
        host->ProcessConnect(&request, kLoopback, kStranger);
      } catch (const std::bad_alloc&) {} // behind the connection: the game would end
      if (refused() == last) {
        break;
      }
      ++refusals;
      left += connections() - before;
      if (!none.GiveBackOne()) {
        break;
      }
    }
  }
  if (held) {
    EXPECT_GE(scfa::RefusedCount(scfa::RefusableRequest::PeerConnection), refusedBefore + 2 + refusals);
    EXPECT_GT(refusals, 2u);
    EXPECT_EQ(left, 0) << "a half-made connection is left";
    EXPECT_EQ(after, before) << "a half-made connection is left";
    EXPECT_GE(lines.count, 1);

    const std::size_t messages = atHost.types.size();
    CMessage message(MessageType(static_cast<std::uint8_t>(kMessageType)));
    toHost->Write(message);
    const auto arrived = [&] {
      return atHost.types.size() > messages;
    };
    EXPECT_TRUE(Pump(host, guest, arrived)) << "the connection that stood no longer carries a message";

    const fa::recursive_mutex::scoped_lock lock{host->lock_};
    EXPECT_EQ(connections(), before + 1) << "memory is there again";
  }
  toGuest->RemoveReceiver(0, 256, &atHost);
  EXPECT_TRUE(net_test::EndConnected(host, toGuest, static_cast<CNetUDPConnector*>(guest), toHost));
  if (!held) {
    GTEST_SKIP() << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
  }
}

/**
 * The step that every object with a socket goes through (platform::net::SocketOwner), with an object that is refused
 * on every system: nothing else has to do without memory.
 */
TEST(
  Sockets,
  ASocketWhoseObjectIsRefusedIsClosed
)
{
  struct Refused
  {
    explicit Refused(
      platform::net::Socket
    ) noexcept
    {}
    static void* operator new(
      const std::size_t size
    )
    {
      scfa::MemoryRefused::Throw(size);
    }
  };
  ASSERT_TRUE(NET_Init());
  const auto open = [] {
    return platform::net::OpenSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  };
  platform::net::CloseSocket(open()); // what a first use opens for good is open then
  const int before = OpenHandles();
  const platform::net::Socket taken = open();
  ASSERT_NE(taken, platform::net::kInvalidSocket);
  EXPECT_GT(OpenHandles(), before);
  const auto answer = scfa::AskForRefusable(scfa::RefusableRequest::PeerConnection, [&] {
    return platform::net::SocketOwner(taken).GiveTo<Refused>();
  });
  EXPECT_FALSE(answer.has_value());
  EXPECT_EQ(OpenHandles(), before) << "its socket is open";
}

/**
 * The socket was opened for an object that then had no memory: nobody else can close it.
 */
TEST(
  Sockets,
  ARefusedObjectClosesItsSocket
)
{
  if constexpr (SCFA_PLATFORM_WINDOWS && sizeof(void*) == 8) {
    GTEST_SKIP() << "cannot work here: the system's sockets take from the heap that is empty, and fail first";
  }
  ASSERT_TRUE(NET_Init());
  INetTCPServer* const server = NET_CreateTCPServer(kLoopback, 0);
  ASSERT_NE(server, nullptr);
  const u_short port = server->GetLocalPort();
  // Each once with memory: what a first use opens for good is open then.
  delete NET_TCPConnect(kLoopback, port);
  delete server->Accept();
  delete NET_OpenDatagramSocket(0, nullptr);
  delete NET_CreateTCPServer(kLoopback, 0);
  NET_MakeTCPConnector(0)->Destroy();

  struct Case
  {
    const char* name;
    void* (*open)(INetTCPServer& server, u_short port);
  };
  constexpr Case kCases[] = {
    {"NET_TCPConnect",
     [](INetTCPServer&, const u_short to) -> void* {
    return NET_TCPConnect(kLoopback, to);
  }},
    {"INetTCPServer::Accept",
     [](INetTCPServer& listening, u_short) -> void* {
    return listening.Accept(); // the connection of the case before waits here
  }},
    {"NET_OpenDatagramSocket",
     [](INetTCPServer&, u_short) -> void* {
    return NET_OpenDatagramSocket(0, nullptr);
  }},
    {"NET_CreateTCPServer",
     [](INetTCPServer&, u_short) -> void* {
    return NET_CreateTCPServer(kLoopback, 0);
  }},
    {"NET_MakeTCPConnector", [](INetTCPServer&, u_short) -> void* {
    return NET_MakeTCPConnector(0);
  }},
  };
  for (const Case& one : kCases) {
    bool held = false;
    bool refused = false;
    int before = 0;
    int after = 0;
    if (kOwnBlocks) {
      const NoMemoryLeft none(sizeof(void*));
      held = none.Holds();
      if (held) {
        before = OpenHandles();
        refused = !scfa::AskForRefusable(scfa::RefusableRequest::PeerConnection, [&] {
          return one.open(*server, port);
        }).has_value();
        after = OpenHandles();
      }
    }
    if (!held) {
      delete server;
      GTEST_SKIP()
        << "cannot work here: a sanitizer needs memory of its own for each block, and macOS keeps to no limit";
    }
    ASSERT_TRUE(refused) << one.name << ", and the next case waits for its connection";
    EXPECT_EQ(after, before) << one.name << " leaves its socket open";
  }
  delete server;
}

/**
 * With no connection the thread ends at its next pass, and the connector goes with it.
 */
TEST(
  UdpConnector,
  DestroyFreesThePort
)
{
  ASSERT_TRUE(NET_Init());
  INetConnector* const connector = NET_MakeUDPConnector(0, {});
  ASSERT_NE(connector, nullptr);
  const u_short port = connector->GetLocalPort();
  EXPECT_FALSE(PortFree(port)) << "the connector holds its port";
  connector->Destroy();
  EXPECT_TRUE(PortFree(port, kConnectorGoneWithin)) << "port " << port << " is still bound after Destroy";
  ExpectANewConnectorOn(port);
}

/**
 * A connection's log lines name its peer by address and never ask DNS: the loopback has a name on every PC, so a name
 * that was asked for shows here.
 */
TEST(
  UdpConnector,
  NamesAPeerByItsAddress
)
{
  ASSERT_TRUE(NET_Init());
  INetConnector* const connector = NET_MakeUDPConnector(0, {});
  ASSERT_NE(connector, nullptr);
  INetConnection* const connection = connector->Connect(kLoopback, 9);
  ASSERT_NE(connection, nullptr);
  EXPECT_STREQ(connection->ToString().c_str(), "127.0.0.1:9");
  connector->Destroy();
}

/**
 * A native link gives its peer an address in 240.0.0.0/4 (netlink/EngineLinks.h), which no DNS server has a name for:
 * a resolver that waits for an answer held the lobby 4.5 s for each player who joined.
 */
TEST(
  UdpConnector,
  ANativeLinksAddressIsNeverAskedOfDns
)
{
  ASSERT_TRUE(NET_Init());
  const Clock::time_point start = Clock::now();
  EXPECT_STREQ(NET_GetHostName(0xF0012345u).c_str(), "240.1.35.69");

  INetConnector* const connector = NET_MakeUDPConnector(0, {});
  ASSERT_NE(connector, nullptr);
  EXPECT_NE(connector->Connect(0xF0054321u, 1000), nullptr);
  EXPECT_LT(Clock::now() - start, std::chrono::seconds(1)) << "somebody asked DNS";
  connector->Destroy();
}

/**
 * A phone keeps a game with others going while a connector is open (moho/app/BackgroundRule.h): the count ends with
 * the connector, which its own thread deletes a moment after Destroy.
 */
TEST(
  UdpConnector,
  CountsAsOpenUntilItIsGone
)
{
  ASSERT_TRUE(NET_Init());
  INetConnector* const connector = NET_MakeUDPConnector(0, {});
  ASSERT_NE(connector, nullptr);
  EXPECT_TRUE(NET_UDPConnectorOpen());
  connector->Destroy();
  const Clock::time_point until = Clock::now() + kConnectorGoneWithin;
  while (NET_UDPConnectorOpen() && Clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_FALSE(NET_UDPConnectorOpen()) << "a destroyed connector still counts as open";
}

/**
 * The same for a TCP lobby's connector, which Destroy deletes at once.
 */
TEST(
  TcpConnector,
  CountsAsOpenUntilDestroyed
)
{
  ASSERT_TRUE(NET_Init());
  INetConnector* const connector = NET_MakeTCPConnector(0);
  ASSERT_NE(connector, nullptr);
  EXPECT_TRUE(NET_TCPConnectorOpen());
  connector->Destroy();
  EXPECT_FALSE(NET_TCPConnectorOpen());
}

/**
 * A lobby that is left: its connection says goodbye, which ends the connection on the other side, and then the
 * connector goes, so the next lobby can make its connector on that port.
 */
TEST(
  UdpConnector,
  DestroyFreesThePortOnceTheConnectionsHaveSaidGoodbye
)
{
  ASSERT_TRUE(NET_Init());
  INetConnector* const leaving = NET_MakeUDPConnector(0, {});
  INetConnector* const staying = NET_MakeUDPConnector(0, {});
  ASSERT_TRUE(leaving != nullptr && staying != nullptr);
  const u_short port = leaving->GetLocalPort();
  const u_short stayingPort = staying->GetLocalPort();

  INetConnection* const outgoing = leaving->Connect(kLoopback, stayingPort);
  ASSERT_NE(outgoing, nullptr);
  u_long address = 0;
  u_short from = 0;
  const auto knocked = [&] {
    return staying->FindNextAddress(address, from);
  };
  ASSERT_TRUE(Pump(leaving, staying, knocked)) << "no CONNECT arrived";
  INetConnection* const incoming = staying->Accept(address, from);
  ASSERT_NE(incoming, nullptr);
  Inbox atLeaving;
  Inbox atStaying;
  outgoing->PushReceiver(0, 256, &atLeaving);
  incoming->PushReceiver(0, 256, &atStaying);
  const auto made = [&] {
    return !atStaying.types.empty();
  };
  ASSERT_TRUE(Pump(leaving, staying, made)) << "no connection made";
  // The staying side's stream ends first, so its own end, at the test's end, waits for no answer from one gone.
  incoming->Close();
  const unsigned endOfStream = static_cast<unsigned>(EMatchLobbyMsg::LOBMSG_ConnLostEof);
  const auto leavingHasItsEnd = [&] {
    return !atLeaving.types.empty() && atLeaving.types.back() == endOfStream;
  };
  ASSERT_TRUE(Pump(leaving, staying, leavingHasItsEnd)) << "the staying side's end did not arrive";

  // As a lobby leaves (CMatchLobby::~CMatchLobby): the connection, then the connector. The receiver lets go first, as
  // the connector's thread deletes the connection from Destroy on; the staying side is pumped alone from here.
  outgoing->RemoveReceiver(0, 256, &atLeaving);
  outgoing->ScheduleDestroy();
  leaving->Push();
  leaving->Destroy();
  const auto stayingHasItsEnd = [&] {
    return atStaying.types.back() == endOfStream;
  };
  EXPECT_TRUE(Pump(staying, staying, stayingHasItsEnd)) << "the leaving side's end did not arrive";
  EXPECT_TRUE(PortFree(port, kConnectorGoneWithin)) << "port " << port << " is still bound after the goodbye";
  ExpectANewConnectorOn(port);

  incoming->RemoveReceiver(0, 256, &atStaying);
  staying->Destroy();
  EXPECT_TRUE(PortFree(stayingPort, kConnectorGoneWithin));
}

/**
 * A lobby's Lua can destroy the lobby from a message's callback: Destroy then comes inside the connector's own Pull.
 * The connector still goes, once Pull is over and its connection has said goodbye, and frees its port. That goodbye
 * takes a round trip after Pull, so the thread does not end while Pull's end runs: this shows nothing of the lock
 * that end takes.
 */
TEST(
  UdpConnector,
  DestroyInsideItsOwnPullFreesThePort
)
{
  ASSERT_TRUE(NET_Init());
  INetConnector* const guest = NET_MakeUDPConnector(0, {});
  INetConnector* const host = NET_MakeUDPConnector(0, {});
  ASSERT_TRUE(guest != nullptr && host != nullptr);
  const u_short guestPort = guest->GetLocalPort();
  const u_short port = host->GetLocalPort();
  INetConnection* const toHost = guest->Connect(kLoopback, port);
  ASSERT_NE(toHost, nullptr);
  u_long address = 0;
  u_short from = 0;
  const auto knocked = [&] {
    return host->FindNextAddress(address, from);
  };
  ASSERT_TRUE(Pump(host, guest, knocked)) << "no CONNECT arrived";
  DestroysItsConnector receiver;
  receiver.connector = host;
  INetConnection* const fromGuest = host->Accept(address, from);
  ASSERT_NE(fromGuest, nullptr);
  fromGuest->PushReceiver(kMessageType, kMessageType + 1, &receiver);

  CMessage message(MessageType(static_cast<std::uint8_t>(kMessageType)));
  toHost->Write(message);
  toHost->Close(); // the host's goodbye has it, so the guest's own end waits for nobody
  guest->Push();
  // Not Pump: once the receiver has destroyed the host, nothing may touch it, as its thread may delete it.
  const Clock::time_point end = Clock::now() + std::chrono::seconds(5);
  while (receiver.connector != nullptr && Clock::now() < end) {
    host->Pull();
    guest->Pull();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_EQ(receiver.connector, nullptr) << "the message did not arrive";
  EXPECT_TRUE(PortFree(port, kConnectorGoneWithin)) << "port " << port << " is still bound";
  ExpectANewConnectorOn(port);

  toHost->ScheduleDestroy();
  guest->Destroy();
  EXPECT_TRUE(PortFree(guestPort, kConnectorGoneWithin));
}

#if SCFA_PLATFORM_WINDOWS
namespace
{
  /**
   * A connector made, destroyed at once and gone (its port bound again).
   */
  bool MakeAndEndOne()
  {
    INetConnector* const connector = NET_MakeUDPConnector(0, {});
    if (connector == nullptr) {
      return false;
    }
    const u_short port = connector->GetLocalPort();
    connector->Destroy();
    return PortFree(port, kConnectorGoneWithin);
  }
} // namespace

// What a connector opened, its socket and its event, is closed once it is gone: the process's handle count comes
// back. Each connector of a lobby or game would leave one behind otherwise.
TEST(
  UdpConnector,
  AConnectorThatIsGoneLeavesNoHandleOpen
)
{
  ASSERT_TRUE(NET_Init());
  ASSERT_TRUE(MakeAndEndOne()); // what Winsock and the first thread open once
  DWORD before = 0;
  ASSERT_TRUE(::GetProcessHandleCount(::GetCurrentProcess(), &before));
  constexpr int kConnectors = 20;
  for (int i = 0; i < kConnectors; ++i) {
    ASSERT_TRUE(MakeAndEndOne()) << "connector " << i;
  }
  // The port is free before the destructor closes the event and the thread ends: wait for the count to settle.
  DWORD after = 0;
  const Clock::time_point end = Clock::now() + std::chrono::seconds(5);
  do {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ASSERT_TRUE(::GetProcessHandleCount(::GetCurrentProcess(), &after));
  } while (after > before + 2 && Clock::now() < end);
  EXPECT_LE(after, before + 2) << before << " handles before " << kConnectors << " connectors, " << after << " after";
}
#endif

#if SCFA_PLATFORM_LINUX && defined(__GLIBC__) // pthread_setattr_default_np is glibc's
namespace
{
  /**
   * In the death test's child: a connector whose thread cannot start, as every thread started from then on asks
   * for a stack larger than any address space. Exits 0 when the constructor threw what std::thread throws.
   */
  [[noreturn]] void MakeAConnectorWhoseThreadDoesNotStart()
  {
    // A crash's report can wait for ever on a lock the crash left held: the alarm ends the child then.
    ::alarm(30);
    if (!NET_Init()) {
      std::_Exit(2);
    }
    // The socket poller's thread starts with the first connector, in a function that may not throw.
    if (NET_MakeUDPConnector(0, {}) == nullptr) {
      std::_Exit(3);
    }
    pthread_attr_t attributes;
    if (
      ::pthread_attr_init(&attributes) != 0 ||
      ::pthread_attr_setstacksize(&attributes, std::numeric_limits<std::size_t>::max() / 2) != 0 ||
      ::pthread_setattr_default_np(&attributes) != 0
    ) {
      std::_Exit(4);
    }
    try {
      (void)NET_MakeUDPConnector(0, {});
    } catch (const std::system_error&) {
      std::fputs("the thread did not start, and the constructor threw\n", stderr);
      std::_Exit(0);
    }
    std::fputs("the thread started after all\n", stderr);
    std::_Exit(6);
  }
} // namespace

// The connector's owner deletes it, but not one whose thread did not start: the constructor throws then, its
// unwinding runs only the members' destructors, and the new-expression frees the memory.
TEST(
  UdpConnectorDeathTest,
  AThreadThatDoesNotStartLeavesTheConnectorToItsConstructor
)
{
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(MakeAConnectorWhoseThreadDoesNotStart(), ::testing::ExitedWithCode(0), "the thread did not start");
}
#endif
