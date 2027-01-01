// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "netlink/GameCounters.h"

#include <algorithm>

namespace scfa::netlink
{
  namespace
  {
    constexpr unsigned char kPacketConnect = 0;      // PT_Connect
    constexpr unsigned char kPacketAnswer = 1;       // PT_Answer
    constexpr unsigned char kPacketData = 4;         // PT_Data
    constexpr unsigned char kPacketNatTraversal = 8; // PT_NATTraversal: a raw message, no serial
    constexpr unsigned char kPacketTypes = 9;        // PT_Connect .. PT_NATTraversal
    constexpr std::size_t kHeaderSize = 15;   // kNetPacketHeaderSize
    constexpr std::int32_t kRestartGap = 1024; // serials behind the newest sent that mean a new connection

    std::uint16_t U16(
      const unsigned char* p
    )
    {
      return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
    }
    /**
     * Serial and sequence numbers wrap at 16 bits.
     */
    std::int32_t Diff16(
      const std::uint16_t a,
      const std::uint16_t b
    )
    {
      return static_cast<std::int16_t>(a - b);
    }
  } // namespace

  void GameCounters::OnSent(
    const unsigned char* d,
    const std::size_t n,
    const std::int64_t nowUs
  )
  {
    ++sent;
    if (n < kHeaderSize || d[0] >= kPacketNatTraversal) {
      return;
    }
    // Every new send takes the next serial; only a DATA copy reuses an older one,
    // net_DuplicateGapMs later. A handshake packet behind the newest, or any packet
    // far behind it, is a new connection to this peer numbering from 1 again.
    const std::uint16_t serial = U16(d + 5);
    const std::int32_t ahead = mHaveSentSerial ? Diff16(serial, mTopSentSerial) : 1;
    const bool handshake = d[0] == kPacketConnect || d[0] == kPacketAnswer;
    const bool restart = ahead < -kRestartGap || (handshake && ahead <= 0);
    if (restart) {
      mHaveSeq = false;
    }
    const bool newSerial = ahead > 0 || restart;
    if (newSerial) {
      mHaveSentSerial = true;
      mTopSentSerial = serial;
      if (nowUs >= 0) {
        mSentAt[serial & 0x7Fu] = {serial, true, nowUs};
      }
    }
    if (d[0] != kPacketData) {
      return;
    }
    const std::uint16_t seq = U16(d + 9);
    if (mHaveSeq && Diff16(seq, mTopSeq) <= 0) {
      ++(newSerial ? dataResends : dataCopies);
      return;
    }
    mHaveSeq = true;
    mTopSeq = seq;
  }

  void GameCounters::OnReceived(
    const unsigned char* d,
    const std::size_t n,
    const std::int64_t nowUs
  )
  {
    ++received;
    if (n < kHeaderSize || d[0] >= kPacketTypes) {
      return;
    }
    if (const std::uint16_t answers = U16(d + 7); nowUs >= 0 && answers != 0) {
      SSentAt& at = mSentAt[answers & 0x7Fu];
      if (at.waiting && at.serial == answers && nowUs >= at.atUs) {
        at.waiting = false;
        mRoundTrips[mRoundTripCount % mRoundTrips.size()] = static_cast<double>(nowUs - at.atUs) / 1000.0;
        ++mRoundTripCount;
      }
    }
    const std::uint16_t serial = U16(d + 5);
    if (!mHaveSerial) {
      mHaveSerial = true;
      mTopSerial = serial;
      mSeenMask = 1;
      return;
    }
    const std::int32_t ahead = Diff16(serial, mTopSerial);
    if (ahead > 0) {
      // Everything skipped counts as lost until it turns up late.
      const auto shift = static_cast<std::uint64_t>(ahead);
      lost += shift - 1;
      mSeenMask = shift >= 64 ? 1 : (mSeenMask << shift) | 1;
      mTopSerial = serial;
      return;
    }
    const auto back = static_cast<std::uint64_t>(-ahead);
    if (back >= 64) {
      ++late; // too old to tell apart
      return;
    }
    if ((mSeenMask >> back) & 1) {
      ++repeats;
      return;
    }
    mSeenMask |= std::uint64_t{1} << back;
    ++late;
    if (lost > 0) {
      --lost; // counted missing when a newer one came first
    }
  }

  double GameCounters::RoundTripMs() const
  {
    if (mRoundTripCount == 0) {
      return -1.0;
    }
    std::array<double, 9> sorted = mRoundTrips;
    const std::size_t count = std::min(mRoundTripCount, sorted.size());
    std::sort(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(count));
    return sorted[count / 2];
  }

  double GameCounters::LossPercent() const
  {
    const std::uint64_t expected = received - repeats + lost;
    return expected > 0 ? 100.0 * static_cast<double>(lost) / static_cast<double>(expected) : 0.0;
  }
} // namespace scfa::netlink
