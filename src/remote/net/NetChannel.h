// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

#include "remote/net/Datagram.h"
#include "remote/net/DatagramCipher.h"
#include "remote/net/ReliableStream.h"

// Added in our engine implementation, net channel (plan §7.1, D1; WP10.2, WP10.3, WP10.6,
// WP10.8): one end of a link to one peer. It does no I/O and reads no clock: the owner hands
// it each datagram that arrives with the time, calls Poll() with the time to collect the
// datagrams to send, and moves them over whatever carries them (a UDP socket for the server,
// the game's link for peers). Every time is in microseconds on one monotonic clock of the
// owner's choosing.
//
// What goes over it:
//   - reliable messages, in order, of any size up to ChannelConfig::maxMessageSize
//     (ReliableStream.h);
//   - unreliable messages: one datagram each, delivered at most once, never resent:
//       [2] chunk type 2, varint length, the bytes
//
// Redundant messages (issue #240): unreliable messages that ride again in the
// next datagrams until one carrying them is acked, at most `redundancy` more
// times each, so one lost datagram costs no wait:
//       [4] chunk type 4, varint lane sequence (1, 2, ...), varint length, the bytes
// The receiver hands each lane sequence out once (TakeUnreliable) and drops
// repeats. With nothing new to send, Poll repeats unacked ones at most every
// redundantRepeatUs.
//
// Acks: the header acks the newest datagram and the 32 before it. When more than that
// arrived since the last datagram out (a burst), an ack chunk covers the rest, up to 16
// blocks of 32 below the header's range:
//       [3] chunk type 3, varint block count, per block: varint (header ack - block top),
//           4 bytes of bits, bit i set when sequence (block top - i) was received
// An ack goes out at once after a gap, a late arrival or 4 unanswered datagrams.
//
// What it keeps (WP10.8): an ack-only datagram goes out within ackDelayUs of an arrival
// when nothing else does; a keepalive goes out when nothing was sent for
// keepaliveIntervalUs (ack-only datagrams do not count), so an idle link keeps measuring its
// RTT; RTT and its variation are smoothed as RFC 6298 does, from the newest acked datagram
// less the delay the peer reports, and the retransmission timeout adds maxAckDelayUs;
// a datagram counts as lost once one sent lossThreshold later is acked, or once it is older
// than 9/8 RTT behind an acked one, or older than the retransmission timeout; a late ack
// takes a loss back, and raises the reordering allowance (the count to what was seen, the
// time by 1/8 RTT, to 2 RTT) so a path that reorders stops causing resends; and the
// channel times out when nothing arrives for timeoutUs, which the server's disconnect
// handling (WP3.5) reads from State().

namespace scfa::remote::net
{
  struct ChannelConfig
  {
    std::size_t maxDatagramSize = kMaxDatagramSize;
    /**
     * Reliable bytes sent past the peer's acked prefix at most.
     */
    std::size_t maxReliableInFlight = 256 * 1024;
    /**
     * Out-of-order reliable bytes the receiver holds at most; later ones come back.
     */
    std::size_t receiveWindow = 1024 * 1024;
    std::size_t maxMessageSize = 16 * 1024 * 1024;
    /**
     * Unreliable messages waiting either way at most; past it they are dropped.
     */
    std::size_t maxUnreliableQueued = 1024;
    std::size_t maxDatagramsPerPoll = 64;
    /**
     * The first sequence number sent (1 in use; tests start near the end).
     */
    std::uint32_t firstSequence = 1;
    /**
     * SendRedundant: how many later datagrams repeat each message (0: none).
     */
    std::uint32_t redundancy = 2;
    /**
     * With nothing new to send, unacked redundant messages (and reliable repeats) go again this often.
     */
    std::uint64_t redundantRepeatUs = 30'000;
    /**
     * SendReliable: how many times each newly sent range goes again while it is unacked, redundantRepeatUs after it
     * was sent, then twice that later, four times and so on (0: none, the stream relies on loss detection alone).
     */
    std::uint32_t reliableRepeats = 0;
    /**
     * Reliable repeats only while at most this many reliable bytes are in flight (a beat is tens of bytes).
     */
    std::uint64_t reliableRepeatMaxInFlight = 4096;
    /**
     * Reliable repeats only for this long after the channel starts and after each datagram counted lost, so a clean
     * link sends no copies and a lossy one repeats while it loses. 0: always.
     */
    std::uint64_t reliableRepeatHoldUs = 0;
    /**
     * Issue #529: with a hold, repeats also only while the share of the last 256 datagrams counted lost
     * (`ChannelStats::lossRecent`) is at least this, so a link that loses one datagram now and then sends no copies.
     * 0: any loss starts the hold.
     */
    double reliableRepeatMinLoss = 0.0;
    /**
     * Issue #529: with a hold, repeats stop when the share of the last 256 datagrams lost, over those resolved two
     * minimum round trips ago and not shown late since (`ChannelStats::lossRecentConfirmed`), rose more than this above
     * its level while they were on (taken when they came on, then following the loss down over about 3 s and up over
     * about 30 s), and stay off for reliableRepeatStopUs, unless, over 256 datagrams sent from 5 s after the stop, the
     * loss stays more than half this above that level and less than this below the loss
     * at the stop (the link's own loss: they come back at once). Then their own bytes overflow a queue on the way, as a
     * slow downlink's router drops what it can't carry, and they make the loss they answer. On a link that loses at
     * random the share stays where it was (bench, the worst network early in a game: 4.1 % of the server's datagrams
     * lost without repeats, 4.5 % with them); a full queue moves it from 4-7.5 % to 45-71 %. 0: no such limit.
     */
    double reliableRepeatMaxLossRise = 0.0;
    /**
     * Issue #529: how long repeats stay off once reliableRepeatMaxLossRise stopped them, and the longest: each stop
     * that comes within reliableRepeatStopMaxUs of the repeats coming back doubles the time, up to that.
     */
    std::uint64_t reliableRepeatStopUs = 60'000'000;
    std::uint64_t reliableRepeatStopMaxUs = 960'000'000;
    /**
     * A datagram after this long without one means the path is back (an outage, a route change): whatever is in
     * flight is resent at once and the timeout backoff starts over, instead of waiting out a timer that doubled
     * through the outage. 0: off.
     */
    std::uint64_t resendAfterSilenceUs = 0;
    std::uint64_t ackDelayUs = 10'000;
    /**
     * The most ack delay a peer's report may take off an RTT sample; added to the RTO.
     */
    std::uint64_t maxAckDelayUs = 25'000;
    std::uint64_t keepaliveIntervalUs = 250'000;
    std::uint64_t timeoutUs = 10'000'000;
    std::uint32_t lossThreshold = 3;
    /**
     * Issue #529: after this many datagrams counted lost with none of them found spurious since, the reordering
     * allowance (which each spurious loss raises) goes back to its start. Without it one reordered burst (a
     * game's first whole view through a jittery path) raised it to its most for good, and every later loss
     * waited for the time rule or the timeout. 0: it only grows.
     */
    std::uint32_t reorderPersist = 16;
    /**
     * Issue #529: reliable bytes resent after a resend timeout go once more this long after the resend unless acked by
     * then (ReliableSender::SetTimeoutCopy). In a run of losses the resend is often lost too, and without a copy the
     * next try waits for the doubled timeout. 0: no copies.
     */
    std::uint64_t timeoutCopyUs = 0;
    std::uint64_t initialRttUs = 100'000;
    std::uint64_t minRtoUs = 50'000;
    std::uint64_t maxRtoUs = 2'000'000;
    /**
     * Issue #529: run a datagram's resend timeout from the later of its send and the last acknowledgement that acked
     * something new, as TCP restarts its retransmission timer on progress (RFC 6298 5.3). Without it the timeout runs
     * from each datagram's own send, so on a slow uplink the datagrams queued behind others that keep being acked are
     * counted lost one timeout after they were handed over, sent again behind themselves, and forgotten before their
     * late acknowledgement (a 44,891-byte order on 256 kbit/s: 328 counted lost where the link lost 7). And a timeout
     * counts only the oldest datagram lost, as TCP resends one segment and doubles its timer (RFC 6298 5.4-5.5); the
     * others are found by the acknowledgements that follow or by the doubled timeout. Off by default.
     */
    bool timeoutFromProgress = false;
    /**
     * Plan WP10.7: keep a congestion window on the reliable stream (AIMD as TCP Reno, RFC 5681): it starts at
     * initialWindowDatagrams, grows by the bytes acked until the first loss and by about a datagram an RTT after,
     * halves on a loss (once for whatever was sent before the cut), never under minWindowDatagrams or over
     * maxReliableInFlight. Off by default: the lockstep game links keep their behaviour; the server's player channels
     * turn it on.
     */
    bool congestionControl = false;
    std::uint32_t initialWindowDatagrams = 16;
    std::uint32_t minWindowDatagrams = 4;
    /**
     * With congestionControl: the queue the window lets build on the path, in us, measured as the smoothed round trip
     * over its base (the least of the last 10 s, rttBaseUs); the target is this or half the base, whichever is more.
     * The window grows only while it was filled: by what was acked (doubling a round trip) under the target, by about
     * a datagram a round trip up to twice it, not past that; past three times the target it shrinks once a round trip
     * to what would bring the queue back to twice the target (at most by half), and a loss under twice the target
     * (radio, not a full queue) costs 15 % instead of half. When no round trip of 10 s came near the base, the window
     * holds at its least for 200 ms or two round trips so the queue drains and the base is measured again. A slow line
     * keeps a short queue for everything else on it, and random loss doesn't starve the stream as Reno's halving
     * does. While the queue is at or past the target the reliable repeats and timeout copies wait: the line is full,
     * and their bytes would take its room from the stream. 0: Reno.
     */
    std::uint64_t congestionDelayTargetUs = 0;
  };

  enum class ChannelState
  {
    /**
     * Nothing received yet.
     */
    Connecting,
    Connected,
    /**
     * Nothing arrived for timeoutUs.
     */
    TimedOut,
    /**
     * The peer broke the protocol, or the sequence ran out.
     */
    Failed,
  };

  enum class ReceiveResult
  {
    Accepted,
    /**
     * Seen before: a duplicate on the path or a replay.
     */
    Duplicate,
    /**
     * Behind the receive window.
     */
    TooOld,
    Malformed,
    /**
     * Keys are set and the tag does not match, or the datagram is not sealed.
     */
    Unauthenticated,
    /**
     * The channel has timed out or failed.
     */
    Closed,
  };

  /**
   * A path's round trip as its answers gave it.
   */
  struct SRoundTrip
  {
    std::uint64_t smoothedUs = 0;
    std::uint64_t lowestUs = 0; // the path with empty queues
  };

  struct ChannelStats
  {
    std::uint64_t datagramsSent = 0;
    std::uint64_t bytesSent = 0;
    std::uint64_t ackOnlySent = 0;
    std::uint64_t keepalivesSent = 0;
    /**
     * Issue #529: datagrams carrying reliable stream bytes (new, resent, repeated or copied), and those carrying
     * only unreliable messages. With ackOnlySent and keepalivesSent they say what a link's datagrams are.
     */
    std::uint64_t reliableDatagramsSent = 0;
    std::uint64_t unreliableOnlySent = 0;
    std::uint64_t datagramsReceived = 0;
    std::uint64_t bytesReceived = 0;
    std::uint64_t duplicatesDropped = 0;
    std::uint64_t tooOldDropped = 0;
    std::uint64_t malformedDropped = 0;
    std::uint64_t unauthenticatedDropped = 0;
    std::uint64_t unreliableDropped = 0;

    /**
     * Ack-eliciting datagrams the peer acked, and those counted lost.
     */
    std::uint64_t datagramsAcked = 0;
    std::uint64_t datagramsLost = 0;
    /**
     * Counted lost, then acked after all: moved from datagramsLost to datagramsAcked.
     */
    std::uint64_t spuriousLosses = 0;
    /**
     * The reordering allowance now: datagrams, and eighths of an RTT.
     */
    std::uint32_t reorderThreshold = 0;
    std::uint32_t reorderTimeEighths = 9;
    /**
     * Issue #529: times the allowance went back to its start (`ChannelConfig::reorderPersist`).
     */
    std::uint64_t reorderResets = 0;

    /**
     * Redundant lane: messages sent, repeats sent, messages that ran out of
     * repeats before an ack, and on the receiving side repeats dropped.
     */
    std::uint64_t redundantSent = 0;
    std::uint64_t redundantRepeats = 0;
    std::uint64_t redundantUnacked = 0;
    std::uint64_t redundantReceived = 0;
    std::uint64_t redundantDuplicates = 0;
    std::uint64_t reliableBytesResent = 0;
    /**
     * Reliable bytes sent again as repeats (ChannelConfig::reliableRepeats).
     */
    std::uint64_t reliableBytesRepeated = 0;
    /**
     * Issue #529: reliable bytes sent again as timeout copies (ChannelConfig::timeoutCopyUs).
     */
    std::uint64_t reliableBytesCopied = 0;
    /**
     * Times a datagram ended a silence of resendAfterSilenceUs and everything in flight went again.
     */
    std::uint64_t silenceRecoveries = 0;
    /**
     * Whether reliable repeats are on now (reliableRepeatHoldUs).
     */
    bool reliableRepeatsActive = false;
    /**
     * Issue #529: times the repeats stopped because the loss rose while they were on (reliableRepeatMaxLossRise).
     */
    std::uint64_t reliableRepeatLossStops = 0;
    /**
     * Issue #529: of those, times the loss stayed up without them, so they came back at once (the link's own loss).
     */
    std::uint64_t reliableRepeatLossResumes = 0;
    /**
     * Lost share of the last 256 ack-eliciting datagrams resolved (acked or counted lost;
     * a later spurious ack does not change it).
     */
    double lossRecent = 0.0;
    /**
     * Issue #529: of those 256, the ones resolved at least two minimum round trips ago (250 ms at least), the share
     * counted lost and not shown late since (a late ack of one still among them clears it). What
     * reliableRepeatMaxLossRise reads, kept while that limit is on: a burst shuffled on the way, such as a game's first
     * state of 130 KB sent at once, is counted half lost within a round trip, before the late acks show it was not.
     */
    double lossRecentConfirmed = 0.0;
    /**
     * Peer sequences skipped and not (yet) filled by a late arrival: inbound loss.
     */
    std::uint64_t inboundMissing = 0;
    std::uint64_t inboundReordered = 0;

    std::uint64_t rttLatestUs = 0;
    std::uint64_t rttSmoothedUs = 0;
    std::uint64_t rttVarUs = 0;
    std::uint64_t rttMinUs = 0;
    /**
     * The least round trip of the last 10 s or of the last drain (congestionDelayTargetUs); 0 before a sample.
     */
    std::uint64_t rttBaseUs = 0;
    std::uint64_t rttSamples = 0;
    /**
     * What the owner may show: none before the first answer, as rttSmoothedUs is a guess until then
     * (ChannelConfig::initialRttUs).
     */
    [[nodiscard]] std::optional<SRoundTrip> RoundTrip() const noexcept
    {
      return rttSamples != 0 ? std::optional(SRoundTrip{rttSmoothedUs, rttMinUs}) : std::nullopt;
    }
    std::uint64_t rtoUs = 0;
    /**
     * Resend timeouts in a row now (each doubles the timeout, up to 6), and timeouts in all.
     */
    std::uint32_t rtoBackoff = 0;
    std::uint64_t rtoTimeouts = 0;
    /**
     * Plan WP10.7: the congestion window now (bytes; 0 without congestion control) and its cuts.
     */
    std::uint64_t congestionWindow = 0;
    std::uint64_t congestionCuts = 0;
    /**
     * congestionDelayTargetUs: cuts for a queue past twice the target, and drains to measure the base again.
     */
    std::uint64_t congestionDelayCuts = 0;
    std::uint64_t congestionDrains = 0;
  };

  class NetChannel
  {
  public:
    explicit NetChannel(const ChannelConfig& config = {});
    ~NetChannel();
    NetChannel(const NetChannel&) = delete;
    NetChannel& operator=(const NetChannel&) = delete;

    /**
     * From now on every datagram out is sealed and every datagram in must be (WP10.6). Called once, when the handshake
     * has made the keys; the sequence numbers go on from where they are, so no nonce repeats within this channel.
     */
    bool SetKeys(const ChannelKeys& keys);

    /**
     * False when larger than maxMessageSize, or the channel is closed.
     */
    bool SendReliable(const void* data, std::size_t size);
    /**
     * False when it does not fit one datagram, the queue is full, or the channel is closed.
     */
    bool SendUnreliable(const void* data, std::size_t size);
    /**
     * An unreliable message that later datagrams repeat until one carrying it is acked (ChannelConfig::redundancy).
     * Arrives through TakeUnreliable, at most once. False when it does not fit one datagram or the channel is closed.
     */
    bool SendRedundant(const void* data, std::size_t size);
    /**
     * The largest unreliable message one datagram carries.
     */
    [[nodiscard]] std::size_t MaxUnreliableSize() const noexcept;

    [[nodiscard]] ReceiveResult Receive(const void* data, std::size_t size, std::uint64_t nowUs);
    /**
     * Appends the datagrams to send now to `out`.
     */
    void Poll(std::uint64_t nowUs, std::vector<std::vector<std::uint8_t>>& out);

    bool TakeReliable(
      std::vector<std::uint8_t>& out
    )
    {
      return mReceiver.Take(out);
    }
    bool TakeUnreliable(std::vector<std::uint8_t>& out);

    [[nodiscard]] ChannelState State() const noexcept
    {
      return mState;
    }
    [[nodiscard]] const ChannelStats& Stats() const noexcept
    {
      return mStats;
    }
    /**
     * Time since the last datagram accepted (or since the first Poll before any).
     */
    [[nodiscard]] std::uint64_t SinceLastReceivedUs(std::uint64_t nowUs) const noexcept;
    /**
     * Reliable bytes queued and not yet acked by the peer.
     */
    [[nodiscard]] std::uint64_t ReliableUnacked() const noexcept
    {
      return mSender.Unacked();
    }
    [[nodiscard]] std::size_t ReliableHeld() const noexcept
    {
      return mReceiver.Held();
    }

  private:
    struct SentDatagram
    {
      std::uint32_t sequence = 0;
      std::uint64_t sentUs = 0;
      bool acked = false;
      bool lost = false; // kept a while: a late ack takes the loss back
      bool lostByTime = false;
      bool lostByTimeout = false;   // issue #529: counted lost by the resend timeout (its resend gets a timeout copy)
      std::uint32_t lostBehind = 0; // how far behind the largest acked it was counted lost
      std::uint64_t lostAt = 0;     // issue #529: the resolution it was counted lost at (mResolutions), for the window
      std::vector<StreamRange> reliable;
      std::uint64_t reliableBytes = 0;      // plan WP10.7: the reliable bytes it carried, in flight until resolved
      std::vector<std::uint32_t> redundant; // lane sequences it carried
    };

    struct AckBlock
    {
      std::uint32_t top = 0;
      std::uint32_t bits = 0;
    };

    struct LaneMessage
    {
      std::uint32_t sequence = 0;
      std::vector<std::uint8_t> bytes;
      std::uint32_t repeatsLeft = 0;
      bool sent = false;
    };

    /**
     * Appends lane chunks to `out` within `budget`: new messages, then repeats
     * of unacked ones (newest first) unless `newOnly`.
     */
    void WriteLane(ByteWriter& out, std::size_t budget, bool newOnly, std::vector<std::uint32_t>& carried);
    [[nodiscard]] bool HasLaneRepeats() const noexcept;
    void LaneAcked(const std::vector<std::uint32_t>& sequences);

    struct ParsedChunk
    {
      std::uint8_t type = 0;
      std::uint64_t offset = 0;
      const std::uint8_t* data = nullptr;
      std::size_t size = 0;
    };

    [[nodiscard]] bool ParsePayload(
      const DatagramHeader& header,
      const std::uint8_t* data,
      std::size_t size,
      std::vector<ParsedChunk>& out,
      std::vector<AckBlock>& acks
    ) const;
    void ProcessAcks(const DatagramHeader& header, const std::vector<AckBlock>& blocks, std::uint64_t nowUs);
    /**
     * Acks every sequence top - i with bit i set in `bits` (i < span).
     */
    bool AckDown(
      std::uint32_t top,
      std::uint64_t bits,
      std::uint32_t span,
      const DatagramHeader& header,
      std::uint64_t nowUs
    );
    void WriteAckChunk(std::vector<std::uint8_t>& out) const;
    void Resolve(SentDatagram& sent, bool acked);
    void DropSettled(std::uint64_t nowUs);
    void DetectLoss(std::uint64_t nowUs);
    void UpdateRepeatLossLimit(std::uint64_t nowUs);
    void SampleRtt(std::uint64_t latestUs, std::uint64_t adjustedUs);
    void UpdateRttBase(std::uint64_t nowUs);
    [[nodiscard]] std::uint64_t QueueTargetUs() const noexcept;
    [[nodiscard]] bool QueueFull() const noexcept;
    [[nodiscard]] std::uint64_t Rto() const noexcept;
    void Emit(
      std::uint8_t flags,
      const std::vector<std::uint8_t>& payload,
      std::vector<StreamRange>&& reliable,
      std::vector<std::uint32_t>&& redundant,
      std::uint64_t nowUs,
      std::vector<std::vector<std::uint8_t>>& out
    );
    [[nodiscard]] std::size_t PayloadBudget() const noexcept;

    ChannelConfig mConfig;
    ChannelState mState = ChannelState::Connecting;
    ChannelStats mStats;
    std::optional<ChannelKeys> mKeys;

    /**
     * Sending.
     */
    std::uint32_t mNextSequence = 1;
    std::deque<SentDatagram> mSent; // ack-eliciting datagrams not yet acked, by sequence
    std::uint32_t mLargestAcked = 0;
    std::uint32_t mLossesSinceSpurious = 0; // issue #529: datagrams counted lost since the last spurious one
    std::uint32_t mBackoff = 0; // retransmission timeouts in a row
    std::uint64_t mLastProgressUs = 0; // issue #529: when an acknowledgement last acked something new
    // Plan WP10.7 (`ChannelConfig::congestionControl`): the window, the slow-start threshold, and when the last cut
    // was made (a loss of a datagram sent before it makes no second cut).
    double mCongestionBytes = 0.0;
    std::uint64_t mOutstanding = 0; // reliable bytes in datagrams neither acked nor counted lost (the window's measure)
    double mSlowStartEnd = 1.0e18;
    std::uint64_t mLastCutUs = 0;
    /**
     * congestionDelayTargetUs: the current 10 s period of round trips (its start and least sample), and the drain
     * that holds the window at its least until mDrainUntilUs (its least sample).
     */
    std::uint64_t mBasePeriodStartUs = 0;
    std::uint64_t mBasePeriodMinUs = 0;
    std::uint64_t mDrainUntilUs = 0;
    std::uint64_t mDrainMinUs = 0;
    std::uint64_t mLastElicitingSentUs = 0;
    bool mSentAny = false;
    ReliableSender mSender;
    std::deque<std::vector<std::uint8_t>> mUnreliableOut;
    std::vector<bool> mRecentOutcomes; // ring of the last 256 resolutions, true = lost
    std::size_t mRecentNext = 0;
    std::size_t mRecentCount = 0;
    std::size_t mRecentLost = 0;
    /**
     * Issue #529: of those lost, the ones whose late ack came while they were still in the window
     * (lossRecentConfirmed).
     */
    std::vector<bool> mRecentSpurious;
    std::size_t mRecentSpuriousCount = 0;
    std::vector<std::uint64_t> mRecentResolvedUs; // when each slot's datagram was acked or counted lost
    std::uint64_t mClockUs = 0;                   // the latest Receive or Poll time, for Resolve
    std::uint64_t mResolutions = 0;               // resolutions so far
    std::deque<LaneMessage> mLaneOut; // by lane sequence
    std::uint32_t mNextLaneSequence = 1;
    std::uint64_t mRepeatsUntilUs = 0; // reliableRepeatHoldUs: repeats on until then (0: not started)
    std::uint64_t mRepeatsStoppedUntilUs = 0; // reliableRepeatStopUs: repeats off until then after a loss stop
    std::uint64_t mRepeatsStopUs = 0;         // the last stop's length (0: none yet); doubles on a stop soon after
    std::uint64_t mRepeatsOnSinceUs = 0;      // when the repeats last came on
    std::uint64_t mLossLimitPolledUs = 0;     // the last poll, for the base's following
    std::uint64_t mStopUsBefore = 0;          // mRepeatsStopUs before the last stop (a stop found not theirs undoes it)
    std::uint64_t mStoppedAtUs = 0;           // when the last stop came
    std::uint64_t mResolvedAtSettle = 0;      // datagrams acked + lost 5 s after it (0: not yet)
    double mLossAtStop = 0.0;                 // lossRecentConfirmed at the last stop
    bool mStopChecked = true;                 // whether the last stop was checked against the loss without repeats
    double mLossBase = 0.0;                   // reliableRepeatMaxLossRise: the recent loss with the repeats on
    bool mLossBaseSet = false;
    std::uint64_t mLostSeen = 0;       // datagramsLost when Poll last looked
    std::uint64_t mLastLaneRepeatUs = 0;

    /**
     * Receiving.
     */
    ReceiveWindow mWindow;
    std::uint64_t mNewestReceivedUs = 0;
    std::uint64_t mLastReceivedUs = 0;
    std::uint64_t mStartUs = 0;
    bool mStarted = false;
    bool mAckPending = false;
    std::uint64_t mAckDueUs = 0;
    std::uint32_t mUnanswered = 0; // ack-eliciting datagrams since the last datagram out
    std::uint32_t mReportFrom = 0; // lowest sequence received since then, 0 = none
    ReliableReceiver mReceiver;
    std::deque<std::vector<std::uint8_t>> mUnreliableIn;
    ReceiveWindow mLaneIn;
  };
} // namespace scfa::remote::net
