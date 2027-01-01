// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "NetGameChannel.h"

#include "CNetUDPConnection.h"
#include "CNetUDPConnector.h"
#include "NetConVars.h"
#include "NetPeerTransport.h"
#include "SNetPacket.h"
#include "scfa/core/utils/Logging.h"
#include "remote/net/DatagramCipher.h"
#include "remote/net/DatagramCounts.h"
#include "remote/net/NetChannel.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace moho
{
  namespace
  {
    namespace rn = scfa::remote::net;

    /**
     * The first byte of each reliable message on the channel.
     */
    constexpr std::uint8_t kStreamBytes = 1; // then stream bytes
    constexpr std::uint8_t kStreamEnd = 2;   // the sender closed its stream

    // How often SendData wakes while the channel has something in flight or an ack is owed (ms): the channel's ack
    // delay is 10 ms and its repeat interval 30 ms.
    constexpr int kBusyWakeMs = 5;
    constexpr int kIdleWakeMs = 100;

    struct GameChannel
    {
      explicit GameChannel(
        const rn::ChannelConfig& config
      )
        : channel(config)
      {}

      rn::NetChannel channel;
      /**
       * Issue #799: the peer's address and the channel's smoothed round trip (-1: no sample), read by the network panel
       * under the table's lock.
       */
      std::uint32_t addr = 0;
      std::uint16_t port = 0;
      std::int64_t roundTripUs = -1;
      std::uint64_t datagramsSent = 0;
      std::uint32_t loggedBackoff = 0; // net_DebugLevel >= 2: the last resend backoff logged
      std::uint64_t nextStatsUs = 0;   // net_GameChannelStatsSec: when the next CHANSTATS line is due
    };

    /**
     * Issue #805: what became of each game channel datagram from the peer, the ones before the channel started as well.
     */
    struct Record
    {
      rn::DatagramCounts received;
      std::unique_ptr<GameChannel> channel;
    };

    /**
     * Keyed by connection. Every use but the destructor's holds the connector lock; the destructor may run on the
     * connector's thread after it let go of a connection, so the table has its own lock too.
     */
    struct Table
    {
      std::mutex lock;
      std::unordered_map<const CNetUDPConnection*, Record> records;
      /**
       * Datagrams from an address with no connection, until it gets one. Only peers with a transport have such
       * addresses.
       */
      std::map<std::tuple<const CNetUDPConnector*, std::uint32_t, std::uint16_t>, std::uint64_t> strays;
    };

    Table& Channels()
    {
      static Table* const table = new Table(); // used by connector threads until they end; never destroyed
      return *table;
    }

    Record* FindRecord(
      const CNetUDPConnection* connection
    )
    {
      Table& t = Channels();
      std::scoped_lock lock(t.lock);
      const auto it = t.records.find(connection);
      return it == t.records.end() ? nullptr : &it->second;
    }

    GameChannel* Find(
      const CNetUDPConnection* connection
    )
    {
      Record* const record = FindRecord(connection);
      return record == nullptr ? nullptr : record->channel.get();
    }

    /**
     * The connection's record, new with what came from its address before. Table::lock is held.
     */
    Record& RecordLocked(
      Table& t,
      CNetUDPConnection* const connection
    )
    {
      const auto [it, isNew] = t.records.try_emplace(connection);
      if (isNew) {
        const auto stray =
          t.strays.find(std::tuple(connection->mConnector, connection->GetAddr(), connection->GetPort()));
        if (stray != t.strays.end()) {
          it->second.received.Count(rn::DatagramFate::NoConnection, stray->second);
          t.strays.erase(stray);
        }
      }
      return it->second;
    }

    void CountNotReady(
      CNetUDPConnection* const connection
    )
    {
      Table& t = Channels();
      const std::scoped_lock lock(t.lock);
      RecordLocked(t, connection).received.Count(rn::DatagramFate::WrongState);
    }

    rn::ChannelConfig GameChannelConfig()
    {
      rn::ChannelConfig config;
      config.reliableRepeats = static_cast<std::uint32_t>(std::clamp(net_GameChannelRepeats, 0, 8));
      config.redundancy = 0;
      // No lane messages here, so the lane's repeat interval is the reliable repeats' first gap alone.
      config.redundantRepeatUs = static_cast<std::uint64_t>(std::clamp(net_GameChannelRepeatMs, 5, 1000)) * 1000;
      // The connection has its own liveness check (10 s without a datagram); the channel never times out by itself.
      config.timeoutUs = 24ull * 3600 * 1000 * 1000;
      // A keepalive at least every 250 ms, so only an outage leaves resendAfterSilenceUs without a datagram.
      config.keepaliveIntervalUs = 250'000;
      // A few datagrams per call, each counted against net_MaxSendRate as a shipped packet is (SendPacket), so the
      // connector's backlog check paces bulk data (a large order, a rejoin's save) as it always has.
      config.maxDatagramsPerPoll = 8;
      // net_GameChannelRepeatHoldMs: repeats only while the link loses; 0 (default), always (the measurements:
      // at most 11 % fewer bytes, but on a 0.5 % loss link more than twice the order delay needed).
      config.reliableRepeatHoldUs = static_cast<std::uint64_t>(std::max(net_GameChannelRepeatHoldMs, 0)) * 1000;
      // After an outage the first datagram from the peer sends everything in flight again at once.
      config.resendAfterSilenceUs = 500'000;
      return config;
    }
  } // namespace

  void NET_ForgetGameChannel(
    const CNetUDPConnection* const connection
  )
  {
    Table& t = Channels();
    std::scoped_lock lock(t.lock);
    t.records.erase(connection);
  }

  void NET_CountStrayGameDatagram(
    const CNetUDPConnector* const connector,
    const std::uint32_t addr,
    const std::uint16_t port
  )
  {
    Table& t = Channels();
    const std::scoped_lock lock(t.lock);
    ++t.strays[std::tuple(connector, addr, port)];
  }

  void NET_ForgetStrayGameDatagrams(
    const CNetUDPConnector* const connector
  )
  {
    std::vector<std::pair<std::string, std::uint64_t>> left;
    {
      Table& t = Channels();
      const std::scoped_lock lock(t.lock);
      for (auto it = t.strays.lower_bound(std::tuple(connector, 0u, std::uint16_t{0}));
           it != t.strays.end() && std::get<0>(it->first) == connector;) {
        const fa::string host = NET_GetDottedOctetFromUInt32(std::get<1>(it->first));
        left.emplace_back(std::string(host.c_str()) + ':' + std::to_string(std::get<2>(it->first)), it->second);
        it = t.strays.erase(it);
      }
    }
    for (const auto& [address, datagrams] : left) {
      scfa::Logf(
        "NET: %llu game channel datagrams came from %s while it had no connection",
        static_cast<unsigned long long>(datagrams),
        address.c_str()
      );
    }
  }

  double NET_GameChannelRoundTripMs(
    const std::uint32_t addr,
    const std::uint16_t port
  )
  {
    Table& t = Channels();
    std::scoped_lock lock(t.lock);
    for (const auto& [connection, record] : t.records) {
      (void)connection;
      const GameChannel* const channel = record.channel.get();
      if (channel != nullptr && channel->addr == addr && channel->port == port && channel->roundTripUs >= 0) {
        return static_cast<double>(channel->roundTripUs) / 1000.0;
      }
    }
    return -1.0;
  }

  bool CNetUDPConnection::InGameChannel() const
  {
    return Find(this) != nullptr;
  }

  std::string CNetUDPConnection::GameChannelReceiveSummary()
  {
    const Record* const record = FindRecord(this);
    if (record == nullptr) {
      return {};
    }
    const GameChannel* const gc = record->channel.get();
    if (gc == nullptr) {
      return record->received.Text() + "; the channel never started";
    }
    const char* state = "connecting";
    switch (gc->channel.State()) {
    case rn::ChannelState::Connecting:
      break;
    case rn::ChannelState::Connected:
      state = "connected";
      break;
    case rn::ChannelState::TimedOut:
      state = "timed out";
      break;
    case rn::ChannelState::Failed:
      state = "closed: the peer broke the protocol";
      break;
    }
    return record->received.Text() + "; channel " + state + ", " + std::to_string(gc->datagramsSent) +
      " datagrams sent, " + std::to_string(gc->channel.ReliableUnacked()) + " bytes not acknowledged, " +
      std::to_string(mPendingOutputData.GetLength()) + " bytes not sent yet";
  }

  std::string CNetUDPConnection::StreamLeftSummary()
  {
    std::uint64_t sent = 0;
    if (const GameChannel* const gc = Find(this); gc != nullptr) {
      sent = gc->channel.ReliableUnacked();
    } else {
      for (const SNetPacket* const packet : mUnAckedPayloads.owners()) {
        sent += packet->header.mPayloadLength;
      }
    }
    const unsigned int waiting = mPendingOutputData.GetLength();
    if (sent == 0 && waiting == 0) {
      return {};
    }
    return std::to_string(sent) + " bytes not acknowledged, " + std::to_string(waiting) + " bytes not sent yet";
  }

  bool CNetUDPConnection::StartGameChannel()
  {
    if (Find(this) != nullptr) {
      return true;
    }
    if (net_GameChannel == 0) {
      return false;
    }
    rn::ChannelKeys keys;
    bool keyed = false;
    if (!NET_PeerTransportOffersGameChannel(mConnector, GetAddr(), GetPort(), keys, keyed)) {
      return false;
    }
    auto channel = std::make_unique<GameChannel>(GameChannelConfig());
    channel->addr = GetAddr();
    channel->port = GetPort();
    if (keyed) {
      keyed = channel->channel.SetKeys(keys);
    }
    rn::WipeKey(keys.send);
    rn::WipeKey(keys.receive);
    {
      Table& t = Channels();
      std::scoped_lock lock(t.lock);
      RecordLocked(t, this).channel = std::move(channel);
    }
    scfa::Logf(
      "NET: %s carries its stream on the game channel (%s)", ToString().c_str(), keyed ? "encrypted" : "not encrypted"
    );
    return true;
  }

  int CNetUDPConnection::GameChannelSendData(
    const std::int64_t nowUs
  )
  {
    GameChannel* const gc = Find(this);
    rn::NetChannel& channel = gc->channel;
    const auto now = static_cast<std::uint64_t>(nowUs);
    if (const std::optional<rn::SRoundTrip> measured = channel.Stats().RoundTrip()) {
      Table& t = Channels();
      std::scoped_lock lock(t.lock);
      gc->roundTripUs = static_cast<std::int64_t>(measured->smoothedUs);
    }

    // The stream: held, as DATA packets are, until it is flushed, net_SendDelay has passed or a packet's worth waits
    // (HasPacketWaiting); then all of it goes into the channel at once. A closed stream holds nothing back: its end
    // goes out below, and the peer drops whatever comes after that.
    const bool hold = !mOutputShutdown && nowUs <= mSendBy.mTime && mFlushedOutputData == 0 &&
      mPendingOutputData.GetLength() < static_cast<unsigned int>(kNetPacketMaxPayload);
    if (!hold) {
      if (mOutputFlushPending) {
        if (mOutputFilterStream) {
          mOutputFilterStream->VirtFlush();
        }
        mPendingOutputData.VirtFlush();
        mOutputFlushPending = false;
      }
      const unsigned int length = mPendingOutputData.GetLength();
      if (length != 0) {
        std::vector<std::uint8_t> message(1 + static_cast<std::size_t>(length));
        message[0] = kStreamBytes;
        mPendingOutputData.Read(reinterpret_cast<char*>(message.data() + 1), length);
        mTotalBytesSent += length;
        mTotalBytesSentMD5.Update(message.data() + 1, length);
        (void)channel.SendReliable(message.data(), message.size());
      }
      mFlushedOutputData = 0;
      if (!mOutputFlushPending) {
        mSendBy.mTime = 0;
      }
    }
    // Close(): the end of the stream, once everything before it went in.
    if (
      !mSentShutdown && mPendingOutputData.mReadHead == mPendingOutputData.mReadEnd && mPendingOutputData.VirtAtEnd()
    ) {
      const std::uint8_t end = kStreamEnd;
      (void)channel.SendReliable(&end, 1);
      mSentShutdown = true;
    }

    // An ACK still owed for a shipped packet (the handshake's ANSWER), so the peer's side completes as shipped.
    if (mInResponseTo != 0 && nowUs >= mSendBy.mTime) {
      SendPacket(&NewPacket(true, 0, PT_Ack));
    }

    std::vector<std::vector<std::uint8_t>> datagrams;
    channel.Poll(now, datagrams);
    for (const std::vector<std::uint8_t>& d : datagrams) {
      mSendTime = static_cast<int>(d.size()) + GetSentTime(nowUs);
      mLastSend.mTime = nowUs;
      if (NET_SendThroughPeerTransport(mConnector, GetAddr(), GetPort(), d.data(), d.size())) {
        ++gc->datagramsSent;
        gNetTraffic.packets.fetch_add(1, std::memory_order_relaxed);
        gNetTraffic.bytes.fetch_add(static_cast<std::int64_t>(d.size()), std::memory_order_relaxed);
      }
    }
    const rn::ChannelStats& stats = channel.Stats();
    if (net_DebugLevel >= 2 && stats.rtoBackoff != gc->loggedBackoff) {
      // Added in our engine implementation (issue #529 follow-up): resend timeouts in a row on this
      // connection, on the wall clock every process on the machine shares, to set against BEATIN/ACKIN lines
      // when the game stands still.
      const double wallMs =
        std::chrono::duration<double, std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
      scfa::Debugf(
        "CHANRTO %s backoff %u timeouts %llu rto %llu at %.3f",
        ToString().c_str(),
        stats.rtoBackoff,
        static_cast<unsigned long long>(stats.rtoTimeouts),
        static_cast<unsigned long long>(stats.rtoUs),
        wallMs
      );
      gc->loggedBackoff = stats.rtoBackoff;
    }
    if (net_GameChannelStatsSec > 0 && now >= gc->nextStatsUs) {
      // Issue #529: how this connection finds its losses (the network model's channel rules against the lab).
      if (gc->nextStatsUs != 0) {
        scfa::Logf(
          "CHANSTATS %s sent %llu lost %llu spurious %llu timeouts %llu resets %llu threshold %u eighths %u rtt %.1f "
          "rto %.1f",
          ToString().c_str(),
          static_cast<unsigned long long>(gc->datagramsSent),
          static_cast<unsigned long long>(stats.datagramsLost),
          static_cast<unsigned long long>(stats.spuriousLosses),
          static_cast<unsigned long long>(stats.rtoTimeouts),
          static_cast<unsigned long long>(stats.reorderResets),
          stats.reorderThreshold,
          stats.reorderTimeEighths,
          static_cast<double>(stats.RoundTrip().value_or(rn::SRoundTrip{}).smoothedUs) / 1000.0, // 0: not measured
          static_cast<double>(stats.rtoUs) / 1000.0
        );
      }
      gc->nextStatsUs = now + static_cast<std::uint64_t>(net_GameChannelStatsSec) * 1'000'000ull;
    }
    if (const std::optional<rn::SRoundTrip> measured = stats.RoundTrip()) {
      mPingTime = static_cast<float>(measured->smoothedUs) / 1000.0f;
    }
    mLastKeepAlive = nowUs;

    // Goodbye as shipped, once the stream's end is acked.
    if (mScheduleDestroy && mSentShutdown && channel.ReliableUnacked() == 0) {
      SNetPacket& goodbye = NewGoodbyePacket();
      mDestroyed = true;
      SendPacket(&goodbye);
      return -1;
    }

    // A full batch: call again at once (the connector's backlog check decides whether it may send now).
    if (datagrams.size() >= GameChannelConfig().maxDatagramsPerPoll) {
      return 0;
    }
    const bool busy = channel.ReliableUnacked() != 0 || stats.redundantUnacked != 0 || !datagrams.empty();
    int wake = busy ? kBusyWakeMs : kIdleWakeMs;
    if (mSendBy.mTime != 0) {
      wake = std::min(wake, TimeSince(mSendBy.mTime));
    }
    return wake;
  }

  void CNetUDPConnection::ProcessGameChannelDatagram(
    const std::uint8_t* const data,
    const std::size_t size
  )
  {
    // The peer finished its handshake first and went to the channel: its datagrams complete ours, as its ACK would.
    if (Find(this) == nullptr && (mState != kNetStateAnswering || !StartGameChannel())) {
      CountNotReady(this);
      return;
    }
    if (mState == kNetStateAnswering) {
      CreateFilterStream();
    } else if (mState == kNetStateTimedOut) {
      mState = kNetStateEstablishing;
    }
    if (mState != kNetStateEstablishing) {
      CountNotReady(this);
      return;
    }
    Record* const record = FindRecord(this);
    GameChannel* const gc = record->channel.get();
    const std::int64_t nowUs = mConnector->GetTime();
    const rn::ReceiveResult result = gc->channel.Receive(data, size, static_cast<std::uint64_t>(nowUs));
    record->received.Count(rn::FateOf(result));
    if (result != rn::ReceiveResult::Accepted) {
      return;
    }
    mLastRecv = nowUs;
    std::vector<std::uint8_t> message;
    bool progressed = false;
    while (gc->channel.TakeReliable(message)) {
      if (message.empty() || mReceivedEndOfInput) {
        continue;
      }
      if (message[0] == kStreamBytes && message.size() > 1) {
        ConsumeInputBytes(reinterpret_cast<const char*>(message.data() + 1), message.size() - 1);
      } else if (message[0] == kStreamEnd) {
        ConsumeEndOfInput();
      }
      progressed = true;
    }
    if (progressed && mConnector->mSelectedEvent) {
      SetEvent(mConnector->mSelectedEvent);
    }
  }
} // namespace moho
