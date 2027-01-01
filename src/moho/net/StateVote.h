// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #723): with three or more simulating players, the state most of them
// hold is the game. Every simulating player reports a hash of its state for a beat (`CMDST_VerifyChecksum`); this
// collects the reports of one beat and says, once every simulating player still in the game has reported, whose
// state is the odd one.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

namespace moho
{
  using SStateHash = std::array<std::uint8_t, 16>;

  enum class EStateVote : std::uint8_t
  {
    Agreed,       // every report is the same
    MajorityOurs, // more than half of the reports are this player's state; the others are outvoted
    Outvoted,     // more than half of the reports are one state, and it is not this player's
    NoMajority,   // no state has more than half of the reports: a desync as in a plain lockstep game
  };

  struct SStateReport
  {
    std::int32_t source = 0;
    SStateHash hash{};
  };

  struct SStateVoteResult
  {
    std::int32_t beat = 0;
    EStateVote outcome = EStateVote::Agreed;
    SStateHash ours{};
    std::size_t reports = 0;             // how many players reported this beat
    std::size_t majority = 0;            // how many of them hold the most common state
    std::vector<SStateReport> differing; // the reports that are not this player's state, in the order they came
  };

  [[nodiscard]] const char* StateVoteText(EStateVote outcome) noexcept;

  class CStateVote
  {
  public:
    /**
     * A beat still open this many beats behind the newest report is settled with the reports it has.
     */
    static constexpr std::int32_t kSettleAfterBeats = 96;

    /**
     * The command sources of the simulating players. The vote is on with three or more.
     */
    void SetVoters(std::span<const std::int32_t> sources);

    [[nodiscard]] bool On() const noexcept
    {
      return mOn;
    }

    [[nodiscard]] std::size_t Voters() const noexcept
    {
      return mVoters.size();
    }

    /**
     * Whether `source` is a simulating player still in the game. Only those have a vote.
     */
    [[nodiscard]] bool IsVoter(std::int32_t source) const noexcept;

    /**
     * `source` reported `reported` for `beat`, where this player's state is `ours`. Settled beats go to `settled`. A
     * report under a source that has no vote (a carried player's, or a player's that left) doesn't count.
     */
    void Note(
      std::int32_t beat,
      std::int32_t source,
      const SStateHash& reported,
      const SStateHash& ours,
      std::vector<SStateVoteResult>& settled
    );

    /**
     * `source` left the game: the beats that waited only for its report are settled.
     */
    void VoterLeft(std::int32_t source, std::vector<SStateVoteResult>& settled);

  private:
    struct SBeat
    {
      SStateHash ours{};
      std::vector<SStateReport> reports; // in the order they came
    };

    [[nodiscard]] bool Complete(const SBeat& beat) const;
    [[nodiscard]] static SStateVoteResult Settle(std::int32_t beat, const SBeat& entry);
    void SettleComplete(std::vector<SStateVoteResult>& settled);

    bool mOn = false;
    std::vector<std::int32_t> mVoters; // the simulating players still in the game
    std::map<std::int32_t, SBeat> mBeats;
  };
} // namespace moho
