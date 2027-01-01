// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "moho/net/CClientManagerImpl.h"
#include "moho/net/ECmdStreamOp.h"
#include "remote/Seat.h"

// Added in our engine implementation (issue #720): the seat of a carried player on the simulating player that
// hosts it.
//
// A carried player's game doesn't simulate. It sends its commands to its host as a server game's client sends them
// to the server, and the host puts each into its own lockstep stream under the carried player's command source
// (`CClientManagerImpl::CarriedOrders`), so every simulating player runs it as that player's. The carried player
// takes no part in the lockstep itself: nobody waits for it, and when it leaves, its host ends its source.

namespace scfa::remote
{
  class CCarriedSeat final : public ISeat
  {
  public:
    inline static constexpr std::size_t kOpCount = static_cast<std::size_t>(moho::ECmdStreamOp::CMDST_EndGame) + 1u;

    /**
     * `manager`: the host's own, which outlives the seat. `source`: the carried player's command source.
     */
    CCarriedSeat(moho::CClientManagerImpl& manager, std::uint32_t source);

    /**
     * What a server game's player may send (`SeatMaySend`), and only while the source is still carried.
     */
    [[nodiscard]] bool ReceiveCommand(moho::CMessage& message, std::int32_t* beat = nullptr) override;

    /**
     * Not while the game's stream has the player at another simulating player.
     */
    [[nodiscard]] bool TakesCommands() override;

    /**
     * Every simulating player counts the command as this one's, and runs nothing.
     */
    void SkipCommand() override;

    /**
     * Nothing: the lockstep doesn't wait for a carried player.
     */
    void MarkLoaded() override {}

    /**
     * Ends the carried player's source, as an ejected client's own source is ended.
     */
    void LeaveGame() override;

    /**
     * A carried player has no client in the session.
     */
    [[nodiscard]] std::int32_t SeatIndex() const override
    {
      return -1;
    }

    [[nodiscard]] std::vector<std::uint8_t> SeatSources() const override
    {
      return {static_cast<std::uint8_t>(mSource)};
    }

    [[nodiscard]] std::uint64_t Refused(
      const moho::ECmdStreamOp op
    ) const noexcept
    {
      const auto index = static_cast<std::size_t>(op);
      return index < mRefused.size() ? mRefused[index] : 0u;
    }

  private:
    moho::CClientManagerImpl& mManager;
    std::uint32_t mSource;
    std::array<std::uint64_t, kOpCount> mRefused{};
  };

  /**
   * Added in our engine implementation (issue #720): the seat of a simulating player's own player, whose game is a
   * window beside the program that simulates for it. Its commands go into that program's stream as its own.
   */
  class COwnSeat final : public ISeat
  {
  public:
    /**
     * `manager`: the simulating program's own, which outlives the seat. `source`: its player's command source.
     */
    COwnSeat(moho::CClientManagerImpl& manager, std::uint32_t source);

    /**
     * What a server game's player may send (`SeatMaySend`).
     */
    [[nodiscard]] bool ReceiveCommand(moho::CMessage& message, std::int32_t* beat = nullptr) override;

    /**
     * Nothing: the program plays the lockstep, and it has loaded.
     */
    void MarkLoaded() override {}

    /**
     * The player is out of the game; the program reads `Left` and leaves the lockstep.
     */
    void LeaveGame() override
    {
      mLeft.store(true, std::memory_order_relaxed);
    }

    /**
     * Not listed apart: the program is this player's client in the session.
     */
    [[nodiscard]] std::int32_t SeatIndex() const override
    {
      return -1;
    }

    [[nodiscard]] std::vector<std::uint8_t> SeatSources() const override
    {
      return {static_cast<std::uint8_t>(mSource)};
    }

    [[nodiscard]] bool Left() const noexcept
    {
      return mLeft.load(std::memory_order_relaxed);
    }

  private:
    moho::CClientManagerImpl& mManager;
    std::uint32_t mSource;
    std::atomic<bool> mLeft{false};
  };
} // namespace scfa::remote
