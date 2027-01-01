// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "remote/ViewCheck.h"
#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "remote/net/Handshake.h"
#include "remote/net/UdpSocket.h"

// Added in our engine implementation (issue #721): how a player checks the views it plays from. Its host's own checks
// tell whether it holds what that host sent; a second host's checks tell whether both hosts run the same game; and the
// beats it holds let the second host go on from there when the first one leaves.

namespace scfa::remote::client
{
  /**
   * The frames held against the server's own checks: when to ask for them whole, and what became of it.
   */
  class CHeldViewCheck
  {
  public:
    enum class EVerdict : std::uint8_t
    {
      Matches,
      /**
       * The frames differ: the server should send them whole.
       */
      AskWhole,
      /**
       * They still differ; asked already.
       */
      Differs,
      /**
       * They are right again after a mismatch.
       */
      MatchesAgain,
    };

    /**
     * Beats before a mismatch that stays is asked about again: the server sends a view whole once in 10 s at the most
     * and drops what is asked in between.
     */
    static constexpr std::uint64_t kAskAgainBeats = 150;

    [[nodiscard]] EVerdict Take(
      const SViewCheck& expected,
      const SFrameHashes& held
    ) noexcept
    {
      ++mChecks;
      if (held == expected.held) {
        mStays = false;
        return std::exchange(mAsked, false) ? EVerdict::MatchesAgain : EVerdict::Matches;
      }
      ++mMismatches;
      mStays = mStays || (mAsked && mWholeSince);
      if (mAsked && expected.beat >= mAskedBeat && expected.beat - mAskedBeat < kAskAgainBeats) {
        return EVerdict::Differs;
      }
      mAsked = true;
      mWholeSince = false;
      mAskedBeat = expected.beat;
      return EVerdict::AskWhole;
    }

    /**
     * A view whose frames came whole is held from here on.
     */
    void TookWhole() noexcept
    {
      mWholeSince = true;
    }

    /**
     * Whether the frames held are what the host shows: they match its checks, or a whole view didn't make them match.
     * False while a whole view is awaited: a frame damaged here says nothing about the host.
     */
    [[nodiscard]] bool Settled() const noexcept
    {
      return !mAsked || mStays;
    }
    [[nodiscard]] std::uint64_t Checks() const noexcept
    {
      return mChecks;
    }
    [[nodiscard]] std::uint64_t Mismatches() const noexcept
    {
      return mMismatches;
    }

  private:
    bool mAsked = false;
    bool mWholeSince = false; // a whole view came after the ask
    bool mStays = false;      // and didn't make them match
    std::uint64_t mAskedBeat = 0;
    std::uint64_t mChecks = 0;
    std::uint64_t mMismatches = 0;
  };

  /**
   * What this player holds after each checked beat against what a second host says a player of this army holds.
   */
  class CHostComparison
  {
  public:
    enum class EResult : std::uint8_t
    {
      /**
       * The other side of this beat hasn't come.
       */
      NotYet,
      Agree,
      Differ,
    };

    /**
     * Beats kept of each side while the other's haven't come: 51 s of checks at the least (`ChecksBeat`).
     */
    static constexpr std::size_t kMostBeats = 256;

    /**
     * What this player holds after `beat`'s view.
     */
    [[nodiscard]] EResult TakeOwn(
      const std::uint64_t beat,
      const SFrameHashes& held
    )
    {
      return Pair(beat, held, mOwn, mOther);
    }
    /**
     * What the other host says is held after `beat`'s view.
     */
    [[nodiscard]] EResult TakeOther(
      const std::uint64_t beat,
      const SFrameHashes& held
    )
    {
      return Pair(beat, held, mOther, mOwn);
    }

    /**
     * Another pair of hosts from now on: nothing kept or counted of the last one stays.
     */
    void Reset() noexcept
    {
      mOwn.clear();
      mOther.clear();
      mCompared = 0;
      mDiffering = 0;
    }

    [[nodiscard]] std::uint64_t Compared() const noexcept
    {
      return mCompared;
    }
    [[nodiscard]] std::uint64_t Differing() const noexcept
    {
      return mDiffering;
    }
    /**
     * Beats waiting for their other side, the longer of the two.
     */
    [[nodiscard]] std::size_t Waiting() const noexcept
    {
      return mOwn.size() > mOther.size() ? mOwn.size() : mOther.size();
    }

  private:
    using Beats = std::map<std::uint64_t, SFrameHashes>;

    [[nodiscard]] EResult Pair(
      const std::uint64_t beat,
      const SFrameHashes& held,
      Beats& mine,
      Beats& others
    )
    {
      const auto other = others.find(beat);
      if (other == others.end()) {
        mine[beat] = held;
        while (mine.size() > kMostBeats) {
          mine.erase(mine.begin());
        }
        return EResult::NotYet;
      }
      const bool agree = other->second == held;
      others.erase(other);
      mine.erase(beat);
      ++mCompared;
      mDiffering += agree ? 0u : 1u;
      return agree ? EResult::Agree : EResult::Differ;
    }

    Beats mOwn;
    Beats mOther;
    std::uint64_t mCompared = 0;
    std::uint64_t mDiffering = 0;
  };

  /**
   * The beats this player holds its host's messages of, for a host that goes on from there (`ResumeViews`).
   */
  class CHeldBeats
  {
  public:
    /**
     * A message from the host for the game's session, in arrival order.
     */
    void Took(
      const std::span<const std::uint8_t> message
    )
    {
      if (message.size() < 2u) {
        return;
      }
      net::ByteReader reader(message.data() + 1, message.size() - 1u);
      switch (static_cast<net::ESeatMessage>(message[0])) {
      case net::ESeatMessage::View:
        if (const std::uint64_t beat = reader.Varint(); reader.Ok()) {
          mView = beat;
          mHaveView = true;
        }
        return;
      case net::ESeatMessage::SessionTables: {
        const std::uint64_t beat = reader.Varint();
        const std::uint8_t flags = reader.Byte();
        if (!reader.Ok()) {
          return;
        }
        mTables = beat;
        if (flags == 1u) {
          mHaveView = false; // every table comes again, and a whole view after them: until then nothing is whole
        }
        return;
      }
      case net::ESeatMessage::LuaSync:
        if (const std::uint64_t beat = reader.Varint(); reader.Ok()) {
          mLua = beat;
        }
        return;
      default:
        return;
      }
    }

    /**
     * Whether a host can go on after the last view held. Table records past it may be only part of their beat's, which
     * a beat number can't say.
     */
    [[nodiscard]] bool CanResume() const noexcept
    {
      return mHaveView && mTables <= mView;
    }
    /**
     * The host started over: its tables, then a whole view, are on their way.
     */
    [[nodiscard]] bool WholeViewComing() const noexcept
    {
      return !mHaveView;
    }
    [[nodiscard]] std::uint64_t View() const noexcept
    {
      return mView;
    }
    [[nodiscard]] std::uint64_t Tables() const noexcept
    {
      return mTables;
    }
    [[nodiscard]] std::uint64_t Lua() const noexcept
    {
      return mLua;
    }

    /**
     * The whole `ResumeViews` message.
     */
    [[nodiscard]] std::vector<std::uint8_t> EncodeResume() const
    {
      std::vector<std::uint8_t> message;
      net::ByteWriter writer(message);
      writer.Byte(static_cast<std::uint8_t>(net::ESeatMessage::ResumeViews));
      writer.Varint(mView);
      writer.Varint(mTables);
      writer.Varint(mLua);
      return message;
    }

  private:
    std::uint64_t mView = 0;
    std::uint64_t mTables = 0;
    std::uint64_t mLua = 0;
    bool mHaveView = false; // and no reset of the tables since
  };

  /**
   * The link to the second host that serves this player, for its checks alone (`WatchViews`). It must be gone before
   * the player's own link moves to that host: a host has one link for a player.
   */
  class COtherHostWatch
  {
  public:
    enum class ENews : std::uint8_t
    {
      None,
      /**
       * Connected; the host was asked for its checks.
       */
      Watching,
      Lost,
      /**
       * The host doesn't take this player: no more tries.
       */
      Refused,
      /**
       * The host sends whole views again and again instead of its checks: no more tries.
       */
      GaveUp,
    };

    static constexpr std::uint64_t kRetryLostUs = 5'000'000;
    static constexpr int kMostViewSessions = 3;
    /**
     * Checks kept until `TakeCheck`: as many as the comparison keeps, so a long frame costs none of them.
     */
    static constexpr std::size_t kMostChecks = CHostComparison::kMostBeats;

    COtherHostWatch(
      const std::int32_t uid,
      const net::Token& token,
      const net::SEndpoint& host,
      const net::ChannelConfig& channel
    )
      : mLink(uid, token, host, channel)
    {}

    [[nodiscard]] std::expected<void, std::string> Open(
      const net::SEndpoint& local
    )
    {
      return mLink.Open(local);
    }

    /**
     * Moves the link and takes what came; what changed since the last call.
     */
    [[nodiscard]] ENews Pump(
      const std::uint64_t nowUs
    )
    {
      if (mStopped) {
        return ENews::None;
      }
      mLink.Pump(nowUs);
      switch (mLink.State()) {
      case net::CClientLink::EState::Connecting:
        return ENews::None;
      case net::CClientLink::EState::Refused:
        mStopped = true;
        return ENews::Refused;
      case net::CClientLink::EState::Lost:
        if (mRetryAtUs == 0u) {
          mRetryAtUs = nowUs + kRetryLostUs;
          return ENews::Lost;
        }
        if (nowUs >= mRetryAtUs) {
          mRetryAtUs = 0;
          StartAgain();
        }
        return ENews::None;
      case net::CClientLink::EState::Connected:
        break;
      }
      ENews news = ENews::None;
      if (!mAsked) {
        mAsked = true;
        const auto kind = static_cast<std::uint8_t>(net::ESeatMessage::WatchViews);
        (void)mLink.SendReliable(&kind, 1u);
        mLink.Pump(nowUs); // out at once: a host asked for nothing within half a second takes the player for its own
        news = ENews::Watching;
      }
      bool views = false;
      while (mLink.TakeReliable(mMessage)) {
        if (const std::optional<SViewCheck> check = DecodeViewCheck(mMessage); check) {
          mChecks.push_back(*check);
          if (mChecks.size() > kMostChecks) {
            mChecks.pop_front();
          }
        }
        views = views || (!mMessage.empty() && mMessage[0] == static_cast<std::uint8_t>(net::ESeatMessage::View));
      }
      while (mLink.TakeUnreliable(mMessage)) {}
      if (views) {
        // The host took the link for the player itself, as at a player's first join. On a new session it waits for what
        // the player asks first.
        if (++mViewSessions >= kMostViewSessions) {
          mStopped = true;
          return ENews::GaveUp;
        }
        StartAgain();
      }
      return news;
    }

    /**
     * The host's next check, in the order they came.
     */
    [[nodiscard]] std::optional<SViewCheck> TakeCheck()
    {
      if (mChecks.empty()) {
        return std::nullopt;
      }
      const SViewCheck check = mChecks.front();
      mChecks.pop_front();
      return check;
    }

    /**
     * For a caller with nothing else to do (tests): until something arrives, or that long.
     */
    void Wait(
      const int milliseconds
    ) noexcept
    {
      mLink.Wait(milliseconds);
    }

  private:
    void StartAgain()
    {
      mAsked = false;
      mLink.Reconnect();
    }

    net::CClientLink mLink;
    std::vector<std::uint8_t> mMessage;
    std::deque<SViewCheck> mChecks;
    std::uint64_t mRetryAtUs = 0; // the link is lost: when to try again
    int mViewSessions = 0;
    bool mAsked = false; // `WatchViews` went on this session
    bool mStopped = false;
  };
} // namespace scfa::remote::client
