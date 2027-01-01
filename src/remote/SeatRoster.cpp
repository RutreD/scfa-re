// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/SeatRoster.h"

#include <algorithm>
#include <utility>

#include "remote/net/GameLinks.h"

// Added in our engine implementation, server mode: see SeatRoster.h.

namespace scfa::remote
{
  std::vector<std::uint8_t> EncodeRosterMessage(
    const wire::SRoster& roster
  )
  {
    wire::BitWriter writer;
    roster.Encode(writer);
    const std::span<const std::uint8_t> bits = writer.Bytes();
    std::vector<std::uint8_t> message;
    message.reserve(1u + bits.size());
    message.push_back(static_cast<std::uint8_t>(net::ESeatMessage::Roster));
    message.insert(message.end(), bits.begin(), bits.end());
    return message;
  }

  std::optional<wire::SRoster> DecodeRosterMessage(
    const std::span<const std::uint8_t> message
  )
  {
    if (message.empty() || message[0] != static_cast<std::uint8_t>(net::ESeatMessage::Roster)) {
      return std::nullopt;
    }
    wire::BitReader reader(message.subspan(1));
    return wire::SRoster::Decode(reader);
  }

  float RosterPing(
    const net::ChannelStats& stats
  ) noexcept
  {
    const std::optional<net::SRoundTrip> measured = stats.RoundTrip();
    return measured ? static_cast<float>(std::max<std::uint64_t>(measured->smoothedUs / 1000u, 1u)) : 0.0f;
  }

  bool SameBesidesTimes(
    const wire::SRoster& a,
    const wire::SRoster& b
  ) noexcept
  {
    if (a.localIndex != b.localIndex || a.entries.size() != b.entries.size()) {
      return false;
    }
    for (std::size_t i = 0; i < a.entries.size(); ++i) {
      wire::SRosterEntry left = a.entries[i];
      left.ping = b.entries[i].ping;
      left.quiet = b.entries[i].quiet;
      left.behind = b.entries[i].behind;
      left.awaySeconds = b.entries[i].awaySeconds;
      if (!(left == b.entries[i])) {
        return false;
      }
    }
    return true;
  }

  std::vector<SAwayNotice> AwayNotices(
    const wire::SRoster& before,
    const wire::SRoster& now
  )
  {
    using EAway = wire::SRosterEntry::EAway;
    std::vector<SAwayNotice> notices;
    for (const wire::SRosterEntry& entry : now.entries) {
      if (static_cast<std::int32_t>(entry.index) == now.localIndex) {
        continue;
      }
      const auto old = std::find_if(before.entries.begin(), before.entries.end(), [&entry](const auto& other) {
        return other.index == entry.index;
      });
      const EAway was = old != before.entries.end() && old->connected ? old->away : EAway::None;
      const EAway is = entry.connected ? entry.away : EAway::None;
      if (was == is) {
        continue;
      }
      SAwayNotice notice{entry.name, SAwayNotice::EKind::Back, 0u};
      if (is == EAway::Lost) {
        notice.kind = SAwayNotice::EKind::Lost;
        notice.seconds = entry.awaySeconds;
      } else if (is == EAway::Returning) {
        notice.kind = SAwayNotice::EKind::Returning;
      } else if (!entry.connected) {
        notice.kind = SAwayNotice::EKind::Gone;
      }
      notices.push_back(std::move(notice));
    }
    return notices;
  }

  std::vector<std::uint8_t> EncodeChatMessage(
    const int clientIndex,
    const std::span<const std::uint8_t> payload
  )
  {
    std::vector<std::uint8_t> message;
    message.reserve(3u + payload.size());
    message.push_back(static_cast<std::uint8_t>(net::ESeatMessage::Chat));
    auto value = static_cast<std::uint32_t>(clientIndex < 0 ? 0 : clientIndex);
    do {
      const auto low = static_cast<std::uint8_t>(value & 0x7Fu);
      value >>= 7u;
      message.push_back(static_cast<std::uint8_t>(low | (value != 0u ? 0x80u : 0u)));
    } while (value != 0u);
    message.insert(message.end(), payload.begin(), payload.end());
    return message;
  }

  bool DecodeChatMessage(
    const std::span<const std::uint8_t> message,
    int& clientIndex,
    std::span<const std::uint8_t>& payload
  )
  {
    if (message.empty() || message[0] != static_cast<std::uint8_t>(net::ESeatMessage::Chat)) {
      return false;
    }
    std::uint32_t value = 0;
    std::size_t at = 1;
    for (unsigned shift = 0;; shift += 7u) {
      if (at >= message.size() || shift > 14u) {
        return false; // cut short, or more than an index needs
      }
      const std::uint8_t byte = message[at++];
      value |= static_cast<std::uint32_t>(byte & 0x7Fu) << shift;
      if ((byte & 0x80u) == 0u) {
        break;
      }
    }
    if (value >= wire::SRoster::kMaxEntries || message.size() - at > kMaxChatBytes) {
      return false;
    }
    clientIndex = static_cast<int>(value);
    payload = message.subspan(at);
    return true;
  }

  bool CChatBudget::Take(
    const std::uint64_t nowUs
  ) noexcept
  {
    if (mStarted && nowUs > mLastUs) {
      mTokens = std::min(kBurst, mTokens + static_cast<double>(nowUs - mLastUs) * 1e-6 * kPerSecond);
    }
    mStarted = true;
    mLastUs = std::max(mLastUs, nowUs);
    if (mTokens < 1.0) {
      return false;
    }
    mTokens -= 1.0;
    return true;
  }
} // namespace scfa::remote
