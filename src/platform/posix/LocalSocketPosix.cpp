// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #561): platform::local on Unix-domain stream sockets
// (src/platform/LocalSocket.h).

#include "platform/LocalSocket.h"
#include "platform/PlatformDefines.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace platform::local
{
  namespace
  {
    // On macOS beside SO_NOSIGPIPE (NewSocket), which it refuses once the other side has closed.
    constexpr int kSendFlags = MSG_NOSIGNAL;
    /**
     * How long a write waits for room before it gives the connection up (SocketStream::Write).
     */
    constexpr std::chrono::milliseconds kWriteLimit{2000};

    std::string ErrorText(
      const char* const what,
      const int code
    )
    {
      return std::string(what) + " failed: " + std::strerror(code);
    }

    /**
     * A socket that never raises SIGPIPE when the other side has gone.
     */
    int NewSocket()
    {
      const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
      if (fd < 0) {
        return fd;
      }
      (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
#if SCFA_PLATFORM_MACOS // SO_NOSIGPIPE, the socket option only macOS has
      int on = 1;
      (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
      return fd;
    }

    /**
     * Makes a connected socket non-blocking, so a send to a full socket fails with EAGAIN instead of waiting for room:
     * macOS ignores MSG_DONTWAIT on a local socket. False, with errno set, if fcntl fails.
     */
    bool SetNonBlocking(
      const int fd
    )
    {
      const int flags = ::fcntl(fd, F_GETFL, 0);
      return flags != -1 && ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) != -1;
    }

    std::expected<sockaddr_un, std::string> AddressOf(
      const std::string& path
    )
    {
      sockaddr_un address{};
      address.sun_family = AF_UNIX;
      if (path.empty() || path.size() >= sizeof(address.sun_path)) {
        return std::unexpected("the socket path is empty or too long: " + path);
      }
      std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
      return address;
    }

    /**
     * Waits up to `wait` for `events` on `fd`: 1 ready, 0 not yet, -1 error (errno).
     */
    int WaitFor(
      const int fd,
      const short events,
      const std::chrono::milliseconds wait
    )
    {
      pollfd entry{fd, events, 0};
      for (;;) {
        const int count = ::poll(&entry, 1, static_cast<int>(std::max<std::int64_t>(0, wait.count())));
        if (count < 0 && errno == EINTR) {
          continue;
        }
        return count;
      }
    }

    class SocketStream final : public Stream
    {
    public:
      explicit SocketStream(
        const int fd
      )
        : fd_(fd)
      {}

      ~SocketStream() override
      {
        ::close(fd_);
      }

      SocketStream(const SocketStream&) = delete;
      SocketStream& operator=(const SocketStream&) = delete;

      std::expected<void, std::string> Write(
        const void* const data,
        const std::size_t size
      ) override
      {
        // A peer that stopped reading fills the socket: give up after kWriteLimit instead of blocking the worker.
        const auto until = std::chrono::steady_clock::now() + kWriteLimit;
        const auto* bytes = static_cast<const char*>(data);
        std::size_t left = size;
        while (left > 0) {
          const auto now = std::chrono::steady_clock::now();
          const int ready = WaitFor(
            fd_,
            POLLOUT,
            now >= until ? std::chrono::milliseconds(0)
                         : std::chrono::duration_cast<std::chrono::milliseconds>(until - now)
          );
          if (ready < 0) {
            return std::unexpected(ErrorText("poll", errno));
          }
          if (ready == 0) {
            return std::unexpected(std::string("the other side stopped reading"));
          }
          const ssize_t sent = ::send(fd_, bytes, left, kSendFlags | MSG_DONTWAIT);
          if (sent < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
              continue;
            }
            return std::unexpected(ErrorText("send", errno));
          }
          bytes += sent;
          left -= static_cast<std::size_t>(sent);
        }
        return {};
      }

      std::expected<std::size_t, std::string> Read(
        void* const into,
        const std::size_t max,
        const std::chrono::milliseconds wait
      ) override
      {
        const int ready = WaitFor(fd_, POLLIN, wait);
        if (ready < 0) {
          return std::unexpected(ErrorText("poll", errno));
        }
        if (ready == 0) {
          return std::size_t{0};
        }
        for (;;) {
          const ssize_t got = ::recv(fd_, into, max, 0);
          if (got < 0 && errno == EINTR) {
            continue;
          }
          if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return std::size_t{0}; // poll woke with nothing to read after all
          }
          if (got < 0) {
            return std::unexpected(ErrorText("recv", errno));
          }
          if (got == 0) {
            return std::unexpected(std::string("the other side closed the connection"));
          }
          return static_cast<std::size_t>(got);
        }
      }

    private:
      int fd_;
    };

    class SocketListener final : public Listener
    {
    public:
      SocketListener(
        const int fd,
        std::string path
      )
        : fd_(fd)
        , path_(std::move(path))
      {}

      ~SocketListener() override
      {
        ::close(fd_);
        (void)::unlink(path_.c_str());
      }

      SocketListener(const SocketListener&) = delete;
      SocketListener& operator=(const SocketListener&) = delete;

      std::expected<std::unique_ptr<Stream>, std::string> Accept(
        const std::chrono::milliseconds wait
      ) override
      {
        const int ready = WaitFor(fd_, POLLIN, wait);
        if (ready < 0) {
          return std::unexpected(ErrorText("poll", errno));
        }
        if (ready == 0) {
          return std::unique_ptr<Stream>();
        }
        const int client = ::accept(fd_, nullptr, nullptr);
        if (client < 0) {
          return std::unexpected(ErrorText("accept", errno));
        }
        (void)::fcntl(client, F_SETFD, FD_CLOEXEC);
#if SCFA_PLATFORM_MACOS // SO_NOSIGPIPE, the socket option only macOS has
        int on = 1;
        (void)::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
        return std::unique_ptr<Stream>(std::make_unique<SocketStream>(client));
      }

    private:
      int fd_;
      std::string path_;
    };
  } // namespace

  std::expected<std::unique_ptr<Stream>, std::string> Connect(
    const std::string& address
  )
  {
    const auto target = AddressOf(address);
    if (!target) {
      return std::unexpected(target.error());
    }
    const int fd = NewSocket();
    if (fd < 0) {
      return std::unexpected(ErrorText("socket", errno));
    }
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&*target), sizeof(*target)) != 0) {
      const int error = errno;
      ::close(fd);
      return std::unexpected(ErrorText("connect", error));
    }
    if (!SetNonBlocking(fd)) {
      const int error = errno;
      ::close(fd);
      return std::unexpected(ErrorText("fcntl", error));
    }
    return std::unique_ptr<Stream>(std::make_unique<SocketStream>(fd));
  }

  std::expected<std::unique_ptr<Listener>, std::string> Listen(
    const std::string& address
  )
  {
    const auto target = AddressOf(address);
    if (!target) {
      return std::unexpected(target.error());
    }
    const int fd = NewSocket();
    if (fd < 0) {
      return std::unexpected(ErrorText("socket", errno));
    }
    (void)::unlink(address.c_str());
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&*target), sizeof(*target)) != 0 || ::listen(fd, 4) != 0) {
      const int error = errno;
      ::close(fd);
      return std::unexpected(ErrorText("bind/listen", error));
    }
    return std::unique_ptr<Listener>(std::make_unique<SocketListener>(fd, address));
  }
} // namespace platform::local
