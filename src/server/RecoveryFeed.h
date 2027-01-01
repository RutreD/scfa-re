// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "moho/net/CMessage.h"
#include "remote/ServerClient.h"

// Added in our engine implementation (issue #196): a game whose server stopped unexpectedly goes on in a new server
// (`--recover <the old --out>`). The new server's sim starts from the old one's newest autosave; this plays the old
// game's own replay, from the save's beat to the last beat it recorded, into the new server's seats, beat by beat, as
// fast as the sim runs. After that the players, back on the new server, play on.
//
// The ops are each seat's own (the command source a seat plays); the server's own source is left out, as the new
// server makes its own checksums. A recorded source's end (a player who left) ends that seat again.

namespace scfa::server
{
  /**
   * What a replay's header (`VCR_WriteReplayHeader`) holds that a lobby can change: the scenario's settings, with the
   * game options in them, and whether cheats are on.
   */
  struct SRecordedOptions
  {
    std::string scenarioInfo; // LaunchInfoNew::mScenarioInfo, the Lua byte form
    bool cheatsEnabled = false;
  };

  /**
   * Reads them from the start of a replay; fails when the header is short or isn't a replay's.
   */
  [[nodiscard]] std::expected<SRecordedOptions, std::string>
  ReadRecordedOptions(const std::uint8_t* replay, std::size_t size);

  class CRecoveryFeed
  {
  public:
    /**
     * Splits `stream`, a replay's command stream (the bytes after its header), into each seat's ops after the first
     * `resumeBeat` beats, the ones the restored sim already holds (the save's beat minus 1).
     */
    [[nodiscard]] static std::expected<std::unique_ptr<CRecoveryFeed>, std::string> Parse(
      const std::uint8_t* stream,
      std::size_t size,
      std::int32_t resumeBeat,
      const std::vector<std::uint32_t>& seatSources,
      std::int32_t serverSource = -1
    );

    /**
     * The bytes of the stream up to the end of beat `resumeBeat`: the old replay's part the new replay keeps.
     */
    [[nodiscard]] std::size_t ResumeOffset() const noexcept
    {
      return mResumeOffset;
    }

    /**
     * The beats recorded past `resumeBeat`, up to the last whole one (a beat cut off by the stop is left out).
     */
    [[nodiscard]] std::int32_t BeatsToPlay() const noexcept
    {
      return mLastBeat - mResumeBeat;
    }

    /**
     * The ops kept for the seats, all beats together.
     */
    [[nodiscard]] std::size_t OpCount() const noexcept;

    /**
     * Called from the seat's beat hook (CServerClient::SetBeatHook): the seat's ops of the beat being queued.
     */
    void Deliver(remote::CServerClient& seat, std::int32_t queuedBeat);

    /**
     * The server's own pauses and resumes after `resumeBeat`.
     */
    [[nodiscard]] std::size_t ServerOpCount() const noexcept
    {
      return mServerOps.size();
    }

    /**
     * The recording ends paused by the server: the new server resumes once it has caught up.
     */
    [[nodiscard]] bool EndsPausedByServer() const noexcept
    {
      return mEndsPausedByServer;
    }

    /**
     * True until every seat has had the last recorded beat (or was ended on the way).
     */
    [[nodiscard]] bool CatchingUp() const noexcept
    {
      return mSeatsDone.load(std::memory_order_acquire) < mOps.size();
    }

    [[nodiscard]] std::string Report() const;

  private:
    struct SOp
    {
      std::int32_t beat = 0; // the recorded beats before it: it goes in with the beat after them
      moho::CMessage message;
    };

    CRecoveryFeed() = default;

    std::int32_t mResumeBeat = 0;
    std::int32_t mLastBeat = 0;
    std::size_t mResumeOffset = 0;
    std::vector<std::uint32_t> mSeatSources;
    std::vector<std::vector<SOp>> mOps; // by seat
    std::vector<SOp> mServerOps;        // the server's own pauses and resumes
    std::size_t mServerNext = 0;
    bool mEndsPausedByServer = false;
    std::vector<std::size_t> mNext; // by seat
    std::vector<bool> mDone;        // by seat
    std::int32_t mBase = -1;        // the first queued beat a hook saw: recorded beat mResumeBeat
    std::atomic<std::size_t> mSeatsDone{0};
    std::atomic<std::uint64_t> mDelivered{0};
    std::atomic<std::uint64_t> mEjected{0};
    std::atomic<std::uint64_t> mServerDelivered{0};
  };
} // namespace scfa::server
