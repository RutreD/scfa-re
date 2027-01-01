// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_netbench: how long the game's beat messages take between players over an impaired network, for each way the
// engine can carry them. Not a pass/fail test: it writes one JSON object of raw numbers, and
// tools/netbench/report.py turns many of them into the tables and charts of docs/measurements/NETWORK_MEASUREMENTS.md.
//
// N real CNetUDPConnectors in this process, joined pairwise by in-process links (NetPeerTransport.h) that add
// latency, jitter, loss (independent or in bursts), an uplink bandwidth and partitions. Every player sends one beat
// message every 100 ms, as the game's issue thread does, sized from an order model, plus an optional burst. The
// receiving connector's dispatch times each beat's arrival. The beat a client executes needs every other player's
// beat, so the report replays these arrival times through the game's pacing to get the pauses players would see.
//
// Carriers (carrier=):
//   plain   the game's datagrams go straight onto the link, as the shipped game and the Java adapter
//   lane    our native links (#240): each game datagram rides a net channel's redundant lane, repeated in later
//           datagrams until acked, encrypted (#289); polled on send, on receive and every 50 ms, as Link does
//   channel the game channel (net_GameChannel): the transport offers it, so each connection carries its stream on a
//           net channel after the handshake, encrypted, with net_GameChannelRepeats repeats
//   server  client-server: the dedicated server's link to one player (RunServer below), with no lockstep at all. The
//           server ticks every 100 ms and sends each tick's view; the player sends each order as it is given and the
//           client's own display code (RunDisplayModel) decides when each view is on screen
//
//   display the client's display alone (RunDisplay below) over view arrivals read from `arrivals=<file>`, lines of
//           "<beat> <tick ms> <arrival ms>" in beat order: the network model (tools/netmodel) draws the arrivals, the
//           engine's own display code decides what the player sees
//
// Usage: scfa_netbench key=value ...
//   seconds=60 players=2 seed=1 carrier=plain|lane redundancy=2
//   latency=25 jitter=0 loss=0 burst=1 (mean lost run length) bandwidth=0 (kbit/s uplink, 0 = unlimited) reorder=0
//   downbandwidth=0 (carrier=server: kbit/s of the player's downlink, 0 = unlimited; lockstep carriers: player 0's
//   downlink, shared by what every peer sends it) downqueue=0 (ms of that link's
//   queue; a datagram that would wait longer is dropped, as a full router queue drops it; 0 = never)
//   partition=<start s>:<length s> (may repeat)
//   downbandat=<s>:<kbps> (carrier=server: the player's downlink changes to this rate that many seconds in, as a
//   mobile line does when it moves to another tower)
//   apm=120 burstat=-1 burstbytes=0
//   view=1000 viewspread=0.5 (carrier=server: a view's bytes on the wire on average, as the server's zstd stream
//   carries them, and the spread of their log-normal sizes)
//   ccdelay=0 (carrier=server: with cc=1, the queue in ms the server's window lets build, congestionDelayTargetUs)
//   cc=0 ackdelay=10 minrto=50 (carrier=server: the server's congestion window (on unless --no-congestion-control; the
//   server's queue target is ccdelay=50), the channels'
//   ack delay and least resend timeout in ms) clientcc=0 (carrier=server: the same window on the player's channel)
//   tcopy=20 (carrier=server: the server's timeout copies in ms, --timeout-copy-ms, its default; 0 none)
//   clientrto=0 serverrto=0 (carrier=server: the player's / the server's channel runs each resend timeout from the last
//   acknowledgement that brought progress, net_ServerLinkTimeoutFromAck)
//   srepeats=0 srepeatmax=16 srepeathold=10000 srepeatgap=30 (carrier=server: the server channel's repeats of the view
//   stream, --view-repeats, their in-flight cap in KB, how long after a loss they run in ms, the first gap in ms)
//   srepeatminloss=0 (carrier=server: repeats only while the share of recent datagrams lost is at least this, in %,
//   --view-repeat-min-loss)
//   srepeatmaxlossrise=0 srepeatstop=60000 srepeatstopmax=960000 (carrier=server: the repeats stop when the share of
//   recent datagrams lost rose this many points above its level while they were on, and stay off this many ms, twice
//   as long after each stop soon after they came back, up to the longest: --view-repeat-max-loss-rise,
//   --view-repeat-stop-ms, --view-repeat-stop-max-ms)
//   beatmsg=after|before|none (carrier=server: the server's unreliable beat message each tick, in a datagram of its own
//   after the view as the server sends it; it is acknowledged, so a view lost at a tick's end is found sooner)
//   table=<file> (netem's delay table, e.g. tc/paretonormal.dist: jitter as netem draws it, reordering on)
//   arrivalsout=<file> chanlog=<file> (carrier=server: each beat's tick and arrival; the server channel's counters
//   every 10 ms)
//   net_ClientInterp=1 net_ClientInterpAdaptive=1 net_ClientInterpTicks=1 net_ClientInterpMaxTicks=10
//   net_ClientExtrapolateBeats=2 (carrier=server: the client's display buffer, as its console variables)
//   flush=0 (1: the sender flushes its connections as soon as a beat is written, instead of waiting for net_SendDelay)
//   any net_* console variable the connector reads, e.g. net_MaxSendRate=65536 net_FastRetransmit=1
//   out=<file> (default stdout)

#include "moho/net/CMessage.h"
#include "moho/net/CNetUDPConnector.h"
#include "moho/net/Common.h"
#include "moho/net/IMessageReceiver.h"
#include "moho/net/INetConnection.h"
#include "moho/net/INetConnector.h"
#include "moho/net/NetConVars.h"
#include "moho/net/NetPeerTransport.h"
#include "platform/PlatformDefines.h"
#include "remote/net/DatagramCipher.h"
#include "remote/client/DisplayModel.h"
#include "remote/client/InterpBuffer.h"
#include "remote/net/NetChannel.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#include <windows.h>
#include <timeapi.h>
#endif

using namespace moho;

namespace
{
  using Clock = std::chrono::steady_clock;

  Clock::time_point gStart;

  double NowMs()
  {
    return std::chrono::duration<double, std::milli>(Clock::now() - gStart).count();
  }

  std::uint64_t NowUs()
  {
    return static_cast<std::uint64_t>(
             std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - gStart).count()
           ) +
      1;
  }

  struct Options
  {
    double seconds = 60;
    int players = 2;
    std::uint32_t seed = 1;
    std::string carrier = "plain";
    int redundancy = 2;
    double latencyMs = 25;
    double jitterMs = 0;
    double loss = 0;
    double burst = 1;
    double bandwidthKbps = 0;
    double downBandwidthKbps = 0; // carrier=server: the player's downlink (the server's view stream)
    double downQueueMs = 0;       // its queue's length in ms; past it, drop-tail
    double downChangeAtS = -1;    // downbandat=<s>:<kbps>: the server carrier's downlink changes rate then
    double downChangeKbps = 0;
    bool reorder = false;
    /**
     * `table=<file>`: netem's delay table (a .dist file of iproute2, values in eighths of a thousand of a standard
     * deviation): jitter is drawn as netem draws it, latency + jitter * t never below 0, and datagrams may pass each
     * other (as netem without a rate), for the lab's links. Empty: the even spread +- jitter.
     */
    std::vector<double> table;
    std::vector<std::pair<double, double>> partitions; // start, length (s from the workload's start)
    double apm = 120;
    double burstAtS = -1;
    int burstBytes = 0;
    bool flush = false;
    double viewBytes = 1000;
    double viewSpread = 0.5;
    bool congestionControl = false;
    double congestionDelayMs = 0; // ccdelay=: the server window's queue target (ChannelConfig::congestionDelayTargetUs)
    bool clientCongestionControl = false;
    bool clientTimeoutFromProgress = false; // clientrto=1: the player's channel restarts its resend timeout on progress
    bool serverTimeoutFromProgress = false; // serverrto=1: the same on the server's channel
    std::uint32_t serverRepeats = 0;        // srepeats: the server channel's reliable repeats (--view-repeats)
    double serverRepeatMaxKb = 16;          // srepeatmax: their in-flight cap in KB (--view-repeat-max-kb)
    double serverRepeatHoldMs = 10000;      // srepeathold: repeats only this long after a loss (--view-repeat-hold-ms)
    double serverRepeatGapMs = 30;          // srepeatgap: the first repeat's gap (ChannelConfig::redundantRepeatUs)
    double serverRepeatMinLossPercent = 0;  // srepeatminloss: repeats only while recent loss is at least this (%)
    double serverRepeatMaxLossRise = 0;     // srepeatmaxlossrise: stop when the recent loss rose this much (% points)
    double serverRepeatStopMs = 60000;      // srepeatstop: and stay off this long at first (ms)
    double serverRepeatStopMaxMs = 960000;  // srepeatstopmax: and at most (ms)
    double timeoutCopyMs = 20; // the server's default (--timeout-copy-ms)
    double ackDelayMs = 10;
    double minRtoMs = 50;
    scfa::remote::client::SInterpConfig interp;
    std::string out;
    std::string arrivals;
    std::string arrivalsOut; // carrier=server: each beat's tick and view arrival, in the arrivals= format
    std::string chanLog;     // carrier=server: the server channel's counters every 10 ms
    // Issue #529: every datagram each wire carries ("<from> <to> <ms> <type> <sequence> <bytes> <lost>"; type and
    // sequence from the engine's packet header, so a resend shows as a DATA packet with a sequence seen before).
    std::string wireLog;
    /**
     * carrier=server: the server's beat message each tick (ServerNet's ESeatMessage::Beat, unreliable, a datagram of
     * its own as the lab's link lines count them): 0 none, 1 before the tick's view, 2 after it (the server's order:
     * views are queued in the sim's sync, the beat when the loop takes the beat's packet).
     */
    int beatMessage = 2;
    std::vector<std::pair<std::string, std::string>> convars;
  };

  constexpr unsigned kBeatType = 100;
  constexpr unsigned kHelloType = 101;
  constexpr unsigned kBurstType = 102;
  constexpr unsigned kOrderType = 103;
  constexpr unsigned kChecksumType = 104;
  constexpr double kBeatMs = 100.0;
  constexpr int kIpUdpBytes = 28;

  double Mean(
    const std::vector<double>& values
  )
  {
    double sum = 0.0;
    for (const double v : values) {
      sum += v;
    }
    return values.empty() ? 0.0 : sum / static_cast<double>(values.size());
  }

  double Percentile(
    std::vector<double> values,
    const double share
  )
  {
    if (values.empty()) {
      return 0.0;
    }
    const auto index = static_cast<std::size_t>(share * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(index), values.end());
    return values[index];
  }

  std::uint32_t AddrOf(
    const int player
  )
  {
    return 0xC6336401u + static_cast<std::uint32_t>(player); // 198.51.100.1 + player
  }

  std::uint16_t PortOf(
    const int player
  )
  {
    return static_cast<std::uint16_t>(1 + player);
  }

  /**
   * One direction of the network between two players: an uplink queue, then latency and jitter, losses and
   * partitions. Thread-safe; the network thread delivers what is due.
   */
  class Wire
  {
  public:
    Wire(
      const Options& o,
      const std::uint32_t seed
    )
      : mOpt(o)
      , mRng(seed)
    {}

    using Sink = std::function<void(const std::vector<std::uint8_t>&)>;
    Sink sink;

    /**
     * False: no uplink limit on this direction (the server's side of a client-server link).
     */
    bool limited = true;
    /**
     * Issue #529: a rate of this direction's own instead (the player's downlink; 0 none) and its queue in ms (a
     * datagram that would wait longer is dropped: drop-tail; 0 never).
     */
    double ownKbps = 0;
    double ownQueueMs = 0;
    std::atomic<std::uint64_t> queueDropped{0};
    /**
     * Added in our engine implementation: how long each datagram that got into this direction's own queue waited
     * there, in ms, the wait any other traffic on that line sees too (guarded by mMutex).
     */
    std::vector<double> queueWaits;
    /**
     * Issue #529: a downlink several wires share after their own uplinks (lockstep: player 0's, from every peer);
     * null when none. A datagram that would wait in its queue longer than queueMs is dropped (drop-tail).
     */
    struct SDownlink
    {
      std::mutex mutex;
      double freeAt = 0;
      double kbps = 0;
      double queueMs = 0;
      std::atomic<std::uint64_t> dropped{0};
    };
    std::shared_ptr<SDownlink> downlink;
    std::atomic<std::uint64_t> datagrams{0};
    std::atomic<std::uint64_t> bytes{0}; // with IP and UDP headers
    std::atomic<std::uint64_t> dropped{0};
    std::vector<std::uint64_t> bytesPerBeat; // by 100 ms slot from the workload's start (guarded by mMutex)
    struct SLogged
    {
      double ms;
      std::uint8_t type;
      std::uint16_t sequence;
      std::uint32_t bytes;
      bool lost;
    };
    bool logging = false;
    std::vector<SLogged> log; // wirelog=: every datagram from the workload's start (guarded by mMutex)
    std::mutex& LogMutex() noexcept
    {
      return mMutex;
    }
    double workloadStartMs = 0;

    void Send(
      const void* data,
      const std::size_t size,
      const int extraHeaderBytes
    )
    {
      std::lock_guard lock(mMutex);
      const double now = NowMs();
      const std::size_t wireSize = size + static_cast<std::size_t>(extraHeaderBytes + kIpUdpBytes);
      datagrams.fetch_add(1);
      bytes.fetch_add(wireSize);
      if (now >= workloadStartMs && workloadStartMs > 0) {
        const auto slot = static_cast<std::size_t>((now - workloadStartMs) / kBeatMs);
        if (slot < 100000) {
          if (bytesPerBeat.size() <= slot) {
            bytesPerBeat.resize(slot + 1, 0);
          }
          bytesPerBeat[slot] += wireSize;
        }
      }
      // Uplink: one datagram at a time at the given rate (a queue that never overflows: the game sends little).
      double departure = now;
      double rateKbps = limited ? mOpt.bandwidthKbps : ownKbps;
      if (
        !limited && mOpt.downChangeAtS >= 0 && workloadStartMs > 0 &&
        now - workloadStartMs >= mOpt.downChangeAtS * 1000.0
      ) {
        rateKbps = mOpt.downChangeKbps;
      }
      bool queueFull = false;
      if (rateKbps > 0) {
        if (ownQueueMs > 0 && mUplinkFreeAt - now > ownQueueMs) {
          queueFull = true;
        } else {
          if (!limited && workloadStartMs > 0 && now >= workloadStartMs) {
            queueWaits.push_back(std::max(0.0, mUplinkFreeAt - now));
          }
          departure = std::max(now, mUplinkFreeAt) + static_cast<double>(wireSize) * 8.0 / rateKbps;
          mUplinkFreeAt = departure;
        }
      }
      if (!queueFull && downlink && downlink->kbps > 0) {
        std::lock_guard downLock(downlink->mutex);
        if (downlink->queueMs > 0 && downlink->freeAt - departure > downlink->queueMs) {
          queueFull = true;
          downlink->dropped.fetch_add(1);
        } else {
          departure = std::max(departure, downlink->freeAt) + static_cast<double>(wireSize) * 8.0 / downlink->kbps;
          downlink->freeAt = departure;
        }
      }
      const bool lost = queueFull || Lost(now);
      if (logging && workloadStartMs > 0 && now >= workloadStartMs) {
        const auto* h = static_cast<const std::uint8_t*>(data);
        const std::uint16_t sequence = size >= 11 ? static_cast<std::uint16_t>(h[9] | (h[10] << 8)) : 0;
        log.push_back(
          {now - workloadStartMs,
           size > 0 ? h[0] : std::uint8_t{0xFF},
           sequence,
           static_cast<std::uint32_t>(wireSize),
           lost}
        );
      }
      if (lost) {
        dropped.fetch_add(1);
        if (queueFull) {
          queueDropped.fetch_add(1);
        }
        return;
      }
      double delay = mOpt.latencyMs;
      if (mOpt.jitterMs > 0) {
        if (!mOpt.table.empty()) {
          const auto i = std::uniform_int_distribution<std::size_t>(0, mOpt.table.size() - 1)(mRng);
          delay += mOpt.jitterMs * mOpt.table[i];
        } else {
          delay += std::uniform_real_distribution<double>(-mOpt.jitterMs, mOpt.jitterMs)(mRng);
        }
      }
      double at = departure + std::max(0.0, delay);
      if (!mOpt.reorder) {
        at = std::max(at, mLastAt); // jitter from queues keeps the order
      }
      mLastAt = std::max(mLastAt, at);
      const auto* p = static_cast<const std::uint8_t*>(data);
      mQueue.push_back({at, std::vector<std::uint8_t>(p, p + size)});
    }

    /**
     * Takes what is due by `now`, in arrival order.
     */
    void TakeDue(
      const double now,
      std::vector<std::vector<std::uint8_t>>& out
    )
    {
      std::lock_guard lock(mMutex);
      std::stable_sort(mQueue.begin(), mQueue.end(), [](const Item& a, const Item& b) {
        return a.at < b.at;
      });
      while (!mQueue.empty() && mQueue.front().at <= now) {
        out.push_back(std::move(mQueue.front().bytes));
        mQueue.pop_front();
      }
    }

  private:
    struct Item
    {
      double at;
      std::vector<std::uint8_t> bytes;
    };

    /**
     * Gilbert-Elliott: losses come in runs of `burst` datagrams on average, `loss` of them in the long run.
     */
    bool Lost(
      const double now
    )
    {
      if (workloadStartMs > 0) {
        const double s = (now - workloadStartMs) / 1000.0;
        for (const auto& [start, length] : mOpt.partitions) {
          if (s >= start && s < start + length) {
            return true;
          }
        }
      }
      if (mOpt.loss <= 0) {
        return false;
      }
      std::uniform_real_distribution<double> u(0.0, 1.0);
      if (mOpt.burst <= 1.0) {
        return u(mRng) < mOpt.loss;
      }
      const double toGood = 1.0 / mOpt.burst;
      const double toBad = mOpt.loss * toGood / (1.0 - mOpt.loss);
      mBad = mBad ? u(mRng) >= toGood : u(mRng) < toBad;
      return mBad;
    }

    const Options& mOpt;
    std::mutex mMutex;
    std::mt19937 mRng;
    std::deque<Item> mQueue;
    double mUplinkFreeAt = 0;
    double mLastAt = 0;
    bool mBad = false;
  };

  /**
   * The game's datagrams to one peer: onto the wire as they are, or into a redundant lane first.
   */
  class Carrier final : public INetPeerTransport
  {
  public:
    Carrier(
      const Options& o,
      Wire& wire,
      const bool lane,
      const bool initiator,
      const bool channel
    )
      : mWire(wire)
      , mLaneOn(lane)
      , mChannel(channel)
      , mInitiator(initiator)
    {
      if (mLaneOn) {
        scfa::remote::net::ChannelConfig config;
        config.redundancy = static_cast<std::uint32_t>(o.redundancy);
        config.timeoutUs = 24ull * 3600 * 1000 * 1000;
        config.keepaliveIntervalUs = 1'000'000;
        mLane = std::make_unique<scfa::remote::net::NetChannel>(config);
        scfa::remote::net::ChannelKeys keys;
        for (std::size_t i = 0; i < keys.send.size(); ++i) {
          keys.send[i] = static_cast<std::uint8_t>(initiator ? i : 0x80 + i);
          keys.receive[i] = static_cast<std::uint8_t>(initiator ? 0x80 + i : i);
        }
        (void)mLane->SetKeys(keys);
      }
    }

    /**
     * Where the peer's datagrams for this side go once unwrapped.
     */
    CNetUDPConnector* local = nullptr;
    std::uint32_t peerAddr = 0;
    std::uint16_t peerPort = 0;

    void SendDatagram(
      const void* data,
      const std::size_t size
    ) override
    {
      if (!mLaneOn) {
        mWire.Send(data, size, 0);
        return;
      }
      std::vector<std::vector<std::uint8_t>> datagrams;
      {
        std::lock_guard lock(mLaneMutex);
        (void)mLane->SendRedundant(data, size);
        mLane->Poll(NowUs(), datagrams);
      }
      Transmit(datagrams);
    }

    /**
     * A datagram from the peer's wire.
     */
    void Arrive(
      const std::vector<std::uint8_t>& datagram
    )
    {
      if (!mLaneOn) {
        NET_DeliverFromPeerTransport(local, peerAddr, peerPort, datagram.data(), datagram.size());
        return;
      }
      std::vector<std::vector<std::uint8_t>> messages;
      std::vector<std::vector<std::uint8_t>> datagrams;
      {
        std::lock_guard lock(mLaneMutex);
        const std::uint64_t now = NowUs();
        (void)mLane->Receive(datagram.data(), datagram.size(), now);
        std::vector<std::uint8_t> m;
        while (mLane->TakeUnreliable(m)) {
          messages.push_back(std::move(m));
        }
        mLane->Poll(now, datagrams);
      }
      Transmit(datagrams);
      for (const auto& m : messages) {
        NET_DeliverFromPeerTransport(local, peerAddr, peerPort, m.data(), m.size());
      }
    }

    [[nodiscard]] bool OffersGameChannel(
      scfa::remote::net::ChannelKeys& keys,
      bool& keyed
    ) const override
    {
      keyed = false;
      if (!mChannel) {
        return false;
      }
      for (std::size_t i = 0; i < keys.send.size(); ++i) {
        keys.send[i] = static_cast<std::uint8_t>(mInitiator ? 0x40 + i : 0xC0 + i);
        keys.receive[i] = static_cast<std::uint8_t>(mInitiator ? 0xC0 + i : 0x40 + i);
      }
      keyed = true;
      return true;
    }

    /**
     * The link's 50 ms timer: acks, and repeats while the game is quiet.
     */
    void Tick()
    {
      if (!mLaneOn) {
        return;
      }
      std::vector<std::vector<std::uint8_t>> datagrams;
      {
        std::lock_guard lock(mLaneMutex);
        mLane->Poll(NowUs(), datagrams);
      }
      Transmit(datagrams);
    }

  private:
    void Transmit(
      const std::vector<std::vector<std::uint8_t>>& datagrams
    )
    {
      for (const auto& d : datagrams) {
        mWire.Send(d.data(), d.size(), 1); // ICE carries the lane behind one 'c' byte
      }
    }

    Wire& mWire;
    bool mLaneOn;
    bool mChannel;
    bool mInitiator;
    std::mutex mLaneMutex;
    std::unique_ptr<scfa::remote::net::NetChannel> mLane;
  };

  /**
   * Arrival times of one sender's beats at one receiver.
   */
  struct Arrivals final : IMessageReceiver
  {
    std::mutex mutex;
    std::map<int, double> beatAt; // beat -> ms since start
    int hellos = 0;
    int burstMessages = 0;
    double burstDoneAt = -1;

    void ReceiveMessage(
      CMessage* message,
      CMessageDispatcher* /*dispatcher*/
    ) override
    {
      const double now = NowMs();
      std::lock_guard lock(mutex);
      const unsigned type = static_cast<unsigned>(static_cast<std::uint8_t>(message->mBuff[0]));
      if (type == kHelloType) {
        ++hellos;
        return;
      }
      if (type == kOrderType || type == kChecksumType) {
        return;
      }
      if (type == kBurstType) {
        ++burstMessages;
        burstDoneAt = now;
        return;
      }
      int beat = -1;
      if (message->GetSize() >= 3 + sizeof(beat)) {
        std::memcpy(&beat, &message->mBuff[3], sizeof(beat));
      }
      beatAt.emplace(beat, now);
    }
  };

  /**
   * One beat as a player's stream carries it (CClientManagerImpl): each order its own message, then the beat's
   * checksum, then the end of the beat, which says which beat it was.
   */
  std::vector<CMessage> MakeBeat(
    const int beat,
    std::mt19937& rng,
    const double apm
  )
  {
    std::vector<CMessage> out;
    std::poisson_distribution<int> count(apm / 600.0);
    const int n = count(rng);
    std::uniform_int_distribution<int> units(1, 12);
    std::uniform_int_distribution<std::uint32_t> id(0x100000, 0x100400);
    std::uniform_real_distribution<float> pos(0.0f, 1024.0f);
    for (int i = 0; i < n; ++i) {
      CMessage m(MessageType(static_cast<std::uint8_t>(kOrderType)));
      std::uint8_t header[4] = {0x0C, 0x00, static_cast<std::uint8_t>(i), 0x01};
      m.Append(reinterpret_cast<const char*>(header), sizeof(header));
      const int u = units(rng);
      m.Append(reinterpret_cast<const char*>(&u), sizeof(u));
      for (int k = 0; k < u; ++k) {
        const std::uint32_t unit = id(rng);
        m.Append(reinterpret_cast<const char*>(&unit), sizeof(unit));
      }
      const float target[3] = {pos(rng), 25.0f, pos(rng)};
      m.Append(reinterpret_cast<const char*>(target), sizeof(target));
      const char tail[12] = {};
      m.Append(tail, sizeof(tail));
      out.push_back(std::move(m));
    }
    CMessage checksum(MessageType(static_cast<std::uint8_t>(kChecksumType)));
    std::uint8_t digest[16];
    for (std::uint8_t& b : digest) {
      b = static_cast<std::uint8_t>(rng());
    }
    checksum.Append(reinterpret_cast<const char*>(digest), sizeof(digest));
    checksum.Append(reinterpret_cast<const char*>(&beat), sizeof(beat));
    out.push_back(std::move(checksum));
    CMessage advance(MessageType(static_cast<std::uint8_t>(kBeatType)));
    advance.Append(reinterpret_cast<const char*>(&beat), sizeof(beat));
    out.push_back(std::move(advance));
    return out;
  }

  bool SetConVar(
    const std::string& name,
    const std::string& value
  )
  {
    struct Int
    {
      const char* name;
      std::int32_t* var;
    };
    static const Int ints[] = {
      {"net_AckDelay", &net_AckDelay},
      {"net_SendDelay", &net_SendDelay},
      {"net_MinResendDelay", &net_MinResendDelay},
      {"net_MaxResendDelay", &net_MaxResendDelay},
      {"net_MaxSendRate", &net_MaxSendRate},
      {"net_MaxBacklog", &net_MaxBacklog},
      {"net_ResendDelayBias", &net_ResendDelayBias},
      {"net_FastRetransmit", &net_FastRetransmit},
      {"net_FastAckDelay", &net_FastAckDelay},
      {"net_CompressionMethod", &net_CompressionMethod},
      {"net_GameChannelRepeats", &net_GameChannelRepeats},
      {"net_GameChannelRepeatMs", &net_GameChannelRepeatMs},
      {"net_GameChannelRepeatHoldMs", &net_GameChannelRepeatHoldMs},
      {"net_DuplicateGapMs", &net_DuplicateGapMs},
      {"net_DuplicateLossySeconds", &net_DuplicateLossySeconds},
    };
    for (const Int& i : ints) {
      if (name == i.name) {
        *i.var = std::stoi(value);
        return true;
      }
    }
    if (name == "net_FastResendPings") {
      net_FastResendPings = std::stof(value);
      return true;
    }
    if (name == "net_ResendPingMultiplier") {
      net_ResendPingMultiplier = std::stof(value);
      return true;
    }
    return false;
  }

  bool Parse(
    const int argc,
    char** argv,
    Options& o
  )
  {
    for (int i = 1; i < argc; ++i) {
      const std::string arg = argv[i];
      const auto eq = arg.find('=');
      if (eq == std::string::npos) {
        std::fprintf(stderr, "not key=value: %s\n", arg.c_str());
        return false;
      }
      const std::string k = arg.substr(0, eq);
      const std::string v = arg.substr(eq + 1);
      if (k == "seconds")
        o.seconds = std::stod(v);
      else if (k == "players")
        o.players = std::stoi(v);
      else if (k == "seed")
        o.seed = static_cast<std::uint32_t>(std::stoul(v));
      else if (k == "carrier")
        o.carrier = v;
      else if (k == "redundancy")
        o.redundancy = std::stoi(v);
      else if (k == "latency")
        o.latencyMs = std::stod(v);
      else if (k == "jitter")
        o.jitterMs = std::stod(v);
      else if (k == "loss")
        o.loss = std::stod(v);
      else if (k == "burst")
        o.burst = std::stod(v);
      else if (k == "bandwidth")
        o.bandwidthKbps = std::stod(v);
      else if (k == "downbandwidth")
        o.downBandwidthKbps = std::stod(v);
      else if (k == "downqueue")
        o.downQueueMs = std::stod(v);
      else if (k == "downbandat" && v.find(':') != std::string::npos) {
        o.downChangeAtS = std::stod(v.substr(0, v.find(':')));
        o.downChangeKbps = std::stod(v.substr(v.find(':') + 1));
      } else if (k == "table") {
        std::ifstream f(v);
        if (!f) {
          std::fprintf(stderr, "cannot read %s\n", v.c_str());
          return false;
        }
        std::string line;
        while (std::getline(f, line)) {
          line = line.substr(0, line.find('#'));
          std::istringstream words(line);
          long value = 0;
          while (words >> value) {
            o.table.push_back(static_cast<double>(value) / 8192.0);
          }
        }
        o.reorder = true;
      } else if (k == "reorder")
        o.reorder = v != "0";
      else if (k == "partition") {
        const auto colon = v.find(':');
        o.partitions.emplace_back(std::stod(v.substr(0, colon)), std::stod(v.substr(colon + 1)));
      } else if (k == "apm")
        o.apm = std::stod(v);
      else if (k == "burstat")
        o.burstAtS = std::stod(v);
      else if (k == "burstbytes")
        o.burstBytes = std::stoi(v);
      else if (k == "flush")
        o.flush = v != "0";
      else if (k == "view")
        o.viewBytes = std::stod(v);
      else if (k == "viewspread")
        o.viewSpread = std::stod(v);
      else if (k == "cc")
        o.congestionControl = v != "0";
      else if (k == "ccdelay")
        o.congestionDelayMs = std::stod(v);
      else if (k == "clientcc")
        o.clientCongestionControl = v != "0";
      else if (k == "clientrto")
        o.clientTimeoutFromProgress = v != "0";
      else if (k == "serverrto")
        o.serverTimeoutFromProgress = v != "0";
      else if (k == "srepeats")
        o.serverRepeats = static_cast<std::uint32_t>(std::stoul(v));
      else if (k == "srepeatmax")
        o.serverRepeatMaxKb = std::stod(v);
      else if (k == "srepeathold")
        o.serverRepeatHoldMs = std::stod(v);
      else if (k == "srepeatminloss")
        o.serverRepeatMinLossPercent = std::stod(v);
      else if (k == "srepeatstop" || k == "srepeatqueueoff") // srepeatqueueoff: the name the first runs used
        o.serverRepeatStopMs = std::stod(v);
      else if (k == "srepeatstopmax")
        o.serverRepeatStopMaxMs = std::stod(v);
      else if (k == "srepeatmaxlossrise")
        o.serverRepeatMaxLossRise = std::stod(v);
      else if (k == "srepeatgap")
        o.serverRepeatGapMs = std::stod(v);
      else if (k == "tcopy")
        o.timeoutCopyMs = std::stod(v);
      else if (k == "ackdelay")
        o.ackDelayMs = std::stod(v);
      else if (k == "minrto")
        o.minRtoMs = std::stod(v);
      else if (k == "net_ClientInterp")
        o.interp.enabled = v != "0";
      else if (k == "net_ClientInterpAdaptive")
        o.interp.adaptive = v != "0";
      else if (k == "net_ClientInterpTicks")
        o.interp.floorBeats = std::stoi(v);
      else if (k == "net_ClientInterpMaxTicks")
        o.interp.maxBeats = std::stoi(v);
      else if (k == "net_ClientExtrapolateBeats")
        o.interp.synthBeats = std::stoi(v);
      else if (k == "out")
        o.out = v;
      else if (k == "arrivals")
        o.arrivals = v;
      else if (k == "arrivalsout")
        o.arrivalsOut = v;
      else if (k == "chanlog")
        o.chanLog = v;
      else if (k == "wirelog")
        o.wireLog = v;
      else if (k == "beatmsg")
        o.beatMessage = v == "none" ? 0 : v == "before" ? 1 : 2;
      else if (k.rfind("net_", 0) == 0) {
        if (!SetConVar(k, v)) {
          std::fprintf(stderr, "unknown console variable %s\n", k.c_str());
          return false;
        }
        o.convars.emplace_back(k, v);
      } else {
        std::fprintf(stderr, "unknown key %s\n", k.c_str());
        return false;
      }
    }
    if (
      o.carrier != "plain" && o.carrier != "lane" && o.carrier != "channel" && o.carrier != "server" &&
      o.carrier != "display"
    ) {
      std::fprintf(stderr, "carrier must be plain, lane, channel, server or display\n");
      return false;
    }
    return o.players >= 2 && o.players <= 8;
  }

  std::string JsonEscape(
    const std::string& s
  )
  {
    std::string r;
    for (const char c : s) {
      if (c == '"' || c == '\\') {
        r += '\\';
      }
      r += c;
    }
    return r;
  }

  void AppendList(
    std::ostringstream& js,
    const char* name,
    const std::vector<double>& values
  )
  {
    js << ",\"" << name << "\":[";
    for (std::size_t i = 0; i < values.size(); ++i) {
      js << (i ? "," : "") << values[i];
    }
    js << "]";
  }

  void AppendList(
    std::ostringstream& js,
    const char* name,
    const std::vector<std::uint64_t>& values
  )
  {
    js << ",\"" << name << "\":[";
    for (std::size_t i = 0; i < values.size(); ++i) {
      js << (i ? "," : "") << values[i];
    }
    js << "]";
  }

  /**
   * carrier=server: the dedicated server's link to one player. Two real NetChannels with the settings CServerNet and
   * CClientLink give theirs (the defaults: encrypted, every message reliable, no congestion window).
   */
  int RunServer(
    const Options& o
  )
  {
    namespace rn = scfa::remote::net;
    namespace rc = scfa::remote::client;
    constexpr std::uint8_t kView = 1;
    constexpr std::uint8_t kOrder = 2;
    constexpr std::uint8_t kBurst = 3;

    gStart = Clock::now();
    Wire down(o, o.seed * 7919u + 1u); // server to player
    Wire up(o, o.seed * 7919u + 31u);  // player to server
    down.limited = false;
    down.ownKbps = o.downBandwidthKbps;
    down.ownQueueMs = o.downQueueMs;
    rn::ChannelConfig config; // CClientLink's: the defaults
    config.ackDelayUs = static_cast<std::uint64_t>(o.ackDelayMs * 1000.0);
    config.minRtoUs = static_cast<std::uint64_t>(o.minRtoMs * 1000.0);
    rn::ChannelConfig serverConfig = config; // CServerNet's: the defaults and its congestion window (cc=, ccdelay=)
    serverConfig.congestionControl = o.congestionControl;
    serverConfig.congestionDelayTargetUs = static_cast<std::uint64_t>(std::max(0.0, o.congestionDelayMs) * 1000.0);
    serverConfig.timeoutCopyUs = static_cast<std::uint64_t>(o.timeoutCopyMs * 1000.0);
    config.congestionControl = o.clientCongestionControl;
    config.timeoutFromProgress = o.clientTimeoutFromProgress;
    serverConfig.timeoutFromProgress = o.serverTimeoutFromProgress;
    serverConfig.reliableRepeats = o.serverRepeats;
    serverConfig.reliableRepeatMaxInFlight = static_cast<std::uint64_t>(o.serverRepeatMaxKb * 1024.0);
    serverConfig.reliableRepeatHoldUs = static_cast<std::uint64_t>(o.serverRepeatHoldMs * 1000.0);
    serverConfig.redundantRepeatUs = static_cast<std::uint64_t>(o.serverRepeatGapMs * 1000.0);
    serverConfig.reliableRepeatMinLoss = o.serverRepeatMinLossPercent / 100.0;
    serverConfig.reliableRepeatMaxLossRise = o.serverRepeatMaxLossRise / 100.0;
    serverConfig.reliableRepeatStopUs = static_cast<std::uint64_t>(o.serverRepeatStopMs * 1000.0);
    serverConfig.reliableRepeatStopMaxUs =
      static_cast<std::uint64_t>(std::max(o.serverRepeatStopMs, o.serverRepeatStopMaxMs) * 1000.0);
    rn::NetChannel server(serverConfig);
    rn::NetChannel client(config);
    rn::ChannelKeys serverKeys;
    rn::ChannelKeys clientKeys;
    for (std::size_t i = 0; i < serverKeys.send.size(); ++i) {
      serverKeys.send[i] = static_cast<std::uint8_t>(0x20 + i);
      serverKeys.receive[i] = static_cast<std::uint8_t>(0xA0 + i);
      clientKeys.send[i] = serverKeys.receive[i];
      clientKeys.receive[i] = serverKeys.send[i];
    }
    (void)server.SetKeys(serverKeys);
    (void)client.SetKeys(clientKeys);

    const double start = NowMs() + 200;
    down.workloadStartMs = start;
    up.workloadStartMs = start;
    const int beats = static_cast<int>(o.seconds * 1000.0 / kBeatMs);

    // The orders, given at random moments: Poisson per 100 ms as MakeBeat counts them.
    struct Order
    {
      double givenMs;
      int bytes;
      double atServerMs = -1;
      int beat = -1;
    };
    std::vector<Order> orders;
    {
      std::mt19937 rng(o.seed * 104729u);
      std::poisson_distribution<int> count(o.apm / 600.0);
      std::uniform_real_distribution<double> within(0.0, kBeatMs);
      std::uniform_int_distribution<int> units(1, 12);
      for (int k = 0; k < beats; ++k) {
        const int n = count(rng);
        for (int i = 0; i < n; ++i) {
          orders.push_back({start + k * kBeatMs + within(rng), 32 + 4 * units(rng)});
        }
      }
      std::sort(orders.begin(), orders.end(), [](const Order& a, const Order& b) {
        return a.givenMs < b.givenMs;
      });
    }
    std::mt19937 viewRng(o.seed * 15485863u);
    const double sigma = std::max(0.0, o.viewSpread);
    std::lognormal_distribution<double> viewSize(std::log(std::max(1.0, o.viewBytes)) - sigma * sigma / 2.0, sigma);
    std::uniform_int_distribution<int> byte(0, 255);

    std::vector<double> tickAt(static_cast<std::size_t>(beats), -1);
    std::vector<double> viewAt(static_cast<std::size_t>(beats), -1);
    // Issue #529: the server channel's counters through the run, to see what it did around a late view.
    std::FILE* chanLog = o.chanLog.empty() ? nullptr : std::fopen(o.chanLog.c_str(), "w");
    double chanLogAt = 0;
    std::vector<std::uint64_t> viewBytes(static_cast<std::size_t>(beats), 0);
    std::size_t nextOrder = 0;
    std::vector<std::size_t> pending;
    int nextTick = 0;
    bool burstSent = o.burstAtS < 0 || o.burstBytes <= 0;
    double burstSentAt = -1;
    double burstDoneAt = -1;
    int burstLeft = 0;
    std::uint64_t upPayload = 0;
    std::uint64_t downPayload = 0;
    std::vector<std::vector<std::uint8_t>> out;
    std::vector<std::vector<std::uint8_t>> due;
    std::vector<std::uint8_t> m;
    const double endAt = start + beats * kBeatMs + 10000.0;
    while (NowMs() < endAt) {
      const double now = NowMs();
      const std::uint64_t nowUs = NowUs();
      due.clear();
      up.TakeDue(now, due);
      for (const auto& d : due) {
        (void)server.Receive(d.data(), d.size(), nowUs);
      }
      due.clear();
      down.TakeDue(now, due);
      for (const auto& d : due) {
        (void)client.Receive(d.data(), d.size(), nowUs);
      }
      while (client.TakeUnreliable(m)) {
        // beatmsg=: the beat messages, read and dropped
      }
      while (server.TakeReliable(m)) {
        if (!m.empty() && m[0] == kOrder && m.size() >= 5) {
          std::uint32_t id = 0;
          std::memcpy(&id, &m[1], sizeof(id));
          if (id < orders.size()) {
            orders[id].atServerMs = now;
            pending.push_back(id);
          }
        } else if (!m.empty() && m[0] == kBurst) {
          burstLeft -= static_cast<int>(m.size());
          if (burstLeft <= 0 && burstDoneAt < 0) {
            burstDoneAt = now;
          }
        }
      }
      while (client.TakeReliable(m)) {
        if (!m.empty() && m[0] == kView && m.size() >= 5) {
          std::int32_t beat = 0;
          std::memcpy(&beat, &m[1], sizeof(beat));
          if (beat >= 0 && beat < beats && viewAt[beat] < 0) {
            viewAt[beat] = now;
          }
        }
      }
      // The player's orders, each the moment it is given.
      while (nextOrder < orders.size() && orders[nextOrder].givenMs <= now) {
        m.assign(static_cast<std::size_t>(orders[nextOrder].bytes), 0);
        m[0] = kOrder;
        const auto id = static_cast<std::uint32_t>(nextOrder);
        std::memcpy(&m[1], &id, sizeof(id));
        for (std::size_t i = 5; i < m.size(); ++i) {
          m[i] = static_cast<std::uint8_t>(byte(viewRng) & 0x3F); // order bytes are not random; zstd shrinks them
        }
        (void)client.SendReliable(m.data(), m.size());
        upPayload += m.size();
        ++nextOrder;
      }
      if (!burstSent && now >= start + o.burstAtS * 1000.0) {
        std::mt19937 rng(o.seed);
        int left = o.burstBytes;
        burstLeft = 0;
        while (left > 0) {
          const int size = std::min(left, 4096);
          m.assign(static_cast<std::size_t>(size) + 1, 0);
          m[0] = kBurst;
          for (std::size_t i = 1; i < m.size(); ++i) {
            m[i] = static_cast<std::uint8_t>(byte(rng));
          }
          (void)client.SendReliable(m.data(), m.size());
          upPayload += m.size();
          burstLeft += static_cast<int>(m.size());
          left -= size;
        }
        burstSent = true;
        burstSentAt = now;
      }
      // The server's ticks: the orders in so far go into this tick, and its view goes out.
      while (nextTick < beats && now >= start + nextTick * kBeatMs) {
        for (const std::size_t id : pending) {
          orders[id].beat = nextTick;
        }
        pending.clear();
        // beatmsg=: the beat message in a datagram of its own, before or after the view's.
        const auto flushServer = [&] {
          out.clear();
          server.Poll(nowUs, out);
          for (const auto& d : out) {
            down.Send(d.data(), d.size(), 0);
          }
        };
        const std::uint8_t beatMessage[3] = {
          0xB7, static_cast<std::uint8_t>(0x80 | (nextTick & 0x7F)), static_cast<std::uint8_t>((nextTick >> 7) & 0x7F)
        };
        if (o.beatMessage == 1) {
          (void)server.SendUnreliable(beatMessage, sizeof(beatMessage));
          flushServer();
        }
        const auto size = static_cast<std::size_t>(std::max(8.0, std::round(viewSize(viewRng))));
        m.assign(size, 0);
        m[0] = kView;
        std::memcpy(&m[1], &nextTick, sizeof(nextTick));
        for (std::size_t i = 5; i < m.size(); ++i) {
          m[i] = static_cast<std::uint8_t>(byte(viewRng));
        }
        (void)server.SendReliable(m.data(), m.size());
        downPayload += m.size();
        viewBytes[nextTick] = m.size();
        tickAt[nextTick] = now;
        if (o.beatMessage == 2) {
          flushServer();
          (void)server.SendUnreliable(beatMessage, sizeof(beatMessage));
        }
        ++nextTick;
      }
      out.clear();
      server.Poll(nowUs, out);
      for (const auto& d : out) {
        down.Send(d.data(), d.size(), 0);
      }
      if (chanLog != nullptr && now >= chanLogAt) {
        const rn::ChannelStats& st = server.Stats();
        std::fprintf(
          chanLog,
          "%.1f %llu %llu %llu %llu %u %u %u %.1f %.1f %llu %llu %llu %llu %llu %llu\n",
          now - start,
          static_cast<unsigned long long>(st.datagramsSent),
          static_cast<unsigned long long>(st.datagramsLost),
          static_cast<unsigned long long>(st.spuriousLosses),
          static_cast<unsigned long long>(st.rtoTimeouts),
          static_cast<unsigned>(st.rtoBackoff),
          static_cast<unsigned>(st.reorderThreshold),
          static_cast<unsigned>(st.reorderTimeEighths),
          static_cast<double>(st.rtoUs) / 1000.0,
          static_cast<double>(st.rttSmoothedUs) / 1000.0,
          static_cast<unsigned long long>(st.reliableBytesResent),
          static_cast<unsigned long long>(st.reliableBytesCopied),
          static_cast<unsigned long long>(st.reliableDatagramsSent),
          static_cast<unsigned long long>(st.unreliableOnlySent),
          static_cast<unsigned long long>(st.ackOnlySent),
          static_cast<unsigned long long>(st.keepalivesSent)
        );
        chanLogAt = now + 10.0;
      }
      out.clear();
      client.Poll(nowUs, out);
      for (const auto& d : out) {
        up.Send(d.data(), d.size(), 0);
      }
      if (nextTick >= beats && std::all_of(viewAt.begin(), viewAt.end(), [](double t) {
        return t >= 0;
      })) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(500));
    }

    if (chanLog != nullptr) {
      std::fclose(chanLog);
    }
    // The client's display over the arrivals: when each real view started being shown.
    std::vector<rc::SViewArrival> arrivals;
    for (int b = 0; b < beats; ++b) {
      if (viewAt[b] < 0) {
        break; // the display needs them in order; a view that never came ends the run there
      }
      arrivals.push_back({b, tickAt[b] / 1000.0, viewAt[b] / 1000.0});
    }
    if (!o.arrivalsOut.empty()) {
      // Issue #529: the same arrivals the display gets, to set the model's views beside the bench's.
      if (std::FILE* f = std::fopen(o.arrivalsOut.c_str(), "w"); f != nullptr) {
        for (const rc::SViewArrival& a : arrivals) {
          std::fprintf(f, "%d %.3f %.3f\n", a.beat, a.serverSeconds * 1000.0, a.localSeconds * 1000.0);
        }
        std::fclose(f);
      }
    }
    const rc::SDisplayRun run = rc::RunDisplayModel(arrivals, rc::EDisplayPolicy::Buffered, o.interp);
    std::vector<double> shownMs(static_cast<std::size_t>(beats), -1);
    for (const rc::SBeatShown& s : run.shown) {
      if (s.beat >= 0 && s.beat < beats) {
        shownMs[s.beat] = s.seconds * 1000.0;
      }
    }
    std::vector<double> viewDelay(static_cast<std::size_t>(beats), -1);
    std::vector<double> shownFromTick(static_cast<std::size_t>(beats), -1);
    for (int b = 0; b < beats; ++b) {
      if (viewAt[b] >= 0) {
        viewDelay[b] = viewAt[b] - tickAt[b];
      }
      if (shownMs[b] >= 0) {
        shownFromTick[b] = shownMs[b] - start;
      }
    }
    std::vector<double> orderGiven;
    std::vector<double> orderToServer;
    std::vector<double> orderToScreen;
    for (const Order& order : orders) {
      orderGiven.push_back(order.givenMs - start);
      orderToServer.push_back(order.atServerMs >= 0 ? order.atServerMs - order.givenMs : -1.0);
      const double shown = order.beat >= 0 ? shownMs[order.beat] : -1.0;
      orderToScreen.push_back(shown >= 0 ? shown - order.givenMs : -1.0);
    }

    std::ostringstream js;
    js.setf(std::ios::fixed);
    js.precision(2);
    js << "{\"carrier\":\"server\",\"players\":1,\"seconds\":" << o.seconds << ",\"seed\":" << o.seed
       << ",\"latency\":" << o.latencyMs << ",\"jitter\":" << o.jitterMs << ",\"loss\":" << o.loss
       << ",\"burst\":" << o.burst << ",\"bandwidth\":" << o.bandwidthKbps
       << ",\"downbandwidth\":" << o.downBandwidthKbps << ",\"downqueue\":" << o.downQueueMs << ",\"apm\":" << o.apm
       << ",\"downbandat\":" << o.downChangeAtS << ",\"downbandto\":" << o.downChangeKbps
       << ",\"burstat\":" << o.burstAtS << ",\"burstbytes\":" << o.burstBytes << ",\"view\":" << o.viewBytes
       << ",\"viewspread\":" << o.viewSpread << ",\"cc\":" << (o.congestionControl ? 1 : 0)
       << ",\"ccdelay\":" << o.congestionDelayMs << ",\"clientcc\":" << (o.clientCongestionControl ? 1 : 0)
       << ",\"clientrto\":" << (o.clientTimeoutFromProgress ? 1 : 0)
       << ",\"serverrto\":" << (o.serverTimeoutFromProgress ? 1 : 0) << ",\"srepeats\":" << o.serverRepeats
       << ",\"srepeatmax\":" << o.serverRepeatMaxKb << ",\"srepeathold\":" << o.serverRepeatHoldMs
       << ",\"srepeatgap\":" << o.serverRepeatGapMs << ",\"srepeatminloss\":" << o.serverRepeatMinLossPercent
       << ",\"srepeatmaxlossrise\":" << o.serverRepeatMaxLossRise << ",\"srepeatstop\":" << o.serverRepeatStopMs
       << ",\"srepeatstopmax\":" << o.serverRepeatStopMaxMs << ",\"tcopy\":" << o.timeoutCopyMs
       << ",\"beatmsg\":" << o.beatMessage << ",\"ackdelay\":" << o.ackDelayMs << ",\"minrto\":" << o.minRtoMs
       << ",\"interp\":{\"enabled\":" << (o.interp.enabled ? 1 : 0) << ",\"adaptive\":" << (o.interp.adaptive ? 1 : 0)
       << ",\"floor\":" << o.interp.floorBeats << ",\"max\":" << o.interp.maxBeats
       << ",\"synth\":" << o.interp.synthBeats << "},\"partitions\":[";
    for (std::size_t p = 0; p < o.partitions.size(); ++p) {
      js << (p ? "," : "") << "[" << o.partitions[p].first << "," << o.partitions[p].second << "]";
    }
    js << "],\"beats\":" << beats << ",\"payloadUp\":" << upPayload << ",\"payloadDown\":" << downPayload
       << ",\"up\":{\"datagrams\":" << up.datagrams.load() << ",\"bytes\":" << up.bytes.load()
       << ",\"dropped\":" << up.dropped.load() << "},\"down\":{\"datagrams\":" << down.datagrams.load()
       << ",\"bytes\":" << down.bytes.load() << ",\"dropped\":" << down.dropped.load()
       << ",\"queuedropped\":" << down.queueDropped.load() << ",\"queueMeanMs\":" << Mean(down.queueWaits)
       << ",\"queue95Ms\":" << Percentile(down.queueWaits, 0.95) << "}"
       << ",\"display\":{\"stallSeconds\":" << run.stallSeconds << ",\"stallEvents\":" << run.stallEvents
       << ",\"longestStall\":" << run.longestStall << ",\"synthesized\":" << run.synthesized
       << ",\"catchUps\":" << run.catchUps << ",\"jumpBeats\":" << run.jumpBeats
       << ",\"meanDelayMs\":" << run.meanDelayMs << ",\"p95DelayMs\":" << run.p95DelayMs
       << ",\"meanTarget\":" << run.meanTarget << ",\"mostTarget\":" << run.mostTarget
       << ",\"raised\":" << run.buffer.raised << ",\"lowered\":" << run.buffer.lowered
       << ",\"lateViews\":" << run.buffer.lateViews << ",\"outages\":" << run.buffer.outages
       << ",\"lateness95Ms\":" << run.buffer.lateness95Ms << ",\"latenessMedianMs\":" << run.buffer.latenessMedianMs
       << "}";
    AppendList(js, "viewDelay", viewDelay);
    AppendList(js, "shown", shownFromTick);
    AppendList(js, "viewBytes", viewBytes);
    AppendList(js, "orderGiven", orderGiven);
    AppendList(js, "orderToServer", orderToServer);
    AppendList(js, "orderToScreen", orderToScreen);
    // The channels' own counts at the end: how each side found its losses (issue #529, the network model).
    const auto stats = [&js](const char* name, const rn::ChannelStats& st) {
      js << ",\"" << name << "\":{\"datagramsSent\":" << st.datagramsSent << ",\"datagramsAcked\":" << st.datagramsAcked
         << ",\"datagramsLost\":" << st.datagramsLost << ",\"spuriousLosses\":" << st.spuriousLosses
         << ",\"reorderThreshold\":" << st.reorderThreshold << ",\"reorderTimeEighths\":" << st.reorderTimeEighths
         << ",\"reliableBytesResent\":" << st.reliableBytesResent << ",\"congestionCuts\":" << st.congestionCuts
         << ",\"congestionDelayCuts\":" << st.congestionDelayCuts << ",\"congestionDrains\":" << st.congestionDrains
         << ",\"rttBaseUs\":" << st.rttBaseUs << ",\"rttSmoothedUs\":" << st.rttSmoothedUs
         << ",\"reliableBytesCopied\":" << st.reliableBytesCopied
         << ",\"reliableBytesRepeated\":" << st.reliableBytesRepeated
         << ",\"repeatLossStops\":" << st.reliableRepeatLossStops
         << ",\"repeatLossResumes\":" << st.reliableRepeatLossResumes << ",\"rtoTimeouts\":" << st.rtoTimeouts
         << ",\"inboundMissing\":" << st.inboundMissing << ",\"inboundReordered\":" << st.inboundReordered
         << ",\"rttSmoothedUs\":" << st.rttSmoothedUs << ",\"rttVarUs\":" << st.rttVarUs << ",\"rtoUs\":" << st.rtoUs
         << ",\"ackOnlySent\":" << st.ackOnlySent << ",\"keepalivesSent\":" << st.keepalivesSent
         << ",\"reliableDatagramsSent\":" << st.reliableDatagramsSent
         << ",\"unreliableOnlySent\":" << st.unreliableOnlySent << "}";
    };
    stats("serverChannel", server.Stats());
    stats("clientChannel", client.Stats());
    js << ",\"burstMs\":" << (burstSentAt >= 0 && burstDoneAt >= 0 ? burstDoneAt - burstSentAt : -1.0);
    js << "}\n";
    if (o.out.empty()) {
      std::fputs(js.str().c_str(), stdout);
    } else {
      std::ofstream f(o.out, std::ios::app);
      f << js.str();
    }
    std::fflush(stdout);
    std::_Exit(0);
  }

  /**
   * carrier=display: the client's display over arrivals from a file, the same counts as RunServer's "display" and
   * "shown" (each real beat's first moment on screen, ms from tick 0).
   */
  int RunDisplay(
    const Options& o
  )
  {
    namespace rc = scfa::remote::client;
    std::ifstream f(o.arrivals);
    if (!f) {
      std::fprintf(stderr, "cannot read %s\n", o.arrivals.c_str());
      return 2;
    }
    std::vector<rc::SViewArrival> arrivals;
    int beat = 0;
    double tickMs = 0.0;
    double atMs = 0.0;
    while (f >> beat >> tickMs >> atMs) {
      arrivals.push_back({beat, tickMs / 1000.0, atMs / 1000.0});
    }
    const rc::SDisplayRun run = rc::RunDisplayModel(arrivals, rc::EDisplayPolicy::Buffered, o.interp);
    std::vector<double> shownMs(arrivals.size(), -1);
    for (const rc::SBeatShown& sh : run.shown) {
      if (sh.beat >= 0 && static_cast<std::size_t>(sh.beat) < shownMs.size()) {
        shownMs[static_cast<std::size_t>(sh.beat)] = sh.seconds * 1000.0;
      }
    }
    std::ostringstream js;
    js.setf(std::ios::fixed);
    js.precision(2);
    js << "{\"carrier\":\"display\",\"beats\":" << arrivals.size()
       << ",\"display\":{\"stallSeconds\":" << run.stallSeconds << ",\"stallEvents\":" << run.stallEvents
       << ",\"longestStall\":" << run.longestStall << ",\"synthesized\":" << run.synthesized
       << ",\"catchUps\":" << run.catchUps << ",\"jumpBeats\":" << run.jumpBeats
       << ",\"meanDelayMs\":" << run.meanDelayMs << ",\"p95DelayMs\":" << run.p95DelayMs
       << ",\"meanTarget\":" << run.meanTarget << ",\"mostTarget\":" << run.mostTarget
       << ",\"raised\":" << run.buffer.raised << ",\"lowered\":" << run.buffer.lowered
       << ",\"lateViews\":" << run.buffer.lateViews << "}";
    AppendList(js, "shown", shownMs);
    js << "}\n";
    std::fputs(js.str().c_str(), stdout);
    return 0;
  }
} // namespace

int main(
  int argc,
  char** argv
)
{
  Options o;
  if (!Parse(argc, argv, o)) {
    return 2;
  }
#if SCFA_PLATFORM_WINDOWS
  // The game raises the timer resolution to 1 ms at startup (StartupClientHelpers.cpp); so does the bench.
  (void)::timeBeginPeriod(1u);
#endif
  if (o.carrier == "server") {
    return RunServer(o);
  }
  if (o.carrier == "display") {
    return RunDisplay(o);
  }
  if (!NET_Init()) {
    std::fprintf(stderr, "NET_Init failed\n");
    return 3;
  }
  gStart = Clock::now();
  const int n = o.players;
  const bool lane = o.carrier == "lane";

  std::vector<CNetUDPConnector*> connectors(static_cast<std::size_t>(n));
  for (auto& c : connectors) {
    c = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    if (c == nullptr) {
      std::fprintf(stderr, "no connector\n");
      return 3;
    }
  }

  // wires[i][j]: i's datagrams to j. carriers[i][j]: i's side of the i-j link.
  std::vector<std::vector<std::unique_ptr<Wire>>> wires(static_cast<std::size_t>(n));
  std::vector<std::vector<std::shared_ptr<Carrier>>> carriers(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) {
    wires[i].resize(static_cast<std::size_t>(n));
    carriers[i].resize(static_cast<std::size_t>(n));
    for (int j = 0; j < n; ++j) {
      if (i != j) {
        wires[i][j] = std::make_unique<Wire>(o, o.seed * 7919u + static_cast<std::uint32_t>(i * 31 + j));
        wires[i][j]->logging = !o.wireLog.empty();
      }
    }
  }
  // Issue #529: player 0's downlink (downbandwidth=, downqueue=), shared by every peer's wire into it.
  auto downlink0 = std::make_shared<Wire::SDownlink>();
  downlink0->kbps = o.downBandwidthKbps;
  downlink0->queueMs = o.downQueueMs;
  if (o.downBandwidthKbps > 0) {
    for (int i = 1; i < n; ++i) {
      wires[i][0]->downlink = downlink0;
    }
  }
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      if (i == j) {
        continue;
      }
      auto c = std::make_shared<Carrier>(o, *wires[i][j], lane, i < j, o.carrier == "channel");
      c->local = connectors[i];
      c->peerAddr = AddrOf(j);
      c->peerPort = PortOf(j);
      carriers[i][j] = c;
      NET_SetPeerTransport(connectors[i], AddrOf(j), PortOf(j), c);
    }
  }
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      if (i != j) {
        Carrier* const receiver = carriers[j][i].get();
        wires[i][j]->sink = [receiver](const std::vector<std::uint8_t>& d) {
          receiver->Arrive(d);
        };
      }
    }
  }

  // connections[i][j]: i's connection to j; arrivals[i][j]: j's beats as i received them.
  std::vector<std::vector<INetConnection*>> connections(static_cast<std::size_t>(n), std::vector<INetConnection*>(n));
  std::vector<std::vector<std::unique_ptr<Arrivals>>> arrivals(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) {
    arrivals[i].resize(static_cast<std::size_t>(n));
    for (int j = 0; j < n; ++j) {
      if (i == j) {
        continue;
      }
      connections[i][j] =
        i < j ? connectors[i]->Connect(AddrOf(j), PortOf(j)) : connectors[i]->Accept(AddrOf(j), PortOf(j));
      arrivals[i][j] = std::make_unique<Arrivals>();
      connections[i][j]->PushReceiver(kBeatType, kChecksumType + 1, arrivals[i][j].get());
    }
  }

  std::atomic<bool> stop{false};
  std::thread network([&] {
    std::vector<std::vector<std::uint8_t>> due;
    while (!stop.load()) {
      const double now = NowMs();
      for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
          if (i == j) {
            continue;
          }
          due.clear();
          wires[i][j]->TakeDue(now, due);
          for (const auto& d : due) {
            wires[i][j]->sink(d);
          }
        }
      }
      std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
  });

  // As the game's issue thread (CClientManagerImpl::DoBeat): Pull only. In a running game nothing calls the
  // connector's Push, which would flush the connections at once; written data waits for net_SendDelay or a full packet.
  auto pump = [&] {
    for (CNetUDPConnector* c : connectors) {
      c->Pull();
    }
  };

  // Connect: a hello each way, until every connection has heard one.
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      if (i != j) {
        CMessage hello(MessageType(static_cast<std::uint8_t>(kHelloType)));
        hello.Append("hi", 2);
        connections[i][j]->Write(hello);
      }
    }
  }
  const Clock::time_point connectBy = Clock::now() + std::chrono::seconds(10);
  double nextTick = NowMs();
  for (;;) {
    bool all = true;
    for (int i = 0; i < n; ++i) {
      for (int j = 0; j < n; ++j) {
        if (i != j) {
          std::lock_guard lock(arrivals[i][j]->mutex);
          all = all && arrivals[i][j]->hellos > 0;
        }
      }
    }
    if (all) {
      break;
    }
    if (Clock::now() > connectBy) {
      std::fprintf(stderr, "connections did not come up\n");
      std::_Exit(4);
    }
    pump();
    if (NowMs() >= nextTick) {
      nextTick += 50;
      for (auto& row : carriers) {
        for (auto& c : row) {
          if (c) {
            c->Tick();
          }
        }
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  // Workload: beat k leaves every player at start + k * 100 ms.
  const double start = NowMs() + 200;
  for (auto& row : wires) {
    for (auto& w : row) {
      if (w) {
        w->workloadStartMs = start;
      }
    }
  }
  const int beats = static_cast<int>(o.seconds * 1000.0 / kBeatMs);
  std::vector<std::vector<double>> sentAt(static_cast<std::size_t>(n), std::vector<double>(beats, -1));
  std::vector<std::mt19937> orderRng;
  for (int i = 0; i < n; ++i) {
    orderRng.emplace_back(o.seed * 104729u + static_cast<std::uint32_t>(i));
  }
  std::vector<std::uint64_t> beatBytes(static_cast<std::size_t>(n), 0);
  int next = 0;
  bool burstSent = o.burstAtS < 0 || o.burstBytes <= 0;
  double burstSentAt = -1;
  const double endAt = start + beats * kBeatMs + 10000.0; // 10 s for the last beats to arrive
  while (NowMs() < endAt) {
    const double now = NowMs();
    while (next < beats && now >= start + next * kBeatMs) {
      for (int i = 0; i < n; ++i) {
        std::vector<CMessage> beat = MakeBeat(next, orderRng[i], o.apm);
        for (CMessage& m : beat) {
          beatBytes[i] += m.GetSize();
          for (int j = 0; j < n; ++j) {
            if (i != j) {
              connections[i][j]->Write(m);
            }
          }
        }
        sentAt[i][next] = NowMs();
        if (o.flush) {
          connectors[i]->Push(); // flush=1: the beat goes out as soon as it is complete
        }
      }
      ++next;
    }
    if (!burstSent && now >= start + o.burstAtS * 1000.0) {
      // A large order (#236's modelled burst): incompressible bytes from player 0 to everyone, in 4 KB messages.
      std::mt19937 rng(o.seed);
      std::uniform_int_distribution<int> byte(0, 255);
      for (int j = 1; j < n; ++j) {
        int left = o.burstBytes;
        while (left > 0) {
          const int size = std::min(left, 4096);
          CMessage m(MessageType(static_cast<std::uint8_t>(kBurstType)));
          std::vector<char> filler(static_cast<std::size_t>(size));
          for (char& c : filler) {
            c = static_cast<char>(byte(rng));
          }
          m.Append(filler.data(), filler.size());
          connections[0][j]->Write(m);
          left -= size;
        }
      }
      burstSent = true;
      burstSentAt = NowMs();
    }
    pump();
    if (now >= nextTick) {
      nextTick += 50;
      for (auto& row : carriers) {
        for (auto& c : row) {
          if (c) {
            c->Tick();
          }
        }
      }
    }
    // Done early once every beat has arrived everywhere.
    if (next >= beats) {
      bool all = true;
      for (int i = 0; i < n && all; ++i) {
        for (int j = 0; j < n && all; ++j) {
          if (i != j) {
            std::lock_guard lock(arrivals[i][j]->mutex);
            all = static_cast<int>(arrivals[i][j]->beatAt.size()) >= beats;
          }
        }
      }
      if (all) {
        break;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  stop = true;
  network.join();

  std::ostringstream js;
  js.setf(std::ios::fixed);
  js.precision(2);
  js << "{\"carrier\":\"" << o.carrier << "\",\"players\":" << n << ",\"seconds\":" << o.seconds
     << ",\"seed\":" << o.seed << ",\"redundancy\":" << o.redundancy << ",\"latency\":" << o.latencyMs
     << ",\"jitter\":" << o.jitterMs << ",\"loss\":" << o.loss << ",\"burst\":" << o.burst
     << ",\"bandwidth\":" << o.bandwidthKbps << ",\"reorder\":" << (o.reorder ? 1 : 0) << ",\"apm\":" << o.apm
     << ",\"burstat\":" << o.burstAtS << ",\"burstbytes\":" << o.burstBytes << ",\"flush\":" << (o.flush ? 1 : 0)
     << ",\"downbandwidth\":" << o.downBandwidthKbps << ",\"downqueue\":" << o.downQueueMs
     << ",\"downdropped\":" << downlink0->dropped.load() << ",\"partitions\":[";
  for (std::size_t p = 0; p < o.partitions.size(); ++p) {
    js << (p ? "," : "") << "[" << o.partitions[p].first << "," << o.partitions[p].second << "]";
  }
  js << "],\"convars\":{";
  for (std::size_t c = 0; c < o.convars.size(); ++c) {
    js << (c ? "," : "") << "\"" << JsonEscape(o.convars[c].first) << "\":\"" << JsonEscape(o.convars[c].second)
       << "\"";
  }
  js << "},\"beats\":" << beats << ",\"traffic\":{\"packets\":" << gNetTraffic.packets.load()
     << ",\"bytes\":" << gNetTraffic.bytes.load() << ",\"resends\":" << gNetTraffic.resends.load()
     << ",\"copies\":" << gNetTraffic.duplicates.load() << "},\"payloadBytes\":[";
  for (int i = 0; i < n; ++i) {
    js << (i ? "," : "") << beatBytes[i];
  }
  if (!o.wireLog.empty()) {
    if (std::FILE* f = std::fopen(o.wireLog.c_str(), "w")) {
      for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
          if (i == j) {
            continue;
          }
          Wire& w = *wires[i][j];
          std::lock_guard lock(w.LogMutex());
          for (const Wire::SLogged& e : w.log) {
            std::fprintf(f, "%d %d %.3f %u %u %u %d\n", i, j, e.ms, e.type, e.sequence, e.bytes, e.lost ? 1 : 0);
          }
        }
      }
      std::fclose(f);
    }
  }
  js << "],\"links\":[";
  bool firstLink = true;
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      if (i == j) {
        continue;
      }
      // Beats from i as j received them.
      Arrivals& a = *arrivals[j][i];
      Wire& w = *wires[i][j];
      std::lock_guard lock(a.mutex);
      js << (firstLink ? "" : ",") << "{\"from\":" << i << ",\"to\":" << j << ",\"datagrams\":" << w.datagrams.load()
         << ",\"bytes\":" << w.bytes.load() << ",\"dropped\":" << w.dropped.load() << ",\"delay\":[";
      firstLink = false;
      for (int b = 0; b < beats; ++b) {
        const auto it = a.beatAt.find(b);
        js << (b ? "," : "") << (it == a.beatAt.end() ? -1.0 : it->second - sentAt[i][b]);
      }
      js << "],\"bytesPerBeat\":[";
      for (std::size_t s = 0; s < w.bytesPerBeat.size(); ++s) {
        js << (s ? "," : "") << w.bytesPerBeat[s];
      }
      js << "],\"burstMs\":";
      js << (i == 0 && burstSentAt >= 0 && a.burstDoneAt >= 0 ? a.burstDoneAt - burstSentAt : -1.0);
      js << "}";
    }
  }
  js << "]}\n";

  if (o.out.empty()) {
    std::fputs(js.str().c_str(), stdout);
  } else {
    std::ofstream f(o.out, std::ios::app);
    f << js.str();
  }
  std::fflush(stdout);
  // The connectors' goodbyes take a round trip each and change nothing measured here.
  std::_Exit(0);
}
