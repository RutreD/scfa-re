// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #723): the simulating players' vote on the game's state, in the running
// game.

#include "moho/sim/SimStateVote.h"

#include <cstring>
#include <mutex>

#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/ECmdStreamOp.h"
#include "moho/sim/DesyncRecorder.h"
#include "moho/sim/Sim.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  std::atomic<std::int32_t> gSimTestAlterBeat{-1};

  namespace
  {
    struct SVoteState
    {
      /**
       * The sim's thread only.
       */
      CStateVote vote;
      std::vector<char> late;        // bytes for the recording, taken by the decoder after the message it decodes
      bool holdCurrent = false;      // the report being decoded stays out of the recording for now
      std::int32_t currentBeat = -1; // the report being decoded
      std::int32_t currentSource = -1;

      std::mutex newsLock;
      std::vector<SStateVoteNews> news;
      std::vector<std::int32_t> gone; // `SIM_StateVoteVoterGone`, under newsLock, for the sim's thread
    };

    std::atomic<bool> sOn{false};

    SVoteState& State()
    {
      static SVoteState state;
      return state;
    }

    [[nodiscard]] SStateHash HashOf(
      const scfa::MD5Digest& digest
    ) noexcept
    {
      SStateHash hash{};
      std::memcpy(hash.data(), &digest, hash.size());
      return hash;
    }

    [[nodiscard]] scfa::MD5Digest DigestOf(
      const SStateHash& hash
    ) noexcept
    {
      scfa::MD5Digest digest{};
      std::memcpy(&digest, hash.data(), hash.size());
      return digest;
    }

    [[nodiscard]] const char* SourceName(
      const Sim& sim,
      const std::int32_t source
    )
    {
      return source >= 0 && static_cast<std::size_t>(source) < sim.mCommandSources.size()
        ? sim.mCommandSources[static_cast<std::size_t>(source)].mName.c_str()
        : "???";
    }

    void Append(
      std::vector<char>& out,
      const CMessage& message
    )
    {
      out.insert(out.end(), message.mBuff.start_, message.mBuff.start_ + message.mBuff.Size());
    }

    void AppendSourceChange(
      std::vector<char>& out,
      const std::int32_t source
    )
    {
      CMessage message{ECmdStreamOp::CMDST_SetCommandSource};
      CMessageStream stream{message};
      stream.Write(static_cast<std::uint8_t>(source));
      Append(out, message);
    }

    /**
     * A held report goes into the recording after all: under its own source, then back to the stream's.
     */
    void RecordLate(
      SVoteState& state,
      const Sim& sim,
      const std::int32_t beat,
      const SStateReport& report
    )
    {
      AppendSourceChange(state.late, report.source);
      {
        const scfa::MD5Digest digest = DigestOf(report.hash);
        CMessage message{ECmdStreamOp::CMDST_VerifyChecksum};
        CMessageStream stream{message};
        stream.Write(&digest, sizeof(digest));
        stream.Write(static_cast<CSeqNo>(beat));
        Append(state.late, message);
      }
      AppendSourceChange(state.late, sim.mCurCommandSource);
    }

    void Handle(
      Sim& sim,
      SVoteState& state,
      const std::vector<SStateVoteResult>& settled
    )
    {
      for (const SStateVoteResult& result : settled) {
        if (result.outcome == EStateVote::Agreed) {
          continue;
        }
        SStateVoteNews news;
        news.beat = result.beat;
        news.outcome = result.outcome;
        news.reports = result.reports;
        news.majority = result.majority;
        for (const SStateReport& report : result.differing) {
          news.odd.push_back(report.source);
          if (result.outcome == EStateVote::MajorityOurs) {
            // Outvoted: no desync, and the held report never reaches the recording.
            scfa::Warnf(
              "Beat %d: the state of %s differs from the one %d of %d simulating players hold; it is outvoted.",
              result.beat,
              SourceName(sim, report.source),
              static_cast<int>(result.majority),
              static_cast<int>(result.reports)
            );
            continue;
          }
          // The desync recorder hears of a differing report only here, when the vote has made it a desync.
          if (CDesyncRecorder* const recorder = CDesyncRecorder::For(&sim)) {
            recorder->NoteChecksum(sim, result.beat, report.source, DigestOf(report.hash), DigestOf(result.ours));
          }
          sim.RaiseDesync(result.beat, report.source, DigestOf(result.ours), DigestOf(report.hash));
          if (result.beat == state.currentBeat && report.source == state.currentSource) {
            state.holdCurrent = false; // the decoder records it after this decode
          } else {
            RecordLate(state, sim, result.beat, report);
          }
        }
        const std::scoped_lock lock(state.newsLock);
        state.news.push_back(std::move(news));
      }
    }
  } // namespace

  void SIM_StartStateVote(
    const std::span<const std::int32_t> sources
  )
  {
    SVoteState& state = State();
    state.vote.SetVoters(sources);
    state.late.clear();
    state.holdCurrent = false;
    state.currentBeat = -1;
    state.currentSource = -1;
    {
      const std::scoped_lock lock(state.newsLock);
      state.news.clear();
      state.gone.clear();
    }
    sOn.store(state.vote.On(), std::memory_order_release);
  }

  std::vector<SStateVoteNews> SIM_TakeStateVoteNews()
  {
    if (!sOn.load(std::memory_order_acquire)) {
      return {};
    }
    SVoteState& state = State();
    const std::scoped_lock lock(state.newsLock);
    return std::exchange(state.news, {});
  }

  bool SIM_StateVoteOn() noexcept
  {
    return sOn.load(std::memory_order_acquire);
  }

  void SIM_StateVoteReport(
    Sim& sim,
    const std::int32_t beat,
    const std::int32_t source,
    const scfa::MD5Digest& reported,
    const scfa::MD5Digest& ours
  )
  {
    SVoteState& state = State();
    std::vector<SStateVoteResult> settled;
    {
      std::vector<std::int32_t> gone;
      {
        const std::scoped_lock lock(state.newsLock);
        gone.swap(state.gone);
      }
      for (const std::int32_t voter : gone) {
        state.vote.VoterLeft(voter, settled);
      }
    }
    state.currentBeat = beat;
    state.currentSource = source;
    if (!state.vote.IsVoter(source)) {
      // A report under a carried player's source, or of a player that no longer simulates: it has no vote, raises
      // nothing and stays out of the recording.
      state.holdCurrent = true;
      Handle(sim, state, settled);
      return;
    }
    const bool same = std::memcmp(&reported, &ours, sizeof(scfa::MD5Digest)) == 0;
    state.holdCurrent = !same;
    state.vote.Note(beat, source, HashOf(reported), HashOf(ours), settled);
    Handle(sim, state, settled);
  }

  void SIM_StateVoteVoterGone(
    const std::int32_t source
  )
  {
    if (!sOn.load(std::memory_order_acquire)) {
      return;
    }
    SVoteState& state = State();
    const std::scoped_lock lock(state.newsLock);
    state.gone.push_back(source);
  }

  void SIM_StateVoteSourceLeft(
    Sim& sim,
    const std::int32_t source
  )
  {
    SVoteState& state = State();
    std::vector<SStateVoteResult> settled;
    state.vote.VoterLeft(source, settled);
    Handle(sim, state, settled);
  }

  bool SIM_StateVoteAfterDecode(
    const CMessage& message,
    std::vector<char>& late
  )
  {
    SVoteState& state = State();
    late.insert(late.end(), state.late.begin(), state.late.end());
    state.late.clear();
    const bool record = !state.holdCurrent;
    state.holdCurrent = false;
    state.currentBeat = -1;
    state.currentSource = -1;
    return static_cast<ECmdStreamOp>(static_cast<std::uint8_t>(message.mBuff[0])) !=
      ECmdStreamOp::CMDST_VerifyChecksum ||
      record;
  }
} // namespace moho
