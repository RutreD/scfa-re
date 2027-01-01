// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The server's TCP listeners on the loopback address: the REST API's header limit (server/RestListener.h) and the
// observer requests that wait for the organiser (server/ObserverListener.h, plan WP17.9).
#include <gtest/gtest.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "moho/sim/SimWorkerPool.h"
#include "remote/net/TcpSocket.h"
#include "remote/net/UdpSocket.h"
#include "server/ControlListener.h"
#include "server/ObserverListener.h"
#include "server/ReplayLog.h"
#include "server/RestListener.h"

#if SCFA_PLATFORM_POSIX // the descriptor flags tcp sets, read back through fcntl, and SIGPIPE
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#endif

namespace
{
  constexpr const char* kToken = "listener-test-admin-token";

  std::uint64_t NowUs()
  {
    return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()
    );
  }

  /**
   * A loopback endpoint `open` accepts, from a few fixed ports (the listeners don't report a port of the system's).
   */
  template <typename Open>
  int OpenOnSomePort(
    const int first,
    Open&& open
  )
  {
    for (int port = first; port < first + 20; ++port) {
      scfa::remote::net::SEndpoint at{};
      if (scfa::remote::net::ParseEndpoint("127.0.0.1:" + std::to_string(port), at) && open(at)) {
        return port;
      }
    }
    return -1;
  }

  namespace tcp = scfa::remote::net::tcp;

  /**
   * A loopback connection to `port`; reads never wait (the tests poll the listener between them).
   */
  tcp::Socket Connect(
    const int port
  )
  {
    const tcp::Socket s = tcp::Connect("127.0.0.1", static_cast<std::uint16_t>(port));
    if (s != tcp::kNoSocket) {
      tcp::SetNonBlocking(s);
    }
    return s;
  }

  void SendAll(
    const tcp::Socket s,
    const std::string& text
  )
  {
    std::size_t sent = 0;
    while (sent < text.size()) {
      const std::ptrdiff_t n = tcp::Send(s, text.data() + sent, text.size() - sent);
      if (n < 0 && tcp::WouldBlock()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }
      if (n <= 0) {
        return;
      }
      sent += static_cast<std::size_t>(n);
    }
  }

  /**
   * Polls the REST listener until the client has an answer (or 3 s pass); the answer and the requests handed out.
   */
  std::string Exchange(
    scfa::server::CRestListener& rest,
    const tcp::Socket client,
    std::vector<scfa::server::SControlRequest>& requests
  )
  {
    std::string answer;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
      rest.Poll(requests, NowUs());
      if (!requests.empty()) {
        break;
      }
      char buffer[4096];
      const std::ptrdiff_t got = tcp::Recv(client, buffer, sizeof(buffer));
      if (got > 0) {
        answer.append(buffer, static_cast<std::size_t>(got));
      } else if (got == 0) {
        break;
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
    return answer;
  }

  /**
   * Waits up to 3 s for `done`.
   */
  bool Within3s(
    const std::function<bool()>& done
  )
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
      if (done()) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return done();
  }
} // namespace

TEST(
  RestListener,
  RefusesHeadersPastTheLimitAlsoWhenTheyComeWhole
)
{
  scfa::server::CRestListener rest;
  const int port = OpenOnSomePort(27390, [&rest](const scfa::remote::net::SEndpoint& at) {
    return rest.Open(at, kToken, "").has_value();
  });
  ASSERT_GT(port, 0);
  const std::string auth = std::string("Authorization: Bearer ") + kToken + "\r\n";

  // 9 KB of headers with their blank line, sent at once: refused, not handed out as a request.
  const tcp::Socket big = Connect(port);
  ASSERT_GE(big, 0);
  SendAll(big, "GET /api/v1/status HTTP/1.1\r\nHost: x\r\n" + auth + "X-Pad: " + std::string(9000, 'a') + "\r\n\r\n");
  std::vector<scfa::server::SControlRequest> requests;
  const std::string answer = Exchange(rest, big, requests);
  tcp::Close(big);
  EXPECT_TRUE(requests.empty());
  EXPECT_NE(answer.find(" 413 "), std::string::npos) << answer;
  EXPECT_NE(answer.find("headers too large"), std::string::npos) << answer;

  // A request under the limit still becomes the status op.
  const tcp::Socket small = Connect(port);
  ASSERT_GE(small, 0);
  SendAll(small, "GET /api/v1/status HTTP/1.1\r\nHost: x\r\n" + auth + "X-Pad: " + std::string(6000, 'a') + "\r\n\r\n");
  requests.clear();
  (void)Exchange(rest, small, requests);
  tcp::Close(small);
  ASSERT_EQ(requests.size(), 1u);
  EXPECT_EQ(requests[0].op, "status");
}

TEST(
  ObserverListener,
  SaysWhyWhenTheSystemGivesNoThread // and gives its port back
)
{
  const auto log = std::make_shared<scfa::server::CReplayLog>();
  scfa::server::CObserverListener refused(log, &NowUs, 0.0);
  scfa::server::CObserverListener next(log, &NowUs, 0.0);
  std::string error;
  const int port = OpenOnSomePort(27430, [&](const scfa::remote::net::SEndpoint& at) {
    moho::sim_WorkerStartLimit = 0;
    const auto started = refused.Start(at);
    moho::sim_WorkerStartLimit = -1;
    error = started.has_value() ? "" : started.error();
    return error.contains("no thread") && next.Start(at).has_value();
  });
  EXPECT_GT(port, 0) << error;
}

TEST(
  ObserverListener,
  WaitingListsTheHeldRequestsUntilAnsweredOrGone
)
{
  auto log = std::make_shared<scfa::server::CReplayLog>();
  scfa::server::CObserverListener observers(log, &NowUs, 0.0);
  observers.HoldUnknownTokens();
  const int port = OpenOnSomePort(27410, [&observers](const scfa::remote::net::SEndpoint& at) {
    return observers.Start(at).has_value();
  });
  ASSERT_GT(port, 0);
  const auto waitingTokens = [&observers] {
    std::vector<std::string> tokens;
    for (const scfa::server::CObserverListener::SRequest& asked : observers.Waiting()) {
      tokens.push_back(asked.token);
    }
    return tokens;
  };

  const tcp::Socket first = Connect(port);
  const tcp::Socket second = Connect(port);
  const tcp::Socket third = Connect(port);
  ASSERT_GE(first, 0);
  ASSERT_GE(second, 0);
  ASSERT_GE(third, 0);
  SendAll(first, std::string("G/asks-1") + '\0');
  ASSERT_TRUE(Within3s([&] {
    return waitingTokens().size() == 1u;
  }));
  SendAll(second, std::string("G/asks-2") + '\0');
  SendAll(third, std::string("G/asks-3") + '\0');
  ASSERT_TRUE(Within3s([&] {
    return waitingTokens().size() == 3u;
  }));
  EXPECT_EQ(waitingTokens().front(), "asks-1"); // oldest first
  EXPECT_EQ(observers.TakeRequests().size(), 3u);
  EXPECT_EQ(observers.Waiting().size(), 3u); // reporting them doesn't answer them
  for (const scfa::server::CObserverListener::SRequest& asked : observers.Waiting()) {
    EXPECT_FALSE(asked.from.empty());
  }

  observers.AllowToken("asks-1");
  observers.RefuseToken("asks-2");
  EXPECT_TRUE(Within3s([&] {
    return waitingTokens() == std::vector<std::string>{"asks-3"};
  }));
  tcp::Close(third); // left while waiting
  EXPECT_TRUE(Within3s([&] {
    return observers.Waiting().empty();
  }));
  tcp::Close(first);
  tcp::Close(second);
  observers.Stop();
}

#if SCFA_PLATFORM_POSIX // FD_CLOEXEC and O_NONBLOCK: what SOCK_CLOEXEC and accept4 set on Linux, fcntl on macOS
/**
 * TcpSocket.h's promise on every POSIX system: no socket is inherited by a child process, an accepted one doesn't
 * block, and a send to a closed peer fails instead of raising SIGPIPE, which would end this test.
 */
TEST(
  ServerTcpSocket,
  SocketsCloseOnExecAndASendToAClosedPeerFails
)
{
  // SIGPIPE ends the process for this test, whatever it inherited: ignored or blocked, a send that raises it would
  // pass.
  struct DefaultSigpipe
  {
    struct sigaction action{};
    sigset_t mask{};
    DefaultSigpipe()
    {
      struct sigaction byDefault{};
      byDefault.sa_handler = SIG_DFL;
      (void)::sigaction(SIGPIPE, &byDefault, &action);
      sigset_t pipeSignal{};
      (void)sigemptyset(&pipeSignal); // macros on macOS
      (void)sigaddset(&pipeSignal, SIGPIPE);
      (void)::pthread_sigmask(SIG_UNBLOCK, &pipeSignal, &mask);
    }
    ~DefaultSigpipe()
    {
      (void)::pthread_sigmask(SIG_SETMASK, &mask, nullptr);
      (void)::sigaction(SIGPIPE, &action, nullptr);
    }
  };
  const DefaultSigpipe sigpipe;
  // Each socket is closed however the test ends.
  struct Owned
  {
    tcp::Socket socket = tcp::kNoSocket;
    ~Owned()
    {
      if (socket != tcp::kNoSocket) {
        tcp::Close(socket);
      }
    }
  };
  Owned listener;
  Owned client;
  Owned accepted;
  // Port 0: the kernel picks a free one, read back for the client.
  listener.socket = tcp::Listen(0x7F000001u, 0, 4);
  ASSERT_NE(listener.socket, tcp::kNoSocket);
  sockaddr_in bound{};
  socklen_t boundSize = sizeof(bound);
  ASSERT_EQ(::getsockname(listener.socket, reinterpret_cast<sockaddr*>(&bound), &boundSize), 0);
  client.socket = tcp::Connect("127.0.0.1", ntohs(bound.sin_port));
  ASSERT_NE(client.socket, tcp::kNoSocket);
  for (int i = 0; i < 200 && accepted.socket == tcp::kNoSocket; ++i) {
    std::uint32_t fromIpv4 = 0;
    std::uint16_t fromPort = 0;
    accepted.socket = tcp::Accept(listener.socket, fromIpv4, fromPort);
    if (accepted.socket == tcp::kNoSocket) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  ASSERT_NE(accepted.socket, tcp::kNoSocket);

  for (const tcp::Socket socket : {listener.socket, client.socket, accepted.socket}) {
    const int flags = ::fcntl(socket, F_GETFD);
    ASSERT_GE(flags, 0) << "socket " << socket;
    EXPECT_NE(flags & FD_CLOEXEC, 0) << "socket " << socket;
  }
  const int status = ::fcntl(accepted.socket, F_GETFL);
  ASSERT_GE(status, 0);
  EXPECT_NE(status & O_NONBLOCK, 0);

  // The closed peer answers the first send with a reset (ECONNRESET); a later one fails with EPIPE, the error that
  // raises SIGPIPE unless the send suppresses it.
  tcp::Close(client.socket);
  client.socket = tcp::kNoSocket;
  const char byte = 0;
  int error = 0;
  for (int i = 0; i < 200 && error != EPIPE; ++i) {
    if (tcp::Send(accepted.socket, &byte, 1) < 0) {
      error = errno;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(error, EPIPE);
}
#endif
