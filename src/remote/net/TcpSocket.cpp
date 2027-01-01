// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/net/TcpSocket.h"

#include <vector>

#if SCFA_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

// Added in our engine implementation, server mode: see TcpSocket.h.

namespace scfa::remote::net::tcp
{
  namespace
  {
#if SCFA_PLATFORM_WINDOWS
    using Native = SOCKET;
    using AddressLength = int;
    using PollNative = WSAPOLLFD;

    [[nodiscard]] Native ToNative(
      const Socket socket
    ) noexcept
    {
      return static_cast<Native>(socket);
    }
    [[nodiscard]] Socket FromNative(
      const Native socket
    ) noexcept
    {
      return socket == INVALID_SOCKET ? kNoSocket : static_cast<Socket>(socket);
    }

    [[nodiscard]] bool Started() noexcept
    {
      static const bool started = [] {
        WSADATA data{};
        return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
      }();
      return started;
    }

    [[nodiscard]] Native NewSocket(
      const int family,
      const int type,
      const int protocol
    ) noexcept
    {
      if (!Started()) {
        return INVALID_SOCKET;
      }
      // Not inherited by the processes the server starts.
      return ::WSASocketW(family, type, protocol, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT | WSA_FLAG_OVERLAPPED);
    }

    void CloseNative(
      const Native socket
    ) noexcept
    {
      (void)::closesocket(socket);
    }

    void NonBlocking(
      const Native socket
    ) noexcept
    {
      u_long enabled = 1;
      (void)::ioctlsocket(socket, FIONBIO, &enabled);
    }

    [[nodiscard]] Native AcceptNative(
      const Native listener,
      sockaddr_in& from
    ) noexcept
    {
      AddressLength size = sizeof(from);
      const Native socket = ::accept(listener, reinterpret_cast<sockaddr*>(&from), &size);
      if (socket != INVALID_SOCKET) {
        (void)::SetHandleInformation(reinterpret_cast<HANDLE>(socket), HANDLE_FLAG_INHERIT, 0);
        NonBlocking(socket);
      }
      return socket;
    }

    constexpr int kSendFlags = 0; // Windows raises no signal on a closed peer

    [[nodiscard]] int LastError() noexcept
    {
      return ::WSAGetLastError();
    }
    [[nodiscard]] bool IsWouldBlock(
      const int error
    ) noexcept
    {
      return error == WSAEWOULDBLOCK || error == WSAEINTR || error == WSAEINPROGRESS;
    }
    [[nodiscard]] bool IsPeerGone(
      const int error
    ) noexcept
    {
      return error == WSAECONNRESET || error == WSAECONNABORTED || error == WSAESHUTDOWN || error == WSAENOTCONN;
    }
    int PollNatives(
      PollNative* entries,
      const std::size_t count,
      const int timeoutMs
    ) noexcept
    {
      return ::WSAPoll(entries, static_cast<ULONG>(count), timeoutMs);
    }
#else
    using Native = int;
    using AddressLength = socklen_t;
    using PollNative = pollfd;
    constexpr Native INVALID_SOCKET = -1;

    [[nodiscard]] Native ToNative(
      const Socket socket
    ) noexcept
    {
      return socket;
    }
    [[nodiscard]] Socket FromNative(
      const Native socket
    ) noexcept
    {
      return socket < 0 ? kNoSocket : socket;
    }

    void NonBlocking(
      const Native socket
    ) noexcept
    {
      (void)::fcntl(socket, F_SETFL, ::fcntl(socket, F_GETFL, 0) | O_NONBLOCK);
    }

    void CloseNative(
      const Native socket
    ) noexcept
    {
      (void)::close(socket);
    }

#if SCFA_PLATFORM_LINUX // SOCK_CLOEXEC, SOCK_NONBLOCK and accept4, which macOS lacks
    [[nodiscard]] Native NewSocket(
      const int family,
      const int type,
      const int protocol
    ) noexcept
    {
      return ::socket(family, type | SOCK_CLOEXEC, protocol);
    }

    [[nodiscard]] Native AcceptNative(
      const Native listener,
      sockaddr_in& from
    ) noexcept
    {
      AddressLength size = sizeof(from);
      return ::accept4(listener, reinterpret_cast<sockaddr*>(&from), &size, SOCK_NONBLOCK | SOCK_CLOEXEC);
    }
#else
    /**
     * macOS: a new or accepted socket takes close-on-exec through fcntl.
     */
    [[nodiscard]] Native Prepared(
      const Native socket
    ) noexcept
    {
      if (socket >= 0) {
        (void)::fcntl(socket, F_SETFD, FD_CLOEXEC);
      }
      return socket;
    }

    [[nodiscard]] Native NewSocket(
      const int family,
      const int type,
      const int protocol
    ) noexcept
    {
      return Prepared(::socket(family, type, protocol));
    }

    [[nodiscard]] Native AcceptNative(
      const Native listener,
      sockaddr_in& from
    ) noexcept
    {
      AddressLength size = sizeof(from);
      const Native accepted = Prepared(::accept(listener, reinterpret_cast<sockaddr*>(&from), &size));
      if (accepted >= 0) {
        NonBlocking(accepted);
      }
      return accepted;
    }
#endif

    constexpr int kSendFlags = MSG_NOSIGNAL; // a send to a closed peer fails with EPIPE instead of raising SIGPIPE

    [[nodiscard]] int LastError() noexcept
    {
      return errno;
    }
    [[nodiscard]] bool IsWouldBlock(
      const int error
    ) noexcept
    {
      return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
    }
    [[nodiscard]] bool IsPeerGone(
      const int error
    ) noexcept
    {
      return error == ECONNRESET || error == EPIPE || error == ENOTCONN;
    }
    int PollNatives(
      PollNative* entries,
      const std::size_t count,
      const int timeoutMs
    ) noexcept
    {
      return ::poll(entries, static_cast<nfds_t>(count), timeoutMs);
    }
#endif

    void NoDelay(
      const Native socket
    ) noexcept
    {
      const int yes = 1;
      (void)::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof(yes));
    }
  } // namespace

  void KeepAlive(
    const Socket socket
  ) noexcept
  {
    const auto set = [socket](const int level, const int option, const int setting) {
      (void)::setsockopt(ToNative(socket), level, option, reinterpret_cast<const char*>(&setting), sizeof(setting));
    };
    set(SOL_SOCKET, SO_KEEPALIVE, 1);
#ifdef TCP_KEEPIDLE
    set(IPPROTO_TCP, TCP_KEEPIDLE, 60);
#else
    set(IPPROTO_TCP, TCP_KEEPALIVE, 60);
#endif
    set(IPPROTO_TCP, TCP_KEEPINTVL, 60);
  }

  Socket Listen(
    const std::uint32_t ipv4,
    const std::uint16_t port,
    const int backlog
  )
  {
    const Native socket = NewSocket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == INVALID_SOCKET) {
      return kNoSocket;
    }
#if !SCFA_PLATFORM_WINDOWS
    // A restarted server takes its port back at once. (On Windows the same option would let another program take a
    // port in use, so Windows keeps its default.)
    const int yes = 1;
    (void)::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(ipv4);
    if (
      ::bind(socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
      ::listen(socket, backlog) != 0
    ) {
      CloseNative(socket);
      return kNoSocket;
    }
    NonBlocking(socket);
    return FromNative(socket);
  }

  Socket Accept(
    const Socket listener,
    std::uint32_t& fromIpv4,
    std::uint16_t& fromPort
  )
  {
    sockaddr_in from{};
    const Native socket = AcceptNative(ToNative(listener), from);
    if (socket == INVALID_SOCKET) {
      return kNoSocket;
    }
    NoDelay(socket);
    fromIpv4 = ntohl(from.sin_addr.s_addr);
    fromPort = ntohs(from.sin_port);
    return FromNative(socket);
  }

  Socket Connect(
    const std::string& host,
    const std::uint16_t port
  )
  {
#if SCFA_PLATFORM_WINDOWS
    if (!Started()) {
      return kNoSocket;
    }
#endif
    addrinfo hints{};
    hints.ai_family = AF_INET; // the launcher link is IPv4
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || found == nullptr) {
      return kNoSocket;
    }
    Native socket = NewSocket(found->ai_family, found->ai_socktype, found->ai_protocol);
    if (
      socket != INVALID_SOCKET && ::connect(socket, found->ai_addr, static_cast<AddressLength>(found->ai_addrlen)) != 0
    ) {
      CloseNative(socket);
      socket = INVALID_SOCKET;
    }
    ::freeaddrinfo(found);
    if (socket != INVALID_SOCKET) {
      NoDelay(socket);
    }
    return FromNative(socket);
  }

  void Close(
    const Socket socket
  ) noexcept
  {
    if (socket != kNoSocket) {
      CloseNative(ToNative(socket));
    }
  }

  void ShutdownSend(
    const Socket socket
  ) noexcept
  {
#if SCFA_PLATFORM_WINDOWS
    (void)::shutdown(ToNative(socket), SD_SEND);
#else
    (void)::shutdown(ToNative(socket), SHUT_WR);
#endif
  }

  void SetNonBlocking(
    const Socket socket
  ) noexcept
  {
    NonBlocking(ToNative(socket));
  }

  std::ptrdiff_t Send(
    const Socket socket,
    const void* const data,
    const std::size_t size
  ) noexcept
  {
    const int chunk = size > 0x40000000u ? 0x40000000 : static_cast<int>(size);
    return ::send(ToNative(socket), static_cast<const char*>(data), chunk, kSendFlags);
  }

  std::ptrdiff_t Recv(
    const Socket socket,
    void* const data,
    const std::size_t size
  ) noexcept
  {
    const int chunk = size > 0x40000000u ? 0x40000000 : static_cast<int>(size);
    return ::recv(ToNative(socket), static_cast<char*>(data), chunk, 0);
  }

  std::ptrdiff_t Peek(
    const Socket socket,
    void* const data,
    const std::size_t size
  ) noexcept
  {
    const int chunk = size > 0x40000000u ? 0x40000000 : static_cast<int>(size);
#if SCFA_PLATFORM_WINDOWS
    return ::recv(ToNative(socket), static_cast<char*>(data), chunk, MSG_PEEK); // the socket never waits
#else
    return ::recv(ToNative(socket), static_cast<char*>(data), chunk, MSG_PEEK | MSG_DONTWAIT);
#endif
  }

  bool WouldBlock() noexcept
  {
    return IsWouldBlock(LastError());
  }

  bool PeerGone() noexcept
  {
    return IsPeerGone(LastError());
  }

  int Poll(
    const std::span<SPollEntry> entries,
    const int timeoutMs
  ) noexcept
  {
    std::vector<PollNative> natives(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
      natives[i].fd = ToNative(entries[i].socket);
      natives[i].events = static_cast<short>((entries[i].wantRead ? POLLIN : 0) | (entries[i].wantWrite ? POLLOUT : 0));
      natives[i].revents = 0;
    }
    const int ready = natives.empty() ? 0 : PollNatives(natives.data(), natives.size(), timeoutMs);
    for (std::size_t i = 0; i < entries.size(); ++i) {
      const short events = ready > 0 ? natives[i].revents : static_cast<short>(0);
      entries[i].readable = (events & POLLIN) != 0;
      entries[i].writable = (events & POLLOUT) != 0;
      entries[i].failed = (events & (POLLERR | POLLHUP | POLLNVAL)) != 0;
    }
    return ready;
  }
} // namespace scfa::remote::net::tcp
