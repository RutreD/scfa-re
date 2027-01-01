// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "platform/PlatformDefines.h"

// Added in our engine implementation, server mode (docs/servers/CLIENT_SERVER.md "The master server"): the TCP calls
// the server's listeners make (REST, control, observers, the live replay), one set for Windows and POSIX, so the server
// program also runs on a player's Windows machine. Sockets are IPv4, non-blocking once accepted or listening, never
// inherited by a child process, and a send to a closed peer fails instead of raising SIGPIPE.

namespace scfa::remote::net::tcp
{
#if SCFA_PLATFORM_WINDOWS
  using Socket = std::uintptr_t; // Winsock's SOCKET
  inline constexpr Socket kNoSocket = ~std::uintptr_t{0};
#else
  using Socket = int;
  inline constexpr Socket kNoSocket = -1;
#endif

  /**
   * A listening socket on `ipv4` (host order) and `port`, non-blocking; `kNoSocket` when it can't.
   */
  [[nodiscard]] Socket Listen(std::uint32_t ipv4, std::uint16_t port, int backlog);
  /**
   * The next waiting connection, non-blocking and without Nagle's delay; `kNoSocket` when none waits.
   */
  [[nodiscard]] Socket Accept(Socket listener, std::uint32_t& fromIpv4, std::uint16_t& fromPort);
  /**
   * A blocking IPv4 connection to `host` (a name or an address) and `port`, without Nagle's delay; `kNoSocket` on
   * failure.
   */
  [[nodiscard]] Socket Connect(const std::string& host, std::uint16_t port);
  void Close(Socket socket) noexcept;
  /**
   * No more sends: the peer reads the end of the stream.
   */
  void ShutdownSend(Socket socket) noexcept;
  void SetNonBlocking(Socket socket) noexcept;
  /**
   * An idle connection is probed every minute: routers on the way keep it open, and it fails when the peer is gone.
   */
  void KeepAlive(Socket socket) noexcept;

  /**
   * Bytes sent, or -1 (see `WouldBlock`).
   */
  [[nodiscard]] std::ptrdiff_t Send(Socket socket, const void* data, std::size_t size) noexcept;
  /**
   * Bytes read, 0 when the peer closed, or -1 (see `WouldBlock`).
   */
  [[nodiscard]] std::ptrdiff_t Recv(Socket socket, void* data, std::size_t size) noexcept;
  /**
   * As `Recv`, leaving the bytes queued, never waiting.
   */
  [[nodiscard]] std::ptrdiff_t Peek(Socket socket, void* data, std::size_t size) noexcept;
  /**
   * The last call failed only because nothing was ready yet (or a signal broke in): try again later.
   */
  [[nodiscard]] bool WouldBlock() noexcept;
  /**
   * The last call failed because the peer reset the connection or had closed it.
   */
  [[nodiscard]] bool PeerGone() noexcept;

  struct SPollEntry
  {
    Socket socket = kNoSocket;
    bool wantRead = false;
    bool wantWrite = false;
    /**
     * Set by `Poll`.
     */
    bool readable = false;
    bool writable = false;
    bool failed = false; // an error or a hang-up
  };
  /**
   * Waits up to `timeoutMs` for any entry to be ready; the number ready, 0 on timeout, -1 on error.
   */
  int Poll(std::span<SPollEntry> entries, int timeoutMs) noexcept;
} // namespace scfa::remote::net::tcp
