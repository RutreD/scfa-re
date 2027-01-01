// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>

namespace scfa::remote::client
{
  /**
   * Added in our engine implementation, server mode: the cookies of the commands a client sends to a game server, by
   * which the UI holds its edits of the orders until the data shown has the command (`ISTIDriver::TakenCookie`). A
   * cookie is the command's running number, as the beat it goes in is known only from the server's answer; the answers
   * come in the order the commands were sent.
   */
  class CCommandCookies
  {
  public:
    /**
     * The server's answer is the last beat closed when the order came, so the sim runs the order in the next one.
     */
    static constexpr std::int32_t kBeatsAfterAnswer = 1;

    /**
     * A command was sent.
     */
    void Sent() noexcept
    {
      ++mSent;
    }

    /**
     * The last command sent, 0 before the first.
     */
    [[nodiscard]] std::int32_t Cookie() const noexcept
    {
      return mSent;
    }

    /**
     * The `count` oldest answered commands go to a new host, which answers them again before all others: their cookies
     * stand as the first answer left them.
     */
    void SentAgain(
      const std::size_t count
    ) noexcept
    {
      mAgain += count;
    }

    /**
     * The oldest unanswered command went in at `beat`; none: refused, dropped or lost with the link, so no data will
     * ever hold it and it counts as taken at once, after those sent before it.
     */
    void Answered(
      const std::optional<std::int32_t> beat
    )
    {
      if (mAgain > 0u) {
        --mAgain;
        return;
      }
      if (mTaken + static_cast<std::int32_t>(mDue.size()) < mSent) {
        mDue.push_back(beat ? *beat + kBeatsAfterAnswer : std::numeric_limits<std::int32_t>::min());
      }
    }

    /**
     * The newest cookie whose command the data of `beat` holds.
     */
    [[nodiscard]] std::int32_t Taken(
      const std::int32_t beat
    ) noexcept
    {
      while (!mDue.empty() && mDue.front() <= beat) {
        mDue.pop_front();
        ++mTaken;
      }
      return mTaken;
    }

  private:
    std::int32_t mSent = 0;
    std::int32_t mTaken = 0;
    std::size_t mAgain = 0;        // second answers to come, before any first one
    std::deque<std::int32_t> mDue; // per command answered and not taken: the first beat whose data holds it
  };
} // namespace scfa::remote::client
