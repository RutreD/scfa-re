// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Counts read from the game protocol's packets on one peer link (issue #241):
// what faf-netbridge logs per peer and the engine's network panel shows (#322).
// Added in our engine implementation.

#include <array>
#include <cstddef>
#include <cstdint>

namespace scfa::netlink
{
  /**
   * Counts read from the game protocol's 15-byte header (SNetPacketHeader:
   * type +0, serial +5, sequence +9). Every packet a connection sends, resends
   * included, takes the next serial; a resent DATA packet keeps its sequence.
   * A copy (net_DuplicateGapMs) keeps both, so its serial is behind the newest.
   */
  struct GameCounters
  {
    /**
     * From the game, toward the peer.
     */
    std::uint64_t sent = 0;
    std::uint64_t dataResends = 0; // DATA with a sequence number sent before, under a new serial
    std::uint64_t dataCopies = 0;  // DATA sent again under its first serial
    // From the peer, toward the game.
    std::uint64_t received = 0;
    std::uint64_t lost = 0;    // serial numbers not seen (yet)
    std::uint64_t repeats = 0; // serial numbers seen twice (duplicates)
    std::uint64_t late = 0;    // older than the newest, first time seen

    // With nowUs (a steady clock in microseconds), the packets also time the round trip: a packet from the peer
    // names the serial it answers (+7), as the game's own ping reads it. Issue #799.
    void OnSent(const unsigned char* d, std::size_t n, std::int64_t nowUs = -1);
    void OnReceived(const unsigned char* d, std::size_t n, std::int64_t nowUs = -1);

    /**
     * Lost as a share of what the peer sent, in percent; 0 before anything arrived.
     */
    [[nodiscard]] double LossPercent() const;

    /**
     * The median of the last round trips timed this way, in ms; -1 before the first. Issue #799.
     */
    [[nodiscard]] double RoundTripMs() const;

  private:
    bool mHaveSeq = false;
    std::uint16_t mTopSeq = 0;
    bool mHaveSentSerial = false;
    std::uint16_t mTopSentSerial = 0;
    bool mHaveSerial = false;
    std::uint16_t mTopSerial = 0;
    std::uint64_t mSeenMask = 0; // bit i: serial mTopSerial - i seen
    // Issue #799: when each of the last 128 serials was first sent (by serial modulo 128), and the last round trips.
    struct SSentAt
    {
      std::uint16_t serial = 0;
      bool waiting = false; // not answered yet; a copy's late answer doesn't time it again
      std::int64_t atUs = 0;
    };
    std::array<SSentAt, 128> mSentAt{};
    std::array<double, 9> mRoundTrips{};
    std::size_t mRoundTripCount = 0; // samples taken, the newest at (count - 1) % size
  };
} // namespace scfa::netlink
