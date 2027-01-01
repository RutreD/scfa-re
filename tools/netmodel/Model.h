// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The model of docs/measurements/NETWORK_MEASUREMENTS.md ("The model"): a link, the copies each way of connecting sends
// of a message, and what a player sees. Every function here is one formula of that section; the comments name it.

#include "netmodel/Dist.h"
#include "netmodel/Values.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace scfa::netmodel
{
  inline constexpr double kBeatMs = 100.0;
  inline constexpr double kPauseMs = 150.0;
  /**
   * How far the issue thread runs past the last beat run while it waits (SimDriver.cpp: 2000 ms, at most 99).
   */
  inline constexpr std::size_t kAheadBeats = 20;

  /**
   * The quantiles a cell's distributions are reported at: 1 % to 99 % in steps of 1, then 99.5 and 99.9.
   */
  [[nodiscard]] std::vector<double> Quantiles();
  /**
   * The bench report's lags: 50 to 1500 ms in steps of 25.
   */
  [[nodiscard]] std::vector<double> Lags();

  /**
   * Constants measured once, on the `lan` profile, and used everywhere else: the time a message spends in the program's
   * own threads and timers before and after the network (the bench's 1 ms loops, the connector's thread).
   */
  struct Calibration
  {
    double epsPlain = 1.4;
    double epsChannel = 1.4;
    double epsServer = 1.0;
    /**
     * The server's time from a tick's start to its view on the network (0 in the bench, measured in the lab).
     */
    double serverTickMs = 0.0;
    /**
     * Datagrams a second on the server's link besides the views (acks, keepalives): down to the client, and all the
     * client sends up (its acks of the views, the orders, keepalives). Counted on the `lan` profile.
     */
    double serverExtraDown = 8.0;
    double clientUp = 14.5;
  };

  // --- The link -----------------------------------------------------------------------------------------------------

  struct Link
  {
    double latency = 0.0;
    /**
     * `fixed`: the part of `latency` without jitter (client-server in the lab: the server's own line), so the lab's
     * netem floor at 0 ms applies to the home connections' share alone.
     */
    double fixed = 0.0;
    double jitter = 0.0;
    double loss = 0.0;
    double burst = 0.0;
    double bandwidthKbps = 0.0;
    std::vector<std::pair<double, double>> partitions;
    /**
     * netem's jitter table (values in standard deviations), for the lab's links: each home connection on the way adds
     * d_h + sigma_h t, t drawn from the table, never below 0. Empty: the bench's uniform +- J.
     */
    std::vector<double> table;
    /**
     * The jitter (sigma, ms) of each home connection a datagram crosses, when `table` is set; the latency is shared
     * evenly between them.
     */
    std::vector<double> homes;
    /**
     * Datagrams of other links that go through the same loss chain for each one of this link's (a home connection
     * carries the traffic to every other player): the chain moves that much faster between two copies.
     */
    double share = 0.0;
    /**
     * Datagrams may pass each other (netem delays each on its own); the bench's wire keeps their order.
     */
    bool reorder = false;
    /**
     * The link is a libjuice ICE connection that checks consent (RFC 7675): the lab's native ICE, not the bench.
     */
    bool consent = false;
    /**
     * With libjuice's consent_from_requests (net_NativeNetConsent 1): the peer's own checks renew consent too.
     */
    bool consentRequests = false;
    /**
     * Our netlink's echo watchdog (Link.cpp, as FAF's Java adapter): the offerer of each link drops it after 10 s
     * without an echo answer; the lab's native ICE. With `aliveData` any datagram from the peer counts.
     */
    bool echo = false;
    /**
     * net_NativeNetAlive 1: any datagram from the peer keeps the link alive for the echo watchdog.
     */
    bool aliveData = false;
    /**
     * Native ICE with the beat round: the acknowledgements ride in the beats' ordered stream (Server::streamAcks).
     * `streamacks`, on by default with `ackround`; 0 gives the earlier model, beats alone in the stream.
     */
    bool streamAcks = false;
    /**
     * ChannelConfig::reorderPersist on native ICE's channels (`reorderpersist`, 16 when read from a predict line as the
     * game channel keeps the default; 0: the reordering allowance only grows, as in the lab's builds before
     * 2026-12-07).
     */
    std::uint32_t reorderPersist = 0;
    /**
     * The game's own beat round (CClientManagerImpl::EveryoneResponsiveSince): a beat runs once every player knows
     * every other player has every player's beat, from their acks (CLIMSG_Ack) in the same streams; so two legs, the
     * beat to B and B's ack on to the others. The lab's games; the bench sends beats alone.
     */
    bool ackRound = false;

    [[nodiscard]] static Link FromRun(const JsonNode& run);

    /**
     * The one-way delay's law: U(L - J, L + J) on the bench; on the lab's links the sum over the home connections
     * crossed of max(0, L/h + sigma_h t), t from netem's table.
     */
    [[nodiscard]] Dist OneWayDist() const;
    /**
     * The quickest one-way delay that still happens (the 0.5 % quantile): what a buffer measures lateness from.
     */
    [[nodiscard]] double Quickest() const;
    /**
     * Gilbert-Elliott (the bench's Wire::Lost): to good a = 1/b, to bad c = p a / (1 - p), lambda = 1 - a - c.
     */
    [[nodiscard]] double Lambda() const;
    /**
     * pi(dn) = p + (1 - p) lambda^dn: a datagram dn datagrams after a lost one is lost too.
     */
    [[nodiscard]] double LossAfterLoss(double dn) const;
    /**
     * P(n datagrams in a row all get through): (1 - p) (1 - c)^(n - 1), (1 - p)^n when losses are independent.
     */
    [[nodiscard]] double NoneLost(double n) const;
    /**
     * The one-way delay's range: L +- J, uniform.
     */
    [[nodiscard]] std::pair<double, double> OneWay() const;
    [[nodiscard]] double RoundTrip() const
    {
      return 2.0 * latency;
    }
  };

  /**
   * netem's distribution table (iproute2's tc/<name>.dist): 4,096 values in units of 1/8192 of a standard deviation.
   */
  [[nodiscard]] std::vector<double> ReadNetemTable(const std::string& path);

  // --- Copies of a message ------------------------------------------------------------------------------------------

  /**
   * When each copy of one message leaves, from the first (`at[0] = 0`), and how many datagrams the sender puts on the
   * same wire per millisecond (which decides how far apart in the loss chain two copies are).
   */
  struct Copies
  {
    std::vector<double> at;
    double perMs = 0.0;

    /**
     * How far apart in the loss chain two copies dt apart are: the datagrams sent between them (this link's and, on a
     * shared home connection, the other links'), plus one.
     */
    [[nodiscard]] double Steps(
      const double dt,
      const double share
    ) const
    {
      return perMs * share * dt + 1.0;
    }
  };

  /**
   * D = h + t_K + delta: K is the first copy that gets through, P(K = k) = P(copies 0..k-1 lost) (1 - pi_k), pi_0 = p
   * and pi_k = pi(r (t_k - t_(k-1)) + 1) after that; delta ~ U(L - J, L + J).
   */
  [[nodiscard]] Dist Delivery(const Link& link, const Copies& copies, double hold);

  /**
   * Copies sent on average: copy k leaves unless the ack of an earlier copy is back by t_k (the ack takes a round trip
   * plus the ack delay and is itself lost with probability p).
   */
  [[nodiscard]] double CopiesSent(const Link& link, const Copies& copies, double ackMs);

  // --- The setups ---------------------------------------------------------------------------------------------------

  struct Shipped
  {
    double sendDelay = 0.0;
    bool flush = false;
    bool fast = false;
    double fastPings = 0.0;
    double fastAck = 0.0;
    double ackDelay = 0.0;
    double minResend = 0.0;
    double maxResend = 0.0;
    double bias = 0.0;
    double mult = 0.0;
    double rate = 0.0;
    double backlog = 0.0;
    /**
     * Issue #529 (B2): each datagram sent once more this many ms after its first send, which a peer on any build drops
     * as a repeat by its sequence number; 0: not at all (`net_DuplicateGapMs`, the model's name).
     */
    double dupGap = 0.0;
  };

  struct Channel
  {
    std::uint32_t repeats = 0;
    double gap = 0.0;

    /**
     * Repeats that leave before `t` ms (at g, 3g, 7g, ...).
     */
    [[nodiscard]] std::size_t AtBefore(double t) const;
  };

  /**
   * One home line's loss in one direction over time, shared by every link that crosses it: netem's Gilbert-Elliott
   * chain stepped once per `slotMs` (about the time between two datagrams on that line), so a run of losses on a
   * player's line hits its links to every other player together, as in the lab. Used where losses come in runs; with
   * independent losses which datagram shares a line changes nothing.
   */
  struct LineLoss
  {
    double slotMs = 0.0;
    std::shared_ptr<const std::vector<std::uint8_t>> bad;

    LineLoss(double loss, double burst, double slot, double ms, std::uint64_t seed);
    [[nodiscard]] bool At(double t) const;
  };

  struct Server
  {
    double view = 0.0;
    double spread = 0.0;
    double ackDelay = 0.0;
    /**
     * The channels' least resend timeout (ChannelConfig::minRtoUs): the floor of the simulated timeout.
     */
    double minRto = 0.0;
    bool interp = false;
    bool adaptive = false;
    std::int32_t floor = 0;
    std::int32_t max = 0;
    std::int32_t synth = 0;
    double apm = 0.0;
    /**
     * Datagrams a second from the server to this client when known (the lab's server log); else 10 n + extra.
     */
    std::optional<double> downRate;
    /**
     * The channel's reliable repeats (ChannelConfig::reliableRepeats; native ICE: net_GameChannelRepeats) and the first
     * gap (redundantRepeatUs; net_GameChannelRepeatMs): copy j of a new datagram at g (2^(j+1) - 1) while it is
     * unacked. For the server's player links the row's srepeats (0 unless the row sets it, as the bench's client-server
     * cells; the server itself repeats 2 times since 9 December, `--view-repeats`).
     */
    std::uint32_t repeats = 0;
    double repeatGap = 0.0;
    /**
     * Issue #529: after each view the client doesn't read its socket for this long (it decodes the view on the thread
     * that reads; the lab's test player 15 ms early in a game, 60-80 ms later); what arrives meanwhile is seen, and
     * acknowledged, when it ends. 0: read at once (the link's own thread, `net_ServerLinkThread`).
     */
    double readBlock = 0.0;
    /**
     * Issue #529: ChannelConfig::reorderPersist: after this many datagrams counted lost with none spurious, the
     * reordering allowance goes back to its start. 0: it only grows (the server before the fix).
     */
    std::uint32_t reorderPersist = 0;
    /**
     * Issue #529: the sim's full Lua collection every 70th tick (SimTick.cpp, the shipped cycle) runs before the beat's
     * views are taken, so that beat's view leaves this many ms late (`servergc`; the lab's 4-player AI game: about 55
     * ms early on, 105-110 ms from minute 8), and the next one `servergcnext` ms late. 0: no collection.
     */
    double gcMs = 0.0;
    double gcNextMs = 0.0;
    /**
     * `servergcspread`: each collection's delay is lognormal with median `servergc` and this sigma (S2: 0.15 in the
     * first 5 minutes, 0.24-0.38 later); 0: always `servergc`. The next beat's scales with it.
     */
    double gcSpread = 0.0;
    /**
     * `servergclist=a:b:c:d,...`: a game's own collections in order, how late each one's beat and the beats after it
     * left (ms), replayed in turn and over again; in place of `servergc`, `servergcnext` and `servergcspread`.
     */
    std::vector<std::vector<double>> gcList;
    /**
     * `viewlist=a,b,...`: the game's mean view size (bytes) minute by minute, in place of `view` for the views drawn
     * beat by beat, replayed in turn and over again. The server's views grow as a game goes on (5 KB/s a player in
     * minute 2 to 57 KB/s in minute 10 of the lab's 4-player games), and a view of more datagrams is more often hit.
     */
    std::vector<double> viewList;
    /**
     * `timeoutcopy=g` (ms): the server copies each range it resends after a resend timeout once, g ms after the resend,
     * unless acked by then (`--timeout-copy-ms`, 20 by default since 8 December); 0: none.
     */
    double timeoutCopy = 0.0;
    /**
     * `beat=s`: the share of ticks whose beat message (ServerNet's ESeatMessage::Beat, unreliable) goes in a datagram
     * of its own, which the player acknowledges: 0.97 for the game server (lab link lines, C-131), 0 for a bench row
     * run with `beatmsg=none` and for the lockstep links, which have no such message.
     */
    double beat = 0.0;
    /**
     * `ackonly=r` (a second): on a link with the beat message, the server's ack-only datagrams, which the player does
     * not acknowledge: 3.15 a second in the lab (939-954 in 300 s per player, C-131); a bench row gives its own count.
     * With the beat, these and the beats are the link's other datagrams: what the measured rate holds beyond them is
     * resends, which the model makes itself (C-139).
     */
    double ackOnly = 0.0;
    /**
     * Lockstep on native ICE only: the other players' acknowledgements on this link, each a reliable message in the
     * same ordered stream as the beats (`CClientBase`: a client acks a peer's beat when that beat is queued, to every
     * other client). This many per beat, each written when one other player's previous beat reaches the sender: a
     * one-way delay after that beat left, plus the channel's repeat schedule for each copy lost on the way. A beat is
     * handed on only after every message sent before it, so a lost acknowledgement holds the beat behind it; one that
     * waits for the send delay when the next beat leaves goes in the beat's own datagram (`streamHold`). 0: none
     * (client-server; the earlier lockstep model).
     */
    std::uint32_t streamAcks = 0;
    /**
     * How long a written message waits for others before it leaves (net_SendDelay; CNetUDPConnection::Write sets the
     * send time once, at the first message). A beat flushes at once (net_FlushBeats), taking whatever waits with it in
     * one datagram; acknowledgements that leave on the timer leave together, one datagram for all of them.
     */
    double streamHold = 0.0;
    /**
     * Datagrams a second that share this link's download loss chain but belong to other channels (native ICE: the
     * sender's datagrams to its other peers through the same home line). They move the chain and nothing else: this
     * channel's receiver never acknowledges them, so they find none of its losses.
     */
    double foreignRate = 0.0;
    /**
     * Native ICE with losses in runs: the four lines a link crosses (sender's upload, receiver's download, and back:
     * receiver's upload, sender's download), shared with the other links on them; nothing: one chain per wire.
     */
    std::optional<std::array<LineLoss, 4>> lines;
  };

  /**
   * Native ICE: the game's messages on the net channel, written by the connection below it.
   */
  struct GameChannel
  {
    Channel channel;
    Shipped shipped;
  };

  using Setup = std::variant<Shipped, GameChannel, Server>;

  /**
   * The setup a bench run used, from its JSON line (carrier, flush and console variables; the engine's defaults for
   * anything not set).
   */
  [[nodiscard]] std::optional<Setup> SetupFromRun(const JsonNode& run);

  /**
   * The shipped connection's copies: resend i after R_i = clamp(2^min(i,3) (P m + B), R_min, R_max), P the ping (round
   * trip plus the peer's wait before answering), the first one after max(1.15 P, 10) with fast resend.
   */
  [[nodiscard]] Copies ShippedCopies(const Link& link, const Shipped& shipped);

  /**
   * Native ICE's copies: repeats g, 3g, 7g, ... (the gap doubles), the copy loss detection sends once a later datagram
   * is acked and 9/8 of a round trip has passed, then the timeout's, doubling.
   */
  [[nodiscard]] Copies ChannelCopies(const Link& link, const Channel& channel);

  // --- Lockstep: pacing, stalls, the order delay
  // ----------------------------------------------------------------------

  /**
   * Frozen ms and pauses of 150 ms or more: of a run, or (as LagStall) a minute and ten minutes.
   */
  struct Stall
  {
    double ms = 0.0;
    std::size_t pauses = 0;
  };

  struct LagStall
  {
    double lag = 0.0;
    double ms = 0.0;
    double pauses = 0.0;
  };

  /**
   * The order on screen at one lag.
   */
  struct LagOrder
  {
    double lag = 0.0;
    double p50 = 0.0;
    double p99 = 0.0;
  };

  /**
   * The game's pacing (CSimDriver::ThreadRun): beat k leaves at I_k, when beat k - m has run (m = ceil(lag / 100)),
   * I_k = E_(k-m) + 100 m - lag; it arrives d_k after it left and not before beat k - 1 (the stream keeps order),
   * A_k = max(I_k + d_k, A_(k-1)); it runs once it is in and 100 ms after beat k - 1, E_k = max(E_(k-1) + 100, A_k). A
   * late beat stalls the game, and the beats after it leave later by as much, so each starts with the full lag.
   */
  [[nodiscard]] Stall Pace(const std::vector<double>& delays, double lag);

  struct AheadStall
  {
    Stall stall;
    /**
     * Order delays sampled every 25 ms of the run.
     */
    std::vector<double> orders;
  };

  /**
   * The issue thread's whole rule (CSimDriver::ThreadRun, SimDriver.cpp): with j the last beat run, beat k is due at
   * E_j + 100 (k - j) - lag, and while j stands still (a stall) the thread keeps issuing as the due times pass, up to
   * `ahead` beats past j (two seconds' worth, 20 at the normal rate). So I_k = the first t with t >= E_j(t) + 100 (k -
   * j(t)) - lag and k - j(t) <= ahead, j(t) the last beat run by t; A_k and E_k as in `Pace`. An order given at t goes
   * into the next beat to be issued, k with I_(k-1) < t <= I_k, and is on screen when that beat runs: E_k - t. In a
   * stalled game orders land up to `ahead` beats out, each beat as long as the game's beats are then. `Pace` is this
   * rule with the stall's issuing left out (I_k = E_(k-m) + 100 m - lag).
   */
  [[nodiscard]] AheadStall PaceAhead(const std::vector<double>& delays, double lag, std::size_t ahead);

  /**
   * The earlier bench report's pacing (report.py `pace` before #529): every beat's delay counted from the moment the
   * bench sent it, S_k = 100 k, and a beat a stalled game sends later no sooner than the quickest delivery after it,
   * A_k = max(S_k + d_k, I_k + d_min). Right for an outage or a large order, which hold the network until a moment
   * whatever is sent; for independent losses it gives every beat after a stall that stall as extra slack, so a run
   * stalls about once, by its slowest delivery less the lag.
   */
  [[nodiscard]] Stall PaceFixed(const std::vector<double>& delays, double lag);

  /**
   * The shortest lag with at most 60 ms frozen a minute and one pause in ten.
   */
  [[nodiscard]] std::optional<double> LagNeeded(const std::vector<LagStall>& byLag);

  /**
   * A one-off event in a run: no connection for `outageMs`, or a large order of `burstBytes`.
   */
  struct Event
  {
    double outageMs = 0.0;
    double burstBytes = 0.0;

    [[nodiscard]] static std::optional<Event> FromRun(const JsonNode& run, const Link& link);
  };

  struct LockstepPrediction
  {
    double hold = 0.0;
    double p50 = 0.0;
    double p99 = 0.0;
    /**
     * (stall ms/min, pauses per 10 min): the first-order formula 600 E[(Dmax - lag)+], 6000 P(Dmax > lag + 150).
     */
    std::vector<LagStall> byLag;
    /**
     * The same through the pacing recursion on delays drawn from the model.
     */
    std::vector<LagStall> byLagPaced;
    /**
     * `PaceAhead`: (stall ms/min, pauses per 10 min), and the order on screen p50, p99 in ms.
     */
    std::vector<LagStall> byLagAhead;
    std::vector<LagOrder> orderByLag;
    std::optional<double> lagNeeded;
    std::optional<double> lagNeededPaced;
    double copies = 0.0;
    double datagramsPerS = 0.0;
    std::optional<double> stallEventMs;
    std::vector<double> deliveryQ;
    /**
     * Frozen a minute by connections libjuice drops (a part of every byLag figure).
     */
    double consentMs = 0.0;
    /**
     * Share of beats on one wire in the delay bands [80, 200), [200, 420), [420, 900), 900+: simulated, and from F_A.
     */
    std::vector<double> wireBands;
    std::vector<double> distBands;
    /**
     * The delivery a beat sees in the stream, after waiting for the beats before it: F_A(x) = prod_j F_D(x + 100 j).
     */
    double streamP99 = 0.0;
  };

  [[nodiscard]] LockstepPrediction PredictLockstep(
    const Link& link,
    const Setup& setup,
    std::uint32_t players,
    const Calibration& calibration,
    const std::optional<Event>& event
  );

  /**
   * What one drop of an ICE connection freezes, by libjuice's consent check and by our echo watchdog.
   */
  inline constexpr double kConsentReconnectMs = 6200.0;
  inline constexpr double kEchoReconnectMs = 1400.0;

  /**
   * libjuice's consent checks (RFC 7675): every 4 to 6 s each end of each link asks the other, and drops the connection
   * after 30 s without an answer, so after 6 checks in a row fail. A check fails when the request or the answer is
   * lost, f = 1 - (1 - p)^2. Each end starts a run of 6 failures (1 - f) f^6 times per check, 12 checks a minute; a
   * dropped link freezes everyone until it is up again: 21 drops in three lab games at 16 % loss on every home
   * connection were down 5.5 s and froze the game 6.2 s each (drop_cost.py over the link logs; the lab with fixed
   * neighbour entries; the 12.5 s measured before included the lab's ARP holds): frozen per minute = n (n - 1) 12 (1 -
   * f) f^6 6,200 ms. Those three games froze 9.8 s a minute; this term says 7.1. With consent_from_requests
   * (net_NativeNetConsent 1) the peer's own check, one per 4 to 6 s too, renews consent when it arrives (it crosses
   * once, lost with p), so a period counts as failed only when both fail: f becomes f p. Seven 12 % lab games without
   * it: 10 failures, all "Consent expired", 1.43 a game against this term's 1.3. Five more without it: 8 drops (0.46 a
   * minute, the term 0.35); with it, none in five games.
   */
  [[nodiscard]] double ConsentDropMsPerMin(const Link& link, std::uint32_t players);

  /**
   * Our netlink's echo watchdog (Link.cpp): the offerer of each link sends an echo every second and drops the link when
   * no answer came for 10 s. An answer arrives a second after the one before it, so the link drops when 9 echo round
   * trips in a row fail, f = 1 - (1 - p)^2 each: (1 - f) f^9 runs a second, on n (n - 1) / 2 links. A drop costs less
   * than a consent drop (the link is offered again at once): three lab games at 16 % loss on every home connection,
   * consent on, aliveData off, had 3 "no echo answer" drops in 9 minutes (0.33 a minute against this term's 0.36), and
   * the two the link logs show froze the game 0.8 and 2.0 s, 1.4 on average (drop_cost.py; fixed neighbour entries).
   * With aliveData (net_NativeNetAlive 1) the game's own datagrams, about 20 a second, answer too: no drop in three
   * games.
   */
  [[nodiscard]] double EchoDropMsPerMin(const Link& link, std::uint32_t players);

  // --- Client-server ------------------------------------------------------------------------------------------------

  /**
   * What the client's own display code made of the model's views.
   */
  struct DisplayFigures
  {
    double stallPerMin = 0.0;
    double stallLeftPerMin = 0.0;
    double depth = 0.0;
    double wait = 0.0;
  };

  struct ServerPrediction
  {
    double viewP50 = 0.0;
    double viewP99 = 0.0;
    /**
     * The display's mean depth in beats, and P(depth = k) for k = 0..=10.
     */
    double depth = 0.0;
    std::vector<double> depthP;
    double latenessQ50 = 0.0;
    double latenessQ95 = 0.0;
    double orderP50 = 0.0;
    double orderP99 = 0.0;
    double stallRealPerMin = 0.0;
    double stallPerMin = 0.0;
    double downKbs = 0.0;
    double upKbs = 0.0;
    std::optional<double> eventStallMs;
    std::optional<double> eventOrderWaitMs;
    /**
     * After an outage the display is T behind and catches up at most 15 % faster than real time
     * (wld_SkewRateAdjustMax 1.15): T / 0.15 seconds with orders late by max(0, T - 0.15 t) at t seconds after it.
     */
    std::optional<double> eventCatchupS;
    std::vector<double> orderQ;
    /**
     * The model beat by beat (SimulateViews) through the client's own display code (`scfa_netbench carrier=display`,
     * when
     * `--display <scfa_netbench>` is given): frozen ms a minute as the display counts it, the same less the made-up
     * beats' cover from the moments real beats were shown (as the lab measures it), the mean depth, the mean wait.
     */
    std::optional<DisplayFigures> sim;
  };

  /**
   * Client-server, the formulas of "The model": the display's depth
   *   d = clamp(ceil((Q95(A) - Q50(A)) / 100 + 0.3), floor, max), A the views' head-of-line lateness,
   * an order on screen after O = D_up + W + T_s + q + Q50 + 100 d + F (W ~ U(0, 100) the wait for the next tick, q the
   * quickest view, Q50 the median lateness: the display holds d views behind the newest one in, F ~ U(0, 16.7) the
   * frame), and the picture still for 600 n p/b E[(eps + delta + X_R - q - Q50 - 100 (d + s))+] ms a minute (s made-up
   * beats; s = 0 for the real views alone), X_R the recovery of a run of R lost datagrams.
   */
  [[nodiscard]] ServerPrediction PredictServer(
    const Link& link,
    const Server& server,
    const Calibration& calibration,
    const std::optional<Event>& event
  );

  /**
   * The server's views beat by beat, the model's own assumptions drawn in time order: tick k's view leaves at 100 k as
   * n datagrams (n from the log-normal view size), the link's other datagrams evenly between; each moves the download's
   * Gilbert-Elliott chain one step and is lost in its bad state, and one that gets through takes eps + delta (in order
   * on an ordered link). The client acks within the ack delay of a datagram coming in, one ack for all that came
   * meanwhile, on the upload's own loss chain. The server finds losses by NetChannel's rules (NetChannel.cpp
   * DetectLoss): a datagram is lost once one sent `thr` later is acked (thr starts at 3), or once one after it is acked
   * and it is e/8 of a round trip old (e starts at 9), or when it is older than the timeout; a datagram counted lost
   * whose ack comes after all raises thr to its distance + 1 (up to 64) or e by one (up to 16), and neither comes down.
   * A lost datagram goes again at once. A view is in when all its datagrams are, and handed on in order. Returns each
   * view's arrival in ms.
   */
  [[nodiscard]] std::vector<double> SimulateViews(
    const Link& link,
    const Server& server,
    const Calibration& calibration,
    std::size_t beats,
    std::uint64_t seed
  );

  /**
   * What the command line sets for the whole run.
   */
  struct Switches
  {
    /**
     * The channel's time threshold for loss detection in eighths of a round trip: 9 at the start, raised by one for
     * each loss it counted too early, up to 16 (NetChannel.cpp kMaxReorderTimeEighths), never lowered.
     */
    double reorderEighths = 9.0;
    /**
     * `--loss-rules simple`: the server resends a lost datagram once an ack shows a later one in and 9/8 RTT have
     * passed since it left, with no count rule, no timeout and nothing raised (the formulas' assumption).
     */
    bool simpleLossRules = false;
    /**
     * The display bench, when given (`--display <scfa_netbench>`).
     */
    std::optional<std::string> displayBench;
  };
  extern Switches gSwitches;
} // namespace scfa::netmodel
