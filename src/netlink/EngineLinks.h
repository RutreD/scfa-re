// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Links inside the engine: the launcher link messages of native mode and the
// address the game reaches each peer at. Added in our engine implementation.

#include <cstdint>
#include <string>

namespace scfa::netlink
{
  /**
   * Issue #274, native mode: no adapter; the launcher talks to the game
   * directly (docs/network/LAUNCHER_NATIVE_NETWORK.md). The lobby server's own game
   * messages arrive as it sends them, plus one of the launcher's:
   *
   *   launcher -> game  IceServers      [string json]  the TURN/STUN list
   *   launcher -> game  JoinGame        [string login, int id]            (server's form)
   *   launcher -> game  ConnectToPeer   [string login, int id, int offer] (server's form)
   *   launcher -> game  IceMsg          [int sender id, string text]
   *   game -> launcher  IceMsg          [int receiver id, string text]    the server routes it
   */
  inline constexpr const char* kCmdIceServers = "IceServers";
  inline constexpr const char* kCmdNativeIceMsg = "IceMsg";

  /**
   * Where the game reaches the player `remoteId` when its link runs in the
   * engine: 240.x.y.z (240.0.0.0/4 is reserved and never routed) with the
   * id's low 24 bits, the port from the bits above. Every player derives the
   * same address for the same player, so an address the host's lobby passes
   * on names the same peer everywhere.
   */
  struct EngineAddress
  {
    std::uint32_t addrHost = 0; // host byte order
    std::uint16_t portHost = 0;
  };

  inline EngineAddress EngineAddressFor(
    const std::int64_t remoteId
  )
  {
    const auto id = static_cast<std::uint32_t>(remoteId);
    EngineAddress a;
    a.addrHost = 0xF0000000u | (id & 0x00FFFFFFu);
    a.portHost = static_cast<std::uint16_t>(1000u + (id >> 24));
    return a;
  }

  inline std::string EngineAddressText(
    const std::int64_t remoteId
  )
  {
    const EngineAddress a = EngineAddressFor(remoteId);
    return std::to_string(a.addrHost >> 24) + "." + std::to_string((a.addrHost >> 16) & 0xFF) + "." +
      std::to_string((a.addrHost >> 8) & 0xFF) + "." + std::to_string(a.addrHost & 0xFF) + ":" +
      std::to_string(a.portHost);
  }
} // namespace scfa::netlink
