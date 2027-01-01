// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"

namespace scfa::server
{
  /**
   * Added in our engine implementation (issue #721): the view messages of a carried player that nobody takes on this
   * host. Two hosts of one game send the same views, so a player that comes from another host goes on from the kept
   * ones without a whole view, when it says which beats it holds.
   */
  class CViewTail
  {
  public:
    /**
     * The beat of a `View`, `ViewCheck`, `LuaSync` or `SessionTables` message (the varint after its type).
     */
    [[nodiscard]] static std::uint64_t BeatOf(
      const std::vector<std::uint8_t>& message
    )
    {
      if (message.size() < 2u) {
        return 0u;
      }
      remote::net::ByteReader reader(message.data() + 1, message.size() - 1u);
      const std::uint64_t beat = reader.Varint();
      return reader.Ok() ? beat : 0u;
    }

    /**
     * Whether a later player continues from this kind of message.
     */
    [[nodiscard]] static bool Keeps(
      const std::vector<std::uint8_t>& message
    ) noexcept
    {
      if (message.empty()) {
        return false;
      }
      const auto kind = static_cast<remote::net::ESeatMessage>(message[0]);
      return kind == remote::net::ESeatMessage::View || kind == remote::net::ESeatMessage::ViewCheck ||
        kind == remote::net::ESeatMessage::LuaSync || kind == remote::net::ESeatMessage::SessionTables;
    }

    /**
     * A message nobody took, in the order it was queued; what is more than `keepBeats` older than it is dropped.
     */
    void Keep(
      std::vector<std::uint8_t> message,
      const std::uint32_t keepBeats
    )
    {
      if (!Keeps(message)) {
        return;
      }
      const std::uint64_t newest = BeatOf(message);
      mKept.push_back(std::move(message));
      while (BeatOf(mKept.front()) + keepBeats < newest) {
        mKept.pop_front();
      }
    }

    void Clear() noexcept
    {
      mKept.clear();
      mSkipHeld = false;
    }

    /**
     * The player's link is new: what it held on the old one no longer says what to leave out.
     */
    void StopSkipping() noexcept
    {
      mSkipHeld = false;
    }

    [[nodiscard]] bool HoldsAView() const
    {
      return std::ranges::any_of(mKept, [](const std::vector<std::uint8_t>& kept) {
        return kept[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::View);
      });
    }

    /**
     * What is kept, oldest first.
     */
    [[nodiscard]] const std::deque<std::vector<std::uint8_t>>& Messages() const noexcept
    {
      return mKept;
    }

    [[nodiscard]] std::size_t Kept() const noexcept
    {
      return mKept.size();
    }

    /**
     * A player that holds the views up to `heldView` (and the table and Lua messages up to theirs) asks to go on: the
     * kept messages it lacks go into `out`, in order, and nothing stays kept. False when the next view it needs is no
     * longer kept; it then needs a whole view.
     */
    [[nodiscard]] bool Resume(
      const std::uint64_t heldView,
      const std::uint64_t heldTables,
      const std::uint64_t heldLua,
      std::vector<std::vector<std::uint8_t>>& out
    )
    {
      const auto oldestView = std::ranges::find_if(mKept, [](const std::vector<std::uint8_t>& kept) {
        return kept[0] == static_cast<std::uint8_t>(remote::net::ESeatMessage::View);
      });
      if (oldestView == mKept.end() || BeatOf(*oldestView) > heldView + 1u) {
        Clear();
        return false;
      }
      mHeldView = heldView;
      mHeldTables = heldTables;
      mHeldLua = heldLua;
      mSkipHeld = true;
      for (std::vector<std::uint8_t>& kept : mKept) {
        if (!Holds(kept)) {
          out.push_back(std::move(kept));
        }
      }
      mKept.clear();
      return true;
    }

    /**
     * After a `Resume`, for each message queued later: whether the player holds it already from its earlier host. A
     * host a beat behind the one that left still has such messages to come.
     */
    [[nodiscard]] bool HeldAlready(
      const std::vector<std::uint8_t>& message
    )
    {
      if (!mSkipHeld || message.empty()) {
        return false;
      }
      if (
        static_cast<remote::net::ESeatMessage>(message[0]) == remote::net::ESeatMessage::View &&
        BeatOf(message) > std::max({mHeldView, mHeldTables, mHeldLua}) + 2u
      ) {
        // Well past everything it held: nothing later is held either. A beat's Lua and table messages may come on
        // either side of its view, so not at the first new view.
        mSkipHeld = false;
        return false;
      }
      return Holds(message);
    }

  private:
    [[nodiscard]] bool Holds(
      const std::vector<std::uint8_t>& message
    ) const
    {
      const std::uint64_t beat = BeatOf(message);
      switch (static_cast<remote::net::ESeatMessage>(message[0])) {
      case remote::net::ESeatMessage::View:
      case remote::net::ESeatMessage::ViewCheck:
        return beat <= mHeldView;
      case remote::net::ESeatMessage::SessionTables:
        return beat <= mHeldTables;
      case remote::net::ESeatMessage::LuaSync:
        return beat <= mHeldLua;
      default:
        return false;
      }
    }

    std::deque<std::vector<std::uint8_t>> mKept; // oldest first
    std::uint64_t mHeldView = 0;                 // after `Resume`: what the player held then
    std::uint64_t mHeldTables = 0;
    std::uint64_t mHeldLua = 0;
    bool mSkipHeld = false;
  };
} // namespace scfa::server
