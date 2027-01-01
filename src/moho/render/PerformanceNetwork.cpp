// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see PerformanceNetwork.h).

#include "moho/render/PerformanceNetwork.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "moho/net/NetlinkPeers.h"
#include "moho/render/PerformanceReading.h"

namespace moho::perfpanel
{
  void ReadPlayerLink(
    Player& player,
    const std::span<const SNetlinkPeerInfo> links,
    const std::int64_t uid
  )
  {
    const auto link = std::ranges::find(links, uid, &SNetlinkPeerInfo::id);
    if (link == links.end() || !link->connected) {
      return;
    }
    player.lossPercent = link->received > 0 ? link->lossPercent : -1.0;
    player.resends = link->resends;
    player.relayed = link->Relayed();
    player.steam = link->onSteam;
  }

  namespace
  {
    /**
     * The tenth of a second that `at` lies in. Fixed ones, so that a drawn column never changes with a later sample.
     */
    [[nodiscard]] std::int64_t TenthOf(
      const double at
    )
    {
      return static_cast<std::int64_t>(std::floor(at / NetHistory::kBeat));
    }
  } // namespace

  bool NetHistory::IsDue(
    const double last,
    const double now
  )
  {
    return TenthOf(now) != TenthOf(last);
  }

  void NetHistory::Add(
    NetSample sample
  )
  {
    bool waited = false;
    double passed = 0.0;
    if (!mEntries.empty()) {
      const NetSample& before = mEntries.back().sample;
      // Another game, or another kind of link: what was counted before says nothing about it.
      if (sample.server != before.server || sample.step < before.step || sample.at < before.at) {
        Clear();
      } else {
        passed = std::max(0.0, sample.at - before.at);
        // The simulation stood still although nobody has paused it, and it says for whom. A server's missing step is
        // counted once, so the wait lasts until there is something to show again.
        waited = !sample.paused &&
          (sample.server ? sample.starved > before.starved || (mWaiting && sample.depth <= 0.0)
                         : sample.step == before.step && sample.ready <= 0 && sample.wait != Wait::Nothing);
      }
    }
    if (waited) {
      if (!mWaiting) {
        ++mWaits;
        mWaitSince = sample.at - passed;
      }
      mWaitedSeconds += passed;
      mWaitsFor = sample.waitsFor;
    }
    mWaiting = waited;
    mEntries.push_back({std::move(sample), waited});
    const std::int64_t oldest = TenthOf(mEntries.back().sample.at) - static_cast<std::int64_t>(kColumns);
    while (TenthOf(mEntries.front().sample.at) <= oldest) {
      mEntries.pop_front();
    }
  }

  NetReading NetHistory::Read() const
  {
    NetReading reading;
    reading.waits = mWaits;
    reading.waitedSeconds = mWaitedSeconds;
    reading.columns.resize(kColumns);
    if (mEntries.empty()) {
      return reading;
    }
    reading.last = mEntries.back().sample;
    if (mWaiting) {
      reading.waitsSince = reading.last.at - mWaitSince;
      reading.waitsFor = mWaitsFor;
    }

    const std::int64_t now = TenthOf(reading.last.at);
    double changes = 0.0;
    std::size_t changed = 0;
    // The rates are of the last second, summed step by step: a link that goes takes its count along, and the step in
    // which that happened tells nothing about this count.
    struct Sum
    {
      std::uint64_t NetSample::* count;
      double NetReading::* rate;
      std::uint64_t added = 0;
      double seconds = 0.0;
    };
    std::array<Sum, 5> sums{
      {{&NetSample::sent, &NetReading::sentPerSecond},
       {&NetSample::received, &NetReading::receivedPerSecond},
       {&NetSample::resends, &NetReading::resendsPerSecond},
       {&NetSample::copies, &NetReading::copiesPerSecond},
       {&NetSample::bytes, &NetReading::bytesPerSecond}}
    };
    for (std::size_t at = 0; at < mEntries.size(); ++at) {
      const auto& [sample, waited] = mEntries[at];
      NetReading::Column& column = reading.columns[kColumns - 1 - static_cast<std::size_t>(now - TenthOf(sample.at))];
      column.pingMs = sample.pingMs;
      column.steps = sample.server ? static_cast<float>(std::max(0.0, sample.depth)) : static_cast<float>(sample.ready);
      column.waited = column.waited || waited;
      if (at == 0) {
        continue;
      }
      const NetSample& before = mEntries[at - 1].sample;
      if (sample.pingMs > 0.0f && before.pingMs > 0.0f) {
        changes += std::abs(static_cast<double>(sample.pingMs) - before.pingMs);
        ++changed;
      }
      if (sample.at > reading.last.at - 1.0) {
        for (Sum& sum : sums) {
          if (sample.*sum.count >= before.*sum.count) {
            sum.added += sample.*sum.count - before.*sum.count;
            sum.seconds += sample.at - before.at;
          }
        }
      }
    }
    if (changed != 0) {
      reading.jitterMs = changes / static_cast<double>(changed);
    }
    for (const Sum& sum : sums) {
      if (sum.seconds > 0.0) {
        reading.*sum.rate = static_cast<double>(sum.added) / sum.seconds;
      }
    }
    return reading;
  }

  void NetHistory::Clear()
  {
    *this = {};
  }
} // namespace moho::perfpanel
