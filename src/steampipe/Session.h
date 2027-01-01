// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1355): a connection to Steam, over a WebSocket: which depots a game has,
// their keys (given only to an account that owns the game), and where their files are.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "platform/Http.h"
#include "steampipe/Content.h"
#include "steampipe/Failure.h"
#include "steampipe/SignIn.h"
#include "steampipe/Wire.h"

namespace scfa::steam
{
  /**
   * One part of a game, as Steam's information about the game lists it.
   */
  struct Depot
  {
    std::uint32_t id = 0;
    std::uint64_t manifest = 0;
    std::uint64_t size = 0; ///< on disk
    std::string language;   ///< Steam's name of the language it is for ("german"); empty: for all
  };

  /**
   * The depots of `appInfo`, an app's KeyValues, that hold its own files for Windows.
   */
  [[nodiscard]] std::vector<Depot> DepotsOf(const KeyValues& appInfo);

  class Session
  {
  public:
    Session() = default;
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    /**
     * Connects to one of Steam's servers, the least busy ones first. `servers`: their WebSocket links, empty for those
     * Steam lists; tests give their own.
     */
    [[nodiscard]] std::expected<void, Failure> Connect(std::vector<std::string> servers = {});
    /**
     * Signs the connection in; without an account, as nobody, who gets what is free.
     */
    [[nodiscard]] std::expected<void, Failure> LogOn(const Account* account);

    [[nodiscard]] std::expected<std::vector<Depot>, Failure> Depots(std::uint32_t app);
    /**
     * A depot's key; Problem::kNotOwned when the account doesn't own the game.
     */
    [[nodiscard]] std::expected<DepotKey, Failure> KeyOf(std::uint32_t app, std::uint32_t depot);
    /**
     * The code that lets the content servers send a manifest, for a few minutes.
     */
    [[nodiscard]] std::expected<std::uint64_t, Failure>
    ManifestCode(std::uint32_t app, std::uint32_t depot, std::uint64_t manifest);
    /**
     * Links of the content servers near the player ("https://host"), the best first.
     */
    [[nodiscard]] std::expected<std::vector<std::string>, Failure> ContentServers(std::uint32_t app);

    /**
     * Leaves Steam and closes the connection, for good. Safe from another thread: a call that waits, or looks for a
     * server that answers, then fails.
     */
    void Close();

  private:
    struct Wanted
    {
      std::uint32_t kind = 0;
      std::uint64_t job = 0; ///< 0: any message of the kind
    };

    [[nodiscard]] std::expected<void, Failure>
    Send(std::uint32_t kind, std::string body, std::uint64_t job = 0, const std::string& method = {});
    [[nodiscard]] std::expected<Packet, Failure> Wait(const Wanted& wanted, const std::string& doing);
    /**
     * Sends a request and waits for its answer.
     */
    [[nodiscard]] std::expected<Packet, Failure> Call(
      std::uint32_t kind,
      std::uint32_t answerKind,
      std::string body,
      const std::string& doing,
      const std::string& method = {}
    );
    void Read();

    platform::http::WebSocket mSocket;
    std::atomic<bool> mClosed = false;
    std::thread mReader;
    std::mutex mLock;
    std::condition_variable mCame;
    std::vector<Packet> mPackets; ///< come and not taken yet
    std::string mLost;            ///< why the connection ended, once it has
    std::uint64_t mSteamId = 0;
    std::int32_t mSession = 0;
    std::uint64_t mJobs = 0;
    std::uint32_t mCell = 0; ///< Steam's number for where the player is
  };
} // namespace scfa::steam
