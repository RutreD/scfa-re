// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #723): the vote of three or more simulating players on the game's state
// (moho/net/StateVote.h), as the running game uses it. A state report that differs from this player's own is held
// until every simulating player has reported that beat. When most of them hold this player's state, the report is
// outvoted: no desync is raised and it stays out of the recording, so the replay checks only the game's state.
// Otherwise it is a desync as before, raised and recorded then.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "moho/net/StateVote.h"
#include "scfa/core/algorithms/MD5.h"

namespace moho
{
  class Sim;
  struct CMessage;

  /**
   * What a settled vote means for the game, for whoever acts on it (ejects the odd player, or leaves).
   */
  struct SStateVoteNews
  {
    std::int32_t beat = 0;
    EStateVote outcome = EStateVote::Agreed;
    std::size_t reports = 0;
    std::size_t majority = 0;
    std::vector<std::int32_t> odd; // the command sources whose state is not this player's
  };

  /**
   * Before a game: the command sources of its simulating players. Three or more turn the vote on for the game about to
   * start; fewer, or none, turn it off.
   */
  void SIM_StartStateVote(std::span<const std::int32_t> sources);

  /**
   * The settled votes that found a differing state, since the last call. Any thread.
   */
  [[nodiscard]] std::vector<SStateVoteNews> SIM_TakeStateVoteNews();

  /**
   * Sim thread: whether this game votes on its state.
   */
  [[nodiscard]] bool SIM_StateVoteOn() noexcept;

  /**
   * Sim thread, from `Sim::VerifyChecksum`: a state report within the beats the sim still has hashes of.
   */
  void SIM_StateVoteReport(
    Sim& sim,
    std::int32_t beat,
    std::int32_t source,
    const scfa::MD5Digest& reported,
    const scfa::MD5Digest& ours
  );

  /**
   * Sim thread, from `Sim::OnCommandSourceTerminated`: a player left the game.
   */
  void SIM_StateVoteSourceLeft(Sim& sim, std::int32_t source);

  /**
   * Any thread: a simulating player stopped simulating without its command source ending (it was ejected and keeps
   * its army as a carried player). It has no vote from the next report on.
   */
  void SIM_StateVoteVoterGone(std::int32_t source);

  /**
   * Sim thread, from the decoder after each message it decoded: `late` gets the bytes to append to the recording now
   * (held reports that turned out to be a desync, each between the source changes it needs). For a state report,
   * returns whether the report itself goes into the recording now.
   */
  [[nodiscard]] bool SIM_StateVoteAfterDecode(const CMessage& message, std::vector<char>& late);

  /**
   * Test only: at this beat the player's game takes one random number more, so its state leaves the others'.
   */
  extern std::atomic<std::int32_t> gSimTestAlterBeat;
} // namespace moho
