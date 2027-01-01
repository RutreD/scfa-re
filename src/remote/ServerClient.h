// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "moho/net/CClientBase.h"
#include "moho/net/ECmdStreamOp.h"
#include "remote/Seat.h"

// Added in our engine implementation, server mode (plan WP3.1, WP3.3): one player's seat on the game
// server.
//
// A lockstep game waits for every player's beats. A seat can't make the sim wait: each beat the
// server issues is queued on every seat at once, whatever its player has sent, so a slow or lost
// player holds nobody up. What the player sent since the last beat goes in that beat. From there on
// a seat is an ordinary client: `CClientBase::UpdateState` merges it into the sim's stream under its
// command source, and `Eject` ends it as a lockstep ejection does.
//
// Nothing the sim side sends reaches the player through here: views go out on their own channel.

namespace moho
{
  struct CMessage;
}

namespace scfa::remote
{
  /**
   * Whether a player may send this op. The beats, the checksums and who's playing are always the server's.
   */
  [[nodiscard]] bool SeatMaySend(moho::ECmdStreamOp op, ESeatCheats cheats = ESeatCheats::Off) noexcept;

  class CServerClient final : public moho::CClientBase, public ISeat
  {
  public:
    inline static constexpr std::size_t kOpCount = static_cast<std::size_t>(moho::ECmdStreamOp::CMDST_EndGame) + 1u;

    /**
     * Called under the manager's lock before each beat is queued: what arrives now goes in `beat`.
     */
    using BeatHook = std::function<void(CServerClient& seat, std::int32_t beat)>;

    /**
     * Installs a seat in slot `index`, with `sourceId` as its only command source. The manager owns it.
     */
    static CServerClient& Create(
      moho::CClientManagerImpl& manager,
      const char* name,
      std::int32_t index,
      std::int32_t ownerId,
      std::uint32_t sourceId
    );

    float GetStatusMetricA() override
    {
      return 0.0f;
    }
    float GetStatusMetricB() override
    {
      return 0.0f;
    }

    /**
     * Before the game starts: the seats of the players who are in take slot `index[i]` and source `sourceId[i]` under
     * `name[i]`, as a launch built for them alone numbers them. The seats change places among themselves only.
     */
    struct SReseat
    {
      CServerClient* seat = nullptr;
      std::int32_t index = -1;
      std::uint32_t sourceId = 0;
      std::string name;
    };
    static void Reseat(moho::CClientManagerImpl& manager, const std::vector<SReseat>& seats);

    /**
     * What the server's side sends to every client: a beat is queued here too, an ack noted, the rest isn't for a
     * seat.
     */
    void Process(moho::CMessage& message) override;

    void Debug() override;

    /**
     * A command from this seat's player. False: refused, as the op isn't allowed or the seat has ended.
     * `beat`, if given: the beat it went in.
     */
    [[nodiscard]] bool ReceiveCommand(moho::CMessage& message, std::int32_t* beat = nullptr) override;

    /**
     * A message the server itself puts in this seat's stream, never one a player sent.
     */
    void AppendFromServer(moho::CMessage& message);

    /**
     * The player has loaded the game (`CLIMSG_Ready`).
     */
    void MarkLoaded() override;

    /**
     * As a lockstep ejection ends a client.
     */
    void LeaveGame() override;
    [[nodiscard]] std::int32_t SeatIndex() const override;
    [[nodiscard]] std::vector<std::uint8_t> SeatSources() const override;

    void SetBeatHook(BeatHook hook);

    /**
     * Plan WP15.4 (#200): whether its player may still pause. The server keeps each seat's pause budget (the sim's own
     * is unlimited, so replays need nothing new) and closes this at 0.
     */
    void SetPauseAllowed(
      const bool allowed
    ) noexcept
    {
      mPauseAllowed.store(allowed, std::memory_order_relaxed);
    }

    /**
     * Which cheat and debug ops may pass this seat.
     */
    void SetCheats(
      const ESeatCheats cheats
    ) noexcept
    {
      mCheats.store(cheats, std::memory_order_relaxed);
    }

    /**
     * Issue #196: while a game catches up on its old replay (server/RecoveryFeed.h), its player's own commands are
     * refused: the beats being played are the recorded game's.
     */
    void SetHoldLive(
      const bool hold
    ) noexcept
    {
      mHoldLive.store(hold, std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t Refused(
      moho::ECmdStreamOp op
    ) const noexcept
    {
      const auto index = static_cast<std::size_t>(op);
      return index < mRefused.size() ? mRefused[index] : 0u;
    }

  private:
    CServerClient(
      moho::CClientManagerImpl& manager,
      const char* name,
      std::int32_t index,
      std::int32_t ownerId,
      moho::BVIntSet& sources,
      std::uint32_t sourceId
    );

    BeatHook mBeatHook;
    std::array<std::uint64_t, kOpCount> mRefused{};
    std::atomic<bool> mPauseAllowed{true};
    std::atomic<ESeatCheats> mCheats{ESeatCheats::Off};
    std::atomic<bool> mHoldLive{false};
  };
} // namespace scfa::remote
