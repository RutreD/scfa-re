// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "remote/net/GameLinks.h"

namespace scfa::remote::client
{
  /**
   * Added in our engine implementation (issue #720): what the player's game says to its host only once, or when it
   * changes. A new link may be to another host, and what was on its way over a lost one never came, so every new link
   * starts with these again. The host takes a repeated one without effect.
   */
  class CSaidToHost
  {
  public:
    void Note(
      const std::span<const std::uint8_t> message
    )
    {
      if (message.empty()) {
        return;
      }
      switch (static_cast<net::ESeatMessage>(message[0])) {
      case net::ESeatMessage::ContentReport:
        mSaid.clear(); // a game's first
        break;
      case net::ESeatMessage::ModReport:
      case net::ESeatMessage::Loaded:
      case net::ESeatMessage::SpeedLimit:
        break;
      default:
        return;
      }
      const auto same = std::ranges::find_if(mSaid, [kind = message[0]](const std::vector<std::uint8_t>& said) {
        return said[0] == kind;
      });
      if (same != mSaid.end()) {
        same->assign(message.begin(), message.end());
      } else {
        mSaid.emplace_back(message.begin(), message.end());
      }
    }

    /**
     * The last message of each kind, in the order the kinds were first said.
     */
    [[nodiscard]] const std::vector<std::vector<std::uint8_t>>& Messages() const noexcept
    {
      return mSaid;
    }

  private:
    std::vector<std::vector<std::uint8_t>> mSaid;
  };
} // namespace scfa::remote::client
