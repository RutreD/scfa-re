// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

// Added in our engine implementation (issue #721): the orders a player of a view-fed game sent, kept until they are
// surely in the game, so a new host of a carried player gets the ones the old host took with it, and no other twice.
//
// An order here is one `ESeatMessage::Command` message. They count from 0 over the whole game, in the order given.
// A host that carries a player puts them into the game in that order and says after each connection how many are in
// (`ESeatMessage::OrdersIn`): those are done, the ones after them go again, then the ones given meanwhile. A host or
// a server that never says it changes nothing: orders on their way when a link breaks are lost, new ones go at once.

namespace scfa::remote::client
{
  class COrderKeeper
  {
  public:
    using Frame = std::vector<std::uint8_t>;

    /**
     * With the new host's views coming and no count from it for this long, the orders go on without one.
     */
    static constexpr double kMostSecondsWaited = 3.0;
    /**
     * What one view adds to that wait at the most: views that come at once, or after a stop, are no such time.
     */
    static constexpr double kMostSecondsPerView = 0.2;
    /**
     * An order answered this many beats ago is in the game on every PC that plays it.
     */
    static constexpr std::uint64_t kBeatsKept = 300;

    struct SStats
    {
      std::uint64_t given = 0;
      std::uint64_t resent = 0;    // went to a second host, the first one hadn't put them into the game
      std::uint64_t alreadyIn = 0; // not answered by the first host, and in the game
      std::uint64_t held = 0;      // given while the new host's count was awaited
      std::uint64_t lost = 0;      // on their way when a link broke, with no count to tell
      std::uint64_t counts = 0;    // `OrdersIn` messages taken
      std::uint64_t waitsGivenUp = 0;
    };

    /**
     * What became of the orders sent earlier, for whoever pairs answers with them: `in` and `lost` first.
     */
    struct SChange
    {
      std::size_t in = 0;    // the oldest unanswered ones: in the game, with no answer to come
      std::size_t lost = 0;  // the oldest unanswered ones: given up
      std::size_t again = 0; // answered ones that go again: they are answered once more, before all others
    };

    /**
     * The link's session when the game starts: a lobby may have connected again.
     */
    void StartIn(
      const std::uint32_t session
    ) noexcept
    {
      mSession = session;
    }

    /**
     * An order the player gives; `NextToSend` hands it out.
     */
    void Add(
      Frame frame
    )
    {
      mKept.push_back(SOrder{.number = mNext++, .frame = std::move(frame)});
      ++mStats.given;
      mStats.held += mWaiting ? 1u : 0u;
    }

    /**
     * The oldest order that is to go to the host now; null: none.
     */
    [[nodiscard]] const Frame* NextToSend() const
    {
      return mWaiting || mSent == mKept.size() ? nullptr : &mKept[mSent].frame;
    }

    /**
     * The link took what `NextToSend` gave.
     */
    void OnSent()
    {
      if (mSent < mKept.size()) {
        mStats.resent += std::exchange(mKept[mSent++].again, false) ? 1u : 0u;
        mSentInSession = true;
      }
    }

    /**
     * The link's session, from the messages that come over it and from the link itself.
     */
    [[nodiscard]] SChange OnSession(
      const std::uint32_t session
    )
    {
      if (session == mSession) {
        return {};
      }
      mSession = session;
      mFirstSession = false;
      mTold = false;
      mSentInSession = false;
      mSecondsWaited = 0.0;
      mLastViewAt.reset();
      // Hosts say it only once the game runs: before that, having heard none is no sign that this one won't.
      mWaiting = mHostsTell || (mFromStart && mNewest == 0u);
      return mWaiting ? SChange{} : GoOnWithout();
    }

    /**
     * The host has put `count` of this player's orders into the game, and no other host will put in more.
     */
    [[nodiscard]] SChange OnOrdersIn(
      const std::uint64_t count
    )
    {
      if (std::exchange(mTold, true)) {
        return {};
      }
      mHostsTell = true;
      ++mStats.counts;
      SChange change;
      if (!std::exchange(mWaiting, false)) {
        // Orders may have gone meanwhile, and the count can't tell which of them it has, except in a game seen from
        // its start, where the numbers are the game's own.
        if (mSentInSession) {
          mNumbered = mFirstSession && mFromStart && mNumbered && count <= mNext;
          return change;
        }
      } else if (mNumbered && count <= mNext) {
        while (!mKept.empty() && mKept.front().number < count) {
          change.in += mSent > 0u && mAnswered == 0u ? 1u : 0u;
          PopFront();
        }
        mStats.alreadyIn += change.in;
      } else {
        change.lost = DropSent();
      }
      mNumbered = true;
      mNext = count;
      change.again = std::exchange(mAnswered, 0u);
      const std::size_t sent = std::exchange(mSent, 0u);
      for (std::size_t index = 0; index < mKept.size(); ++index) {
        mKept[index].number = mNext++;
        mKept[index].again = mKept[index].again || index < sent;
      }
      return change;
    }

    /**
     * A view of beat `beat` came at `now`, in seconds.
     */
    [[nodiscard]] SChange OnView(
      const std::uint64_t beat,
      const double now
    )
    {
      mFromStart = mFromStart && (std::exchange(mViewSeen, true) || beat <= kFirstBeats);
      mNewest = std::max(mNewest, beat);
      while (mAnswered > 0u && mKept.front().answeredAt + kBeatsKept <= mNewest) {
        PopFront();
      }
      mSecondsWaited += mLastViewAt ? std::clamp(now - *mLastViewAt, 0.0, kMostSecondsPerView) : 0.0;
      mLastViewAt = now;
      if (!mWaiting || mSecondsWaited < kMostSecondsWaited) {
        return {};
      }
      mWaiting = false;
      ++mStats.waitsGivenUp;
      return GoOnWithout();
    }

    /**
     * The host answered the next order in the order sent: it went into beat `beat`, 0 when it didn't go in.
     */
    void OnAnswered(
      const std::uint64_t beat
    )
    {
      if (mAnswered < mSent) {
        mKept[mAnswered++].answeredAt = std::max(beat, mNewest);
      }
    }

    [[nodiscard]] std::uint32_t Session() const noexcept
    {
      return mSession;
    }
    [[nodiscard]] bool Waiting() const noexcept
    {
      return mWaiting;
    }
    /**
     * The orders sent that have no answer yet.
     */
    [[nodiscard]] std::size_t Unanswered() const noexcept
    {
      return mSent - mAnswered;
    }
    [[nodiscard]] std::size_t Kept() const noexcept
    {
      return mKept.size();
    }
    /**
     * The number of the next order given.
     */
    [[nodiscard]] std::uint64_t Next() const noexcept
    {
      return mNext;
    }
    [[nodiscard]] const SStats& Stats() const noexcept
    {
      return mStats;
    }

  private:
    /**
     * A game's first views, one of which a player who is there from its start gets first.
     */
    static constexpr std::uint64_t kFirstBeats = 2;

    struct SOrder
    {
      std::uint64_t number = 0;
      Frame frame;
      bool again = false;           // sent to an earlier host, which didn't put it into the game
      std::uint64_t answeredAt = 0; // once answered: the beat it went into, or the newest view's then
    };

    void PopFront()
    {
      mKept.pop_front();
      mSent -= mSent > 0u ? 1u : 0u;
      mAnswered -= mAnswered > 0u ? 1u : 0u;
    }

    /**
     * The orders sent go; returns how many of them had no answer.
     */
    std::size_t DropSent()
    {
      const std::size_t lost = Unanswered();
      mKept.erase(mKept.begin(), mKept.begin() + static_cast<std::ptrdiff_t>(mSent));
      mSent = 0;
      mAnswered = 0;
      mStats.lost += lost;
      return lost;
    }

    /**
     * What was on its way is lost, as nothing says whether it went in; the orders given since go now.
     */
    [[nodiscard]] SChange GoOnWithout()
    {
      mNumbered = false;
      return SChange{.lost = DropSent()};
    }

    std::deque<SOrder> mKept;  // the oldest first
    std::size_t mSent = 0;     // how many of them went to a host: the oldest ones
    std::size_t mAnswered = 0; // how many of those were answered: the oldest ones
    std::uint64_t mNext = 0;
    std::uint64_t mNewest = 0; // the newest view's beat
    std::uint32_t mSession = 0;
    double mSecondsWaited = 0.0;
    std::optional<double> mLastViewAt; // in this session
    bool mFirstSession = true;
    bool mFromStart = true;
    bool mViewSeen = false;
    bool mNumbered = true;       // the numbers are the game's own
    bool mHostsTell = false;     // a host has said a count in this game
    bool mTold = false;          // this session's host has
    bool mWaiting = false;       // for this session's count
    bool mSentInSession = false; // an order went in this session
    SStats mStats;
  };
} // namespace scfa::remote::client
