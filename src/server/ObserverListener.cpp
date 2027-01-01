// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "server/ObserverListener.h"
#include "remote/net/TcpSocket.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/sim/SimWorkerPool.h"

#include <algorithm>
#include <system_error>
#include <utility>

// Added in our engine implementation, dedicated server: see ObserverListener.h.

namespace scfa::server
{
  namespace
  {
    constexpr std::size_t kMaxObservers = 64;
    constexpr std::size_t kMaxRequestBytes = 1024;   // 'G', the path, its NUL
    constexpr std::uint64_t kRequestUs = 5'000'000u; // to send the request
    constexpr std::size_t kChunkBytes = 64u * 1024u;
    constexpr std::uint64_t kHeldUs = 300'000'000u; // a request the organiser hasn't answered (plan WP17.9)

    [[nodiscard]] bool WouldBlock() noexcept
    {
      return remote::net::tcp::WouldBlock();
    }
  } // namespace

  struct CObserverListener::SConnection
  {
    remote::net::tcp::Socket socket = remote::net::tcp::kNoSocket;
    std::string peer;
    std::uint64_t acceptedUs = 0;
    std::string request; // until its NUL
    std::string token;   // once the request is whole
    bool held = false;   // waiting for the organiser's answer
    std::uint64_t heldUs = 0;
    bool watching = false;
    std::size_t offset = 0;    // the log's bytes sent so far
    std::uint64_t delayUs = 0; // the observers' delay, or 0 for a referee (plan WP13.2)
    std::vector<std::uint8_t> pending;
  };

  CObserverListener::CObserverListener(
    std::shared_ptr<const CReplayLog> log,
    Clock clock,
    const double delaySeconds
  )
    : mLog(std::move(log))
    , mClock(std::move(clock))
    , mDelayUs(static_cast<std::uint64_t>(std::max(0.0, delaySeconds) * 1e6))
  {}

  CObserverListener::~CObserverListener()
  {
    Stop();
  }

  std::expected<void, std::string> CObserverListener::Start(
    const remote::net::SEndpoint& at
  )
  {
    if (!at.IsIpv4()) {
      return std::unexpected("observers: an IPv4 address only, not " + at.Text());
    }
    mListenSocket = remote::net::tcp::Listen(at.Ipv4(), at.port, 16);
    if (mListenSocket == remote::net::tcp::kNoSocket) {
      return std::unexpected("observe: can't listen on " + at.Text());
    }
    try {
      moho::CheckWorkerStartLimit(0u);
      mThread = std::thread([this] {
        Run();
      });
    } catch (const std::system_error& error) {
      Stop();
      return std::unexpected("observe: the system gave no thread for it (" + std::string(error.what()) + ")");
    }
    return {};
  }

  void CObserverListener::Stop()
  {
    mStop.store(true, std::memory_order_relaxed);
    if (mThread.joinable()) {
      mThread.join();
    }
    if (mListenSocket != remote::net::tcp::kNoSocket) {
      remote::net::tcp::Close(mListenSocket);
      mListenSocket = remote::net::tcp::kNoSocket;
    }
  }

  void CObserverListener::AllowToken(
    std::string token
  )
  {
    const std::scoped_lock lock(mLock);
    mRefused.erase(token);
    mTokens.insert(std::move(token));
  }

  void CObserverListener::AllowReferee(
    std::string token
  )
  {
    const std::scoped_lock lock(mLock);
    mRefused.erase(token);
    mTokens.insert(token);
    mReferees.insert(std::move(token));
  }

  void CObserverListener::RefuseToken(
    std::string token
  )
  {
    const std::scoped_lock lock(mLock);
    mTokens.erase(token);
    mRefused.insert(std::move(token));
  }

  std::vector<CObserverListener::SRequest> CObserverListener::TakeRequests()
  {
    const std::scoped_lock lock(mLock);
    return std::exchange(mRequests, {});
  }

  std::vector<CObserverListener::SRequest> CObserverListener::Waiting() const
  {
    const std::scoped_lock lock(mLock);
    return mWaiting;
  }

  std::vector<std::string> CObserverListener::TakeNews()
  {
    const std::scoped_lock lock(mLock);
    return std::exchange(mNews, {});
  }

  void CObserverListener::Say(
    std::string line
  )
  {
    const std::scoped_lock lock(mLock);
    mNews.push_back(std::move(line));
  }

  void CObserverListener::Run()
  {
    moho::PlaceNetworkThread();
    std::vector<SConnection> connections;
    std::vector<remote::net::tcp::SPollEntry> polls;
    std::vector<std::uint8_t> chunk;
    while (!mStop.load(std::memory_order_relaxed)) {
      const std::uint64_t now = mClock();
      // New connections, up to the cap.
      for (;;) {
        std::uint32_t fromIpv4 = 0;
        std::uint16_t fromPort = 0;
        const remote::net::tcp::Socket socket = remote::net::tcp::Accept(mListenSocket, fromIpv4, fromPort);
        if (socket == remote::net::tcp::kNoSocket) {
          break;
        }
        const remote::net::SEndpoint peer(fromIpv4, fromPort);
        if (connections.size() >= kMaxObservers) {
          Say("observe: " + peer.Text() + " refused: " + std::to_string(kMaxObservers) + " connections already");
          remote::net::tcp::Close(socket);
          continue;
        }
        remote::net::tcp::KeepAlive(socket); // a spectator waits through the delay with nothing sent
        SConnection connection;
        connection.socket = socket;
        connection.peer = peer.Text();
        connection.acceptedUs = now;
        connections.push_back(std::move(connection));
      }

      // Requests, then bytes as they come of age.
      const bool finished = mLog->Finished();
      const std::size_t logSize = mLog->Size();
      for (SConnection& connection : connections) {
        if (connection.socket == remote::net::tcp::kNoSocket) {
          continue;
        }
        const auto close = [&](std::string why) {
          Say("observe: " + connection.peer + " " + why);
          remote::net::tcp::Close(connection.socket);
          connection.socket = remote::net::tcp::kNoSocket;
        };
        if (connection.held) {
          // Plan WP17.9: waiting for the organiser.
          const auto stopWaiting = [&] {
            const std::scoped_lock lock(mLock);
            std::erase_if(mWaiting, [&](const SRequest& waiting) {
              return waiting.token == connection.token && waiting.from == connection.peer;
            });
          };
          bool allowed = false;
          bool refused = false;
          {
            const std::scoped_lock lock(mLock);
            allowed = mTokens.contains(connection.token);
            refused = mRefused.contains(connection.token);
          }
          char probe = 0;
          const std::ptrdiff_t got = remote::net::tcp::Peek(connection.socket, &probe, 1);
          if (got == 0 || (got < 0 && !WouldBlock())) {
            stopWaiting();
            close("left while waiting for the organiser");
            continue;
          }
          if (refused) {
            stopWaiting();
            close("refused by the organiser");
            continue;
          }
          if (!allowed) {
            if (now - connection.heldUs > kHeldUs) {
              stopWaiting();
              close("closed: the organiser didn't answer in 5 minutes");
            }
            continue;
          }
          stopWaiting();
          connection.held = false;
          connection.watching = true;
          connection.delayUs = mDelayUs; // an approved observer is no referee
          Say(
            "observe: " + connection.peer + " approved, watches " + std::to_string(mDelayUs / 1000000u) +
            " s behind the game"
          );
        }
        if (!connection.watching) {
          char buffer[256];
          const std::ptrdiff_t got = remote::net::tcp::Recv(connection.socket, buffer, sizeof(buffer));
          if (got == 0 || (got < 0 && !WouldBlock())) {
            close("left before its request");
            continue;
          }
          if (got > 0) {
            connection.request.append(buffer, static_cast<std::size_t>(got));
          }
          const std::size_t nul = connection.request.find('\0');
          if (nul == std::string::npos) {
            if (connection.request.size() > kMaxRequestBytes) {
              close("refused: a request past " + std::to_string(kMaxRequestBytes) + " bytes");
            } else if (now - connection.acceptedUs > kRequestUs) {
              close("closed: no request in 5 s");
            }
            continue;
          }
          // 'G' and the path: "/<token>" (`gpgnet://host:port/<token>`).
          if (nul == 0u || connection.request[0] != 'G') {
            close("refused: not a request to read a replay");
            continue;
          }
          const std::string path = connection.request.substr(1, nul - 1);
          const std::string token = !path.empty() && path[0] == '/' ? path.substr(1) : path;
          bool allowed = false;
          bool refused = false;
          {
            const std::scoped_lock lock(mLock);
            allowed = mTokens.contains(token);
            refused = mRefused.contains(token);
          }
          if (!token.empty() && !allowed && !refused && mHoldUnknown) {
            // Plan WP17.9: the organiser decides; the connection waits, sending nothing.
            connection.token = token;
            connection.held = true;
            connection.heldUs = now;
            {
              const std::scoped_lock lock(mLock);
              mRequests.push_back(SRequest{token, connection.peer});
              mWaiting.push_back(SRequest{token, connection.peer});
            }
            Say("observe: " + connection.peer + " asks to watch; waiting for the organiser");
            continue;
          }
          if (token.empty() || !allowed) {
            close(refused ? "refused: the organiser said no to this token" : "refused: not an observer's token");
            continue;
          }
          connection.watching = true;
          bool referee = false;
          {
            const std::scoped_lock lock(mLock);
            referee = mReferees.contains(token);
          }
          connection.delayUs = referee ? 0u : mDelayUs;
          Say(
            "observe: " + connection.peer +
            (referee ? std::string(" referees, with no delay")
                     : " watches, " + std::to_string(mDelayUs / 1000000u) + " s behind the game")
          );
        }
        // What's old enough and not sent yet.
        if (connection.pending.empty()) {
          chunk.clear();
          const std::uint64_t until = now > connection.delayUs ? now - connection.delayUs : 0u;
          if (mLog->Read(connection.offset, until, kChunkBytes, chunk) > 0u) {
            connection.offset += chunk.size();
            connection.pending = chunk;
          }
        }
        while (!connection.pending.empty()) {
          const std::ptrdiff_t sent =
            remote::net::tcp::Send(connection.socket, connection.pending.data(), connection.pending.size());
          if (sent < 0) {
            if (!WouldBlock()) {
              close("disconnected");
            }
            break;
          }
          connection.pending.erase(connection.pending.begin(), connection.pending.begin() + sent);
        }
        if (
          connection.socket != remote::net::tcp::kNoSocket && finished && connection.pending.empty() &&
          connection.offset >= logSize
        ) {
          close("has seen the whole game (" + std::to_string(connection.offset) + " bytes)");
        }
      }
      std::erase_if(connections, [](const SConnection& connection) {
        return connection.socket == remote::net::tcp::kNoSocket;
      });
      const std::size_t watching =
        static_cast<std::size_t>(std::count_if(connections.begin(), connections.end(), [](const SConnection& c) {
        return c.watching;
      }));
      mObservers.store(watching, std::memory_order_relaxed);
      mAllSent.store(finished && watching == 0u, std::memory_order_relaxed);

      // Wake for a new connection, a request, room to send, or the next bytes of age (every 50 ms at most).
      polls.clear();
      polls.push_back({.socket = mListenSocket, .wantRead = true});
      for (const SConnection& connection : connections) {
        polls.push_back(
          {.socket = connection.socket,
           .wantRead = !connection.watching && !connection.held,
           .wantWrite = connection.watching && !connection.pending.empty()}
        );
      }
      (void)remote::net::tcp::Poll(polls, 50);
    }
    for (SConnection& connection : connections) {
      if (connection.socket != remote::net::tcp::kNoSocket) {
        remote::net::tcp::Close(connection.socket);
      }
    }
    mObservers.store(0u, std::memory_order_relaxed);
  }
} // namespace scfa::server
