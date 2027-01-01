// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>

#include "remote/net/UdpSocket.h"

// Added in our engine implementation (issue #720): in a game with carried players, what the PCs' simulating programs
// and games send each other can travel over the links their lobby had, so the game plays wherever the lobby did, a
// launcher's relay included. Each PC's game holds one tunnel. The programs on that PC talk to UDP sockets of the
// tunnel, the game carries each datagram to the other PC's game over their lobby link (`Send`), and that game's
// tunnel hands it to its own side (`Take`). Nothing here knows the lobby: the tests join two tunnels directly.

namespace scfa::remote::net
{
  enum class ECarryTunnelChannel : std::uint8_t
  {
    Lockstep = 0,      // one simulating program to another
    SeatToHost = 1,    // a carried PC's game to the program that serves it
    SeatToCarried = 2, // that program's answers
  };
  inline constexpr std::uint8_t kCarryTunnelChannels = 3;

  /**
   * A simulating program and its game's tunnel put the other player's id before each lockstep datagram.
   */
  inline constexpr std::size_t kCarryTunnelHead = sizeof(std::int32_t);
  /**
   * The largest datagram a tunnel carries: the seat channel's are at most 1200 bytes, the lockstep ones 512.
   */
  inline constexpr std::size_t kCarryTunnelMost = 1400;

  class CCarryTunnel
  {
  public:
    using Send =
      std::function<void(std::int32_t toUid, ECarryTunnelChannel channel, std::span<const std::uint8_t> datagram)>;

    struct SStats
    {
      std::uint64_t sent = 0;    // datagrams handed to `Send`
      std::uint64_t taken = 0;   // datagrams from the other PCs handed to this PC's side
      std::uint64_t dropped = 0; // taken with nobody on this PC to give them to, or malformed
    };

    /**
     * `local`: the address this PC's programs reach each other at (the loopback one unless sockets are held).
     */
    CCarryTunnel(const IpAddress& local, Send send);

    /**
     * A simulating PC: the endpoint its program sends the other programs' datagrams to.
     */
    [[nodiscard]] std::expected<SEndpoint, std::string> OpenLockstep();
    /**
     * A simulating PC: the carried players' datagrams go to its program's seat port.
     */
    void ServeSeats(const SEndpoint& seats);
    /**
     * A carried PC: the endpoint its game joins to reach simulating player `hostUid`'s program.
     */
    [[nodiscard]] std::expected<SEndpoint, std::string> OpenSeat(std::int32_t hostUid);

    /**
     * One datagram that came over the lobby link from player `fromUid`'s game.
     */
    void Take(std::int32_t fromUid, ECarryTunnelChannel channel, std::span<const std::uint8_t> datagram);
    /**
     * Sends on what this PC's programs wrote since the last call.
     */
    void Pump();

    [[nodiscard]] const SStats& Stats() const noexcept
    {
      return mStats;
    }

  private:
    struct SPort
    {
      CUdpSocket socket;
      SEndpoint peer; // the local program that wrote to it last
      bool peerKnown = false;
    };

    [[nodiscard]] std::expected<SPort*, std::string> Open(std::unique_ptr<SPort>& port);

    IpAddress mLocal;
    Send mSend;
    std::unique_ptr<SPort> mLockstep;
    std::map<std::int32_t, std::unique_ptr<SPort>> mToHost;      // a carried PC: by simulating player
    std::map<std::int32_t, std::unique_ptr<SPort>> mFromCarried; // a simulating PC: by carried player
    SEndpoint mSeats;
    bool mServesSeats = false;
    SStats mStats;
  };
} // namespace scfa::remote::net
