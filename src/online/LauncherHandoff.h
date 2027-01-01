// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the handoff from another FAF launcher (FAF's client) to the game, in place of
// GPGNet. The launcher starts the game with `/scfahandoff 127.0.0.1:<port> <nonce>` and listens there. The game
// connects, says hello with the nonce, and gets the player's FAF access token and what to do: join a game by its id,
// host one, or search in a matchmaker queue. The launcher signs out of FAF's lobby (it keeps one connection per
// account), the game signs in with the token and does everything itself, the lobby and every peer link included, and
// tells the launcher how far it got; at the end it says so and quits, and the launcher signs in again.
// docs/network/LAUNCHER_HANDOFF.md is the protocol.
//
// One JSON object per line, both ways:
//   game -> launcher  {"hello": 1, "nonce": "<nonce>", "version": "<the build's version>"}
//   launcher -> game  {"token": "<access token>", "intent": {...}}            once, after the hello
//   game -> launcher  {"want": "token"}                                        when the token is near its end
//   launcher -> game  {"token": "<access token>"}                              the answer
//   game -> launcher  {"state": "signed_in" | "lobby" | "game" | "ended" | "failed", "detail": "..."}
// The intent is {"kind": "join", "game": "<uid>", "password": "..."}, {"kind": "host", "title", "map", "mod",
// "password", "visibility", "rating_min", "rating_max", "enforce_rating"}, or {"kind": "queue", "queues": ["<name>",
// ...]} ("queue": "<name>" for one).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "online/Json.h"

namespace scfa::online
{
  /**
   * What the launcher hands the game to do.
   */
  struct HandoffIntent
  {
    enum class Kind
    {
      Join,
      Host,
      Queue,
    };
    Kind kind = Kind::Join;
    std::string game;                ///< Join: the game's uid
    std::string password;            ///< Join, Host
    std::string title;               ///< Host
    std::string map;                 ///< Host: the map's folder name
    std::string mod;                 ///< Host: the featured mod; empty for the one the game runs
    std::string visibility;          ///< Host: "public" or "friends"; empty for public
    std::optional<double> ratingMin; ///< Host
    std::optional<double> ratingMax; ///< Host
    bool enforceRating = false;      ///< Host
    std::vector<std::string> queues; ///< Queue: the matchmaker queues to search in
    /**
     * Any kind: the featured mod whose files the launcher readied and started the game on ("files"), for a launcher
     * whose init file doesn't name it (FAF's Java client writes `init.lua` for whichever mod it readied last). Empty:
     * the init file's name tells (`init_<mod>.lua`).
     */
    std::string files;
  };

  /**
   * `/scfahandoff`'s address, which must be the loopback: 127.0.0.1:<port>.
   */
  [[nodiscard]] std::expected<std::uint16_t, std::string> ParseHandoffAddress(std::string_view address);

  /**
   * The launcher's first answer: the token and the intent, or why it can't be used.
   */
  [[nodiscard]] std::expected<std::pair<std::string, HandoffIntent>, std::string>
  ParseHandoffWelcome(const JsonNode& message);

  class LauncherHandoff
  {
  public:
    LauncherHandoff() = default;
    ~LauncherHandoff();
    LauncherHandoff(const LauncherHandoff&) = delete;
    LauncherHandoff& operator=(const LauncherHandoff&) = delete;

    /**
     * Connects to the launcher, says hello and waits for its token and intent (up to `timeout`). On success a thread
     * keeps reading the launcher's answers until Stop.
     */
    [[nodiscard]] std::expected<HandoffIntent, std::string>
    Start(std::uint16_t port, const std::string& nonce, const std::string& version, std::chrono::milliseconds timeout);

    /**
     * The latest token the launcher gave.
     */
    [[nodiscard]] std::string Token() const;

    /**
     * Asks the launcher for a fresh token and waits for it (up to `timeout`); the latest one on a timeout.
     */
    [[nodiscard]] std::expected<std::string, std::string> FreshToken(std::chrono::milliseconds timeout);

    /**
     * Tells the launcher how far the game got.
     */
    void Report(std::string_view state, std::string_view detail = {});

    /**
     * Whether the launcher is still there.
     */
    [[nodiscard]] bool Connected() const noexcept
    {
      return mConnected.load();
    }

    void Stop();

  private:
    bool Send(const JsonNode& message);
    void ReadLoop();

    mutable std::mutex mLock;
    std::mutex mSendLock; ///< one message at a time on the socket
    std::condition_variable mTokenChanged;
    std::string mToken;
    std::uint64_t mTokenSerial = 0;
    std::uintptr_t mSocket = static_cast<std::uintptr_t>(-1);
    std::string mPending; ///< bytes after the last full line
    std::thread mReader;
    std::atomic<bool> mStop{false};
    std::atomic<bool> mConnected{false};
  };
} // namespace scfa::online
