// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The tunnel that carries a carried-players game's datagrams over the lobby's links (issue #720): three PCs' tunnels
// joined directly, with plain UDP sockets standing in for the simulating programs and the carried PC's game.

#include <array>
#include <chrono>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "remote/net/CarryTunnel.h"

namespace
{
  using namespace scfa::remote::net;

  constexpr std::uint32_t kLoopback = 0x7F000001u;

  struct SNet
  {
    std::map<std::int32_t, CCarryTunnel*> tunnels;

    [[nodiscard]] CCarryTunnel::Send From(
      const std::int32_t fromUid
    )
    {
      return [this, fromUid](
               const std::int32_t toUid, const ECarryTunnelChannel channel, const std::span<const std::uint8_t> datagram
             ) {
        if (const auto found = tunnels.find(toUid); found != tunnels.end()) {
          found->second->Take(fromUid, channel, datagram);
        }
      };
    }
  };

  struct SLocal
  {
    CUdpSocket socket;

    SLocal()
    {
      EXPECT_TRUE(socket.Open(SEndpoint(kLoopback, 0)).has_value());
    }

    void Send(
      const std::string_view text,
      const SEndpoint& to
    )
    {
      EXPECT_TRUE(socket.SendTo(text.data(), text.size(), to));
    }

    void SendTo(
      const std::int32_t uid,
      const std::string_view text,
      const SEndpoint& to
    )
    {
      std::vector<char> out(kCarryTunnelHead + text.size());
      std::memcpy(out.data(), &uid, kCarryTunnelHead);
      std::memcpy(out.data() + kCarryTunnelHead, text.data(), text.size());
      EXPECT_TRUE(socket.SendTo(out.data(), out.size(), to));
    }

    [[nodiscard]] std::string Receive(
      SEndpoint* const from = nullptr
    )
    {
      std::array<char, 2048> in{};
      SEndpoint source;
      socket.Wait(2000);
      const int size = socket.ReceiveFrom(in.data(), in.size(), source);
      if (from != nullptr) {
        *from = source;
      }
      return size < 0 ? std::string("<nothing>") : std::string(in.data(), static_cast<std::size_t>(size));
    }
  };

  /**
   * Pumps until the tunnel has sent `sent` datagrams on, for at most two seconds.
   */
  void PumpUntil(
    CCarryTunnel& tunnel,
    const std::uint64_t sent
  )
  {
    for (int tries = 0; tries < 2000 && tunnel.Stats().sent < sent; ++tries) {
      tunnel.Pump();
      if (tunnel.Stats().sent < sent) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    EXPECT_EQ(tunnel.Stats().sent, sent);
  }

  [[nodiscard]] std::string WithUid(
    const std::int32_t uid,
    const std::string_view text
  )
  {
    std::string out(kCarryTunnelHead, '\0');
    std::memcpy(out.data(), &uid, kCarryTunnelHead);
    out += text;
    return out;
  }

  TEST(
    CarryTunnel,
    TwoSimulatingProgramsReachEachOther
  )
  {
    SNet net;
    const IpAddress local = SEndpoint(kLoopback, 0).address;
    CCarryTunnel one(local, net.From(1));
    CCarryTunnel two(local, net.From(2));
    net.tunnels = {{1, &one}, {2, &two}};
    const auto oneAt = one.OpenLockstep();
    const auto twoAt = two.OpenLockstep();
    ASSERT_TRUE(oneAt.has_value() && twoAt.has_value());
    SLocal programOne;
    SLocal programTwo;

    // The other PC's program hasn't written yet, so its game has nobody to give the datagram to.
    programOne.SendTo(2, "first", *oneAt);
    PumpUntil(one, 1);
    EXPECT_EQ(two.Stats().dropped, 1u);

    programTwo.SendTo(1, "answer", *twoAt);
    PumpUntil(two, 1);
    EXPECT_EQ(programOne.Receive(), WithUid(2, "answer"));

    programOne.SendTo(2, "second", *oneAt);
    PumpUntil(one, 2);
    EXPECT_EQ(programTwo.Receive(), WithUid(1, "second"));
    EXPECT_EQ(one.Stats().taken, 1u);
    EXPECT_EQ(two.Stats().taken, 1u);
  }

  TEST(
    CarryTunnel,
    ACarriedGameJoinsItsHostsProgramAndHearsBack
  )
  {
    SNet net;
    const IpAddress local = SEndpoint(kLoopback, 0).address;
    CCarryTunnel host(local, net.From(1));
    CCarryTunnel carried(local, net.From(3));
    CCarryTunnel other(local, net.From(4));
    net.tunnels = {{1, &host}, {3, &carried}, {4, &other}};
    SLocal seats; // the simulating program's seat port
    host.ServeSeats(seats.socket.Local());
    const auto joinAt = carried.OpenSeat(1);
    const auto otherAt = other.OpenSeat(1);
    ASSERT_TRUE(joinAt.has_value() && otherAt.has_value());
    SLocal game;
    SLocal otherGame;

    game.Send("join 3", *joinAt);
    PumpUntil(carried, 1);
    SEndpoint threeFrom;
    EXPECT_EQ(seats.Receive(&threeFrom), "join 3");

    otherGame.Send("join 4", *otherAt);
    PumpUntil(other, 1);
    SEndpoint fourFrom;
    EXPECT_EQ(seats.Receive(&fourFrom), "join 4");
    // Each carried player comes to the program from an address of its own.
    EXPECT_FALSE(threeFrom == fourFrom);

    seats.Send("view for 4", fourFrom);
    seats.Send("view for 3", threeFrom);
    PumpUntil(host, 2);
    EXPECT_EQ(game.Receive(), "view for 3");
    EXPECT_EQ(otherGame.Receive(), "view for 4");
  }

  TEST(
    CarryTunnel,
    WhatNobodyHereTakesIsDropped
  )
  {
    const IpAddress local = SEndpoint(kLoopback, 0).address;
    CCarryTunnel tunnel(local, [](std::int32_t, ECarryTunnelChannel, std::span<const std::uint8_t>) {});
    const std::array<std::uint8_t, 4> some{1, 2, 3, 4};
    const std::vector<std::uint8_t> large(kCarryTunnelMost + 1u, 7);

    tunnel.Take(2, ECarryTunnelChannel::Lockstep, some);      // this PC doesn't simulate
    tunnel.Take(3, ECarryTunnelChannel::SeatToHost, some);    // nor serve seats
    tunnel.Take(1, ECarryTunnelChannel::SeatToCarried, some); // nor is it carried by player 1
    tunnel.Take(1, ECarryTunnelChannel::SeatToCarried, {});
    tunnel.Take(1, ECarryTunnelChannel::SeatToCarried, large);
    tunnel.Take(1, static_cast<ECarryTunnelChannel>(9), some);
    EXPECT_EQ(tunnel.Stats().dropped, 6u);
    EXPECT_EQ(tunnel.Stats().taken, 0u);
  }
} // namespace
