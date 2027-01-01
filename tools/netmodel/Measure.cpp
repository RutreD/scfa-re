// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "netmodel/Measure.h"

#include "netmodel/Numbers.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace scfa::netmodel
{
  namespace
  {
    /**
     * Orders and views of the first 20 s and the last 10 s are left out, as the lab's report does.
     */
    constexpr double kSkipStartMs = 20'000.0;
    constexpr double kSkipEndMs = 10'000.0;
    constexpr double kFrameS = 1.5 / 60.0;

    /**
     * The percentile `q` of values in rising order.
     */
    double Percentile(
      const std::vector<double>& sorted,
      const double q
    )
    {
      if (sorted.empty()) {
        return kNan;
      }
      const auto rank = Whole<std::size_t>(std::ceil(q / 100.0 * static_cast<double>(sorted.size())));
      return sorted[Within<std::size_t>(rank, 1, sorted.size()) - 1];
    }

    std::vector<double> PercentilesOf(
      const std::vector<double>& sorted
    )
    {
      std::vector<double> all;
      for (const double q : Quantiles()) {
        all.push_back(Percentile(sorted, q * 100.0));
      }
      return all;
    }

    /**
     * The number at the end of a path of members; NaN when it is missing.
     */
    double Read(
      const JsonNode& run,
      const std::initializer_list<const char*> path
    )
    {
      const JsonNode* node = &run;
      for (const char* const key : path) {
        node = Member(node, key);
      }
      return node != nullptr && node->kind == JsonNode::Kind::Number ? node->number : kNan;
    }

    /**
     * What each run gave at one lag.
     */
    struct Totals
    {
      double ms = 0.0;
      std::size_t pauses = 0;

      void Add(
        const Stall& stall
      )
      {
        ms += stall.ms;
        pauses += stall.pauses;
      }

      [[nodiscard]] LagStall Per(
        const double lag,
        const double minutes
      ) const
      {
        return {lag, ms / minutes, static_cast<double>(pauses) * 10.0 / minutes};
      }
    };
  } // namespace

  LockstepMeasured MeasureLockstep(
    const Runs& runs
  )
  {
    std::vector<double> all;
    double minutes = 0.0;
    const std::vector<double> lags = Lags();
    std::vector<Totals> paced(lags.size());
    std::vector<Totals> fixed(lags.size());
    // An outage or a large order holds the network until a moment, whatever is sent: there the delays count from the
    // bench's own sending (PaceFixed); everywhere else from the game's (Pace).
    bool event = false;
    if (!runs.empty()) {
      const JsonNode* const partitions = runs[0]->Get("partitions");
      event = Read(*runs[0], {"burstbytes"}) > 0.0 || (partitions != nullptr && !partitions->items.empty());
    }
    double datagrams = 0.0;
    double bytes = 0.0;
    double linkSeconds = 0.0;
    for (const JsonNode* const run : runs) {
      const auto beats = Whole<std::size_t>(Read(*run, {"beats"}));
      minutes += static_cast<double>(beats) * kBeatMs / 60'000.0;
      std::vector<double> worst(beats, 0.0);
      static const std::vector<JsonNode> kNoLinks;
      const JsonNode* const links = run->Get("links");
      for (const JsonNode& link : links != nullptr ? links->items : kNoLinks) {
        const std::vector<double> delays = NumbersAt(link, "delay");
        for (std::size_t k = 0; k < delays.size(); ++k) {
          const double d = delays[k];
          if (k < beats) {
            worst[k] = std::fmax(worst[k], d < 0.0 ? kMissingMs : d);
          }
          if (d >= 0.0) {
            all.push_back(d);
          }
        }
        datagrams += Read(link, {"datagrams"});
        bytes += Read(link, {"bytes"});
        linkSeconds += static_cast<double>(beats) * kBeatMs / 1000.0;
      }
      for (std::size_t i = 0; i < lags.size(); ++i) {
        const Stall sentByBench = PaceFixed(worst, lags[i]);
        paced[i].Add(event ? sentByBench : Pace(worst, lags[i]));
        fixed[i].Add(sentByBench);
      }
    }
    LockstepMeasured out;
    for (std::size_t i = 0; i < lags.size(); ++i) {
      out.byLag.push_back(paced[i].Per(lags[i], minutes));
      out.byLagFixed.push_back(fixed[i].Per(lags[i], minutes));
    }
    std::ranges::sort(all);
    out.deliveryQ = PercentilesOf(all);
    out.p50 = Percentile(all, 50.0);
    out.p99 = Percentile(all, 99.0);
    out.lagNeeded = LagNeeded(out.byLag);
    out.lagNeededFixed = LagNeeded(out.byLagFixed);
    out.datagramsPerLinkS = datagrams / linkSeconds;
    out.bytesPerLinkS = bytes / linkSeconds;
    return out;
  }

  ShownStalls ShownStallsOf(
    const std::vector<double>& shownMs,
    const double coverS
  )
  {
    std::vector<double> times;
    for (const double t : shownMs) {
      if (t >= kSkipStartMs) {
        times.push_back(t / 1000.0);
      }
    }
    if (times.size() < 10) {
      return {};
    }
    double all = 0.0;
    double left = 0.0;
    for (std::size_t i = 1; i < times.size(); ++i) {
      const double stall = (times[i] - times[i - 1]) - 0.1;
      if (stall > kFrameS) {
        all += stall;
        left += std::fmax(stall - coverS, 0.0);
      }
    }
    return {all * 1000.0, left * 1000.0, (times.back() - times.front()) / 60.0};
  }

  ServerMeasured MeasureServer(
    const Runs& runs
  )
  {
    std::vector<double> views;
    std::vector<double> orders;
    ServerMeasured out;
    double minutes = 0.0;
    double stall = 0.0;
    double real = 0.0;
    double left = 0.0;
    double shownMinutes = 0.0;
    double down = 0.0;
    double up = 0.0;
    double seconds = 0.0;
    double target = 0.0;
    double most = 0.0;
    for (const JsonNode* const run : runs) {
      const double beats = Read(*run, {"beats"});
      const double end = beats * kBeatMs - kSkipEndMs;
      const std::vector<double> delays = NumbersAt(*run, "viewDelay");
      for (std::size_t k = 0; k < delays.size(); ++k) {
        const double t = static_cast<double>(k) * kBeatMs;
        if (delays[k] >= 0.0 && t >= kSkipStartMs && t <= end) {
          views.push_back(delays[k]);
        }
      }
      const std::vector<double> given = NumbersAt(*run, "orderGiven");
      const std::vector<double> toScreen = NumbersAt(*run, "orderToScreen");
      for (std::size_t i = 0; i < std::min(given.size(), toScreen.size()); ++i) {
        if (given[i] >= kSkipStartMs && given[i] <= end) {
          if (toScreen[i] >= 0.0) {
            orders.push_back(toScreen[i]);
          } else {
            ++out.ordersUnseen;
          }
        }
      }
      minutes += beats * kBeatMs / 60'000.0;
      stall += Read(*run, {"display", "stallSeconds"}) * 1000.0;
      // The made-up beats cover 100 ms each (net_ClientExtrapolateBeats, 2 by default; none with the buffer off).
      static const JsonNode kNone;
      const JsonNode* const interp = run->Get("interp");
      const JsonNode& buffer = interp != nullptr ? *interp : kNone;
      const double made = FlagAt(buffer, "enabled", true) ? NumberAt(buffer, "synth", 2.0) : 0.0;
      const ShownStalls shown = ShownStallsOf(NumbersAt(*run, "shown"), made * 0.1);
      real += shown.allMs;
      left += shown.leftMs;
      shownMinutes += shown.minutes;
      down += Read(*run, {"down", "bytes"});
      up += Read(*run, {"up", "bytes"});
      seconds += Read(*run, {"seconds"});
      target += Read(*run, {"display", "meanTarget"});
      most = std::fmax(most, Read(*run, {"display", "mostTarget"}));
    }
    std::ranges::sort(views);
    std::ranges::sort(orders);
    out.viewP50 = Percentile(views, 50.0);
    out.viewP99 = Percentile(views, 99.0);
    out.orderQ = PercentilesOf(orders);
    out.orderP50 = Percentile(orders, 50.0);
    out.orderP99 = Percentile(orders, 99.0);
    out.stallPerMin = stall / minutes;
    out.stallRealPerMin = shownMinutes > 0.0 ? real / shownMinutes : kNan;
    out.stallLeftPerMin = shownMinutes > 0.0 ? left / shownMinutes : kNan;
    out.meanTarget = target / static_cast<double>(runs.size());
    out.mostTarget = most;
    out.downKbs = down / seconds / 1000.0;
    out.upKbs = up / seconds / 1000.0;
    return out;
  }

  double StallAt(
    const std::vector<LagStall>& byLag,
    const double lag
  )
  {
    const auto at = std::ranges::find_if(byLag, [lag](const LagStall& row) {
      return std::fabs(row.lag - lag) < 0.1;
    });
    return at != byLag.end() ? at->ms : kNan;
  }
} // namespace scfa::netmodel
