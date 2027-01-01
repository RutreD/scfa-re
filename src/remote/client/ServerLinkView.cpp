// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/ServerLinkView.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "remote/net/NetChannel.h"

bool scfa::remote::CQueueWatch::Note(
  const std::optional<net::SRoundTrip>& measured,
  const std::uint32_t reconnects
)
{
  if (reconnects != mReconnects) {
    *this = {};
    mReconnects = reconnects;
  }
  if (!measured) {
    mSeconds = 0;
    return false;
  }
  const std::uint64_t queueUs = measured->smoothedUs - std::min(measured->smoothedUs, measured->lowestUs);
  const bool over = queueUs >= (mQueueing ? kOffUs : kOnUs);
  mSeconds = over == mQueueing ? 0 : mSeconds + 1;
  if (mSeconds < kSeconds) {
    return false;
  }
  mQueueing = !mQueueing;
  mSeconds = 0;
  return true;
}

bool scfa::remote::CQueueWatch::Queueing(
  const std::uint32_t reconnects
) const noexcept
{
  return mQueueing && reconnects == mReconnects;
}

scfa::remote::SServerLinkView scfa::remote::ViewOfServerLink(
  const net::ChannelStats& stats,
  const std::uint32_t reconnects,
  const CQueueWatch& queue
)
{
  SServerLinkView view;
  view.lossPercent = stats.lossRecent * 100.0;
  view.reconnects = reconnects;
  if (const std::optional<net::SRoundTrip> measured = stats.RoundTrip()) {
    const double ms = static_cast<double>(measured->smoothedUs) / 1000.0;
    const double lowestMs = static_cast<double>(measured->lowestUs) / 1000.0;
    view.roundTrip = SServerLinkView::SRoundTrip{ms, lowestMs};
    if (queue.Queueing(reconnects)) {
      view.queueMs = std::max(0.0, ms - lowestMs);
    }
  }
  return view;
}

std::string scfa::remote::RoundTripText(
  const SServerLinkView& view
)
{
  if (!view.roundTrip) {
    return "not measured yet";
  }
  return std::format("{} ms (lowest {})", std::lround(view.roundTrip->ms), std::lround(view.roundTrip->lowestMs));
}

std::string scfa::remote::RosterPingText(
  const float ping
)
{
  return ping > 0.0f ? std::to_string(std::lround(ping)) : "-";
}
