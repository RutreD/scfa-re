// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What became of each datagram a peer sent (issue #805): taken, or turned away and why. One set of counters for the
// game channel (moho/net/NetGameChannel.cpp) and the redundant lane (netlink/Link.cpp), so neither drops one silently.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <string>

#include "remote/net/NetChannel.h"

namespace scfa::remote::net
{
  enum class DatagramFate : std::uint8_t
  {
    Accepted,
    Duplicate,
    TooOld,
    Malformed,
    Unauthenticated,
    Closed,
    /**
     * From an address that no connection had.
     */
    NoConnection,
    /**
     * Its connection's handshake was not that far, or the connection was over.
     */
    WrongState,
    Count,
  };

  /**
   * What the log calls it. No default: the compiler names a reason that has no text.
   */
  [[nodiscard]] constexpr const char* DatagramFateName(
    const DatagramFate fate
  ) noexcept
  {
    switch (fate) {
    case DatagramFate::Accepted:
      return "taken";
    case DatagramFate::Duplicate:
      return "duplicate";
    case DatagramFate::TooOld:
      return "too old";
    case DatagramFate::Malformed:
      return "malformed";
    case DatagramFate::Unauthenticated:
      return "unauthenticated";
    case DatagramFate::Closed:
      return "after the channel closed";
    case DatagramFate::NoConnection:
      return "without a connection";
    case DatagramFate::WrongState:
      return "while the connection was not ready";
    case DatagramFate::Count:
      break;
    }
    return "";
  }

  [[nodiscard]] constexpr DatagramFate FateOf(
    const ReceiveResult result
  ) noexcept
  {
    switch (result) {
    case ReceiveResult::Accepted:
      return DatagramFate::Accepted;
    case ReceiveResult::Duplicate:
      return DatagramFate::Duplicate;
    case ReceiveResult::TooOld:
      return DatagramFate::TooOld;
    case ReceiveResult::Malformed:
      return DatagramFate::Malformed;
    case ReceiveResult::Unauthenticated:
      return DatagramFate::Unauthenticated;
    case ReceiveResult::Closed:
      return DatagramFate::Closed;
    }
    return DatagramFate::Malformed;
  }

  /**
   * Not for several threads at once: the owner's lock guards it.
   */
  class DatagramCounts
  {
  public:
    void Count(
      const DatagramFate fate,
      const std::uint64_t datagrams = 1
    ) noexcept
    {
      mCounts[static_cast<std::size_t>(fate)] += datagrams;
    }

    [[nodiscard]] std::uint64_t operator[](
      const DatagramFate fate
    ) const noexcept
    {
      return mCounts[static_cast<std::size_t>(fate)];
    }

    [[nodiscard]] std::uint64_t Total() const noexcept
    {
      return std::accumulate(mCounts.begin(), mCounts.end(), std::uint64_t{0});
    }

    /**
     * "12 datagrams from the peer: 10 taken; turned away: 2 duplicate, 0 too old, ..."
     */
    [[nodiscard]] std::string Text() const
    {
      std::string text = std::to_string(Total()) +
        " datagrams from the peer: " + std::to_string((*this)[DatagramFate::Accepted]) + " taken; turned away: ";
      for (std::size_t i = static_cast<std::size_t>(DatagramFate::Duplicate); i < mCounts.size(); ++i) {
        text += std::to_string(mCounts[i]) + ' ' + DatagramFateName(static_cast<DatagramFate>(i));
        text += i + 1 < mCounts.size() ? ", " : "";
      }
      return text;
    }

  private:
    std::array<std::uint64_t, static_cast<std::size_t>(DatagramFate::Count)> mCounts{};
  };
} // namespace scfa::remote::net
