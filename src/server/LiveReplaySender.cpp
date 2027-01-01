// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "server/LiveReplaySender.h"
#include "remote/net/TcpSocket.h"
#include "moho/core/ThreadPlacement.h"
#include "moho/sim/SimWorkerPool.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string_view>
#include <system_error>
#include <utility>

// Added in our engine implementation, dedicated server: see LiveReplaySender.h.

namespace scfa::server
{
  namespace
  {
    constexpr int kAttempts = 10; // connections made before giving up
    constexpr int kRetrySeconds = 5;
    constexpr std::size_t kChunkBytes = 64u * 1024u;

    /**
     * A connected TCP socket to `host:port`, or `kNoSocket`.
     */
    [[nodiscard]] remote::net::tcp::Socket Connect(
      const SLauncherLinkAddress& to
    )
    {
      return remote::net::tcp::Connect(to.host, to.port);
    }

    /**
     * All of `data` or false (a closed connection, an error). Waits up to a second at a time so `stop` is heard.
     */
    [[nodiscard]] bool SendAll(
      const remote::net::tcp::Socket socket,
      const std::uint8_t* data,
      std::size_t size,
      const std::atomic<bool>& stop
    )
    {
      while (size > 0u && !stop.load(std::memory_order_relaxed)) {
        remote::net::tcp::SPollEntry ready{.socket = socket, .wantWrite = true};
        if (remote::net::tcp::Poll({&ready, 1u}, 1000) <= 0) {
          continue;
        }
        const std::ptrdiff_t sent = remote::net::tcp::Send(socket, data, size);
        if (sent < 0) {
          if (remote::net::tcp::WouldBlock()) {
            continue;
          }
          return false;
        }
        data += sent;
        size -= static_cast<std::size_t>(sent);
      }
      return size == 0u;
    }
  } // namespace

  std::optional<SLauncherLinkAddress> ParseLauncherLinkAddress(
    const std::string& uri
  )
  {
    static constexpr std::string_view kScheme = "gpgnet://";
    if (uri.size() <= kScheme.size() || uri.compare(0, kScheme.size(), kScheme) != 0) {
      return std::nullopt;
    }
    const std::string rest = uri.substr(kScheme.size());
    const std::size_t slash = rest.find('/');
    const std::string authority = rest.substr(0, slash);
    SLauncherLinkAddress address;
    address.path = slash == std::string::npos ? std::string("/") : rest.substr(slash);
    const std::size_t colon = authority.rfind(':');
    address.host = authority.substr(0, colon);
    if (colon != std::string::npos) {
      const std::string port = authority.substr(colon + 1);
      if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](const char c) {
        return c >= '0' && c <= '9';
      })) {
        return std::nullopt;
      }
      const long value = std::strtol(port.c_str(), nullptr, 10);
      if (value < 1 || value > 65535) {
        return std::nullopt;
      }
      address.port = static_cast<std::uint16_t>(value);
    }
    if (address.host.empty() || address.path.size() > 1000u) {
      return std::nullopt;
    }
    return address;
  }

  CLiveReplaySender::CLiveReplaySender(
    std::shared_ptr<const CReplayLog> log,
    Clock clock,
    const double delaySeconds,
    SLauncherLinkAddress to
  )
    : mLog(std::move(log))
    , mClock(std::move(clock))
    , mDelayUs(static_cast<std::uint64_t>(std::max(0.0, delaySeconds) * 1e6))
    , mTo(std::move(to))
  {}

  CLiveReplaySender::~CLiveReplaySender()
  {
    Stop();
  }

  bool CLiveReplaySender::Start()
  {
    try {
      moho::CheckWorkerStartLimit(0u);
      mThread = std::thread([this] {
        Run();
      });
      return true;
    } catch (const std::system_error& error) {
      Say(std::string("live replay: not sent, the system gave no thread for it (") + error.what() + ")");
      mDone.store(true, std::memory_order_relaxed); // nothing the server has to wait for at the end
      return false;
    }
  }

  void CLiveReplaySender::Stop()
  {
    mStop.store(true, std::memory_order_relaxed);
    if (mThread.joinable()) {
      mThread.join();
    }
  }

  std::vector<std::string> CLiveReplaySender::TakeNews()
  {
    const std::scoped_lock lock(mLock);
    return std::exchange(mNews, {});
  }

  void CLiveReplaySender::Say(
    std::string line
  )
  {
    const std::scoped_lock lock(mLock);
    mNews.push_back(std::move(line));
  }

  void CLiveReplaySender::Run()
  {
    moho::PlaceNetworkThread();
    const std::string where = mTo.host + ":" + std::to_string(mTo.port) + mTo.path;
    std::vector<std::uint8_t> chunk;
    for (int attempt = 1; attempt <= kAttempts && !mStop.load(std::memory_order_relaxed); ++attempt) {
      const remote::net::tcp::Socket socket = Connect(mTo);
      if (socket == remote::net::tcp::kNoSocket) {
        Say(
          "live replay: no connection to " + where + " (try " + std::to_string(attempt) + " of " +
          std::to_string(kAttempts) + ")"
        );
        for (int i = 0; i < kRetrySeconds * 10 && !mStop.load(std::memory_order_relaxed); ++i) {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        continue;
      }
      remote::net::tcp::KeepAlive(socket); // the first bytes go out only after the delay
      // The engine's write request: 'P', then the path with its NUL (`Stream::Write(const fa::string&)`).
      std::vector<std::uint8_t> request;
      request.push_back(static_cast<std::uint8_t>('P'));
      request.insert(request.end(), mTo.path.begin(), mTo.path.end());
      request.push_back(0u);
      bool ok = SendAll(socket, request.data(), request.size(), mStop);
      Say(std::string("live replay: sending to ") + where + (attempt > 1 ? " again, from the start" : ""));
      std::size_t offset = 0;
      while (ok && !mStop.load(std::memory_order_relaxed)) {
        const std::uint64_t now = mClock();
        chunk.clear();
        const bool finished = mLog->Finished(); // before the read: a finished log has nothing after this read
        if (mLog->Read(offset, now > mDelayUs ? now - mDelayUs : 0u, kChunkBytes, chunk) > 0u) {
          ok = SendAll(socket, chunk.data(), chunk.size(), mStop);
          offset += chunk.size();
          continue;
        }
        if (finished && offset >= mLog->Size()) {
          remote::net::tcp::ShutdownSend(socket);
          remote::net::tcp::Close(socket);
          Say("live replay: the whole game sent to " + where + " (" + std::to_string(offset) + " bytes)");
          mDone.store(true, std::memory_order_relaxed);
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
      remote::net::tcp::Close(socket);
      if (!ok) {
        Say("live replay: the connection to " + where + " dropped after " + std::to_string(offset) + " bytes");
      }
    }
    if (!mStop.load(std::memory_order_relaxed)) {
      Say("live replay: gave up on " + where + " after " + std::to_string(kAttempts) + " tries");
    }
    mDone.store(true, std::memory_order_relaxed);
  }
} // namespace scfa::server
