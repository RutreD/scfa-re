// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation: connections to other players over Steam (ISteamNetworkingSockets of the Steam
 * client SteamLink is connected to), between the Steam accounts signed in on both computers. Valve's relays carry the
 * packets, or Steam finds a direct way by itself; the account's privacy settings decide.
 *
 * Both ends connect to each other's Steam ID (Steam's "symmetric" connections), so nobody listens and no stranger's
 * connection is ever taken: only an account this game was told of by the game's lobby gets one.
 *
 * One thread receives for all connections. Any thread may call anything here.
 */

#include "netlink/SidePath.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace scfa::online
{
  namespace steamapi
  {
    class ISteamNetworkingSockets;
    class ISteamNetworkingUtils;
  } // namespace steamapi

  class SteamNetwork final : public netlink::ISidePathSource
  {
  public:
    enum class State : std::uint8_t
    {
      Off,      ///< no Steam client, or one without the networking
      Starting, ///< waiting for Valve's relay network
      Ready,
      Failed, ///< Steam can't reach its relay network, or gives the game no access to it
    };

    SteamNetwork();
    ~SteamNetwork() override;
    SteamNetwork(const SteamNetwork&) = delete;
    SteamNetwork& operator=(const SteamNetwork&) = delete;

    /**
     * `placeThisThread` runs once on the receiving thread. Before the first Attach.
     */
    void SetCallbacks(std::function<void(const char*)> log, std::function<void()> placeThisThread);

    /**
     * The connected client's interfaces; false (and Off) when one is missing.
     */
    bool Attach(steamapi::ISteamNetworkingSockets* sockets, steamapi::ISteamNetworkingUtils* utils);

    /**
     * Before the client's pipe goes: every connection fails, and no call into Steam comes after it.
     */
    void Detach();

    /**
     * Has Steam look for its relays and fetch this account's certificate, which takes a few seconds the first time.
     */
    void Start();

    [[nodiscard]] State GetState();

    /**
     * The own Steam ID; empty unless Ready. Starts the network at the first call.
     */
    [[nodiscard]] std::string LocalAddress() override;

    [[nodiscard]] bool MayCome() override;

    [[nodiscard]] std::shared_ptr<netlink::ISidePath> Connect(
      const std::string& peerAddress,
      bool relayOnly,
      std::function<void(const std::uint8_t*, std::size_t)> onData,
      std::function<void(const std::string&)> onLog
    ) override;

    struct Shared; ///< with the connections, which may outlive this object

  private:
    const std::shared_ptr<Shared> shared_;
  };

  [[nodiscard]] const char* SteamNetworkStateName(SteamNetwork::State state);
} // namespace scfa::online
