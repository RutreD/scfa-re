// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/CarriedSeat.h"

#include "scfa/core/utils/Logging.h"
#include "moho/net/CClientBase.h"
#include "moho/net/CMessage.h"
#include "remote/ServerClient.h"

namespace scfa::remote
{
  namespace
  {
    /**
     * Each refused op is logged this many times per seat, as a player can send them at will.
     */
    constexpr std::uint64_t kRefusalsLoggedPerOp = 3u;
  } // namespace

  CCarriedSeat::CCarriedSeat(
    moho::CClientManagerImpl& manager,
    const std::uint32_t source
  )
    : mManager(manager)
    , mSource(source)
  {}

  bool CCarriedSeat::ReceiveCommand(
    moho::CMessage& message,
    std::int32_t* const beat
  )
  {
    const std::uint8_t type = message.GetType().raw();
    const auto op = static_cast<moho::ECmdStreamOp>(type);
    if (type >= kOpCount || !SeatMaySend(op)) {
      const std::size_t slot = type < kOpCount ? type : 0u;
      if (++mRefused[slot] <= kRefusalsLoggedPerOp) {
        scfa::Logf(
          "Carried player of source %u: refused message type %d from its player",
          static_cast<unsigned int>(mSource),
          static_cast<int>(type)
        );
      }
      return false;
    }
    moho::CClientManagerImpl::CarriedOrders orders(mManager, static_cast<moho::CommandSourceId>(mSource));
    if (!orders.Active()) {
      return false;
    }
    mManager.ProcessClients(message);
    if (beat != nullptr && mManager.mLocalClient != nullptr) {
      *beat = static_cast<std::int32_t>(mManager.mLocalClient->mQueuedBeat);
    }
    return true;
  }

  bool CCarriedSeat::TakesCommands()
  {
    return !mManager.CarriedElsewhere(static_cast<moho::CommandSourceId>(mSource));
  }

  void CCarriedSeat::SkipCommand()
  {
    moho::CClientManagerImpl::CarriedOrders orders(mManager, static_cast<moho::CommandSourceId>(mSource));
    orders.Skip();
  }

  void CCarriedSeat::LeaveGame()
  {
    moho::CClientManagerImpl::CarriedOrders orders(mManager, static_cast<moho::CommandSourceId>(mSource));
    orders.Terminate();
  }

  COwnSeat::COwnSeat(
    moho::CClientManagerImpl& manager,
    const std::uint32_t source
  )
    : mManager(manager)
    , mSource(source)
  {}

  bool COwnSeat::ReceiveCommand(
    moho::CMessage& message,
    std::int32_t* const beat
  )
  {
    const std::uint8_t type = message.GetType().raw();
    if (type >= CCarriedSeat::kOpCount || !SeatMaySend(static_cast<moho::ECmdStreamOp>(type)) || Left()) {
      return false;
    }
    // A program that took its seat mid-game gives no orders before its game plays live (issue #725).
    if (mManager.RejoinCatchingUp()) {
      return false;
    }
    mManager.ProcessClients(message);
    mManager.RequestBeat();
    if (beat != nullptr && mManager.mLocalClient != nullptr) {
      *beat = static_cast<std::int32_t>(mManager.mLocalClient->mQueuedBeat);
    }
    return true;
  }
} // namespace scfa::remote
