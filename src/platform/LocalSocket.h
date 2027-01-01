// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (issue #561, the launcher's Discord status): a byte stream to another program on
 * the same computer, one interface with one implementation per platform. Discord's desktop app takes its local
 * commands this way.
 *
 * - Windows (src/platform/windows/LocalSocketWindows.cpp): a named pipe, `address` being its full name
 *   (`\\?\pipe\discord-ipc-0`).
 * - POSIX (src/platform/posix/LocalSocketPosix.cpp): a Unix-domain stream socket, `address` being its file's path
 *   (`/run/user/1000/discord-ipc-0`).
 *
 * The listening side is there for tests, which stand in for the other program.
 */

#include <chrono>
#include <cstddef>
#include <expected>
#include <memory>
#include <string>

namespace platform::local
{
  /**
   * One open connection. Not shared between threads: one thread reads and writes it.
   */
  class Stream
  {
  public:
    virtual ~Stream() = default;

    /**
     * Sends every byte of `data`; an error means the connection is gone. Gives up after about 2 s without room (the
     * other side stopped reading), so a stuck peer never holds the caller.
     */
    [[nodiscard]] virtual std::expected<void, std::string> Write(const void* data, std::size_t size) = 0;

    /**
     * Reads what has arrived, at most `max` bytes, waiting up to `wait` for the first byte. 0: nothing came in that
     * time. An error means the connection is gone (the other side closed it, or it broke).
     */
    [[nodiscard]] virtual std::expected<std::size_t, std::string>
    Read(void* into, std::size_t max, std::chrono::milliseconds wait) = 0;
  };

  /**
   * Connects to the program listening at `address`; the error when none is there or it refuses.
   */
  [[nodiscard]] std::expected<std::unique_ptr<Stream>, std::string> Connect(const std::string& address);

  /**
   * Listens at `address` for one client at a time (tests).
   */
  class Listener
  {
  public:
    virtual ~Listener() = default;

    /**
     * The next client, waiting up to `wait`; null when none came in that time.
     */
    [[nodiscard]] virtual std::expected<std::unique_ptr<Stream>, std::string>
    Accept(std::chrono::milliseconds wait) = 0;
  };

  /**
   * Starts listening at `address`; on POSIX a file left there by an earlier run is replaced.
   */
  [[nodiscard]] std::expected<std::unique_ptr<Listener>, std::string> Listen(const std::string& address);
} // namespace platform::local
