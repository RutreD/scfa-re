// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// A second way to a peer beside the link's own ICE connection, given by the engine: Steam's connections between two
// accounts (online/SteamNetwork.h). Link carries the game's datagrams on it while it is open and falls back to ICE.
// Added in our engine implementation.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace scfa::netlink
{
  class ISidePath
  {
  public:
    virtual ~ISidePath() = default;
    [[nodiscard]] virtual bool IsOpen() const = 0;
    /**
     * Closed or failed for good: Link drops it and may ask for a new one.
     */
    [[nodiscard]] virtual bool HasFailed() const = 0;
    /**
     * One datagram, delivered whole or not at all; a reliable one arrives unless the path fails.
     */
    virtual bool Send(const void* data, std::size_t size, bool reliable) = 0;
    /**
     * After it returns no callback runs any more. Not called from a callback.
     */
    virtual void Close() = 0;
    [[nodiscard]] virtual double RoundTripMs() const = 0; ///< below 0: not known
    [[nodiscard]] virtual bool IsRelayed() const = 0;
  };

  class ISidePathSource
  {
  public:
    virtual ~ISidePathSource() = default;
    /**
     * What the peer connects to (the own Steam ID); empty while the path can't be used.
     */
    [[nodiscard]] virtual std::string LocalAddress() = 0;
    /**
     * It can be used, or is still starting: worth waiting for.
     */
    [[nodiscard]] virtual bool MayCome() = 0;
    /**
     * Connects to a peer that connects to us in the same way. `relayOnly`: never straight, which would show the peer
     * this computer's address. `onData` runs on the path's own thread. Null: refused.
     */
    [[nodiscard]] virtual std::shared_ptr<ISidePath> Connect(
      const std::string& peerAddress,
      bool relayOnly,
      std::function<void(const std::uint8_t*, std::size_t)> onData,
      std::function<void(const std::string&)> onLog
    ) = 0;
  };
} // namespace scfa::netlink
