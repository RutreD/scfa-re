// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "netmodel/Model.h"

#include "netmodel/Measure.h"
#include "netmodel/Numbers.h"

#include "platform/Process.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <system_error>

namespace scfa::netmodel
{
  Switches gSwitches;

  namespace
  {
    constexpr std::uint64_t kFirstSeed = 0x5eed;

    std::vector<std::string> Split(
      const std::string& text,
      const char separator
    )
    {
      std::vector<std::string> parts;
      std::size_t from = 0;
      for (;;) {
        const std::size_t to = text.find(separator, from);
        parts.push_back(text.substr(from, to - from));
        if (to == std::string::npos) {
          return parts;
        }
        from = to + 1;
      }
    }

    /**
     * The numbers of a list; what is none is left out.
     */
    std::vector<double> NumbersOf(
      const std::string& text,
      const char separator
    )
    {
      std::vector<double> numbers;
      for (const std::string& part : Split(text, separator)) {
        const std::size_t first = part.find_first_not_of(" \t\r\n");
        const std::size_t last = part.find_last_not_of(" \t\r\n");
        if (first == std::string::npos) {
          continue;
        }
        if (const auto value = ParseNumber(std::string_view(part).substr(first, last - first + 1))) {
          numbers.push_back(*value);
        }
      }
      return numbers;
    }

    void Print(
      const std::string& line
    )
    {
      (void)std::fprintf(stderr, "%s\n", line.c_str());
    }

    double Sum(
      const std::vector<double>& values
    )
    {
      double sum = 0.0;
      for (const double value : values) {
        sum += value;
      }
      return sum;
    }

    /**
     * How many beats a lag is, at least one.
     */
    std::size_t BeatsOf(
      const double lag
    )
    {
      return std::max<std::size_t>(Whole<std::size_t>(std::ceil(lag / kBeatMs)), 1);
    }

    double BeatAt(
      const std::size_t k
    )
    {
      return static_cast<double>(k) * kBeatMs;
    }
  } // namespace

  std::vector<double> Quantiles()
  {
    std::vector<double> q;
    for (int i = 1; i <= 99; ++i) {
      q.push_back(i / 100.0);
    }
    q.push_back(0.995);
    q.push_back(0.999);
    return q;
  }

  std::vector<double> Lags()
  {
    std::vector<double> lags;
    for (int i = 0; i <= 58; ++i) {
      lags.push_back(50.0 + 25.0 * i);
    }
    return lags;
  }

  // --- The link -----------------------------------------------------------------------------------------------------

  std::vector<double> ReadNetemTable(
    const std::string& path
  )
  {
    std::ifstream in(path);
    if (!in) {
      throw std::runtime_error(path + ": it cannot be read");
    }
    std::vector<double> table;
    std::string line;
    while (std::getline(in, line)) {
      const std::size_t first = line.find_first_not_of(" \t\r");
      if (first == std::string::npos || line[first] == '#') {
        continue;
      }
      std::ranges::replace(line, '\t', ' ');
      for (const double value : NumbersOf(line, ' ')) {
        table.push_back(value / 8192.0);
      }
    }
    return table;
  }

  Dist Link::OneWayDist() const
  {
    if (table.empty() || homes.empty()) {
      const auto [low, high] = OneWay();
      return Dist::Uniform(low, high);
    }
    const double per = (latency - fixed) / static_cast<double>(homes.size());
    std::optional<Dist> total;
    for (const double sigma : homes) {
      Dist d;
      const double weight = 1.0 / static_cast<double>(table.size());
      for (const double t : table) {
        d.AddPoint(std::fmax(per + sigma * t, 0.0), weight);
      }
      total = total ? total->Convolved(d) : std::move(d);
    }
    if (fixed > 0.0) {
      Dist d;
      d.AddPoint(fixed, 1.0);
      return total->Convolved(d);
    }
    return *std::move(total);
  }

  double Link::Quickest() const
  {
    return table.empty() || homes.empty() ? OneWay().first : OneWayDist().Quantile(0.005);
  }

  Link Link::FromRun(
    const JsonNode& run
  )
  {
    const auto number = [&run](const char* const key) {
      return NumberAt(run, key, 0.0);
    };
    Link link;
    if (const JsonNode* const partitions = run.Get("partitions"); partitions != nullptr) {
      for (const JsonNode& p : partitions->items) {
        if (
          p.items.size() >= 2 && p.items[0].kind == JsonNode::Kind::Number && p.items[1].kind == JsonNode::Kind::Number
        ) {
          link.partitions.emplace_back(p.items[0].number, p.items[1].number);
        }
      }
    }
    link.latency = number("latency");
    link.fixed = Within(number("fixed"), 0.0, link.latency);
    link.jitter = number("jitter");
    link.loss = number("loss");
    link.burst = std::fmax(number("burst"), 1.0);
    link.bandwidthKbps = number("bandwidth");
    if (const std::string* const path = TextAt(run, "netemtable"); path != nullptr) {
      link.table = ReadNetemTable(*path);
    }
    const auto sigma = NumberAt(run, "sigma");
    const auto homes = NumberAt(run, "homes");
    if (sigma && homes) {
      link.homes.assign(Whole<std::size_t>(*homes), *sigma);
    }
    link.share = std::fmax(NumberAt(run, "share", 1.0), 1.0);
    link.reorder = FlagAt(run, "reorder");
    link.consent = FlagAt(run, "consent");
    link.consentRequests = FlagAt(run, "consentreq");
    link.echo = FlagAt(run, "echo");
    link.aliveData = FlagAt(run, "alivedata");
    link.ackRound = FlagAt(run, "ackround");
    link.streamAcks = FlagAt(run, "streamacks", link.ackRound);
    link.reorderPersist = Whole<std::uint32_t>(NumberAt(run, "reorderpersist", 16.0));
    return link;
  }

  double Link::Lambda() const
  {
    const double p = Within(loss, 0.0, 0.999);
    if (burst <= 1.0 || p <= 0.0) {
      return 0.0;
    }
    const double a = 1.0 / burst;
    const double c = p * a / (1.0 - p);
    return 1.0 - a - c;
  }

  double Link::LossAfterLoss(
    const double dn
  ) const
  {
    const double p = loss;
    if (p <= 0.0) {
      return 0.0;
    }
    const double lambda = Lambda();
    if (lambda <= 0.0) {
      return p;
    }
    return p + (1.0 - p) * std::pow(lambda, std::fmax(dn, 1.0));
  }

  double Link::NoneLost(
    const double n
  ) const
  {
    const double p = Within(loss, 0.0, 0.999);
    if (p <= 0.0) {
      return 1.0;
    }
    if (burst <= 1.0) {
      return std::pow(1.0 - p, n);
    }
    const double c = p / burst / (1.0 - p);
    return (1.0 - p) * std::pow(1.0 - c, std::fmax(n - 1.0, 0.0));
  }

  std::pair<double, double> Link::OneWay() const
  {
    return {std::fmax(latency - jitter, 0.0), latency + jitter};
  }

  // --- Copies of a message ------------------------------------------------------------------------------------------

  namespace
  {
    /**
     * The chance that copy k is lost when the ones before it were.
     */
    double LossOfCopy(
      const Link& link,
      const Copies& copies,
      const std::size_t k
    )
    {
      return k == 0 ? link.loss : link.LossAfterLoss(copies.Steps(copies.at[k] - copies.at[k - 1], link.share));
    }

    /**
     * When datagrams can pass each other, a message is in when its first copy to arrive is, lost or not the ones
     * before: F_D(x) = 1 - E[prod_k (1 - (1 - L_k) F_delta(x - h - t_k))], L_k copy k's loss on the chain, worked out
     * copy by copy over the chain's two states (lost, through): alpha_k(lost) = alpha_(k-1)(lost) pi(n_k) +
     * alpha_(k-1)(through) p (1 - lambda^n_k), alpha_k(through) = [alpha_(k-1)(lost) (1 - pi(n_k)) +
     * alpha_(k-1)(through) (1 - p (1 - lambda^n_k))] (1 - F_delta(x - h - t_k)), P(not in by x) = alpha_K(lost) +
     * alpha_K(through). A copy whose ack is back leaves no later than the message is in, so the copies a sender skips
     * don't change the first arrival.
     */
    Dist DeliveryRacing(
      const Link& link,
      const Copies& copies,
      const double hold
    )
    {
      const std::vector<double> f = link.OneWayDist().Cdf();
      const auto at = [&f](const std::size_t x, const double shift) {
        const auto bins = Whole<std::ptrdiff_t>(std::round(shift / kStep));
        const std::ptrdiff_t j = static_cast<std::ptrdiff_t>(x) - bins;
        return j < 0 ? 0.0 : f[std::min(static_cast<std::size_t>(j), f.size() - 1)];
      };
      const double p = link.loss;
      const double lambda = link.Lambda();
      std::vector<double> lost(kBins, p);
      std::vector<double> through(kBins);
      for (std::size_t x = 0; x < kBins; ++x) {
        through[x] = (1.0 - p) * (1.0 - at(x, hold + copies.at[0]));
      }
      for (std::size_t k = 1; k < copies.at.size(); ++k) {
        const double steps = copies.Steps(copies.at[k] - copies.at[k - 1], link.share);
        const double stay = link.LossAfterLoss(steps);
        const double fall = p > 0.0 ? p * (1.0 - std::pow(lambda, steps)) : 0.0;
        for (std::size_t x = 0; x < kBins; ++x) {
          const double l = lost[x];
          const double t = through[x];
          lost[x] = l * stay + t * fall;
          through[x] = (l * (1.0 - stay) + t * (1.0 - fall)) * (1.0 - at(x, hold + copies.at[k]));
        }
      }
      std::vector<double> cdf(kBins);
      for (std::size_t x = 0; x < kBins; ++x) {
        cdf[x] = Within(1.0 - lost[x] - through[x], 0.0, 1.0);
      }
      return Dist::FromCdf(cdf);
    }
  } // namespace

  Dist Delivery(
    const Link& link,
    const Copies& copies,
    const double hold
  )
  {
    if (link.reorder) {
      return DeliveryRacing(link, copies, hold);
    }
    const Dist oneWay = link.OneWayDist();
    Dist d;
    double lostSoFar = 1.0;
    for (std::size_t k = 0; k < copies.at.size(); ++k) {
      const double lose = LossOfCopy(link, copies, k);
      d.AddShifted(oneWay, hold + copies.at[k], lostSoFar * (1.0 - lose));
      lostSoFar *= lose;
    }
    return d;
  }

  double CopiesSent(
    const Link& link,
    const Copies& copies,
    const double ackMs
  )
  {
    std::vector<double> firstOk(copies.at.size(), 0.0); // P(K = j)
    double lostSoFar = 1.0;
    for (std::size_t k = 0; k < copies.at.size(); ++k) {
      const double lose = LossOfCopy(link, copies, k);
      firstOk[k] = lostSoFar * (1.0 - lose);
      lostSoFar *= lose;
    }
    double total = 0.0;
    double lostBefore = 1.0;
    for (std::size_t k = 0; k < copies.at.size(); ++k) {
      double sent = lostBefore; // nothing has got through yet
      for (std::size_t j = 0; j < k; ++j) {
        const double back = copies.at[j] + link.RoundTrip() + ackMs;
        // Got through as copy j: copy k leaves only if the ack isn't back yet, or if it and the acks of the copies
        // since were lost, p^(k - j).
        sent += firstOk[j] * (back > copies.at[k] ? 1.0 : PowWhole(link.loss, static_cast<std::uint32_t>(k - j)));
      }
      total += std::fmin(sent, 1.0);
      lostBefore -= firstOk[k];
    }
    return total;
  }

  // --- The setups ---------------------------------------------------------------------------------------------------

  LineLoss::LineLoss(
    const double loss,
    const double burst,
    const double slot,
    const double ms,
    const std::uint64_t seed
  )
    : slotMs(slot)
  {
    Rng rng(seed);
    const double toGood = 1.0 / std::fmax(burst, 1.0);
    const double toBad = loss / std::fmax(burst, 1.0) / std::fmax(1.0 - loss, 1e-9);
    bool now = rng.Unit() < loss;
    std::vector<std::uint8_t> slots(Whole<std::size_t>(std::ceil(ms / slot)) + 2);
    for (std::uint8_t& one : slots) {
      now = now ? rng.Unit() >= toGood : rng.Unit() < toBad;
      one = now ? 1 : 0;
    }
    bad = std::make_shared<const std::vector<std::uint8_t>>(std::move(slots));
  }

  bool LineLoss::At(
    const double t
  ) const
  {
    return (*bad)[std::min(Whole<std::size_t>(std::fmax(t, 0.0) / slotMs), bad->size() - 1)] != 0;
  }

  namespace
  {
    /**
     * Datagrams a second one native ICE link sends in a 4-player game: the beats, the game's acknowledgements, their
     * routine copies and the channel's own acknowledgements. Measured, not derived: the lab's link counters (link-*.csv
     * `sent`) gave 101-112 a link, median 105-108, in every sweep game from 8 to 20 % loss and on the bursty networks.
     * It sets how long a run of losses lasts on a home line (LineLoss), which decides whether it outlasts a 30 ms copy.
     */
    constexpr double kNativeLinkDatagramsPerS = 106.0;

    /**
     * Ticks between the sim's full Lua collections (SimTick.cpp: `mCurTick % 70`).
     */
    constexpr std::size_t kGcEveryBeats = 70;

    /**
     * A console variable of the run, a text or a number.
     */
    double ConsoleValue(
      const JsonNode& run,
      const char* const name,
      const double fallback
    )
    {
      const JsonNode* const value = Member(run.Get("convars"), name);
      if (value == nullptr) {
        return fallback;
      }
      if (value->kind == JsonNode::Kind::String) {
        return ParseNumber(value->text).value_or(fallback);
      }
      return value->kind == JsonNode::Kind::Number ? value->number : fallback;
    }

    Server ServerFromRun(
      const JsonNode& run
    )
    {
      const auto number = [&run](const char* const key, const double fallback) {
        return NumberAt(run, key, fallback);
      };
      static const JsonNode kNone;
      const JsonNode* const given = run.Get("interp");
      const JsonNode& interp = given != nullptr ? *given : kNone;
      Server s;
      s.view = number("view", 1000.0);
      s.spread = number("viewspread", 0.5);
      s.ackDelay = number("ackdelay", 10.0);
      s.minRto = number("minrto", 50.0);
      s.interp = FlagAt(interp, "enabled", true);
      s.adaptive = FlagAt(interp, "adaptive", true);
      s.floor = Whole<std::int32_t>(NumberAt(interp, "floor", 1.0));
      s.max = Whole<std::int32_t>(NumberAt(interp, "max", 10.0));
      s.synth = Whole<std::int32_t>(NumberAt(interp, "synth", 2.0));
      s.apm = number("apm", 120.0);
      s.downRate = NumberAt(run, "downrate");
      // B6 (issue #529): the server channel's reliable repeats, srepeats (0 when the row doesn't set it, as the bench's
      // own default) and srepeatgap, the first gap in ms.
      s.repeats = Whole<std::uint32_t>(number("srepeats", 0.0));
      s.repeatGap = number("srepeatgap", 30.0);
      s.readBlock = number("readblock", 0.0);
      // ChannelConfig::reorderPersist, the server's default (--reorder-persist); 0: the allowance only grows, as in the
      // lab games before 2026-12-07.
      s.reorderPersist = Whole<std::uint32_t>(number("reorderpersist", 16.0));
      s.gcMs = number("servergc", 0.0);
      s.gcNextMs = number("servergcnext", 0.0);
      s.gcSpread = number("servergcspread", 0.0);
      if (const std::string* const list = TextAt(run, "servergclist"); list != nullptr) {
        for (const std::string& part : Split(*list, ',')) {
          if (std::vector<double> one = NumbersOf(part, ':'); !one.empty()) {
            s.gcList.push_back(std::move(one));
          }
        }
      }
      s.timeoutCopy = number("timeoutcopy", number("tcopy", 0.0)); // the bench row's tcopy; rows before it had none
      // A bench row's beatmsg (0 none, 1 before the view, 2 after it); bench rows before it (they all carry
      // "partitions") had none. A lab game's server sends it: `beat`, 0.97 by default.
      if (const auto message = NumberAt(run, "beatmsg")) {
        s.beat = *message == 0.0 ? 0.0 : 1.0;
      } else {
        s.beat = run.Get("partitions") != nullptr ? 0.0 : number("beat", 0.97);
      }
      // A bench row's own ack-only count (its server channel's, or sent - acked - lost before it was printed).
      if (const JsonNode* const channel = run.Get("serverChannel"); channel != nullptr) {
        const double seconds = std::fmax(number("seconds", 60.0), 1.0);
        if (const auto count = NumberAt(*channel, "ackOnlySent")) {
          s.ackOnly = *count / seconds;
        } else {
          const double sent = NumberAt(*channel, "datagramsSent", 0.0);
          const double acked = NumberAt(*channel, "datagramsAcked", 0.0);
          const double lost = NumberAt(*channel, "datagramsLost", 0.0);
          s.ackOnly = std::fmax(sent - acked - lost, 0.0) / seconds;
        }
      } else {
        s.ackOnly = number("ackonly", 3.15);
      }
      if (const std::string* const list = TextAt(run, "viewlist"); list != nullptr) {
        s.viewList = NumbersOf(*list, ',');
        std::erase_if(s.viewList, [](const double view) {
          return !(view > 0.0);
        });
      }
      return s;
    }
  } // namespace

  std::optional<Setup> SetupFromRun(
    const JsonNode& run
  )
  {
    const std::string carrier = run.String("carrier");
    if (carrier == "server") {
      return ServerFromRun(run);
    }
    if (carrier != "plain" && carrier != "channel") {
      return std::nullopt;
    }
    Shipped shipped;
    shipped.sendDelay = ConsoleValue(run, "net_SendDelay", 25.0);
    shipped.flush = FlagAt(run, "flush");
    shipped.fast = ConsoleValue(run, "net_FastRetransmit", 1.0) != 0.0;
    shipped.fastPings = ConsoleValue(run, "net_FastResendPings", 1.15);
    shipped.fastAck = ConsoleValue(run, "net_FastAckDelay", 5.0);
    shipped.ackDelay = ConsoleValue(run, "net_AckDelay", 25.0);
    shipped.minResend = ConsoleValue(run, "net_MinResendDelay", 100.0);
    shipped.maxResend = ConsoleValue(run, "net_MaxResendDelay", 1000.0);
    shipped.bias = ConsoleValue(run, "net_ResendDelayBias", 25.0);
    shipped.mult = ConsoleValue(run, "net_ResendPingMultiplier", 1.0);
    shipped.rate = ConsoleValue(run, "net_MaxSendRate", 65536.0);
    shipped.backlog = ConsoleValue(run, "net_MaxBacklog", 65536.0);
    shipped.dupGap = ConsoleValue(run, "net_DuplicateGapMs", 20.0);
    if (carrier == "plain") {
      return shipped;
    }
    Channel channel;
    channel.repeats = Whole<std::uint32_t>(ConsoleValue(run, "net_GameChannelRepeats", 5.0));
    channel.gap = ConsoleValue(run, "net_GameChannelRepeatMs", 30.0);
    return GameChannel{channel, shipped};
  }

  Copies ShippedCopies(
    const Link& link,
    const Shipped& shipped
  )
  {
    // The peer answers with an ack after the ack delay, or with its own beat if that leaves first (the two players'
    // beats leave at the same moment of every 100 ms).
    const double ack = shipped.fast ? std::fmin(shipped.ackDelay, shipped.fastAck) : shipped.ackDelay;
    const double ownBeat = Modulo(kBeatMs - Modulo(link.latency, kBeatMs), kBeatMs);
    const double ping = link.RoundTrip() + std::fmin(ack, ownBeat > 0.0 ? ownBeat : kBeatMs);
    const double base = ping * shipped.mult + shipped.bias;
    const auto resend = [&](const std::uint32_t i) {
      return Within(static_cast<double>(1u << std::min(i, 3u)) * base, shipped.minResend, shipped.maxResend);
    };
    Copies copies;
    copies.at.push_back(0.0);
    double t = 0.0;
    // With net_FastRetransmit the peer's ack mask also resends (FastRetransmitFromMask, issue #237): once an ack shows
    // 3 later beats in (beat k + 3 left 300 ms later, is in a one-way trip after, its ack back the ack delay and a
    // one-way trip after that), every ack a round trip or more after the last send sends it again; acks come about
    // every 50 ms (the peer's beats and its acks of ours), so 25 ms on average after that.
    const double maskFrom = 3.0 * kBeatMs + link.RoundTrip() + ack;
    for (std::uint32_t i = 0; i < 12; ++i) {
      double gap = resend(i);
      if (i == 0 && shipped.fast) {
        // A peer whose acks come as late as the shipped game's gets time for them (CNetUDPConnection::PatientResendMs).
        const double patient = shipped.fastAck < shipped.ackDelay ? 0.0 : std::fmin(ping + shipped.ackDelay + 5.0, gap);
        gap = std::fmax(std::fmax(shipped.fastPings * ping, 10.0), patient);
      }
      double next = t + gap;
      if (shipped.fast) {
        next = std::fmin(next, std::fmax(t + std::fmax(link.RoundTrip(), 5.0), maskFrom) + 25.0);
      }
      t = next;
      copies.at.push_back(t);
    }
    // B2: the duplicate leaves whatever the acks say, before any could come back. The engine sends copies only while
    // the connection has resent something in the last net_DuplicateLossySeconds (10 s): on a lossy link nearly always
    // (a game resends every second or so at 1 % loss), on a clean one never. A beat and an ack each way per beat (twice
    // with the duplicate).
    copies.perMs = 2.0 / kBeatMs;
    if (shipped.dupGap > 0.0 && link.loss > 0.0) {
      copies.at.push_back(shipped.dupGap);
      std::ranges::sort(copies.at);
      copies.perMs *= 2.0;
    }
    return copies;
  }

  std::size_t Channel::AtBefore(
    const double t
  ) const
  {
    std::size_t count = 0;
    for (std::uint32_t j = 0; j < repeats; ++j) {
      if (gap * static_cast<double>((2u << (j % 32)) - 1) < t) {
        ++count;
      }
    }
    return count;
  }

  Copies ChannelCopies(
    const Link& link,
    const Channel& channel
  )
  {
    const double rtt = link.RoundTrip();
    const double ack = 10.0;
    Copies copies;
    std::vector<double>& at = copies.at;
    at.push_back(0.0);
    double t = 0.0;
    double gap = channel.gap;
    for (std::uint32_t i = 0; i < channel.repeats; ++i) {
      t += gap;
      at.push_back(t);
      gap *= 2.0;
    }
    const double next = channel.repeats > 0 ? channel.gap : kBeatMs;
    const double detect = std::fmax(1.125 * rtt, next + rtt + ack);
    // A lost resend is found the same way, by the next beat's datagram being acked (beats leave every 100 ms).
    const double again = std::fmax(1.125 * rtt, kBeatMs + rtt + ack);
    at.push_back(detect);
    double x = detect;
    for (int i = 0; i < 8; ++i) {
      x += again;
      at.push_back(x);
    }
    std::ranges::sort(at);
    const auto rest = std::ranges::unique(at, [](const double a, const double b) {
      return std::fabs(b - a) < 1.0;
    });
    at.erase(rest.begin(), rest.end());
    // Datagrams per beat on the wire: the beat, an ack, and the repeats that leave before the ack is back.
    std::size_t repeatsBeforeAck = 0;
    for (std::size_t i = 1; i <= channel.repeats && i < at.size(); ++i) {
      if (at[i] < rtt + ack) {
        ++repeatsBeforeAck;
      }
    }
    copies.perMs = (2.0 + static_cast<double>(repeatsBeforeAck)) / kBeatMs;
    return copies;
  }

  namespace
  {
    /**
     * Datagrams a player puts on one link a second: its beat's copies, and an ack for each datagram it receives unless
     * one of its own leaves within the ack delay after it (then the ack rides along). Both players' beats leave at the
     * same moment of every 100 ms, so the rule runs over one 100 ms cycle: own sends at h + t_i, receptions at h + L +
     * t_i, for the copies t_i sent while the first is unacked.
     */
    double DatagramsPerSecond(
      const Link& link,
      const std::vector<double>& sends,
      const double hold,
      const double ackMs
    )
    {
      std::vector<double> own;
      for (const double t : sends) {
        own.push_back(Modulo(hold + t, kBeatMs));
      }
      std::size_t acks = 0;
      for (const double t : sends) {
        const double in = Modulo(hold + link.latency + t, kBeatMs);
        const bool rides = std::ranges::any_of(own, [&](const double o) {
          return Modulo(o - in, kBeatMs) <= ackMs;
        });
        if (!rides) {
          ++acks;
        }
      }
      return 10.0 * static_cast<double>(sends.size() + acks);
    }
  } // namespace

  // --- Lockstep: pacing, stalls, the order delay
  // ----------------------------------------------------------------------

  Stall Pace(
    const std::vector<double>& delays,
    const double lag
  )
  {
    const std::size_t m = BeatsOf(lag);
    std::vector<double> run; // E_k
    run.reserve(delays.size());
    Stall out;
    double before = 0.0;
    for (std::size_t k = 0; k < delays.size(); ++k) {
      const double issue = k < m ? BeatAt(k) : run[k - m] + kBeatMs * static_cast<double>(m) - lag;
      const double arrival = std::fmax(issue + delays[k], before);
      before = arrival;
      const double due = k > 0 ? run[k - 1] + kBeatMs : lag;
      const double at = std::fmax(due, arrival);
      out.ms += at - due;
      if (at - due >= kPauseMs) {
        ++out.pauses;
      }
      run.push_back(at);
    }
    return out;
  }

  AheadStall PaceAhead(
    const std::vector<double>& delays,
    const double lag,
    const std::size_t ahead
  )
  {
    const std::size_t n = delays.size();
    const std::size_t m = BeatsOf(lag);
    std::vector<double> run; // E_k
    run.reserve(n);
    std::vector<double> issued; // I_k
    issued.reserve(n);
    AheadStall out;
    out.orders.reserve(n * 4);
    double before = 0.0;
    double grid = 12.5;
    for (std::size_t k = 0; k < n; ++k) {
      double issue = BeatAt(k);
      if (k >= m) {
        // The earliest last-run beat j whose window [E_j, E_(j+1)) holds the due time; a later j only moves it on.
        double t = kNan;
        for (std::size_t j = k > ahead ? k - ahead : 0; j < k; ++j) {
          const double due = std::fmax(run[j] + kBeatMs * static_cast<double>(k - j) - lag, run[j]);
          if (j + 1 >= k || due < run[j + 1]) {
            t = due;
            break;
          }
        }
        issue = std::fmax(t, issued[k - 1]);
      }
      issued.push_back(issue);
      const double arrival = std::fmax(issue + delays[k], before);
      before = arrival;
      const double due = k > 0 ? run[k - 1] + kBeatMs : lag;
      const double at = std::fmax(due, arrival);
      out.stall.ms += at - due;
      if (at - due >= kPauseMs) {
        ++out.stall.pauses;
      }
      run.push_back(at);
      while (grid <= issue) {
        out.orders.push_back(at - grid);
        grid += 25.0;
      }
    }
    return out;
  }

  Stall PaceFixed(
    const std::vector<double>& delays,
    const double lag
  )
  {
    const std::size_t m = BeatsOf(lag);
    double quickest = kInfinity;
    for (const double d : delays) {
      quickest = std::fmin(quickest, d);
    }
    std::vector<double> run; // E_k
    run.reserve(delays.size());
    Stall out;
    for (std::size_t k = 0; k < delays.size(); ++k) {
      const double issue = k < m ? BeatAt(k) : run[k - m] + kBeatMs * static_cast<double>(m) - lag;
      const double arrival = std::fmax(BeatAt(k) + delays[k], issue + quickest);
      const double due = k > 0 ? run[k - 1] + kBeatMs : lag;
      const double at = std::fmax(due, arrival);
      out.ms += at - due;
      if (at - due >= kPauseMs) {
        ++out.pauses;
      }
      run.push_back(at);
    }
    return out;
  }

  std::optional<double> LagNeeded(
    const std::vector<LagStall>& byLag
  )
  {
    for (const auto& [lag, ms, pauses] : byLag) {
      if (ms <= 60.0 && pauses <= 1.0) {
        return lag;
      }
    }
    return std::nullopt;
  }

  double ConsentDropMsPerMin(
    const Link& link,
    const std::uint32_t players
  )
  {
    double f = 1.0 - PowWhole(1.0 - link.loss, 2);
    if (link.consentRequests) {
      f *= link.loss;
    }
    const auto checkers = static_cast<double>(players * (players - 1));
    return checkers * 12.0 * (1.0 - f) * PowWhole(f, 6) * kConsentReconnectMs;
  }

  double EchoDropMsPerMin(
    const Link& link,
    const std::uint32_t players
  )
  {
    if (link.aliveData) {
      return 0.0;
    }
    const double f = 1.0 - PowWhole(1.0 - link.loss, 2);
    const auto links = static_cast<double>(players * (players - 1) / 2);
    return links * 60.0 * (1.0 - f) * PowWhole(f, 9) * kEchoReconnectMs;
  }

  namespace
  {
    /**
     * Share of values in [e0, e1), [e1, e2), ..., [e_last, inf).
     */
    std::vector<double> Bands(
      const std::vector<double>& values,
      const std::vector<double>& edges
    )
    {
      const auto n = static_cast<double>(std::max<std::size_t>(values.size(), 1));
      std::vector<double> shares;
      for (std::size_t i = 0; i < edges.size(); ++i) {
        const double high = i + 1 < edges.size() ? edges[i + 1] : kInfinity;
        const auto in = std::ranges::count_if(values, [&](const double x) {
          return x >= edges[i] && x < high;
        });
        shares.push_back(static_cast<double>(in) / n);
      }
      return shares;
    }

    /**
     * One wire beat by beat, the model's own assumptions drawn in time order: beat k leaves at 100 k + h, its copy j at
     * 100 k + h + t_j while the copies before it are lost (and, for native ICE, every copy before `always` ms, the
     * repeats that leave before the ack is back); the wire's other datagrams (acks, keepalives) fill each beat evenly
     * up to `perMs`. Each datagram moves the Gilbert-Elliott chain one step and is lost in its bad state; one that gets
     * through takes delta, and no sooner than the one before it on an ordered wire. Returns each beat's delay.
     */
    std::vector<std::vector<double>> SimulateWire(
      const Link& link,
      const Copies& copies,
      const double hold,
      const double always,
      const std::size_t beats,
      const std::uint64_t seed,
      const std::size_t wires
    )
    {
      constexpr std::size_t kFiller = std::numeric_limits<std::size_t>::max();
      struct Sent
      {
        double at = 0.0;
        std::size_t beat = 0; // or kFiller
        std::size_t copy = 0;
        std::size_t wire = 0;
      };
      Rng rng(seed);
      const std::vector<double> oneWay = link.OneWayDist().Cdf();
      const double p = Within(link.loss, 0.0, 0.999);
      const double toGood = link.burst <= 1.0 ? 1.0 : 1.0 / link.burst;
      const double toBad = link.burst <= 1.0 ? p : p / link.burst / (1.0 - p);
      bool bad = rng.Unit() < p;
      const auto lost = [&] {
        if (link.burst <= 1.0) {
          return rng.Unit() < p;
        }
        bad = bad ? rng.Unit() >= toGood : rng.Unit() < toBad;
        return bad;
      };
      const auto perBeat = Whole<std::size_t>(std::round(copies.perMs * link.share * kBeatMs));
      const std::size_t fillers = perBeat > wires ? perBeat - wires : 0;
      EventQueue<Sent> queue;
      for (std::size_t k = 0; k < beats; ++k) {
        const double start = BeatAt(k) + hold;
        for (std::size_t w = 0; w < wires; ++w) {
          queue.Push({start, k, 0, w});
          for (std::size_t j = 1; j < copies.at.size(); ++j) {
            if (copies.at[j] < always) {
              queue.Push({start + copies.at[j], k, j, w});
            }
          }
        }
        for (std::size_t i = 0; i < fillers; ++i) {
          const double at = BeatAt(k) + static_cast<double>(i + 1) * kBeatMs / static_cast<double>(fillers + 1);
          queue.Push({at, kFiller, 0, 0});
        }
      }
      std::vector<std::vector<double>> first(wires, std::vector<double>(beats, kInfinity));
      std::vector<double> lastArrival(wires, 0.0);
      while (const auto sent = queue.Pop()) {
        const auto& [t, k, j, w] = *sent;
        const bool isLost = lost();
        if (k == kFiller) {
          continue;
        }
        if (isLost) {
          // The next copy leaves only while this message is still not in (repeats before `always` are queued).
          if (std::isinf(first[w][k]) && j + 1 < copies.at.size() && copies.at[j + 1] >= always) {
            queue.Push({BeatAt(k) + hold + copies.at[j + 1], k, j + 1, w});
          }
          continue;
        }
        double arrival = t + Sample(oneWay, rng);
        if (!link.reorder) {
          arrival = std::fmax(arrival, lastArrival[w]);
          lastArrival[w] = arrival;
        }
        if (arrival < first[w][k]) {
          first[w][k] = arrival;
        }
      }
      // In order: a beat is handed on once the ones before it are.
      for (std::vector<double>& wire : first) {
        double before = 0.0;
        for (std::size_t k = 0; k < beats; ++k) {
          before = std::isfinite(wire[k]) ? std::fmax(wire[k], before) : before + kMissingMs;
          wire[k] = before - BeatAt(k);
        }
      }
      return first;
    }
  } // namespace

  std::optional<Event> Event::FromRun(
    const JsonNode& run,
    const Link& link
  )
  {
    Event event;
    event.burstBytes = NumberAt(run, "burstbytes", 0.0);
    for (const auto& [from, length] : link.partitions) {
      event.outageMs += length * 1000.0;
    }
    return event.burstBytes > 0.0 || event.outageMs > 0.0 ? std::optional(event) : std::nullopt;
  }

  namespace
  {
    /**
     * The stall an event causes at order delay `lag`, in ms:
     * - an outage of T: the game stands still until the latest beat sent before it ends arrives,
     *   max over s in [0, min(T, lag)] of c(T - s) + h + L - lag, c(x) the first copy at or after x (native ICE also
     * resends everything when the peer's first datagram after the silence arrives, about 50 ms + L after the end);
     * - a large order of X bytes: the beats behind it wait (X - backlog) / rate, or X / (B/8 eff) on a slow uplink:
     *   stall = wait + h + L - lag.
     */
    double LockstepEvent(
      const Link& link,
      const Shipped& shipped,
      const bool native,
      const Copies& copies,
      const double hold,
      const Event& event,
      const double lag
    )
    {
      double worst = 0.0;
      if (event.outageMs > 0.0) {
        const double t = event.outageMs;
        for (double s = 0.0; s <= std::fmin(t, lag); s += kBeatMs) {
          const auto after = std::ranges::find_if(copies.at, [&](const double at) {
            return at >= t - s;
          });
          double c = after != copies.at.end() ? *after : kInfinity;
          if (native) {
            c = std::fmin(c, t - s + 50.0 + link.latency);
          }
          worst = std::fmax(worst, c + hold + link.latency - lag);
        }
      }
      if (event.burstBytes > 0.0) {
        const double efficiency = native ? 1168.0 / 1260.0 : 497.0 / 540.0;
        double wait = (std::fmax(event.burstBytes - shipped.backlog, 0.0) / shipped.rate) * 1000.0;
        if (link.bandwidthKbps > 0.0) {
          const double byLine = event.burstBytes * 8.0 / (link.bandwidthKbps * efficiency);
          wait = std::fmax(wait, byLine);
        }
        worst = std::fmax(worst, wait + hold + link.latency - lag);
      }
      return std::fmax(worst, 0.0);
    }
  } // namespace

  LockstepPrediction PredictLockstep(
    const Link& link,
    const Setup& setup,
    const std::uint32_t players,
    const Calibration& calibration,
    const std::optional<Event>& event
  )
  {
    const GameChannel* const native = std::get_if<GameChannel>(&setup);
    const Shipped& shipped = native != nullptr ? native->shipped : std::get<Shipped>(setup);
    Copies copies;
    double hold = calibration.epsChannel;
    double ack = 10.0;
    if (native != nullptr) {
      copies = ChannelCopies(link, native->channel);
    } else {
      copies = ShippedCopies(link, shipped);
      hold = (shipped.flush ? 0.0 : shipped.sendDelay) + calibration.epsPlain;
      ack = shipped.fast ? std::fmin(shipped.ackDelay, shipped.fastAck) : shipped.ackDelay;
    }
    const Dist d = Delivery(link, copies, hold);
    const Dist stream = d.HeadOfLine(kBeatMs);
    const std::uint32_t links = players * (players - 1);
    const Dist slowest = d.MaxOf(links);
    const double consent =
      (link.consent ? ConsentDropMsPerMin(link, players) : 0.0) + (link.echo ? EchoDropMsPerMin(link, players) : 0.0);
    LockstepPrediction out;
    out.hold = hold;
    out.p50 = d.Quantile(0.5);
    out.p99 = d.Quantile(0.99);
    for (const double q : Quantiles()) {
      out.deliveryQ.push_back(stream.Quantile(q));
    }
    out.streamP99 = stream.Quantile(0.99);
    out.consentMs = consent;
    for (const double lag : Lags()) {
      out.byLag.push_back({lag, 600.0 * slowest.Excess(lag) + consent, 6000.0 * slowest.Tail(lag + kPauseMs)});
    }
    // The same model beat by beat: every wire's datagrams in time order on one loss chain, so a run of losses that
    // spans two beats delays both, then the game's pacing over the slowest wire of each beat.
    const std::size_t beats = 60'000;
    const double repeatsAlways = native != nullptr ? link.RoundTrip() + ack : 0.0;
    // A sender's datagrams to its `share` peers go through one loss chain (its home connection in the lab).
    const auto perSender = Within<std::size_t>(Whole<std::size_t>(std::round(link.share)), 1, links);
    // Where losses come in runs, each player's home line (upload and download) is one loss timeline that every link
    // through it shares (LineLoss), stepped at the datagrams the line carries: kNativeLinkDatagramsPerS for each of the
    // sender's links.
    struct Home
    {
      LineLoss up;
      LineLoss down;
    };
    const auto sharedLines = [&](const std::uint64_t base) -> std::optional<std::vector<Home>> {
      if (link.burst <= 1.0 || link.homes.size() < 2 || link.share < 1.5 || Environment("NETMODEL_LINE_CHAINS_OFF")) {
        return std::nullopt;
      }
      const double perHome = 1.0 - std::sqrt(std::fmax(1.0 - link.loss, 0.0));
      const double slot = 1000.0 / (kNativeLinkDatagramsPerS * link.share);
      const double ms = BeatAt(beats) + 10'000.0;
      std::vector<Home> homes;
      for (std::uint64_t i = 0; i < players; ++i) {
        const std::uint64_t seed = base ^ 0x11E0'0000u;
        homes.push_back(
          {LineLoss(perHome, link.burst, slot, ms, seed ^ (2 * i)),
           LineLoss(perHome, link.burst, slot, ms, seed ^ (2 * i + 1))}
        );
      }
      return homes;
    };
    // Native ICE runs on NetChannel: its repeats, loss rules and doubling timeout, as the client-server views.
    const auto nativeWires = [&](const std::uint64_t base) {
      const std::optional<std::vector<Home>> homes = sharedLines(base);
      std::vector<std::vector<double>> wires;
      for (std::size_t w = 0; w < links; ++w) {
        const std::size_t routine = 1 + native->channel.AtBefore(link.RoundTrip() + ack);
        // A beat, its repeats before the ack, an ack a beat.
        const double perLink = 10.0 * (static_cast<double>(routine) + 1.0);
        Server server; // no beat message (the beats are the stream's own) and no collection: the orders leave from the
                       // game's thread, not the sim's
        server.view = 60.0;
        server.ackDelay = ack;
        server.minRto = 50.0;
        // This link's beats and acks; the sender's other links on the same loss chain are foreignRate.
        server.downRate = 10.0 + 10.0;
        server.repeats = native->channel.repeats;
        server.repeatGap = native->channel.gap;
        server.reorderPersist = link.reorderPersist;
        server.streamHold = shipped.sendDelay;
        server.foreignRate = std::fmax(link.share - 1.0, 0.0) * perLink;
        // Wire w = A (n - 1) + j: A's datagrams to its j-th peer B (the numbering of the beat round).
        if (homes) {
          const std::size_t a = w / (players - 1);
          const std::size_t j = w % (players - 1);
          const std::size_t b = j >= a ? j + 1 : j;
          server.lines = {(*homes)[a].up, (*homes)[b].down, (*homes)[b].up, (*homes)[a].down};
        }
        // NETMODEL_STREAM_ACKS=n (diagnostic): n acknowledgement messages a beat instead of one per other player.
        if (link.streamAcks) {
          const auto given = Environment("NETMODEL_STREAM_ACKS");
          server.streamAcks =
            (given ? ParseWhole<std::uint32_t>(*given) : std::nullopt).value_or(players > 0 ? players - 1 : 0);
        }
        Calibration ownHold = calibration;
        ownHold.epsServer = hold;
        // NETMODEL_SAME_CHAIN=1 (diagnostic): every link draws the same losses, as if one burst hit them all.
        const std::uint64_t seed = Environment("NETMODEL_SAME_CHAIN") ? base : base + w;
        std::vector<double> delays = SimulateViews(link, server, ownHold, beats, seed);
        for (std::size_t k = 0; k < delays.size(); ++k) {
          delays[k] -= BeatAt(k);
        }
        wires.push_back(std::move(delays));
      }
      return wires;
    };
    const auto makeWires = [&](const std::uint64_t base) {
      if (native != nullptr) {
        return nativeWires(base);
      }
      std::vector<std::vector<double>> wires;
      for (std::size_t w = 0; w * perSender < links; ++w) {
        for (auto& wire : SimulateWire(link, copies, hold, repeatsAlways, beats, base + w, perSender)) {
          wires.push_back(std::move(wire));
        }
      }
      return wires;
    };
    const std::vector<std::vector<double>> wires = makeWires(kFirstSeed);
    const std::vector<double> edges{80.0, 200.0, 420.0, 900.0};
    out.wireBands = Bands(wires.at(0), edges);
    for (std::size_t i = 0; i + 1 < edges.size(); ++i) {
      out.distBands.push_back(stream.Tail(edges[i]) - stream.Tail(edges[i + 1]));
    }
    out.distBands.push_back(stream.Tail(900.0));
    // One delay series per player whose freezes are counted: without the ack round every player waits for the slowest
    // wire of the beat; with it each player C waits for its own acknowledgements (CClientBase::IsReadyForBeat reads
    // mLatestAckReceived, the acks C itself received), and the frozen time is the players' mean, as the lab counts it.
    std::vector<std::vector<double>> observers;
    if (link.ackRound && players >= 2) {
      // Wire w = A (n - 1) + j carries A's beats to its j-th peer B. Each B's ack of a beat goes to the n - 1 others on
      // its own links, drawn the same way with other seeds. For player C:
      //   ready_C(k) = max( max_A w_AC(k), max_{B != C} [ max_A w_AB(k) + ack_BC(k) ] ).
      const std::size_t n = players;
      const std::vector<std::vector<double>> ackWires = makeWires(0xacc0);
      const auto slot = [n](const std::size_t from, const std::size_t to) {
        return from * (n - 1) + (to > from ? to - 1 : to);
      };
      for (std::size_t c = 0; c < n; ++c) {
        std::vector<double> ready(beats);
        for (std::size_t k = 0; k < beats; ++k) {
          const auto beatIn = [&](const std::size_t b) {
            double latest = 0.0;
            for (std::size_t a = 0; a < n; ++a) {
              if (a != b) {
                latest = std::fmax(latest, wires[slot(a, b)][k]);
              }
            }
            return latest;
          };
          ready[k] = beatIn(c);
          for (std::size_t b = 0; b < n; ++b) {
            if (b != c) {
              ready[k] = std::fmax(ready[k], beatIn(b) + ackWires[slot(b, c)][k]);
            }
          }
        }
        observers.push_back(std::move(ready));
      }
    } else {
      std::vector<double> ready(beats, 0.0);
      for (std::size_t k = 0; k < beats; ++k) {
        for (const std::vector<double>& wire : wires) {
          ready[k] = std::fmax(ready[k], wire[k]);
        }
      }
      observers.push_back(std::move(ready));
    }
    // NETMODEL_READY_TAIL=1 (diagnostic): the share of players' beats whose slowest path (beat and acknowledgements)
    // passes 400, 450 and 500 ms, and the mean wait past 500 of those, to set against the lab's beat logs.
    if (Environment("NETMODEL_READY_TAIL")) {
      std::vector<double> all;
      for (const std::vector<double>& ready : observers) {
        all.insert(all.end(), ready.begin(), ready.end());
      }
      const auto n = static_cast<double>(std::max<std::size_t>(all.size(), 1));
      const auto share = [&](const double x) {
        return Fixed(
          100.0 *
            static_cast<double>(std::ranges::count_if(
              all,
              [x](const double ms) {
          return ms > x;
        }
            )) /
            n,
          3
        );
      };
      std::vector<double> over;
      for (const double ms : all) {
        if (ms > 500.0) {
          over.push_back(ms - 500.0);
        }
      }
      const double mean = Sum(over) / static_cast<double>(std::max<std::size_t>(over.size(), 1));
      Print(
        std::format(
          "ready tail: >400 {}% >450 {}% >500 {}%, mean past 500 {} ms",
          share(400.0),
          share(450.0),
          share(500.0),
          Fixed(mean, 0)
        )
      );
    }
    const double minutes = BeatAt(beats) / 60'000.0;
    const auto m = static_cast<double>(observers.size());
    for (const double lag : Lags()) {
      double ms = 0.0;
      double pauses = 0.0;
      for (const std::vector<double>& ready : observers) {
        const Stall one = Pace(ready, lag);
        ms += one.ms;
        pauses += static_cast<double>(one.pauses);
      }
      out.byLagPaced.push_back({lag, ms / m / minutes + consent, pauses / m * 10.0 / minutes});
      ms = 0.0;
      pauses = 0.0;
      std::vector<double> orders;
      for (const std::vector<double>& ready : observers) {
        const AheadStall one = PaceAhead(ready, lag, kAheadBeats);
        ms += one.stall.ms;
        pauses += static_cast<double>(one.stall.pauses);
        orders.insert(orders.end(), one.orders.begin(), one.orders.end());
      }
      out.byLagAhead.push_back({lag, ms / m / minutes + consent, pauses / m * 10.0 / minutes});
      std::ranges::sort(orders);
      const auto at = [&orders](const double q) {
        const auto i = Whole<std::size_t>(std::round((static_cast<double>(orders.size()) - 1.0) * q));
        return i < orders.size() ? orders[i] : kNan;
      };
      out.orderByLag.push_back({lag, at(0.5), at(0.99)});
    }
    out.lagNeeded = LagNeeded(out.byLag);
    out.lagNeededPaced = LagNeeded(out.byLagPaced);
    out.copies = CopiesSent(link, copies, ack);
    // The copies that leave before the first one's ack is back (the repeats of native ICE; one for the others). B2's
    // duplicate on the shipped path is routine too.
    const double duplicate = native == nullptr && shipped.dupGap > 0.0 ? shipped.dupGap : -1.0;
    std::vector<double> routine;
    for (const double t : copies.at) {
      if (t == 0.0 || t == duplicate || (native != nullptr && t < link.RoundTrip() + ack)) {
        routine.push_back(t);
      }
    }
    out.datagramsPerS = DatagramsPerSecond(link, routine, hold, ack) +
      10.0 * std::fmax(out.copies - static_cast<double>(routine.size()), 0.0);
    if (event) {
      out.stallEventMs = LockstepEvent(link, shipped, native != nullptr, copies, hold, *event, 500.0);
    }
    return out;
  }

  // --- Client-server ------------------------------------------------------------------------------------------------

  namespace
  {
    constexpr double kServerPayload = 1168.0;       // a datagram's 1,200 bytes less the channel's header and tag
    constexpr double kServerOverhead = 32.0 + 28.0; // the channel's header and tag, and IP and UDP

    /**
     * Counts of the last SimulateViews, for the diagnostics.
     */
    struct WireCounts
    {
      std::size_t lostByDistance = 0;
      std::size_t lostByTime = 0;
      std::size_t lostByTimeout = 0;
      std::size_t sent = 0;
      std::size_t spurious = 0;
      std::size_t timeouts = 0;
      std::size_t resets = 0; // of the reordering allowance
      std::size_t acksBack = 0;
      std::size_t copiesSent = 0;
      std::size_t copiesQueued = 0; // a view resent by the timeout, copy queued

      [[nodiscard]] std::size_t Lost() const
      {
        return lostByDistance + lostByTime + lostByTimeout;
      }
    };
    thread_local WireCounts gCounts;

    /**
     * The wire's resend timeout and time rule (ms) summed over its round-trip samples, and their count: what the
     * channel's timers stood at on average, for the order's way up (OrderUp).
     */
    struct WireTimers
    {
      double timeout = 0.0;
      double timeRule = 0.0;
      std::uint64_t samples = 0;
    };
    thread_local WireTimers gTimers;

    /**
     * Acklam's rational approximation of the inverse normal CDF (good to 1e-9).
     */
    double InverseNormal(
      const double p
    )
    {
      constexpr double a[] = {
        -3.969683028665376e+01,
        2.209460984245205e+02,
        -2.759285104469687e+02,
        1.383577518672690e+02,
        -3.066479806614716e+01,
        2.506628277459239e+00
      };
      constexpr double b[] = {
        -5.447609879822406e+01,
        1.615858368580409e+02,
        -1.556989798598866e+02,
        6.680131188771972e+01,
        -1.328068155288572e+01
      };
      constexpr double c[] = {
        -7.784894002430293e-03,
        -3.223964580411365e-01,
        -2.400758277161838e+00,
        -2.549732539343734e+00,
        4.374664141464968e+00,
        2.938163982698783e+00
      };
      constexpr double d[] = {
        7.784695709041462e-03, 3.224671290700398e-01, 2.445134137142996e+00, 3.754408661907416e+00
      };
      constexpr double low = 0.02425;
      if (p < low) {
        const double q = std::sqrt(-2.0 * std::log(p));
        return (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
          ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1.0);
      }
      if (p <= 1.0 - low) {
        const double q = p - 0.5;
        const double r = q * q;
        return (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
          (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1.0);
      }
      return -InverseNormal(1.0 - p);
    }

    double NormalDraw(
      Rng& rng
    )
    {
      return InverseNormal(Within(rng.Unit(), 1e-9, 1.0 - 1e-9));
    }

    /**
     * The mean of the logarithms of view sizes whose own mean is `view`.
     */
    double MeanLog(
      const double view,
      const double sigma
    )
    {
      return std::log(std::fmax(view, 1.0)) - sigma * sigma / 2.0;
    }

    /**
     * One wire's Gilbert-Elliott chain.
     */
    struct Chain
    {
      Chain(
        const Link& link,
        const double loss,
        Rng& rng
      )
        : bad(rng.Unit() < loss)
        , p(loss)
        , toGood(1.0 / std::fmax(link.burst, 1.0))
        , toBad(loss / std::fmax(link.burst, 1.0) / (1.0 - loss))
        , independent(link.burst <= 1.0)
      {}

      bool Step(
        Rng& rng
      )
      {
        bad = independent ? rng.Unit() < p : bad ? rng.Unit() >= toGood : rng.Unit() < toBad;
        return bad;
      }

      bool bad;
      double p;
      double toGood;
      double toBad;
      bool independent;
    };

    /**
     * How far behind a datagram may be before it counts as lost, by distance and by time (NetChannel::DetectLoss).
     */
    struct Allowance
    {
      std::uint32_t persist = 0; // ChannelConfig::reorderPersist
      double startEighths = 0.0;
      double eighths = 0.0;
      std::size_t distance = 3;
      std::uint32_t lostSinceSpurious = 0;

      /**
       * One more datagram counted lost; enough of them with none spurious put the allowance back to its start.
       */
      void NoteLost()
      {
        if (persist == 0) {
          return;
        }
        if (++lostSinceSpurious >= persist) {
          lostSinceSpurious = 0;
          if (distance != 3 || eighths != startEighths) {
            ++gCounts.resets;
          }
          eighths = startEighths;
          distance = 3;
        }
      }
    };
  } // namespace

  std::vector<double> SimulateViews(
    const Link& link,
    const Server& s,
    const Calibration& calibration,
    const std::size_t beats,
    const std::uint64_t seed
  )
  {
    constexpr std::size_t kOther = std::numeric_limits<std::size_t>::max(); // the link's other datagrams
    constexpr std::size_t kAckOnly = kOther - 1; // the server's ack-only ones: on the loss chain, never acknowledged
    constexpr std::uint32_t kTimeoutCopy = std::numeric_limits<std::uint32_t>::max() - 1;
    enum class Kind
    {
      Down,    // a datagram leaving the server, of payload `id`
      AckSend, // the client's ack leaves
      AckIn,   // the client's ack: when it `left`, the newest sequence `id` in by then
      Check,   // the time rule for sequence `id`
      Timeout, // of sequence `id`
      Repeat,  // reliable repeat `repeat` of payload `id`
      Foreign, // another channel's datagram on the same download loss chain (Server::foreignRate)
    };
    struct Step
    {
      double at = 0.0;
      Kind kind = Kind::Foreign;
      std::size_t id = 0;
      double left = 0.0;
      std::uint32_t repeat = 0;
    };
    struct Datagram
    {
      double sent = 0.0;
      std::size_t payload = 0;
      double arrive = 0.0; // infinity: lost
    };
    gCounts = {};
    Rng rng(seed);
    const std::vector<double> oneWay = link.OneWayDist().Cdf();
    const double p = Within(link.loss, 0.0, 0.999);
    Chain downChain(link, p, rng);
    Chain upChain(link, p, rng);
    const double rtt = link.RoundTrip();
    // RFC 6298 as Rto() has it: srtt + max(4 rttvar, 1 ms) + the most the peer delays an ack, at least 50 ms. rttvar
    // settles at the mean distance of a round trip (two one-way delays) from its mean.
    double spreadOfTrips = 0.0;
    {
      Rng trips(seed ^ 0x77u);
      std::vector<double> all(20'000);
      for (double& trip : all) {
        const double there = Sample(oneWay, trips);
        trip = there + Sample(oneWay, trips);
      }
      const double mean = Sum(all) / static_cast<double>(all.size());
      for (double& trip : all) {
        trip = std::fabs(trip - mean);
      }
      spreadOfTrips = Sum(all) / static_cast<double>(all.size());
    }
    double rto = std::fmax(rtt + std::fmax(4.0 * spreadOfTrips, 1.0) + 25.0, s.minRto); // minRtoUs (--minrto)
    // The channel's own estimate (NetChannel::SampleRtt, RFC 6298): each ack that names a new newest datagram samples
    // its round trip less the receiver's hold (up to 25 ms); the resend timeout and the time rule follow it. On a
    // reordering link the newest acked datagram is mostly a quick one, so the estimate sits low (the worst network: 225
    // ms in the model, 195-210 in the lab server's counters, against 250 from the link's delay). NETMODEL_FIXED_RTT=1
    // (diagnostic): the round trip and its spread from the link's delays, as before 2026-12-08.
    const bool liveRtt = !Environment("NETMODEL_FIXED_RTT");
    const bool rttFromLost = Environment("NETMODEL_RTT_LOST").has_value();
    const bool timeoutAsTime = Environment("NETMODEL_TIMEOUT_AS_TIME").has_value();
    double srtt = rtt;
    double svar = spreadOfTrips;
    double latestRtt = rtt;
    std::uint64_t samples = 0;
    Allowance allow;
    allow.persist = s.reorderPersist;
    allow.startEighths = gSwitches.reorderEighths;
    allow.eighths = allow.startEighths;
    const auto timeRule = [&] {
      return allow.eighths / 8.0 * (liveRtt ? std::fmax(srtt, latestRtt) : rtt);
    };
    // NETMODEL_START_ALLOW=datagrams:eighths (diagnostic): the reordering allowance a link starts with, as the lab
    // server's links on the worst network reached in their first seconds.
    if (const auto given = Environment("NETMODEL_START_ALLOW")) {
      const std::vector<std::string> parts = Split(*given, ':');
      const auto distance = ParseWhole<std::size_t>(parts[0]);
      const auto eighths = parts.size() == 2 ? ParseNumber(parts[1]) : std::nullopt;
      if (distance && eighths) {
        allow.distance = *distance;
        allow.eighths = *eighths;
      }
    }
    // The client reads its socket except for `readBlock` ms after each view, which lands about a one-way delay after
    // its beat: what arrives in the block is seen at its end.
    const double blockPhase = rtt / 2.0 + calibration.epsServer;
    const auto seen = [&](const double arrival) {
      if (s.readBlock <= 0.0) {
        return arrival;
      }
      const double start = std::floor((arrival - blockPhase) / kBeatMs) * kBeatMs + blockPhase;
      return arrival < start + s.readBlock ? start + s.readBlock : arrival;
    };
    // The timeout doubles each time it fires (up to 6 times) and starts over when an ack takes anything off.
    std::uint32_t backoff = 0;
    const double sigma = std::fmax(s.spread, 0.0);
    const double meanLog = MeanLog(s.view, sigma);
    EventQueue<Step> queue;
    std::vector<std::size_t> left(beats, 0);
    std::vector<std::size_t> viewOf; // by payload
    double views = 0.0;
    double gcScale = 1.0;
    std::vector<double> ackTimes;
    std::vector<double> tickAt; // each tick's view leaving (its beat plus any collection)
    tickAt.reserve(beats);
    constexpr std::size_t kBeatsPerMinute = 600;
    for (std::size_t k = 0; k < beats; ++k) {
      const double z = NormalDraw(rng);
      const double mu =
        s.viewList.empty() ? meanLog : MeanLog(s.viewList[(k / kBeatsPerMinute) % s.viewList.size()], sigma);
      const auto n = Whole<std::size_t>(std::fmax(std::ceil(std::exp(mu + sigma * z) / kServerPayload), 1.0));
      left[k] += n; // += : acknowledgements sent before it may already have joined this beat
      views += static_cast<double>(n);
      const std::size_t sinceGc = k % kGcEveryBeats;
      // One draw per collection (only with a spread), shared by its beat and the next.
      if (sinceGc == 0 && k > 0 && s.gcMs > 0.0) {
        gcScale = s.gcSpread > 0.0 ? std::exp(s.gcSpread * NormalDraw(rng)) : 1.0;
      }
      double late = 0.0;
      if (!s.gcList.empty()) {
        // Beat k is `sinceGc` beats after collection k / 70 (the first at beat 70).
        if (const std::size_t collection = k / kGcEveryBeats; collection >= 1) {
          const std::vector<double>& one = s.gcList[(collection - 1) % s.gcList.size()];
          late = sinceGc < one.size() ? one[sinceGc] : 0.0;
        }
      } else if (sinceGc == 0 && k > 0) {
        late = s.gcMs * gcScale;
      } else if (sinceGc == 1 && k > 1) {
        late = s.gcNextMs * gcScale;
      }
      tickAt.push_back(BeatAt(k) + late);
      for (std::size_t i = 0; i < n; ++i) {
        queue.Push({BeatAt(k) + late, Kind::Down, viewOf.size()});
        viewOf.push_back(k);
      }
      // Acknowledgements of the others' beat k, each sent when that beat reaches this sender: a one-way delay after 100
      // k, later by the repeat schedule for each copy lost (g, 3 g, 7 g, ...). Each joins the first beat this link
      // sends after it, which is handed on only once it is in.
      for (std::uint32_t i = 0; i < s.streamAcks; ++i) {
        std::uint32_t lost = 0;
        while (lost < s.repeats && rng.Unit() < p) {
          ++lost;
        }
        const double wait = lost == 0 ? 0.0 : s.repeatGap * (static_cast<double>(1u << (lost % 32)) - 1.0);
        ackTimes.push_back(BeatAt(k) + calibration.epsServer + Sample(oneWay, rng) + wait);
      }
    }
    // The acknowledgements as they leave: the first one waiting starts the send delay; a beat before it is up takes all
    // that wait into its own datagram; otherwise they leave together when it is up, ahead of the next beat.
    std::ranges::sort(ackTimes);
    for (std::size_t i = 0; i < ackTimes.size();) {
      const double first = ackTimes[i];
      const double due = first + s.streamHold;
      const double beat = std::ceil(first / kBeatMs) * kBeatMs;
      const double leave = beat <= due ? beat : due;
      while (i < ackTimes.size() && ackTimes[i] <= leave) {
        ++i;
      }
      if (beat <= due) {
        continue; // in the beat's datagram
      }
      const auto v = Whole<std::size_t>(std::ceil(leave / kBeatMs));
      if (v < beats) {
        queue.Push({leave, Kind::Down, viewOf.size()});
        viewOf.push_back(v);
        ++left[v];
        views += 1.0;
      }
    }
    const double seconds = BeatAt(beats) / 1000.0;
    double extra = s.downRate ? std::fmax(*s.downRate - views / seconds, 0.0) : calibration.serverExtraDown;
    // NETMODEL_EXTRA_RELIABLE=1 (diagnostic): the link's other datagrams are reliable data in the views' own ordered
    // stream (the server's Lua sync and tables share the reliable stream with the views), so each joins the next view
    // and a lost one holds the views behind it; otherwise they only move the loss chain.
    const bool extraReliable = Environment("NETMODEL_EXTRA_RELIABLE").has_value();
    // The server's beat message (ServerNet's ESeatMessage::Beat) goes in a datagram of its own nearly every tick, with
    // the tick: unreliable only, no reliable data, acknowledged by the player. Lab link lines (`--link-stats`) of two
    // 5-minute games: 2,892-2,917 of 8,715-8,962 datagrams a player, out of about 3,000 ticks (C-131). Its ack shows
    // the server a view lost at the tick's end sooner: on the bench's real channel it cut frozen time 83 -> 9 ms a
    // minute on the lab's lossy link (C-133). With the beat, the rest of the link's other datagrams are the server's
    // ack-only ones (`ackOnly` a second, spread over the run), which the player doesn't acknowledge; without it (the
    // lockstep links, bench rows before the beat) they spread over the run from the measured rate as before. `beat` is
    // the share of ticks that send it; NETMODEL_EXTRA_BEAT=<share> overrides it on a link that has it.
    if (s.beat > 0.0) {
      const auto given = Environment("NETMODEL_EXTRA_BEAT");
      const double share = (given ? ParseNumber(*given) : std::nullopt).value_or(s.beat);
      if (share > 0.0) {
        for (const double at : tickAt) {
          if (rng.Unit() < share) {
            queue.Push({at, Kind::Down, kOther});
          }
        }
        // NETMODEL_ACKED_FILLER=1 (diagnostic): the rest from the measured rate, acknowledged, as before C-139.
        if (Environment("NETMODEL_ACKED_FILLER")) {
          extra = std::fmax(extra - share * 1000.0 / kBeatMs, 0.0);
        } else {
          const auto n = Whole<std::size_t>(std::round(s.ackOnly * seconds));
          for (std::size_t i = 0; i < n; ++i) {
            const double at = (static_cast<double>(i) + 0.5) * 1000.0 / std::fmax(s.ackOnly, 1e-9);
            queue.Push({at, Kind::Down, kAckOnly});
          }
          extra = 0.0;
        }
      }
    }
    const auto extras = Whole<std::size_t>(std::round(extra * seconds));
    for (std::size_t i = 0; i < extras; ++i) {
      const double t = (static_cast<double>(i) + 0.5) * 1000.0 / std::fmax(extra, 1e-9);
      const auto v = Whole<std::size_t>(std::ceil(t / kBeatMs));
      if (extraReliable && v < beats) {
        queue.Push({t, Kind::Down, viewOf.size()});
        viewOf.push_back(v);
        ++left[v];
      } else {
        queue.Push({t, Kind::Down, kOther});
      }
    }
    if (s.foreignRate > 0.0 && !s.lines) {
      const auto n = Whole<std::size_t>(std::round(s.foreignRate * seconds));
      for (std::size_t i = 0; i < n; ++i) {
        queue.Push({(static_cast<double>(i) + 0.25) * 1000.0 / s.foreignRate, Kind::Foreign});
      }
    }
    // Each payload's earliest arrival over all its copies (on a reordering link a later copy can come first).
    std::vector<double> firstIn(viewOf.size(), kInfinity);
    std::vector<bool> acked(viewOf.size(), false);
    std::vector<bool> sentOnce(viewOf.size(), false);
    std::vector<Datagram> datagrams;
    std::set<std::size_t> unresolved; // the payload's datagrams neither acked nor counted lost
    struct Lost
    {
      bool byTime = false;
      std::size_t distance = 0;
    };
    std::map<std::size_t, Lost> counted;
    std::set<std::size_t> checking;
    std::optional<std::size_t> largestAcked;
    std::vector<double> done(beats, 0.0);
    double lastArrival = 0.0;
    using Arrival = std::pair<std::uint64_t, std::size_t>; // when, in microseconds, and which
    std::priority_queue<Arrival, std::vector<Arrival>, std::greater<>> arrived;
    std::optional<std::size_t> newestIn;
    double ackDue = -kInfinity;
    // The client acks at once on a datagram out of turn (NetChannel::Receive: not the one after the newest so far, a
    // gap or a late one), else after its ack delay. On a link that reorders, most acks go at once: more samples, and
    // the first to arrive are the quick ones (lab, 120 ms jitter: srtt 63.5 ms over the game, var 16). The sends'
    // arrival times are known in send order, so a datagram is out of turn when the one before it isn't in yet (gap),
    // and it makes each earlier one still on its way late. Only on the client's link to the server: a lockstep link's
    // acks wait for the send delay and leave with the next flush (streamHold), and the native games fit that (with the
    // rule there, native frozen time fell to 0.5x the lab's). NETMODEL_ACK_LATER=1 (diagnostic): every ack after the
    // delay.
    const bool ackAtOnce = s.streamHold == 0.0 && !Environment("NETMODEL_ACK_LATER");
    std::deque<std::pair<std::size_t, double>> onWay; // recent datagrams (sequence, arrival), for the late rule
    std::set<std::size_t> outOfTurn;
    // NETMODEL_CHANLOG=<file> (diagnostic): the wire's channel state every 10 ms, as the bench's chanlog= writes the
    // server channel's: time, sent, lost, spurious, timeouts (counts so far), backoff, allowance, eighths, rto, srtt.
    std::ofstream channelLog;
    if (const auto path = Environment("NETMODEL_CHANLOG")) {
      channelLog.open(*path, std::ios::binary);
    }
    double channelLogAt = 0.0;
    const auto sendAgain = [&](const double at, const std::size_t seq) {
      queue.Push({at, Kind::Down, datagrams[seq].payload});
    };
    while (const auto step = queue.Pop()) {
      const double t = step->at;
      if (channelLog.is_open() && t >= channelLogAt) {
        channelLog << std::format(
          "{} {} {} {} {} {} {} {} {} {}\n",
          Fixed(t, 1),
          gCounts.sent,
          gCounts.Lost(),
          gCounts.spurious,
          gCounts.timeouts,
          backoff,
          allow.distance,
          Plain(allow.eighths),
          Fixed(rto, 1),
          Fixed(srtt, 1)
        );
        channelLogAt = t + 10.0;
      }
      switch (step->kind) {
      case Kind::Down: {
        const bool acknowledges = step->id != kAckOnly;
        const std::size_t payload = acknowledges ? step->id : kOther;
        if (payload != kOther) {
          if (acked[payload]) {
            continue; // acked through another copy meanwhile: nothing to send
          }
          if (!sentOnce[payload]) {
            sentOnce[payload] = true;
            if (s.repeats > 0) {
              queue.Push({t + s.repeatGap, Kind::Repeat, payload});
            }
          }
        }
        const std::size_t seq = datagrams.size();
        const bool lost =
          s.lines ? (*s.lines)[0].At(t) || (*s.lines)[1].At(t + link.latency / 2.0) : downChain.Step(rng);
        double arrive = kInfinity;
        if (!lost) {
          double in = seen(t + calibration.epsServer + Sample(oneWay, rng));
          if (!link.reorder) {
            in = std::fmax(in, lastArrival);
            lastArrival = in;
          }
          arrive = in;
          if (acknowledges) {
            arrived.emplace(Whole<std::uint64_t>(std::fmax(in * 1000.0, 0.0)), seq);
          }
          if (payload != kOther && in < firstIn[payload]) {
            firstIn[payload] = in;
          }
          // An ack-only datagram asks for no acknowledgement (NetChannel::Receive arms one only without kFlagAckOnly),
          // at once or later; its sequence still leaves a gap until it is in.
          if (acknowledges && in > ackDue) {
            ackDue = in + s.ackDelay;
            queue.Push({ackDue, Kind::AckSend});
          }
          if (ackAtOnce && acknowledges) {
            if (seq > 0 && datagrams[seq - 1].arrive > in && outOfTurn.insert(seq).second) {
              queue.Push({in, Kind::AckSend});
            }
            for (const auto& [earlier, arrival] : onWay) {
              if (std::isfinite(arrival) && arrival > in && outOfTurn.insert(earlier).second) {
                queue.Push({arrival, Kind::AckSend});
              }
            }
          }
        }
        if (ackAtOnce && acknowledges) {
          onWay.emplace_back(seq, arrive);
          while (onWay.size() > 256 ||
                 (!onWay.empty() && std::isfinite(onWay.front().second) && onWay.front().second < t)) {
            outOfTurn.erase(onWay.front().first);
            onWay.pop_front();
          }
        }
        datagrams.push_back({t, payload, arrive});
        ++gCounts.sent;
        if (payload != kOther) {
          unresolved.insert(seq);
          // The channel checks each datagram's age against the timeout with the backoff in force at the check
          // (NetChannel::DetectLoss), not the one in force when it was sent: the first check is at the plain timeout,
          // and Timeout puts it off while a backoff is up.
          queue.Push({t + std::fmin(rto, 2000.0), Kind::Timeout, seq});
        }
        break;
      }
      case Kind::AckSend:
        while (!arrived.empty() && static_cast<double>(arrived.top().first) / 1000.0 <= t) {
          newestIn = std::max(newestIn.value_or(0), arrived.top().second);
          arrived.pop();
        }
        if (newestIn) {
          ++gCounts.acksBack;
          const bool lost =
            s.lines ? (*s.lines)[2].At(t) || (*s.lines)[3].At(t + link.latency / 2.0) : upChain.Step(rng);
          if (!lost) {
            queue.Push({t + calibration.epsServer + Sample(oneWay, rng), Kind::AckIn, *newestIn, t});
          }
        }
        break;
      case Kind::AckIn: {
        const double ackLeft = step->left;
        const std::size_t newest = step->id;
        // NetChannel::AckDown samples the round trip only on a datagram neither acked nor counted lost: one held up
        // past the timeout or the time rule leaves the estimate, which keeps it (and the timeout) low on a link with
        // heavy jitter (lab, 120 ms: srtt 60-71 ms, var 11-26). NETMODEL_RTT_LOST=1 (diagnostic): the old rule, which
        // also sampled datagrams already counted lost.
        if (
          liveRtt && (!largestAcked || newest > *largestAcked) && std::isfinite(datagrams[newest].arrive) &&
          (rttFromLost || unresolved.contains(newest))
        ) {
          const double latest = t - datagrams[newest].sent;
          const double adjusted = latest - Within(ackLeft - datagrams[newest].arrive, 0.0, 25.0);
          if (samples == 0) {
            srtt = adjusted;
            svar = adjusted / 2.0;
          } else {
            svar = 0.75 * svar + 0.25 * std::fabs(srtt - adjusted);
            srtt = 0.875 * srtt + 0.125 * adjusted;
          }
          latestRtt = adjusted;
          ++samples;
          rto = Within(srtt + std::fmax(4.0 * svar, 1.0) + 25.0, s.minRto, 2000.0);
          gTimers.timeout += rto;
          gTimers.timeRule += timeRule();
          ++gTimers.samples;
        }
        largestAcked = std::max(largestAcked.value_or(0), newest);
        const std::size_t largest = *largestAcked;
        // What the ack covers: every datagram in by the time it left.
        std::vector<std::size_t> covered;
        for (auto at = unresolved.begin(); at != unresolved.end() && *at <= largest; ++at) {
          if (datagrams[*at].arrive <= ackLeft) {
            covered.push_back(*at);
          }
        }
        if (!covered.empty()) {
          if (backoff > 0) {
            // An ack puts the backoff back to 0 (NetChannel::ProcessAcks): whatever is older than the plain timeout
            // goes at the next check.
            for (const std::size_t old : unresolved) {
              if (datagrams[old].sent + rto <= t) {
                queue.Push({t, Kind::Timeout, old});
              }
            }
          }
          backoff = 0;
        }
        for (const std::size_t seq : covered) {
          if (datagrams[seq].payload != kOther) {
            acked[datagrams[seq].payload] = true;
          }
          unresolved.erase(seq);
        }
        for (auto at = counted.begin(); at != counted.end() && at->first <= largest;) {
          if (datagrams[at->first].arrive > ackLeft) {
            ++at;
            continue;
          }
          ++gCounts.spurious;
          allow.lostSinceSpurious = 0;
          if (at->second.byTime) {
            allow.eighths = std::fmin(allow.eighths + 1.0, 16.0);
          } else {
            allow.distance = Within<std::size_t>(at->second.distance + 1, allow.distance, 64);
          }
          at = counted.erase(at);
        }
        const std::vector<std::size_t> behind(unresolved.begin(), unresolved.lower_bound(largest));
        for (const std::size_t seq : behind) {
          const std::size_t distance = largest - seq;
          if (gSwitches.simpleLossRules) {
            unresolved.erase(seq);
            sendAgain(std::fmax(t, datagrams[seq].sent + 1.125 * rtt), seq);
          } else if (distance >= allow.distance) {
            unresolved.erase(seq);
            allow.NoteLost();
            counted[seq] = {false, distance};
            ++gCounts.lostByDistance;
            sendAgain(t, seq);
          } else if (checking.insert(seq).second) {
            queue.Push({std::fmax(t, datagrams[seq].sent + timeRule()), Kind::Check, seq});
          }
        }
        // Counted lost long ago and never acked: forget it (its ack would be outside the ack ranges).
        while (!counted.empty() && largest > counted.begin()->first + 2000) {
          counted.erase(counted.begin());
        }
        break;
      }
      case Kind::Check: {
        const std::size_t seq = step->id;
        checking.erase(seq);
        if (unresolved.contains(seq) && largestAcked && *largestAcked > seq) {
          if (t >= datagrams[seq].sent + timeRule() - 1e-9) {
            unresolved.erase(seq);
            allow.NoteLost();
            counted[seq] = {true, 0};
            ++gCounts.lostByTime;
            sendAgain(t, seq);
          } else if (checking.insert(seq).second) {
            queue.Push({datagrams[seq].sent + timeRule(), Kind::Check, seq});
          }
        }
        break;
      }
      case Kind::Foreign:
        (void)downChain.Step(rng);
        break;
      case Kind::Repeat:
        if (!acked[step->id]) {
          if (step->repeat == kTimeoutCopy) {
            ++gCounts.copiesSent;
          }
          queue.Push({t, Kind::Down, step->id});
          if (const std::uint32_t next = step->repeat + 1; step->repeat < kTimeoutCopy && next < s.repeats) {
            const double gap = s.repeatGap * static_cast<double>(1u << (next % 32));
            queue.Push({t + gap, Kind::Repeat, step->id, 0.0, next});
          }
        }
        break;
      case Kind::Timeout: {
        const std::size_t seq = step->id;
        if (gSwitches.simpleLossRules || !unresolved.contains(seq)) {
          break;
        }
        const double due = datagrams[seq].sent + std::fmin(rto * static_cast<double>(1u << backoff), 2000.0);
        if (t + 1e-9 < due) {
          queue.Push({due, Kind::Timeout, seq}); // the timeout grew since it was set
          break;
        }
        // Counted lost by the timeout: when it proves spurious the channel moves neither its time rule nor its
        // allowance (NetChannel::AckDown grows them only for losses by time or by distance); {false, 0} leaves both as
        // they are. Counting it as by time pushed the time rule to its maximum on a link that reorders (15-16 eighths
        // against the bench's 11-12), above the timeout, so the model found its losses by timeout and copied them
        // (C-127). NETMODEL_TIMEOUT_AS_TIME=1 (diagnostic): the old rule.
        std::vector<std::size_t> payloads;
        const auto expire = [&](const std::size_t old) {
          unresolved.erase(old);
          allow.NoteLost();
          counted[old] = {timeoutAsTime, 0};
          ++gCounts.lostByTimeout;
          sendAgain(t, old);
          payloads.push_back(datagrams[old].payload);
        };
        expire(seq);
        // Everything else as old goes in the same pass; the pass raises the backoff once.
        std::vector<std::size_t> alsoOld;
        for (const std::size_t other : unresolved) {
          if (t - datagrams[other].sent >= due - datagrams[seq].sent - 1e-9) {
            alsoOld.push_back(other);
          }
        }
        for (const std::size_t other : alsoOld) {
          expire(other);
        }
        // Timeout copies (`timeoutcopy`, the server's --timeout-copy-ms; NETMODEL_TIMEOUT_COPY_MS overrides): each
        // datagram a timeout resends goes once more g ms later if still unacknowledged, so a resend lost in the same
        // run of losses needn't wait for the doubled timeout.
        const auto given = Environment("NETMODEL_TIMEOUT_COPY_MS");
        const double gap = (given ? ParseNumber(*given) : std::nullopt).value_or(s.timeoutCopy);
        if (gap > 0.0) {
          for (const std::size_t payload : std::set<std::size_t>(payloads.begin(), payloads.end())) {
            ++gCounts.copiesQueued;
            queue.Push({t + gap, Kind::Repeat, payload, 0.0, kTimeoutCopy});
          }
        }
        backoff = std::min(backoff + 1, 6u);
        ++gCounts.timeouts;
        break;
      }
      }
    }
    for (std::size_t payload = 0; payload < firstIn.size(); ++payload) {
      const std::size_t v = viewOf[payload];
      if (std::isfinite(firstIn[payload])) {
        done[v] = std::fmax(done[v], firstIn[payload]);
        --left[v];
      }
    }
    // NETMODEL_LOSS_COUNTS=1 (diagnostic): this wire's counters per 3 minutes, as the game channel's CHANSTATS lines
    // (net_GameChannelStatsSec) and the server's link stats give them.
    if (Environment("NETMODEL_LOSS_COUNTS")) {
      const auto per = [beats](const std::size_t count) {
        return Fixed(static_cast<double>(count) * (1800.0 / static_cast<double>(beats)), 0);
      };
      Print(
        std::format(
          "wire per 3 minutes: sent {}, lost {} (distance {}, time {}, timeout {}), spurious {}, timeouts {}, resets "
          "{}, "
          "acks back {}",
          per(gCounts.sent),
          per(gCounts.Lost()),
          per(gCounts.lostByDistance),
          per(gCounts.lostByTime),
          per(gCounts.lostByTimeout),
          per(gCounts.spurious),
          per(gCounts.timeouts),
          per(gCounts.resets),
          per(gCounts.acksBack)
        )
      );
      Print(
        std::format(
          "wire end: srtt {} var {} rto {} (live samples {})", Fixed(srtt, 1), Fixed(svar, 1), Fixed(rto, 1), samples
        )
      );
      Print(
        std::format(
          "timeout copies per 3 minutes: queued {}, sent {}", per(gCounts.copiesQueued), per(gCounts.copiesSent)
        )
      );
    }
    double before = 0.0;
    for (std::size_t k = 0; k < beats; ++k) {
      before = left[k] == 0 ? std::fmax(done[k], before) : before + kMissingMs;
      done[k] = before;
    }
    return done;
  }

  namespace
  {
    /**
     * SimulateViews as the client's display showed it, and each real beat's delay to the screen.
     */
    struct DisplayRun
    {
      DisplayFigures figures;
      std::vector<double> delays;
    };

    std::uint64_t SeedOf(
      const Link& link,
      const Server& s
    )
    {
      return Whole<std::uint64_t>(link.loss * 1e6) ^ (Whole<std::uint64_t>(link.burst * 1e3) << 20) ^
        (Whole<std::uint64_t>(link.latency * 10.0) << 40) ^ Whole<std::uint64_t>(s.view);
    }

    std::optional<DisplayRun> DisplayRunOf(
      const std::string& bench,
      const Link& link,
      const Server& s,
      const Calibration& calibration,
      const std::uint64_t seed
    )
    {
      const std::size_t beats = 36'000; // an hour
      const std::vector<double> arrivals = SimulateViews(link, s, calibration, beats, seed);
      // NETMODEL_VIEW_TAIL=1 (diagnostic): how late the views come past their median, as the lab's beat-*.csv gives it
      // (arrived_s against server_s).
      if (Environment("NETMODEL_VIEW_TAIL")) {
        std::vector<double> late = arrivals;
        for (std::size_t k = 0; k < late.size(); ++k) {
          late[k] -= BeatAt(k);
        }
        std::ranges::sort(late);
        const double median = late[late.size() / 2];
        const auto share = [&](const double ms, const int digits) {
          const auto over = std::ranges::count_if(late, [&](const double x) {
            return x - median > ms;
          });
          return Fixed(100.0 * static_cast<double>(over) / static_cast<double>(late.size()), digits);
        };
        Print(
          std::format(
            "view tail past the median: >50 {}% >100 {}% >200 {}% >300 {}% >500 {}%",
            share(50.0, 2),
            share(100.0, 2),
            share(200.0, 2),
            share(300.0, 3),
            share(500.0, 3)
          )
        );
        const auto per = [](const std::size_t count) {
          return Fixed(static_cast<double>(count) / 20.0, 0);
        };
        Print(
          std::format(
            "per 3 minutes: sent {}, counted lost by distance {}, by time {}, by timeout {}",
            per(gCounts.sent),
            per(gCounts.lostByDistance),
            per(gCounts.lostByTime),
            per(gCounts.lostByTimeout)
          )
        );
      }
      std::string text;
      for (std::size_t k = 0; k < arrivals.size(); ++k) {
        text += std::format("{} {} {}\n", k, Fixed(BeatAt(k), 3), Fixed(arrivals[k], 3));
      }
      std::error_code error;
      const std::filesystem::path folder = std::filesystem::temp_directory_path(error);
      const std::filesystem::path file = folder /
        std::format("netmodel-views-{}-{:x}-{:x}.txt", platform::process::CurrentProcessId(), SeedOf(link, s), seed);
      std::ofstream written(file, std::ios::binary);
      written << text;
      written.close();
      if (error || !written) {
        return std::nullopt;
      }
      const std::u8string name = file.u8string();
      const auto shownBy = platform::process::Run(
        bench,
        {"carrier=display",
         "arrivals=" + std::string(name.begin(), name.end()),
         std::format("net_ClientInterp={}", s.interp ? 1 : 0),
         std::format("net_ClientInterpAdaptive={}", s.adaptive ? 1 : 0),
         std::format("net_ClientInterpTicks={}", s.floor),
         std::format("net_ClientInterpMaxTicks={}", s.max),
         std::format("net_ClientExtrapolateBeats={}", s.synth)},
        std::chrono::hours(1)
      );
      std::filesystem::remove(file, error);
      if (!shownBy) {
        return std::nullopt;
      }
      const auto answer = online::ParseJson(shownBy->out);
      const JsonNode* const display = answer ? answer->Get("display") : nullptr;
      if (display == nullptr || answer->Get("shown") == nullptr) {
        return std::nullopt;
      }
      const auto stallSeconds = NumberAt(*display, "stallSeconds");
      const auto meanTarget = NumberAt(*display, "meanTarget");
      if (!stallSeconds || !meanTarget) {
        return std::nullopt;
      }
      DisplayRun out;
      const double minutes = BeatAt(beats) / 60'000.0;
      out.figures.stallPerMin = *stallSeconds * 1000.0 / minutes;
      const std::vector<double> shown = NumbersAt(*answer, "shown");
      const double cover = s.interp ? static_cast<double>(s.synth) * 0.1 : 0.0; // 100 ms per made-up beat
      const ShownStalls stalls = ShownStallsOf(shown, cover);
      out.figures.stallLeftPerMin = stalls.minutes > 0.0 ? stalls.leftMs / stalls.minutes : kNan;
      out.figures.depth = *meanTarget;
      // How long each beat waited between its view arriving and being shown, in beats, from beat 50 on, as the lab's
      // beat logs give it (shown_s - arrived_s): the display's buffer depth as players see it. And each real beat's
      // delay from its server time (k beats) to its first moment on screen.
      std::vector<double> waits;
      for (std::size_t k = 50; k < shown.size(); ++k) {
        if (k < arrivals.size() && std::isfinite(arrivals[k]) && shown[k] >= arrivals[k]) {
          waits.push_back((shown[k] - arrivals[k]) / kBeatMs);
        }
        if (shown[k] >= 0.0) {
          out.delays.push_back(shown[k] - BeatAt(k));
        }
      }
      out.figures.wait = waits.empty() ? kNan : Sum(waits) / static_cast<double>(waits.size());
      return out;
    }

    /**
     * Plays SimulateViews through the client's display (`scfa_netbench carrier=display`), over several hours of views.
     */
    std::optional<DisplayRun> DisplayOf(
      const std::string& bench,
      const Link& link,
      const Server& s,
      const Calibration& calibration
    )
    {
      // An hour of views has few freezes, and which datagrams are lost decides them: one hour's frozen time moves by
      // about 1.5 to 1.9 times between seeds (16 % loss: 44-81 ms a minute over five). The average of NETMODEL_SEEDS
      // hours (5) with different seeds; NETMODEL_SEED picks the first.
      const auto given = [](const char* const name, const std::uint64_t fallback) {
        const auto text = Environment(name);
        return (text ? ParseWhole<std::uint64_t>(*text) : std::nullopt).value_or(fallback);
      };
      const std::uint64_t first = given("NETMODEL_SEED", kFirstSeed);
      const std::uint64_t hours = std::max<std::uint64_t>(given("NETMODEL_SEEDS", 5), 1);
      DisplayRun all;
      double runs = 0.0;
      for (std::uint64_t i = 0; i < hours; ++i) {
        const std::optional<DisplayRun> run = DisplayRunOf(bench, link, s, calibration, first + i);
        if (!run) {
          continue;
        }
        runs += 1.0;
        all.figures.stallPerMin += run->figures.stallPerMin;
        all.figures.stallLeftPerMin += run->figures.stallLeftPerMin;
        all.figures.depth += run->figures.depth;
        all.figures.wait += run->figures.wait;
        all.delays.insert(all.delays.end(), run->delays.begin(), run->delays.end());
      }
      if (runs == 0.0) {
        return std::nullopt;
      }
      all.figures.stallPerMin /= runs;
      all.figures.stallLeftPerMin /= runs;
      all.figures.depth /= runs;
      all.figures.wait /= runs;
      return all;
    }

    /**
     * P(Bin(n, p) >= k), summed in logs.
     */
    double BinomialAtLeast(
      const std::uint32_t n,
      const double p,
      const std::uint32_t k
    )
    {
      if (p <= 0.0) {
        return 0.0;
      }
      if (p >= 1.0) {
        return 1.0;
      }
      double below = 0.0;
      for (std::uint32_t i = 0; i < k; ++i) {
        double choose = 0.0; // the logarithm of n over i
        for (std::uint32_t j = 1; j <= i; ++j) {
          choose += std::log(static_cast<double>(n - i + j)) - std::log(static_cast<double>(j));
        }
        below +=
          std::exp(choose + static_cast<double>(i) * std::log(p) + static_cast<double>(n - i) * std::log(1.0 - p));
      }
      return Within(1.0 - below, 0.0, 1.0);
    }

    struct Weighted
    {
      double value = 0.0;
      double weight = 0.0;
    };

    /**
     * How many datagrams a view takes, by the log-normal size the server's views have: (datagrams, weight).
     */
    std::vector<Weighted> ViewDatagrams(
      const Server& s
    )
    {
      const double sigma = std::fmax(s.spread, 0.0);
      const double mu = MeanLog(s.view, sigma);
      // 40 equal-probability bins of the log-normal, by the inverse normal CDF at their midpoints.
      std::vector<Weighted> out;
      for (int i = 0; i < 40; ++i) {
        const double q = (i + 0.5) / 40.0;
        const double size = std::exp(mu + sigma * InverseNormal(q));
        const double n = std::fmax(std::ceil(size / kServerPayload), 1.0);
        const auto same = std::ranges::find(out, n, &Weighted::value);
        if (same != out.end()) {
          same->weight += 1.0 / 40.0;
        } else {
          out.push_back({n, 1.0 / 40.0});
        }
      }
      return out;
    }

    /**
     * P(a run of lost datagrams is r long), geometric with mean b: (1 - 1/b)^(r - 1) / b, up to 60.
     */
    std::vector<Weighted> RunLengths(
      const Link& link
    )
    {
      const double a = 1.0 / std::fmax(link.burst, 1.0);
      std::vector<Weighted> out;
      for (std::uint32_t r = 1; r <= 60; ++r) {
        const double weight = PowWhole(1.0 - a, r - 1) * a;
        if (weight > 1e-12) {
          out.push_back({static_cast<double>(r), weight});
        }
      }
      return out;
    }

    /**
     * How long a lost datagram takes to come back once the loss started: the first datagram after the run of losses
     * leaves R g later (g the gap between datagrams on this link), its ack is back a round trip and the ack delay after
     * that, and loss detection resends at once, no sooner than 9/8 RTT; a resend lost too costs another such cycle,
     * with the next datagram one gap later. Returns (time, weight) pairs.
     */
    std::vector<Weighted> Recovery(
      const Link& link,
      const double gap,
      const double ack,
      const double first
    )
    {
      const double rtt = link.RoundTrip();
      const double cycle = std::fmax(1.125 * rtt, gap + rtt + ack);
      std::vector<Weighted> out;
      double t = std::fmax(1.125 * rtt, first + rtt + ack);
      double left = 1.0;
      for (int i = 0; i < 8; ++i) {
        const double steps = t / std::fmax(gap, 1.0) * link.share + 1.0;
        const double again = link.LossAfterLoss(steps);
        out.push_back({t, left * (1.0 - again)});
        left *= again;
        t += cycle;
      }
      return out;
    }

    /**
     * A view of `datagrams` datagrams that lost one: how often views have that size, and the law of eps + delta + X_R.
     */
    struct LateView
    {
      double datagrams = 0.0;
      double weight = 0.0;
      Dist law;
    };

    struct ViewDelay
    {
      Dist law;
      std::vector<LateView> late;
    };

    /**
     * A view's delay: D_v = eps + delta when none of its n datagrams is lost (probability (1 - p)(1 - c)^(n - 1)); when
     * one is, the run of losses from it is R datagrams long (geometric, mean b) and the view waits for the recovery
     * above, with g = 1000 / (10 n + extra) ms between the link's datagrams. Returns the law of D_v, and per view size
     * (datagrams, weight, the law of eps + delta + X_R).
     */
    ViewDelay ViewDelayOf(
      const Link& link,
      const Server& s,
      const Calibration& calibration
    )
    {
      const Dist oneWay = link.OneWayDist();
      ViewDelay out;
      for (const auto& [n, weight] : ViewDatagrams(s)) {
        const double gap = 1000.0 / s.downRate.value_or(10.0 * n + calibration.serverExtraDown);
        const double ok = link.NoneLost(n);
        out.law.AddShifted(oneWay, calibration.epsServer, weight * ok);
        Dist late;
        for (const auto& [r, ofRun] : RunLengths(link)) {
          for (const auto& [t, ofTime] : Recovery(link, gap, s.ackDelay, r * gap)) {
            late.AddShifted(oneWay, calibration.epsServer + t, ofRun * ofTime);
          }
        }
        for (std::size_t i = 0; i < kBins; ++i) {
          out.law.pmf[i] += weight * (1.0 - ok) * late.pmf[i];
        }
        out.late.push_back({n, weight, std::move(late)});
      }
      return out;
    }

    /**
     * An order's way up: sent at once, D = eps + delta; a lost one (probability p) comes back after the recovery, the
     * client's next datagram leaving u ~ U(0, g) later and the ones after it g apart, g = 1000 / (the client's rate).
     * With `timers` (the channel's mean resend timeout and time rule, from the views' wire: the link is the same both
     * ways) one that is only late goes again too: the server acknowledges the client's next datagram at once (it comes
     * out of turn), the client counts the order lost by time once that acknowledgement is in and the time rule has
     * passed, or at the timeout, and the copy takes a trip of its own, D = eps + min(X, min(RTO, max(rule, u + R)) +
     * Y), X and Y one-way draws and R a round trip. On a link with 120 ms of jitter one draw in 37 is more than 300 ms
     * late; the lab's orders reached the screen 540-732 ms at the 99th percentile where the order sent once gave 782.
     */
    Dist OrderUp(
      const Link& link,
      const Server& s,
      const Calibration& calibration,
      const std::optional<WireTimers>& timers
    )
    {
      const Dist oneWay = link.OneWayDist();
      const double p = link.loss;
      const double gap = 1000.0 / calibration.clientUp;
      Dist d;
      if (timers) {
        const double timeout = timers->timeout / static_cast<double>(timers->samples);
        const double rule = timers->timeRule / static_cast<double>(timers->samples);
        const std::vector<double> cdf = oneWay.Cdf();
        Rng rng(0x0de5);
        const int n = 200'000;
        for (int i = 0; i < n; ++i) {
          const double x = Sample(cdf, rng);
          const double u = rng.Unit() * gap;
          const double there = Sample(cdf, rng);
          const double r = there + Sample(cdf, rng) + 2.0 * calibration.epsServer;
          const double y = Sample(cdf, rng);
          const double t = std::fmin(timeout, std::fmax(rule, u + r));
          d.AddPoint(calibration.epsServer + std::fmin(x, t + y), (1.0 - p) / n);
        }
      } else {
        d.AddShifted(oneWay, calibration.epsServer, 1.0 - p);
      }
      const int steps = 20;
      for (int j = 0; j < steps; ++j) {
        const double u = (j + 0.5) * gap / steps;
        for (const auto& [r, ofRun] : RunLengths(link)) {
          for (const auto& [t, ofTime] : Recovery(link, gap, s.ackDelay, u + (r - 1.0) * gap)) {
            d.AddShifted(oneWay, calibration.epsServer + t, p / steps * ofRun * ofTime);
          }
        }
      }
      return d;
    }

    /**
     * An order's way up, then its wait for the next tick and for the frame.
     */
    Dist WithTickAndFrame(
      const Dist& up
    )
    {
      return up.Convolved(Dist::Uniform(0.0, kBeatMs)).Convolved(Dist::Uniform(0.0, 1000.0 / 60.0));
    }
  } // namespace

  ServerPrediction PredictServer(
    const Link& link,
    const Server& s,
    const Calibration& calibration,
    const std::optional<Event>& event
  )
  {
    const ViewDelay view = ViewDelayOf(link, s, calibration);
    const double quickest = calibration.epsServer + link.Quickest();
    const Dist late = view.law.HeadOfLine(kBeatMs).Shifted(-quickest);
    const double q50 = late.Quantile(0.5);
    const double q95 = late.Quantile(0.95);
    // The depth follows the last 200 views: d = ceil((Q95_w - Q50) / 100 + 0.3) rises past k - 1 when the window's 95th
    // percentile passes Q50 + 100 (k - 1.3), that is when 10 or more of its 200 views are that late:
    //   P(d >= k) = P(Bin(200, P(A - q > Q50 + 100 (k - 1.3))) >= 10).
    std::vector<double> depthP(11, 0.0);
    if (!s.interp) {
      depthP[0] = 1.0;
    } else if (!s.adaptive) {
      depthP[static_cast<std::size_t>(Within(s.floor, 0, 10))] = 1.0;
    } else {
      std::array<double, 12> atLeast{};
      for (std::size_t k = 0; k < atLeast.size(); ++k) {
        atLeast[k] = k <= 1 ? 1.0 : BinomialAtLeast(200, late.Tail(q50 + kBeatMs * (static_cast<double>(k) - 1.3)), 10);
      }
      for (std::int32_t k = 1; k <= 10; ++k) {
        const auto at = static_cast<std::size_t>(k);
        depthP.at(static_cast<std::size_t>(Within(k, s.floor, s.max))) += std::fmax(atLeast[at] - atLeast[at + 1], 0.0);
      }
    }
    double depth = 0.0;
    for (std::size_t k = 0; k < depthP.size(); ++k) {
      depth += static_cast<double>(k) * depthP[k];
    }
    const std::int32_t synth = s.interp ? s.synth : 0;
    const Dist base = WithTickAndFrame(OrderUp(link, s, calibration, std::nullopt));
    Dist order;
    double stallReal = 0.0;
    double stall = 0.0;
    for (std::size_t k = 0; k < depthP.size(); ++k) {
      const double weight = depthP[k];
      if (weight <= 1e-9) {
        continue;
      }
      // The display holds d views behind the newest one in, so it runs d beats behind the usual arrival, q + Q50.
      const Dist shifted = base.Shifted(calibration.serverTickMs + quickest + q50 + BeatAt(k));
      for (std::size_t i = 0; i < kBins; ++i) {
        order.pmf[i] += weight * shifted.pmf[i];
      }
      // Each run of losses stalls the picture once, by its first view's lateness past what the display holds: 600 n p/b
      // runs a minute (a run starts at a datagram with probability (1 - p) c = p / b).
      for (const auto& [n, ofSize, law] : view.late) {
        const double perMin = 600.0 * n * link.loss / std::fmax(link.burst, 1.0);
        const double made = kBeatMs * static_cast<double>(static_cast<std::int32_t>(k) + synth);
        stallReal += weight * ofSize * perMin * law.Excess(quickest + q50 + BeatAt(k));
        stall += weight * ofSize * perMin * law.Excess(quickest + q50 + made);
      }
    }
    const double viewsPerS = 10.0;
    double datagrams = 0.0;
    for (const auto& [n, weight] : ViewDatagrams(s)) {
      datagrams += n * weight;
    }
    const double resent = 1.0 + link.loss; // a lost datagram goes again about once
    const auto quantilesOf = [](const Dist& law) {
      std::vector<double> all;
      for (const double q : Quantiles()) {
        all.push_back(law.Quantile(q));
      }
      return all;
    };
    ServerPrediction out;
    out.viewP50 = view.law.Quantile(0.5);
    out.viewP99 = view.law.Quantile(0.99);
    out.depth = depth;
    out.depthP = depthP;
    out.latenessQ50 = q50;
    out.latenessQ95 = q95;
    out.orderP50 = order.Quantile(0.5);
    out.orderP99 = order.Quantile(0.99);
    out.orderQ = quantilesOf(order);
    out.stallRealPerMin = stallReal;
    out.stallPerMin = stall;
    out.downKbs = viewsPerS * (s.view + datagrams * kServerOverhead) * resent / 1000.0;
    // An ack datagram for each view, and each order in its own datagram.
    out.upKbs = (viewsPerS * (kServerOverhead + 12.0) + s.apm / 60.0 * (70.0 + kServerOverhead)) * resent / 1000.0;
    if (gSwitches.displayBench) {
      gTimers = {};
      if (const auto shown = DisplayOf(*gSwitches.displayBench, link, s, calibration)) {
        out.sim = shown->figures;
        // The order on screen from the display itself: the way up, the wait for the next tick and the frame (base), the
        // server's tick, and each beat's delay from its server time to the screen as the client's display code showed
        // the model's views. The depth formula above misjudges the display's depth when losses come in runs (4.4 beats
        // against the display's 3.3 and the lab's 3.3 at 12 % in runs of 4) and at steady loss (2.1 against 2.5 and 2.5
        // at 12 %). NETMODEL_ORDER_FORMULA=1 keeps the formula.
        if (!shown->delays.empty() && !Environment("NETMODEL_ORDER_FORMULA")) {
          Dist d;
          const double weight = 1.0 / static_cast<double>(shown->delays.size());
          for (const double ms : shown->delays) {
            d.AddPoint(ms, weight);
          }
          // The way up with a late order's copy, the channel's timers as the views' wire had them on average.
          // NETMODEL_UP_ONCE=1 (diagnostic): an order goes again only when lost, as before.
          const bool again = gTimers.samples > 0 && !Environment("NETMODEL_UP_ONCE");
          const Dist way = again ? WithTickAndFrame(OrderUp(link, s, calibration, gTimers)) : base;
          const Dist law = way.Convolved(d).Shifted(calibration.serverTickMs);
          out.orderP50 = law.Quantile(0.5);
          out.orderP99 = law.Quantile(0.99);
          out.orderQ = quantilesOf(law);
        }
      }
    }
    if (event && event->outageMs > 0.0) {
      // Views stop for T; the first one after the outage comes about 50 ms + L after its end (the server resends all in
      // flight when the client's first datagram arrives), and the display covers 100 (d + s) of it.
      const double back = event->outageMs + 50.0 + link.latency;
      const double held = kBeatMs * static_cast<double>(Whole<std::int32_t>(std::round(depth)) + synth);
      out.eventStallMs = std::fmax(back - held, 0.0);
      out.eventCatchupS = event->outageMs / 1000.0 / 0.15;
    }
    if (event && event->burstBytes > 0.0) {
      // The order goes up alone: the views don't wait, the orders behind it do.
      const double line =
        link.bandwidthKbps > 0.0 ? link.bandwidthKbps * kServerPayload / (kServerPayload + kServerOverhead) : kInfinity;
      out.eventOrderWaitMs = event->burstBytes * 8.0 / line;
      out.eventStallMs = out.eventStallMs.value_or(0.0);
    }
    return out;
  }
} // namespace scfa::netmodel
