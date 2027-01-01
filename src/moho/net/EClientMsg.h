// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

namespace moho
{
  /**
   * Client-control/replay control message ids on the shared CMessage byte channel.
   */
  enum class EClientMsg : uint8_t
  {
    /**
     * Client beat ACK (`clientIndex`, `queuedBeat`).
     */
    CLIMSG_Ack = 50,

    /**
     * Remote latest dispatched beat update.
     */
    CLIMSG_Dispatched = 51,

    /**
     * Remote latest available beat update.
     */
    CLIMSG_Available = 52,

    /**
     * Ready notification.
     */
    CLIMSG_Ready = 53,

    /**
     * Eject request (`targetIndex`, `afterBeat`); the sender is the requester.
     */
    CLIMSG_Eject = 54,

    /**
     * Chat relay payload bytes.
     */
    CLIMSG_ReceiveChat = 55,

    /**
     * Adjustable sim-speed update.
     */
    CLIMSG_AdjustSimSpeed = 56,

    /**
     * Generic int parameter from client manager.
     */
    CLIMSG_IntParam = 57,

    /**
     * Added in our engine implementation (issue #285): what this client's
     * engine supports, and any feature's own traffic. docs/modding/PEER_FEATURES.md.
     * Type 59 stays free.
     */
    CLIMSG_PeerFeatures = 58,
  };
} // namespace moho
