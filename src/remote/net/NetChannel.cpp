// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/net/NetChannel.h"

#include <algorithm>
#include <cstring>
#include <ranges>

namespace scfa::remote::net
{
  namespace
  {
    constexpr std::size_t kRecentWindow = 256;
    constexpr std::uint32_t kMaxAckBlocks = 16;
    constexpr std::uint32_t kAckAfterUnanswered = 4;
    constexpr std::uint32_t kMaxReorderThreshold = 64;
    constexpr std::uint32_t kMaxReorderTimeEighths = 16;
    constexpr std::uint32_t kReorderTimeEighths = 9; // the start: ChannelStats::reorderTimeEighths
    // Redundant messages kept for repeats at most; older ones are given up.
    constexpr std::size_t kMaxLaneMessages = 512;
    /**
     * Consecutive timeouts double the retransmission timeout up to 2^this.
     */
    constexpr std::uint32_t kMaxBackoff = 6;
  } // namespace

  NetChannel::NetChannel(
    const ChannelConfig& config
  )
    : mConfig(config)
    , mSender(config.maxReliableInFlight, config.maxMessageSize)
    , mRecentOutcomes(kRecentWindow, false)
    , mRecentSpurious(kRecentWindow, false)
    , mRecentResolvedUs(kRecentWindow, 0)
    , mReceiver(config.receiveWindow, config.maxMessageSize)
  {
    if (mConfig.congestionControl) { // plan WP10.7
      mCongestionBytes =
        static_cast<double>(mConfig.initialWindowDatagrams) * static_cast<double>(mConfig.maxDatagramSize);
      mSender.SetWindow(static_cast<std::uint64_t>(mCongestionBytes));
      mStats.congestionWindow = static_cast<std::uint64_t>(mCongestionBytes);
    }
    // Until the first sample, RFC 6298's starting point from the configured guess.
    mStats.rttSmoothedUs = mConfig.initialRttUs;
    mStats.rttVarUs = mConfig.initialRttUs / 2;
    mStats.rtoUs = Rto();
    mStats.reorderThreshold = mConfig.lossThreshold;
    mNextSequence = std::max<std::uint32_t>(mConfig.firstSequence, 1);
    mSender.SetRepeats(mConfig.reliableRepeats, mConfig.redundantRepeatUs, mConfig.reliableRepeatMaxInFlight);
    mSender.SetTimeoutCopy(mConfig.timeoutCopyUs);
  }

  NetChannel::~NetChannel()
  {
    if (mKeys) {
      WipeKey(mKeys->send);
      WipeKey(mKeys->receive);
    }
  }

  bool NetChannel::SetKeys(
    const ChannelKeys& keys
  )
  {
    if (mKeys) {
      return false;
    }
    mKeys = keys;
    return true;
  }

  std::size_t NetChannel::PayloadBudget() const noexcept
  {
    return mConfig.maxDatagramSize - kHeaderSize - (mKeys ? kTagSize : 0);
  }

  std::size_t NetChannel::MaxUnreliableSize() const noexcept
  {
    const std::size_t budget = PayloadBudget();
    return budget - 1 - VarintSize(budget);
  }

  bool NetChannel::SendReliable(
    const void* const data,
    const std::size_t size
  )
  {
    if (mState == ChannelState::TimedOut || mState == ChannelState::Failed) {
      return false;
    }
    return mSender.Queue(static_cast<const std::uint8_t*>(data), size);
  }

  bool NetChannel::SendUnreliable(
    const void* const data,
    const std::size_t size
  )
  {
    if (
      mState == ChannelState::TimedOut || mState == ChannelState::Failed || size > MaxUnreliableSize() ||
      mUnreliableOut.size() >= mConfig.maxUnreliableQueued
    ) {
      return false;
    }
    const auto* const bytes = static_cast<const std::uint8_t*>(data);
    mUnreliableOut.emplace_back(bytes, bytes + size);
    return true;
  }

  bool NetChannel::SendRedundant(
    const void* const data,
    const std::size_t size
  )
  {
    if (
      mState == ChannelState::TimedOut || mState == ChannelState::Failed || size > MaxUnreliableSize() ||
      mNextLaneSequence == UINT32_MAX
    ) {
      return false;
    }
    if (mLaneOut.size() >= kMaxLaneMessages) {
      if (!mLaneOut.front().sent) {
        return false; // nothing has gone out for a while: the caller is far ahead of Poll
      }
      mLaneOut.pop_front();
      ++mStats.redundantUnacked;
    }
    const auto* const bytes = static_cast<const std::uint8_t*>(data);
    LaneMessage& m = mLaneOut.emplace_back();
    m.sequence = mNextLaneSequence++;
    m.bytes.assign(bytes, bytes + size);
    m.repeatsLeft = mConfig.redundancy;
    return true;
  }

  void NetChannel::LaneAcked(
    const std::vector<std::uint32_t>& sequences
  )
  {
    for (const std::uint32_t s : sequences) {
      const auto it = std::lower_bound(mLaneOut.begin(), mLaneOut.end(), s, [](const LaneMessage& m, std::uint32_t v) {
        return m.sequence < v;
      });
      if (it != mLaneOut.end() && it->sequence == s) {
        mLaneOut.erase(it);
      }
    }
  }

  bool NetChannel::HasLaneRepeats() const noexcept
  {
    return std::any_of(mLaneOut.begin(), mLaneOut.end(), [](const LaneMessage& m) {
      return m.sent && m.repeatsLeft > 0;
    });
  }

  void NetChannel::WriteLane(
    ByteWriter& out,
    const std::size_t budget,
    const bool newOnly,
    std::vector<std::uint32_t>& carried
  )
  {
    const std::size_t start = out.Size();
    const auto fits = [&](const LaneMessage& m) {
      const std::size_t need = 1 + VarintSize(m.sequence) + VarintSize(m.bytes.size()) + m.bytes.size();
      return out.Size() - start + need <= budget;
    };
    const auto write = [&](const LaneMessage& m) {
      out.Byte(kChunkRedundant);
      out.Varint(m.sequence);
      out.Varint(m.bytes.size());
      out.Bytes(m.bytes.data(), m.bytes.size());
      carried.push_back(m.sequence);
    };
    const std::size_t fresh = carried.size();
    for (LaneMessage& m : mLaneOut) {
      if (m.sent) {
        continue;
      }
      if (!fits(m)) {
        break;
      }
      write(m);
      m.sent = true;
      ++mStats.redundantSent;
    }
    if (!newOnly) {
      const auto writtenNow = [&](const std::uint32_t s) {
        return std::find(carried.begin() + static_cast<std::ptrdiff_t>(fresh), carried.end(), s) != carried.end();
      };
      for (auto& entry : mLaneOut | std::views::reverse) {
        if (!entry.sent || entry.repeatsLeft == 0 || writtenNow(entry.sequence) || !fits(entry)) {
          continue;
        }
        write(entry);
        --entry.repeatsLeft;
        ++mStats.redundantRepeats;
      }
    }
    while (!mLaneOut.empty() && mLaneOut.front().sent && mLaneOut.front().repeatsLeft == 0) {
      mLaneOut.pop_front();
      ++mStats.redundantUnacked;
    }
  }

  bool NetChannel::TakeUnreliable(
    std::vector<std::uint8_t>& out
  )
  {
    if (mUnreliableIn.empty()) {
      return false;
    }
    out = std::move(mUnreliableIn.front());
    mUnreliableIn.pop_front();
    return true;
  }

  std::uint64_t NetChannel::SinceLastReceivedUs(
    const std::uint64_t nowUs
  ) const noexcept
  {
    const std::uint64_t since = mStats.datagramsReceived != 0 ? mLastReceivedUs : mStartUs;
    return nowUs > since ? nowUs - since : 0;
  }

  // --- Receiving ------------------------------------------------------------------------

  bool NetChannel::ParsePayload(
    const DatagramHeader& header,
    const std::uint8_t* const data,
    const std::size_t size,
    std::vector<ParsedChunk>& out,
    std::vector<AckBlock>& acks
  ) const
  {
    ByteReader in(data, size);
    while (in.Ok() && !in.AtEnd()) {
      ParsedChunk chunk;
      chunk.type = in.Byte();
      if (chunk.type == kChunkAcks) {
        const std::uint64_t count = in.Varint();
        if (count == 0 || count > kMaxAckBlocks || !acks.empty()) {
          return false;
        }
        for (std::uint64_t i = 0; i < count; ++i) {
          const std::uint64_t below = in.Varint();
          const std::uint8_t* const bits = in.Bytes(4);
          if (!in.Ok() || below == 0 || below >= header.ack) {
            return false;
          }
          acks.push_back(
            {static_cast<std::uint32_t>(header.ack - below),
             static_cast<std::uint32_t>(bits[0] | (bits[1] << 8) | (bits[2] << 16)) |
               (static_cast<std::uint32_t>(bits[3]) << 24)}
          );
        }
        continue;
      }
      if (chunk.type == kChunkReliable || chunk.type == kChunkRedundant) {
        chunk.offset = in.Varint(); // the lane sequence for a redundant message
        if (chunk.type == kChunkRedundant && (chunk.offset == 0 || chunk.offset > UINT32_MAX)) {
          return false;
        }
      } else if (chunk.type != kChunkUnreliable) {
        return false;
      }
      const std::uint64_t length = in.Varint();
      if (!in.Ok() || length > size || (chunk.type == kChunkReliable && length == 0)) {
        return false;
      }
      chunk.size = static_cast<std::size_t>(length);
      chunk.data = in.Bytes(chunk.size);
      out.push_back(chunk);
    }
    return in.Ok();
  }

  ReceiveResult NetChannel::Receive(
    const void* const data,
    const std::size_t size,
    const std::uint64_t nowUs
  )
  {
    mClockUs = nowUs;
    if (!mStarted) {
      mStarted = true;
      mStartUs = nowUs;
    }
    if (mState == ChannelState::TimedOut || mState == ChannelState::Failed) {
      return ReceiveResult::Closed;
    }

    const auto* const bytes = static_cast<const std::uint8_t*>(data);
    DatagramHeader header;
    if (!ReadHeader(bytes, size, header)) {
      ++mStats.malformedDropped;
      return ReceiveResult::Malformed;
    }

    // Authenticate before anything else looks at it, so forged datagrams change nothing.
    std::vector<std::uint8_t> plain;
    const std::uint8_t* payload = bytes + kHeaderSize;
    std::size_t payloadSize = size - kHeaderSize;
    const bool sealed = (header.flags & kFlagEncrypted) != 0;
    if (mKeys) {
      if (!sealed || size < kHeaderSize + kTagSize) {
        ++mStats.unauthenticatedDropped;
        return ReceiveResult::Unauthenticated;
      }
      payloadSize = size - kHeaderSize - kTagSize;
      plain.resize(payloadSize);
      if (!OpenDatagram(mKeys->receive, header.sequence, bytes, size, plain.data())) {
        ++mStats.unauthenticatedDropped;
        return ReceiveResult::Unauthenticated;
      }
      payload = plain.data();
    } else if (sealed) {
      ++mStats.unauthenticatedDropped;
      return ReceiveResult::Unauthenticated;
    }

    switch (mWindow.Check(header.sequence)) {
    case ReceiveWindow::Verdict::Duplicate:
      ++mStats.duplicatesDropped;
      return ReceiveResult::Duplicate;
    case ReceiveWindow::Verdict::TooOld:
      ++mStats.tooOldDropped;
      return ReceiveResult::TooOld;
    case ReceiveWindow::Verdict::New:
      break;
    }

    std::vector<ParsedChunk> chunks;
    std::vector<AckBlock> ackBlocks;
    if (header.ack >= mNextSequence || !ParsePayload(header, payload, payloadSize, chunks, ackBlocks)) {
      ++mStats.malformedDropped;
      return ReceiveResult::Malformed;
    }

    const std::uint32_t previousNewest = mWindow.Newest();
    mWindow.Accept(header.sequence);
    if (mReportFrom == 0 || header.sequence < mReportFrom) {
      mReportFrom = header.sequence;
    }
    if (header.sequence > previousNewest) {
      mStats.inboundMissing += header.sequence - previousNewest - 1;
      mNewestReceivedUs = nowUs;
    } else {
      ++mStats.inboundReordered;
      if (mStats.inboundMissing > 0) {
        --mStats.inboundMissing;
      }
    }
    // The path is back after a silence: resend what is in flight now rather than when its doubled timer runs out.
    const bool afterSilence = mConfig.resendAfterSilenceUs != 0 && mStats.datagramsReceived != 0 &&
      nowUs - mLastReceivedUs >= mConfig.resendAfterSilenceUs;
    mLastReceivedUs = nowUs;
    ++mStats.datagramsReceived;
    mStats.bytesReceived += size;
    if (mState == ChannelState::Connecting) {
      mState = ChannelState::Connected;
    }

    ProcessAcks(header, ackBlocks, nowUs);
    if (afterSilence) {
      ++mStats.silenceRecoveries;
      for (SentDatagram& sent : mSent) {
        if (!sent.acked && !sent.lost && sent.reliableBytes != 0) {
          Resolve(sent, false);
        }
      }
      mBackoff = 0;
      mStats.rtoBackoff = 0;
      DropSettled(nowUs);
    }

    for (const ParsedChunk& chunk : chunks) {
      if (chunk.type == kChunkReliable) {
        if (!mReceiver.OnFragment(chunk.offset, chunk.data, chunk.size)) {
          mState = ChannelState::Failed;
          return ReceiveResult::Malformed;
        }
      } else if (chunk.type == kChunkRedundant) {
        const auto sequence = static_cast<std::uint32_t>(chunk.offset);
        if (mLaneIn.Check(sequence) != ReceiveWindow::Verdict::New) {
          ++mStats.redundantDuplicates;
          continue;
        }
        mLaneIn.Accept(sequence);
        ++mStats.redundantReceived;
        if (mUnreliableIn.size() < mConfig.maxUnreliableQueued) {
          mUnreliableIn.emplace_back(chunk.data, chunk.data + chunk.size);
        } else {
          ++mStats.unreliableDropped;
        }
      } else if (mUnreliableIn.size() < mConfig.maxUnreliableQueued) {
        mUnreliableIn.emplace_back(chunk.data, chunk.data + chunk.size);
      } else {
        ++mStats.unreliableDropped;
      }
    }

    if ((header.flags & kFlagAckOnly) == 0) {
      if (!mAckPending) {
        mAckPending = true;
        mAckDueUs = nowUs + mConfig.ackDelayUs;
      }
      if (header.sequence != previousNewest + 1 || ++mUnanswered >= kAckAfterUnanswered) {
        mAckDueUs = nowUs; // a gap, a late one, or a run of them: tell the peer at once
      }
    }
    return ReceiveResult::Accepted;
  }

  void NetChannel::ProcessAcks(
    const DatagramHeader& header,
    const std::vector<AckBlock>& blocks,
    const std::uint64_t nowUs
  )
  {
    if (header.ack == 0) {
      return;
    }
    // The header: the newest and the 32 before it.
    bool acked = AckDown(header.ack, 1ull | (static_cast<std::uint64_t>(header.ackBits) << 1), 33, header, nowUs);
    for (const AckBlock& block : blocks) {
      acked = AckDown(block.top, block.bits, 32, header, nowUs) || acked;
    }
    mLargestAcked = std::max(mLargestAcked, header.ack);
    if (acked) {
      mBackoff = 0;
      mStats.rtoBackoff = 0;
      mLastProgressUs = nowUs;
    }
    DropSettled(nowUs);
  }

  void NetChannel::DropSettled(
    const std::uint64_t nowUs
  )
  {
    // A lost datagram stays while the peer could still ack it: within the ack chunk's reach
    // below the newest acked, and for a few retransmission timeouts.
    const std::uint64_t keepUs = 4 * Rto();
    while (!mSent.empty()) {
      const SentDatagram& front = mSent.front();
      const bool settled = front.acked ||
        (front.lost && (mLargestAcked - front.sequence > 33 + 32 * kMaxAckBlocks || nowUs - front.sentUs > keepUs));
      if (!settled) {
        break;
      }
      mSent.pop_front();
    }
  }

  bool NetChannel::AckDown(
    const std::uint32_t top,
    const std::uint64_t bits,
    const std::uint32_t span,
    const DatagramHeader& header,
    const std::uint64_t nowUs
  )
  {
    const std::uint32_t lowest = top >= span ? top - span + 1 : 1;
    auto it = std::lower_bound(mSent.begin(), mSent.end(), lowest, [](const SentDatagram& sent, std::uint32_t s) {
      return sent.sequence < s;
    });
    bool acked = false;
    for (; it != mSent.end() && it->sequence <= top; ++it) {
      if (it->acked || ((bits >> (top - it->sequence)) & 1u) == 0) {
        continue;
      }
      if (it->lost) {
        // Counted lost too early (reordering, a delayed ack): its bytes did arrive.
        it->acked = true;
        mSender.OnAcked(it->reliable);
        LaneAcked(it->redundant);
        ++mStats.spuriousLosses;
        mLossesSinceSpurious = 0;
        // Issue #529: still in the window, it leaves lossRecentConfirmed (lossRecent keeps it).
        if (mResolutions - it->lostAt <= mRecentCount) {
          const std::size_t slot = static_cast<std::size_t>(it->lostAt % kRecentWindow);
          if (mRecentOutcomes[slot] && !mRecentSpurious[slot]) {
            mRecentSpurious[slot] = true;
            ++mRecentSpuriousCount;
          }
        }
        --mStats.datagramsLost;
        ++mStats.datagramsAcked;
        if (it->lostByTime) {
          mStats.reorderTimeEighths = std::min(mStats.reorderTimeEighths + 1, kMaxReorderTimeEighths);
        } else if (it->lostBehind != 0) {
          mStats.reorderThreshold = std::clamp(it->lostBehind + 1, mStats.reorderThreshold, kMaxReorderThreshold);
        }
        acked = true;
        continue;
      }
      if (it->sequence == header.ack) {
        // RFC 9002 5.3: the peer's reported delay comes off, up to the most it may delay.
        const std::uint64_t latest = nowUs - it->sentUs;
        const std::uint64_t delay = std::min<std::uint64_t>(header.ackDelay * 100ull, mConfig.maxAckDelayUs);
        SampleRtt(latest, latest >= delay + 1000 ? latest - delay : latest);
      }
      Resolve(*it, true);
      acked = true;
    }
    return acked;
  }

  void NetChannel::WriteAckChunk(
    std::vector<std::uint8_t>& out
  ) const
  {
    // Blocks of 32 below the header's range, down to the lowest sequence received since the
    // last datagram out; blocks with nothing received are left out.
    const std::uint32_t newest = mWindow.Newest();
    if (mReportFrom == 0 || newest <= 33 || mReportFrom + 32 >= newest) {
      return;
    }
    std::vector<AckBlock> blocks;
    for (std::uint32_t top = newest - 33; blocks.size() < kMaxAckBlocks && top >= mReportFrom; top -= 32) {
      if (newest - top >= ReceiveWindow::kSize) {
        break;
      }
      if (const std::uint32_t bits = mWindow.BitsDownFrom(top); bits != 0) {
        blocks.push_back({top, bits});
      }
      if (top <= 32) {
        break;
      }
    }
    if (blocks.empty()) {
      return;
    }
    ByteWriter writer(out);
    writer.Byte(kChunkAcks);
    writer.Varint(blocks.size());
    for (const AckBlock& block : blocks) {
      writer.Varint(newest - block.top);
      for (int shift = 0; shift < 32; shift += 8) {
        writer.Byte(static_cast<std::uint8_t>(block.bits >> shift));
      }
    }
  }

  void NetChannel::UpdateRepeatLossLimit(
    const std::uint64_t nowUs
  )
  {
    // Issue #529 (reliableRepeatMaxLossRise): repeats whose own bytes overflow a queue on the way (a slow downlink's
    // router) raise the loss they answer. The base is the recent loss when they came on; it follows the loss down
    // quickly (3 s: a first reading from a few datagrams fades) and up slowly (30 s), so a link that loses more over
    // minutes moves it and a queue filling in seconds doesn't. Not at once down: loss in runs swings the share of 256
    // datagrams by some 5 points each way, and a base at its lows takes an ordinary high for a rise.
    constexpr std::size_t kTestDatagrams = 32;
    constexpr double kBaseDownUs = 3'000'000.0;
    constexpr double kBaseFollowUs = 30'000'000.0;
    const std::uint64_t sinceLastUs =
      mLossLimitPolledUs != 0 && nowUs > mLossLimitPolledUs ? nowUs - mLossLimitPolledUs : 0;
    mLossLimitPolledUs = nowUs;
    if (mConfig.reliableRepeatMaxLossRise <= 0.0) {
      return;
    }
    // The window's datagrams resolved at least two minimum round trips ago (250 ms at least), and of them the losses no
    // late acknowledgement cleared: a burst shuffled on the way (a game's first state, 130 KB at once) is counted half
    // lost within a round trip, before the late acknowledgements show it was not (in the tests they come within 100 ms
    // of the loss, all within 200). The minimum round trip, as a queue the repeats fill lengthens the smoothed one, and
    // a slow line's window of 256 datagrams spans only about a second.
    const std::uint64_t confirmUs = std::max<std::uint64_t>(250'000, 2 * mStats.rttMinUs);
    std::size_t aged = 0;
    std::size_t confirmed = 0;
    for (std::size_t i = 0; i < mRecentCount; ++i) {
      if (nowUs - std::min(nowUs, mRecentResolvedUs[i]) < confirmUs) {
        continue;
      }
      ++aged;
      if (mRecentOutcomes[i] && !mRecentSpurious[i]) {
        ++confirmed;
      }
    }
    mStats.lossRecentConfirmed = static_cast<double>(confirmed) / static_cast<double>(std::max<std::size_t>(aged, 1));
    const std::uint64_t resolved = mStats.datagramsAcked + mStats.datagramsLost;
    if (!mStats.reliableRepeatsActive) {
      // Stopped: 5 s on (a queue they filled has drained), once a window's worth of datagrams sent since is resolved,
      // see whether the loss came down without them. Still well above the base and not a whole margin below the loss
      // at the stop: it is the link's own (loss in runs, a link that got worse), so the repeats come back now, the
      // stop not counted towards the doubling, and take their base from that loss. A queue they overflowed drops
      // from tens of points back to what the views alone lose.
      constexpr std::uint64_t kSettleUs = 5'000'000;
      if (mStopChecked || nowUs >= mRepeatsStoppedUntilUs) {
        return;
      }
      if (mResolvedAtSettle == 0) {
        if (nowUs - mStoppedAtUs >= kSettleUs) {
          mResolvedAtSettle = resolved;
        }
        return;
      }
      if (resolved - mResolvedAtSettle < kRecentWindow) {
        return;
      }
      mStopChecked = true;
      const double rise = mConfig.reliableRepeatMaxLossRise;
      if (mStats.lossRecentConfirmed > mLossBase + rise / 2.0 && mStats.lossRecentConfirmed > mLossAtStop - rise) {
        mRepeatsStoppedUntilUs = nowUs;
        mRepeatsStopUs = mStopUsBefore;
        ++mStats.reliableRepeatLossResumes;
      }
      return;
    }
    if (!mLossBaseSet) {
      // Taken when they come on, over the whole window as it stands (late-shown losses left out): the loss without
      // them. Taken from the waited part alone it came too late on a slow line, its queue already full.
      mLossBase = static_cast<double>(mRecentLost - mRecentSpuriousCount) /
        static_cast<double>(std::max<std::size_t>(mRecentCount, 1));
      mLossBaseSet = true;
      return;
    }
    if (aged < kTestDatagrams) {
      return;
    }
    const double followUs = mStats.lossRecentConfirmed < mLossBase ? kBaseDownUs : kBaseFollowUs;
    mLossBase += std::min(1.0, static_cast<double>(sinceLastUs) / followUs) * (mStats.lossRecentConfirmed - mLossBase);
    if (mStats.lossRecentConfirmed <= mLossBase + mConfig.reliableRepeatMaxLossRise) {
      return;
    }
    // Off for reliableRepeatStopUs, twice as long after each stop that came within reliableRepeatStopMaxUs of the
    // repeats coming back (a queue they fill again), up to reliableRepeatStopMaxUs; a stop after a long clean run
    // (an outage, a burst) starts over at the shortest.
    const bool again = mRepeatsStopUs != 0 && nowUs - mRepeatsOnSinceUs < mConfig.reliableRepeatStopMaxUs;
    mStopUsBefore = mRepeatsStopUs;
    mRepeatsStopUs =
      again ? std::min(mRepeatsStopUs * 2, mConfig.reliableRepeatStopMaxUs) : mConfig.reliableRepeatStopUs;
    mRepeatsStoppedUntilUs = nowUs + mRepeatsStopUs;
    mStoppedAtUs = nowUs;
    mResolvedAtSettle = 0;
    mLossAtStop = mStats.lossRecentConfirmed;
    mStopChecked = false;
    ++mStats.reliableRepeatLossStops;
  }

  void NetChannel::SampleRtt(
    const std::uint64_t latestUs,
    const std::uint64_t adjustedUs
  )
  {
    // RFC 6298 2.2 and 2.3.
    if (mStats.rttSamples == 0) {
      mStats.rttMinUs = latestUs;
      mStats.rttSmoothedUs = adjustedUs;
      mStats.rttVarUs = adjustedUs / 2;
    } else {
      mStats.rttMinUs = std::min(mStats.rttMinUs, latestUs);
      const std::uint64_t error =
        mStats.rttSmoothedUs > adjustedUs ? mStats.rttSmoothedUs - adjustedUs : adjustedUs - mStats.rttSmoothedUs;
      mStats.rttVarUs = (3 * mStats.rttVarUs + error) / 4;
      mStats.rttSmoothedUs = (7 * mStats.rttSmoothedUs + adjustedUs) / 8;
    }
    mStats.rttLatestUs = adjustedUs;
    ++mStats.rttSamples;
    mStats.rtoUs = Rto();
    if (mConfig.congestionControl && mConfig.congestionDelayTargetUs != 0) {
      mBasePeriodMinUs = mBasePeriodMinUs == 0 ? adjustedUs : std::min(mBasePeriodMinUs, adjustedUs);
      mDrainMinUs = mDrainMinUs == 0 ? adjustedUs : std::min(mDrainMinUs, adjustedUs);
      mStats.rttBaseUs = mStats.rttBaseUs == 0 ? adjustedUs : std::min(mStats.rttBaseUs, adjustedUs);
    }
  }

  std::uint64_t NetChannel::QueueTargetUs() const noexcept
  {
    return std::max(mConfig.congestionDelayTargetUs, mStats.rttBaseUs / 2);
  }

  bool NetChannel::QueueFull() const noexcept
  {
    return mConfig.congestionControl && mConfig.congestionDelayTargetUs != 0 && mStats.rttBaseUs != 0 &&
      mStats.rttSmoothedUs >= mStats.rttBaseUs + QueueTargetUs();
  }

  void NetChannel::UpdateRttBase(
    const std::uint64_t nowUs
  )
  {
    constexpr std::uint64_t kBasePeriodUs = 10'000'000;
    constexpr std::uint64_t kDrainLeastUs = 200'000;
    if (mDrainUntilUs != 0) {
      if (nowUs < mDrainUntilUs) {
        return;
      }
      // The drain's least sample is the base now: the path's own round trip, also after it changed.
      mDrainUntilUs = 0;
      if (mDrainMinUs != 0) {
        mStats.rttBaseUs = mDrainMinUs;
      }
      mBasePeriodStartUs = nowUs;
      mBasePeriodMinUs = 0;
      return;
    }
    if (mBasePeriodStartUs == 0) {
      mBasePeriodStartUs = nowUs;
      return;
    }
    if (nowUs - mBasePeriodStartUs < kBasePeriodUs || mStats.rttBaseUs == 0) {
      return;
    }
    if (mBasePeriodMinUs != 0 && mBasePeriodMinUs <= mStats.rttBaseUs + QueueTargetUs()) {
      // A round trip near the base this period: the queue drained by itself; the base follows that period's least.
      mStats.rttBaseUs = mBasePeriodMinUs;
      mBasePeriodStartUs = nowUs;
      mBasePeriodMinUs = 0;
      return;
    }
    mDrainUntilUs = nowUs + std::max(kDrainLeastUs, 2 * mStats.rttSmoothedUs);
    mDrainMinUs = 0;
    ++mStats.congestionDrains;
  }

  std::uint64_t NetChannel::Rto() const noexcept
  {
    const std::uint64_t rto =
      mStats.rttSmoothedUs + std::max<std::uint64_t>(4 * mStats.rttVarUs, 1000) + mConfig.maxAckDelayUs;
    return std::clamp(rto, mConfig.minRtoUs, mConfig.maxRtoUs);
  }

  void NetChannel::DetectLoss(
    const std::uint64_t nowUs
  )
  {
    const std::uint64_t rto = std::min(mConfig.maxRtoUs, Rto() << mBackoff);
    const std::uint64_t reorderDelay =
      std::max<std::uint64_t>(mStats.reorderTimeEighths * std::max(mStats.rttSmoothedUs, mStats.rttLatestUs) / 8, 1000);
    bool timedOut = false;
    for (SentDatagram& sent : mSent) {
      if (sent.acked || sent.lost) {
        continue;
      }
      const std::uint64_t age = nowUs - sent.sentUs;
      // Issue #529 (ChannelConfig::timeoutFromProgress): the timeout restarts while acknowledgements bring progress.
      const std::uint64_t timerAge =
        mConfig.timeoutFromProgress && mLastProgressUs > sent.sentUs ? nowUs - mLastProgressUs : age;
      const bool behindAcked = sent.sequence < mLargestAcked;
      const std::uint32_t behind = behindAcked ? mLargestAcked - sent.sequence : 0;
      if (behindAcked && behind >= mStats.reorderThreshold) {
        sent.lostBehind = behind;
        Resolve(sent, false);
      } else if (behindAcked && age >= reorderDelay) {
        sent.lostByTime = true;
        Resolve(sent, false);
      } else if (timerAge >= rto && !(timedOut && mConfig.timeoutFromProgress)) {
        // With timeoutFromProgress one timeout counts only the oldest datagram lost, as TCP resends one segment and
        // doubles its timer (RFC 6298 5.4-5.5): the rest wait for the doubled timeout or for the acks to move.
        sent.lostByTimeout = true;
        Resolve(sent, false);
        timedOut = true;
      }
    }
    if (timedOut) {
      ++mStats.rtoTimeouts;
      if (mBackoff < kMaxBackoff) {
        ++mBackoff;
      }
      mStats.rtoBackoff = mBackoff;
    }
    DropSettled(nowUs);
  }

  // --- Sending --------------------------------------------------------------------------

  void NetChannel::Poll(
    const std::uint64_t nowUs,
    std::vector<std::vector<std::uint8_t>>& out
  )
  {
    mClockUs = nowUs;
    if (!mStarted) {
      mStarted = true;
      mStartUs = nowUs;
    }
    if (mState == ChannelState::TimedOut || mState == ChannelState::Failed) {
      return;
    }
    if (SinceLastReceivedUs(nowUs) >= mConfig.timeoutUs) {
      mState = ChannelState::TimedOut;
      return;
    }

    DetectLoss(nowUs);
    mSender.SetNow(nowUs);
    if (mConfig.congestionControl && mConfig.congestionDelayTargetUs != 0) {
      UpdateRttBase(nowUs);
    }
    if (mConfig.reliableRepeats > 0 && mConfig.reliableRepeatHoldUs != 0) {
      // Repeats while losing: on for the hold after the start and after each loss, off on a clean link.
      if (mRepeatsUntilUs == 0 || mStats.datagramsLost != mLostSeen) {
        mRepeatsUntilUs = nowUs + mConfig.reliableRepeatHoldUs;
        mLostSeen = mStats.datagramsLost;
      }
      UpdateRepeatLossLimit(nowUs);
      const bool active = nowUs < mRepeatsUntilUs && mStats.lossRecent >= mConfig.reliableRepeatMinLoss &&
        nowUs >= mRepeatsStoppedUntilUs && !QueueFull();
      if (active != mStats.reliableRepeatsActive) {
        mSender.SetRepeatsActive(active);
        if (active) {
          mRepeatsOnSinceUs = nowUs;
          mLossBaseSet = false; // reliableRepeatMaxLossRise takes its base again (lossRecentConfirmed)
        }
      }
      mStats.reliableRepeatsActive = active;
    } else {
      mStats.reliableRepeatsActive = mConfig.reliableRepeats > 0;
    }

    const std::size_t budget = PayloadBudget();
    std::vector<std::uint8_t> payload;
    std::size_t produced = 0;
    while (produced < mConfig.maxDatagramsPerPoll && mState != ChannelState::Failed) {
      if (mConfig.congestionControl) {
        // Plan WP10.7: new reliable bytes only while what is in flight (sent, neither acked nor counted lost) is under
        // the window. Bytes acked past a hole are out of flight even though the acked prefix hasn't moved, so one loss
        // doesn't stall the stream until its resend arrives. Set before HasPending is asked.
        const auto window = mDrainUntilUs != 0
          ? static_cast<std::uint64_t>(mConfig.minWindowDatagrams) * mConfig.maxDatagramSize
          : static_cast<std::uint64_t>(mCongestionBytes);
        const std::uint64_t room = window > mOutstanding ? window - mOutstanding : 0u;
        mSender.SetWindow(mSender.InFlight() + room);
        if (mConfig.congestionDelayTargetUs != 0) {
          mSender.SetRoom(room); // resends count against the window too, so a burst of losses isn't sent at once
        }
      }
      const bool laneNew = std::any_of(mLaneOut.begin(), mLaneOut.end(), [](const LaneMessage& m) {
        return !m.sent;
      });
      const bool fresh = laneNew || !mUnreliableOut.empty() || mSender.HasPending();
      const bool repeatDue = (HasLaneRepeats() && nowUs - mLastLaneRepeatUs >= mConfig.redundantRepeatUs) ||
        mSender.RepeatDue(nowUs) || (mConfig.timeoutCopyUs != 0 && !QueueFull() && mSender.CopyDue(nowUs));
      if (!fresh && !(repeatDue && produced == 0)) {
        break;
      }
      payload.clear();
      WriteAckChunk(payload);
      const std::size_t dataStart = payload.size();
      ByteWriter writer(payload);
      // Issue #240: the redundant lane first; repeats of unacked messages ride
      // along with new data, or go alone once the repeat interval has passed.
      std::vector<std::uint32_t> lane;
      const std::uint64_t repeatsBefore = mStats.redundantRepeats;
      WriteLane(writer, budget, false, lane);
      if (mStats.redundantRepeats != repeatsBefore) {
        mLastLaneRepeatUs = nowUs;
      }
      while (!mUnreliableOut.empty()) {
        const std::vector<std::uint8_t>& message = mUnreliableOut.front();
        if (1 + VarintSize(message.size()) + message.size() > budget - writer.Size()) {
          if (writer.Size() == dataStart) {
            // Queued before SetKeys took the tag's 16 bytes: it fits no datagram now.
            mUnreliableOut.pop_front();
            ++mStats.unreliableDropped;
            continue;
          }
          break;
        }
        writer.Byte(kChunkUnreliable);
        writer.Varint(message.size());
        writer.Bytes(message.data(), message.size());
        mUnreliableOut.pop_front();
      }
      std::vector<StreamRange> reliable;
      if (budget > writer.Size()) {
        mSender.Write(writer, budget - writer.Size(), reliable);
      }
      // Repeats of reliable ranges still unacked ride in the room left, or go alone once the repeat interval passed.
      if (mConfig.reliableRepeats > 0 && budget > writer.Size()) {
        const std::uint64_t repeatedBefore = mSender.BytesRepeated();
        mSender.WriteRepeats(writer, budget - writer.Size(), reliable, nowUs);
        if (mSender.BytesRepeated() != repeatedBefore) {
          mLastLaneRepeatUs = nowUs;
        }
      }
      // Issue #529: timeout copies due now ride in the room left too.
      if (mConfig.timeoutCopyUs != 0 && !QueueFull() && budget > writer.Size()) {
        mSender.WriteCopies(writer, budget - writer.Size(), reliable, nowUs);
      }
      if (payload.size() == dataStart) {
        break;
      }
      if (!reliable.empty()) {
        ++mStats.reliableDatagramsSent;
      } else if (lane.empty() && writer.Size() > dataStart) {
        ++mStats.unreliableOnlySent;
      }
      Emit(0, payload, std::move(reliable), std::move(lane), nowUs, out);
      ++produced;
      if (!fresh) {
        break; // one repeat-only datagram per interval
      }
    }

    if (produced == 0 && mState != ChannelState::Failed) {
      payload.clear();
      WriteAckChunk(payload);
      if (mAckPending && nowUs >= mAckDueUs) {
        Emit(kFlagAckOnly, payload, {}, {}, nowUs, out);
        ++mStats.ackOnlySent;
      } else if (!mSentAny || nowUs - mLastElicitingSentUs >= mConfig.keepaliveIntervalUs) {
        Emit(0, payload, {}, {}, nowUs, out);
        ++mStats.keepalivesSent;
      }
    }
    mStats.reliableBytesResent = mSender.BytesResent();
    mStats.reliableBytesRepeated = mSender.BytesRepeated();
    mStats.reliableBytesCopied = mSender.BytesCopied();
  }

  void NetChannel::Emit(
    const std::uint8_t flags,
    const std::vector<std::uint8_t>& payload,
    std::vector<StreamRange>&& reliable,
    std::vector<std::uint32_t>&& redundant,
    const std::uint64_t nowUs,
    std::vector<std::vector<std::uint8_t>>& out
  )
  {
    if (mNextSequence == UINT32_MAX) {
      mState = ChannelState::Failed;
      return;
    }
    DatagramHeader header;
    header.flags = static_cast<std::uint8_t>(flags | (mKeys ? kFlagEncrypted : 0));
    header.sequence = mNextSequence++;
    header.ack = mWindow.Newest();
    header.ackBits = mWindow.AckBits();
    if (header.ack != 0) {
      header.ackDelay = static_cast<std::uint16_t>(std::min<std::uint64_t>((nowUs - mNewestReceivedUs) / 100, 0xFFFF));
    }

    std::vector<std::uint8_t> datagram(kHeaderSize + payload.size() + (mKeys ? kTagSize : 0));
    WriteHeader(header, datagram.data());
    if (!payload.empty()) {
      std::memcpy(datagram.data() + kHeaderSize, payload.data(), payload.size());
    }
    if (mKeys) {
      SealDatagram(mKeys->send, header.sequence, datagram.data(), payload.size());
    }

    ++mStats.datagramsSent;
    mStats.bytesSent += datagram.size();
    mAckPending = false;
    mUnanswered = 0;
    mReportFrom = 0;
    if ((flags & kFlagAckOnly) == 0) {
      mSentAny = true;
      mLastElicitingSentUs = nowUs;
      SentDatagram& sent = mSent.emplace_back();
      sent.sequence = header.sequence;
      sent.sentUs = nowUs;
      for (const StreamRange& range : reliable) {
        sent.reliableBytes += range.end - range.begin;
      }
      mOutstanding += sent.reliableBytes;
      sent.reliable = std::move(reliable);
      sent.redundant = std::move(redundant);
    }
    out.push_back(std::move(datagram));
  }

  void NetChannel::Resolve(
    SentDatagram& sent,
    const bool acked
  )
  {
    mOutstanding -= std::min(mOutstanding, sent.reliableBytes); // plan WP10.7: out of flight either way
    if (acked) {
      sent.acked = true;
      mSender.OnAcked(sent.reliable);
      LaneAcked(sent.redundant);
      ++mStats.datagramsAcked;
    } else {
      sent.lost = true;
      mSender.OnLost(sent.reliable, sent.lostByTimeout);
      ++mStats.datagramsLost;
      // Issue #529: enough losses with none spurious: the path doesn't reorder that much (any more).
      if (mConfig.reorderPersist != 0 && ++mLossesSinceSpurious >= mConfig.reorderPersist) {
        mLossesSinceSpurious = 0;
        if (mStats.reorderThreshold != mConfig.lossThreshold || mStats.reorderTimeEighths != kReorderTimeEighths) {
          mStats.reorderThreshold = mConfig.lossThreshold;
          mStats.reorderTimeEighths = kReorderTimeEighths;
          ++mStats.reorderResets;
        }
      }
    }
    if (mConfig.congestionControl) {
      // Plan WP10.7: AIMD on the reliable bytes (RFC 5681). Grow by what was acked: the whole of it below the
      // slow-start threshold (doubling each RTT), about a datagram an RTT above it; halve on a loss, once for whatever
      // was sent before the cut (a burst lost to one overflowing buffer is one congestion event).
      const double datagram = static_cast<double>(mConfig.maxDatagramSize);
      const double floor = static_cast<double>(mConfig.minWindowDatagrams) * datagram;
      const double ceiling = static_cast<double>(mConfig.maxReliableInFlight);
      // congestionDelayTargetUs: the queue on the path decides growth and how much a loss costs.
      const bool delayBound = mConfig.congestionDelayTargetUs != 0 && mStats.rttBaseUs != 0;
      const std::uint64_t queueUs =
        delayBound && mStats.rttSmoothedUs > mStats.rttBaseUs ? mStats.rttSmoothedUs - mStats.rttBaseUs : 0;
      const std::uint64_t targetUs = delayBound ? QueueTargetUs() : 0;
      if (acked) {
        double bytes = 0.0;
        for (const StreamRange& range : sent.reliable) {
          bytes += static_cast<double>(range.end - range.begin);
        }
        // With the delay bound the window grows only while it was filled, so an idle stream doesn't save up a burst.
        const bool filled = static_cast<double>(mOutstanding) + bytes >= mCongestionBytes / 2.0;
        if (!delayBound) {
          mCongestionBytes += mCongestionBytes < mSlowStartEnd ? bytes : datagram * bytes / mCongestionBytes;
        } else if (queueUs < targetUs) {
          mCongestionBytes += filled ? bytes : 0.0;
        } else if (queueUs < 2 * targetUs) {
          mCongestionBytes += filled ? datagram * bytes / mCongestionBytes : 0.0;
        } else if (queueUs > 3 * targetUs && sent.sentUs > mLastCutUs) {
          // To the share of the round trip that would leave twice the target: (base + 2 target) / smoothed.
          const double share = static_cast<double>(mStats.rttBaseUs + 2 * targetUs) /
            static_cast<double>(std::max<std::uint64_t>(mStats.rttSmoothedUs, 1));
          mCongestionBytes *= std::clamp(share, 0.5, 0.95);
          mLastCutUs = mLastElicitingSentUs;
          ++mStats.congestionDelayCuts;
        }
      } else if (sent.sentUs > mLastCutUs) {
        const double keep = delayBound && queueUs < 2 * targetUs ? 0.85 : 0.5;
        mSlowStartEnd = std::max(mCongestionBytes * keep, floor);
        mCongestionBytes = mSlowStartEnd;
        mLastCutUs = mLastElicitingSentUs;
        ++mStats.congestionCuts;
      }
      mCongestionBytes = std::clamp(mCongestionBytes, floor, ceiling);
      mStats.congestionWindow = static_cast<std::uint64_t>(mCongestionBytes);
    }

    if (mRecentCount == kRecentWindow) {
      if (mRecentOutcomes[mRecentNext]) {
        --mRecentLost;
      }
      if (mRecentSpurious[mRecentNext]) {
        mRecentSpurious[mRecentNext] = false;
        --mRecentSpuriousCount;
      }
    } else {
      ++mRecentCount;
    }
    mRecentOutcomes[mRecentNext] = !acked;
    mRecentResolvedUs[mRecentNext] = mClockUs;
    if (!acked) {
      ++mRecentLost;
      sent.lostAt = mResolutions; // its slot is mResolutions % kRecentWindow == mRecentNext
    }
    mRecentNext = (mRecentNext + 1) % kRecentWindow;
    ++mResolutions;
    mStats.lossRecent = static_cast<double>(mRecentLost) / static_cast<double>(mRecentCount);
    mStats.reliableBytesResent = mSender.BytesResent();
    mStats.reliableBytesRepeated = mSender.BytesRepeated();
    mStats.reliableBytesCopied = mSender.BytesCopied();
  }
} // namespace scfa::remote::net
