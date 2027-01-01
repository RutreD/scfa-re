// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "remote/SaveVoteMessages.h"

// Added in our engine implementation (issue #577): the multiplayer save vote of a game on the server. A player asks;
// every active player (a connected human whose army is still in the game) has to agree within kVoteSeconds; then the
// server saves (ServerMain's serverSave) and tells everyone how it went. The rules are a lockstep game's
// (moho/net/SessionSave.cpp): one no, a voter leaving or the time running out ends the vote, and a player who asked
// waits kAskAgainSeconds before asking again. Times are seconds from any steady clock. Main thread only.

namespace scfa::server
{
  class CServerSaveVote
  {
  public:
    static constexpr double kVoteSeconds = 30.0;
    static constexpr double kAskAgainSeconds = 60.0;

    struct SVoter
    {
      std::int32_t uid = 0;
      std::string name;
    };

    /**
     * Starts a vote for `askerUid` among `voters` (the asker among them; the asker's own answer is yes). Returns why
     * it can't, or none when it started.
     */
    [[nodiscard]] std::optional<std::string> Ask(
      const std::int32_t askerUid,
      std::vector<SVoter> voters,
      const double now
    )
    {
      if (mState.phase == remote::ESaveVotePhase::Voting || mState.phase == remote::ESaveVotePhase::Saving) {
        return std::string("A save vote is already running.");
      }
      const auto asker = std::find_if(voters.begin(), voters.end(), [&](const SVoter& voter) {
        return voter.uid == askerUid;
      });
      if (asker == voters.end()) {
        return std::string("Only a player still in the game can ask for a save.");
      }
      for (const auto& [uid, at] : mLastAsk) {
        if (uid == askerUid && now - at < kAskAgainSeconds) {
          return std::string("Wait a minute before asking again.");
        }
      }
      if (voters.size() > remote::kMaxSaveVoters) {
        voters.resize(remote::kMaxSaveVoters);
      }
      std::erase_if(mLastAsk, [&](const auto& entry) {
        return entry.first == askerUid;
      });
      mLastAsk.emplace_back(askerUid, now);
      mState = remote::SSaveVoteState{};
      mState.id = ++mLastId;
      mState.phase = remote::ESaveVotePhase::Voting;
      mState.askerUid = askerUid;
      mState.asker = asker->name;
      mState.text = asker->name + " asks to save the game.";
      for (SVoter& voter : voters) {
        mState.voters.push_back(
          remote::SSaveVoteVoter{
            voter.uid,
            std::move(voter.name),
            voter.uid == askerUid ? remote::ESaveVoteAnswer::Yes : remote::ESaveVoteAnswer::Waiting
          }
        );
      }
      mDeadline = now + kVoteSeconds;
      mChanged = true;
      return std::nullopt;
    }

    /**
     * A voter's answer; ignored from anyone else, after the vote, or once they answered.
     */
    void Answer(
      const std::int32_t uid,
      const bool yes
    )
    {
      if (mState.phase != remote::ESaveVotePhase::Voting) {
        return;
      }
      for (remote::SSaveVoteVoter& voter : mState.voters) {
        if (voter.uid == uid && voter.answer == remote::ESaveVoteAnswer::Waiting) {
          voter.answer = yes ? remote::ESaveVoteAnswer::Yes : remote::ESaveVoteAnswer::No;
          mChanged = true;
          if (!yes) {
            End(voter.name + " said no.");
          }
          return;
        }
      }
    }

    /**
     * A player left the game or lost the connection: a vote they are in can't be unanimous.
     */
    void Left(
      const std::int32_t uid
    )
    {
      if (mState.phase != remote::ESaveVotePhase::Voting) {
        return;
      }
      for (const remote::SSaveVoteVoter& voter : mState.voters) {
        if (voter.uid == uid) {
          End(voter.uid == mState.askerUid ? "The player who asked left." : "A player left during the vote.");
          return;
        }
      }
    }

    /**
     * True once, when every voter has said yes: the caller saves now and reports with `Saved`.
     */
    [[nodiscard]] bool Tick(
      const double now
    )
    {
      if (mState.phase != remote::ESaveVotePhase::Voting) {
        return false;
      }
      const bool all = std::all_of(mState.voters.begin(), mState.voters.end(), [](const remote::SSaveVoteVoter& v) {
        return v.answer == remote::ESaveVoteAnswer::Yes;
      });
      if (all) {
        mState.phase = remote::ESaveVotePhase::Saving;
        mState.text = "Everyone agreed. Saving the game...";
        mChanged = true;
        return true;
      }
      if (now >= mDeadline) {
        End("Not every player answered in time.");
        return false;
      }
      const std::uint32_t left = static_cast<std::uint32_t>(std::max(0.0, mDeadline - now) + 0.999);
      if (left != mState.secondsLeft) {
        mState.secondsLeft = left;
        mChanged = true;
      }
      return false;
    }

    /**
     * How the save went: `fileOrWhy` is the save's file name, or why it failed.
     */
    void Saved(
      const bool ok,
      const std::string& fileOrWhy
    )
    {
      if (mState.phase != remote::ESaveVotePhase::Saving) {
        return;
      }
      mState.phase = ok ? remote::ESaveVotePhase::Saved : remote::ESaveVotePhase::Failed;
      mState.file = ok ? fileOrWhy : std::string();
      mState.text = ok ? "Game saved on the server. To go on later, the host starts a new game from this save."
                       : "The save failed: " + fileOrWhy;
      mState.secondsLeft = 0;
      mChanged = true;
    }

    /**
     * The state to send when it changed since the last call; none otherwise.
     */
    [[nodiscard]] std::optional<remote::SSaveVoteState> TakeChange()
    {
      if (!mChanged) {
        return std::nullopt;
      }
      mChanged = false;
      return mState;
    }

    [[nodiscard]] const remote::SSaveVoteState& State() const noexcept
    {
      return mState;
    }

  private:
    void End(
      std::string why
    )
    {
      mState.phase = remote::ESaveVotePhase::Failed;
      mState.text = "No save: " + std::move(why);
      mState.secondsLeft = 0;
      mChanged = true;
    }

    remote::SSaveVoteState mState;
    double mDeadline = 0.0;
    std::uint32_t mLastId = 0;
    bool mChanged = false;
    std::vector<std::pair<std::int32_t, double>> mLastAsk;
  };
} // namespace scfa::server
