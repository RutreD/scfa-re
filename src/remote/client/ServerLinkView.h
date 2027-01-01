// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace scfa::remote::net
{
  struct ChannelStats;
  struct SRoundTrip;
} // namespace scfa::remote::net

namespace scfa::remote
{
  /**
   * Added in our engine implementation (issue #529): the link to the server as the network panel, the performance panel
   * and the network statistics show it. Having a view means that the link is up.
   */
  struct SServerLinkView
  {
    struct SRoundTrip
    {
      double ms = 0.0;       // smoothed
      double lowestMs = 0.0; // the lowest seen: the path with empty queues
    };
    /**
     * None until this connection's first answer (issue #1478), also after a reconnect: 100 ms is a value like any
     * other.
     */
    std::optional<SRoundTrip> roundTrip;
    double lossPercent = 0.0;
    std::uint32_t reconnects = 0;
    /**
     * How long the round trip is over its lowest, while it has stayed well over it (100 ms for 5 s, until under 50 ms
     * for 5 s): a queue on the way, most often the home router's buffer filled by another download or upload on the
     * same line.
     */
    std::optional<double> queueMs;
  };

  /**
   * Issue #529: whether a queue stands on the line (`SServerLinkView::queueMs`). It belongs to one connection: after
   * `reconnects` more of them, what was seen before says nothing about the new one.
   */
  class CQueueWatch
  {
  public:
    /**
     * Asked once a second. True when a queue came or went.
     */
    [[nodiscard]] bool Note(const std::optional<net::SRoundTrip>& measured, std::uint32_t reconnects);
    [[nodiscard]] bool Queueing(std::uint32_t reconnects) const noexcept;

  private:
    /**
     * Replayed over the lab's server games, 100 / 50 ms for 5 s marked the busy line (from 15 s, 294 of 308 s) and a
     * 3-minute RTT episode, and no other player of any condition (the next highest, `worst`, peaked at 92 ms).
     */
    static constexpr std::uint64_t kOnUs = 100'000;
    static constexpr std::uint64_t kOffUs = 50'000;
    static constexpr int kSeconds = 5;

    std::uint32_t mReconnects = 0;
    int mSeconds = 0;
    bool mQueueing = false;
  };

  /**
   * The one place that makes a connection's statistics into what is shown.
   */
  [[nodiscard]] SServerLinkView
  ViewOfServerLink(const net::ChannelStats& stats, std::uint32_t reconnects, const CQueueWatch& queue);

  /**
   * "42 ms (lowest 38)", or that nothing is measured yet.
   */
  [[nodiscard]] std::string RoundTripText(const SServerLinkView& view);

  /**
   * A player's ping from the server's roster (wire::SRosterEntry::ping) in whole milliseconds, or a dash.
   */
  [[nodiscard]] std::string RosterPingText(float ping);
} // namespace scfa::remote
