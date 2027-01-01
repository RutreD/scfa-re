// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "remote/net/UdpSocket.h"

// Added in our engine implementation (issue #802): a player joining a game another player hosts "On my PC" whose router
// lets nobody in. The joining game tells the master server where its own socket is seen from outside, with the claim of
// its seat, and gets where the host's server is seen; the host's game gets the other half with its next renewal. Then
// both send at once and each router takes the other side's datagrams for answers. No relay: a pair of routers that
// gives every destination another port stays apart, and the player is told so.

namespace scfa::online
{
  class SeatMeeting
  {
  public:
    /**
     * Claims the seat again with this game's outside addresses ("ip:port") and answers the host's. Called on the
     * meeting's own thread, at most every `kClaimEvery`.
     */
    using Claim =
      std::function<std::expected<std::vector<std::string>, std::string>(const std::vector<std::string>& outside)>;
    static constexpr std::chrono::milliseconds kClaimEvery{2000};

    /**
     * `host`: the host's addresses the first claim answered. `stunNames`: "name:port".
     */
    [[nodiscard]] static std::unique_ptr<SeatMeeting>
    Start(const std::vector<std::string>& stunNames, const std::vector<std::string>& host, Claim claim);
    ~SeatMeeting();
    SeatMeeting(const SeatMeeting&) = delete;
    SeatMeeting& operator=(const SeatMeeting&) = delete;

    /**
     * The STUN servers' addresses, once looked up; the link asks them from its own socket.
     */
    [[nodiscard]] std::vector<remote::net::SEndpoint> StunServers() const;
    /**
     * Where the host's server is, as the newest claim answered.
     */
    [[nodiscard]] std::vector<remote::net::SEndpoint> Host() const;
    /**
     * Where the link's socket is seen from outside.
     */
    void SetOutside(const std::vector<remote::net::SEndpoint>& outside);
    /**
     * No more claims; doesn't wait for one under way (the destructor does).
     */
    void Finish();

  private:
    SeatMeeting() = default;
    void Run(const std::vector<std::string>& stunNames);
    void TakeHost(const std::vector<std::string>& host);

    Claim mClaim;
    mutable std::mutex mLock;
    std::condition_variable mChanged;
    std::vector<remote::net::SEndpoint> mStunServers;
    std::vector<remote::net::SEndpoint> mHost;
    std::vector<remote::net::SEndpoint> mOutside;
    std::atomic<bool> mStop{false};
    std::thread mThread;
  };

  /**
   * The endpoints among `texts` a game may send to because another player's game said so: a public address, or with
   * `ownNetwork` a private one, and no port below 1024.
   */
  [[nodiscard]] std::vector<remote::net::SEndpoint>
  MeetingEndpoints(const std::vector<std::string>& texts, bool ownNetwork);
} // namespace scfa::online
