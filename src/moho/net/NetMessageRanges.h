// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "EClientMsg.h"
#include "ECmdStreamOp.h"
#include "MatchLobbyMsg.h"

namespace moho
{
  // Dispatcher ranges are half-open [lower, upper), per CMessageDispatcher::PushReceiver.
  //
  // Binary evidence for these exact bounds:

  /**
   * Sim command stream: 0..49
   */
  constexpr unsigned MSGTYPE_SimBase = static_cast<unsigned>(ECmdStreamOp::CMDST_Advance);
  constexpr unsigned MSGTYPE_SimEnd = static_cast<unsigned>(EClientMsg::CLIMSG_Ack);

  /**
   * Client/replay control: 50..59
   */
  constexpr unsigned MSGTYPE_ClientBase = static_cast<unsigned>(EClientMsg::CLIMSG_Ack);
  constexpr unsigned MSGTYPE_ClientEnd = 60u;

  /**
   * Lobby protocol/handshake: 100..119
   */
  constexpr unsigned MSGTYPE_MatchLobbyMsgStart = static_cast<unsigned>(EMatchLobbyMsg::LOBMSG_Join);
  constexpr unsigned MSGTYPE_MatchLobbyMsgEnd = static_cast<unsigned>(EMatchLobbyMsg::LOBMSG_LobbyMsgEnd);

  /**
   * Connection lifecycle events: 200..209
   */
  constexpr unsigned MSGTYPE_MatchLobbyBase = static_cast<unsigned>(EMatchLobbyMsg::LOBMSG_ConnFailed);
  constexpr unsigned MSGTYPE_MatchLobbyEnd = static_cast<unsigned>(EMatchLobbyMsg::LOBMSG_ConnMsgEnd);
} // namespace moho
