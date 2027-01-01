// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "remote/net/CarryTunnel.h"

#include <array>
#include <cstring>
#include <utility>

namespace scfa::remote::net
{
  namespace
  {
    /**
     * A PC carries at most the players of one lobby.
     */
    constexpr std::size_t kMostCarriedPorts = 16;

    using Buffer = std::array<std::uint8_t, kCarryTunnelHead + kCarryTunnelMost>;
  } // namespace

  CCarryTunnel::CCarryTunnel(
    const IpAddress& local,
    Send send
  )
    : mLocal(local)
    , mSend(std::move(send))
  {}

  std::expected<CCarryTunnel::SPort*, std::string> CCarryTunnel::Open(
    std::unique_ptr<SPort>& port
  )
  {
    if (port) {
      return port.get();
    }
    auto made = std::make_unique<SPort>();
    if (auto opened = made->socket.Open(SEndpoint(mLocal, 0)); !opened) {
      return std::unexpected(opened.error());
    }
    port = std::move(made);
    return port.get();
  }

  std::expected<SEndpoint, std::string> CCarryTunnel::OpenLockstep()
  {
    auto port = Open(mLockstep);
    if (!port) {
      return std::unexpected(port.error());
    }
    return (*port)->socket.Local();
  }

  void CCarryTunnel::ServeSeats(
    const SEndpoint& seats
  )
  {
    mSeats = seats;
    mServesSeats = true;
  }

  std::expected<SEndpoint, std::string> CCarryTunnel::OpenSeat(
    const std::int32_t hostUid
  )
  {
    auto port = Open(mToHost[hostUid]);
    if (!port) {
      mToHost.erase(hostUid);
      return std::unexpected(port.error());
    }
    return (*port)->socket.Local();
  }

  void CCarryTunnel::Take(
    const std::int32_t fromUid,
    const ECarryTunnelChannel channel,
    const std::span<const std::uint8_t> datagram
  )
  {
    if (datagram.empty() || datagram.size() > kCarryTunnelMost) {
      ++mStats.dropped;
      return;
    }
    switch (channel) {
    case ECarryTunnelChannel::Lockstep: {
      if (!mLockstep || !mLockstep->peerKnown) {
        break;
      }
      Buffer out;
      std::memcpy(out.data(), &fromUid, kCarryTunnelHead);
      std::memcpy(out.data() + kCarryTunnelHead, datagram.data(), datagram.size());
      (void)mLockstep->socket.SendTo(out.data(), kCarryTunnelHead + datagram.size(), mLockstep->peer);
      ++mStats.taken;
      return;
    }
    case ECarryTunnelChannel::SeatToHost: {
      if (!mServesSeats) {
        break;
      }
      auto found = mFromCarried.find(fromUid);
      if (found == mFromCarried.end()) {
        if (mFromCarried.size() >= kMostCarriedPorts) {
          break;
        }
        std::unique_ptr<SPort> port;
        if (!Open(port)) {
          break;
        }
        found = mFromCarried.emplace(fromUid, std::move(port)).first;
      }
      (void)found->second->socket.SendTo(datagram.data(), datagram.size(), mSeats);
      ++mStats.taken;
      return;
    }
    case ECarryTunnelChannel::SeatToCarried: {
      const auto found = mToHost.find(fromUid);
      if (found == mToHost.end() || !found->second->peerKnown) {
        break;
      }
      (void)found->second->socket.SendTo(datagram.data(), datagram.size(), found->second->peer);
      ++mStats.taken;
      return;
    }
    }
    ++mStats.dropped;
  }

  void CCarryTunnel::Pump()
  {
    Buffer in;
    SEndpoint from;
    if (mLockstep) {
      for (;;) {
        const int size = mLockstep->socket.ReceiveFrom(in.data(), in.size(), from);
        if (size < 0) {
          break;
        }
        if (static_cast<std::size_t>(size) <= kCarryTunnelHead) {
          continue;
        }
        mLockstep->peer = from;
        mLockstep->peerKnown = true;
        std::int32_t toUid = 0;
        std::memcpy(&toUid, in.data(), kCarryTunnelHead);
        mSend(
          toUid,
          ECarryTunnelChannel::Lockstep,
          std::span<const std::uint8_t>(in.data() + kCarryTunnelHead, static_cast<std::size_t>(size) - kCarryTunnelHead)
        );
        ++mStats.sent;
      }
    }
    const auto pump = [&](std::map<std::int32_t, std::unique_ptr<SPort>>& ports, const ECarryTunnelChannel channel) {
      for (auto& [uid, port] : ports) {
        for (;;) {
          const int size = port->socket.ReceiveFrom(in.data(), kCarryTunnelMost, from);
          if (size < 0) {
            break;
          }
          if (size == 0) {
            continue;
          }
          port->peer = from;
          port->peerKnown = true;
          mSend(uid, channel, std::span<const std::uint8_t>(in.data(), static_cast<std::size_t>(size)));
          ++mStats.sent;
        }
      }
    };
    pump(mToHost, ECarryTunnelChannel::SeatToHost);
    pump(mFromCarried, ECarryTunnelChannel::SeatToCarried);
  }
} // namespace scfa::remote::net
