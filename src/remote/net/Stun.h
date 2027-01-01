// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "remote/net/UdpSocket.h"

// Added in our engine implementation (issue #802): asking a STUN server (RFC 8489 Binding) which outside address and
// port a socket's datagrams leave from. The question has to go out of the game's own socket: a router gives each socket
// a port of its own, and it is that one other players have to send to.

namespace scfa::remote::net
{
  using StunTransactionId = std::array<std::uint8_t, 12>;

  /**
   * A Binding Request with no attributes.
   */
  [[nodiscard]] std::vector<std::uint8_t> StunBindingRequest(const StunTransactionId& id);

  struct SStunMapped
  {
    std::string host; ///< a.b.c.d, or an IPv6 address without brackets
    std::uint16_t port = 0;
  };
  /**
   * The outside address a Binding Response for `id` reports (XOR-MAPPED-ADDRESS, else MAPPED-ADDRESS).
   */
  [[nodiscard]] std::optional<SStunMapped>
  ParseStunBindingResponse(std::span<const std::uint8_t> datagram, const StunTransactionId& id);

  /**
   * One socket's questions to its STUN servers, sent and answered between the socket's other datagrams (a STUN message
   * starts with a byte below 4, ours with 0xFB or 0xFC). An answered server is asked again now and then, which keeps
   * the router's port for the socket open and notices when it changes.
   */
  class CStunProbe
  {
  public:
    static constexpr std::uint64_t kRetryUs = 500'000u;
    /**
     * Below the 30 s after which common routers forget a quiet port.
     */
    static constexpr std::uint64_t kAgainUs = 15'000'000u;
    /**
     * Asked this often without an answer, a server is asked every `kAgainUs`.
     */
    static constexpr int kQuickTries = 10;
    static constexpr std::size_t kMostServers = 8u;

    using Send = std::function<void(const std::vector<std::uint8_t>& datagram, const SEndpoint& to)>;

    /**
     * The servers from now on; one asked before keeps its answer.
     */
    void SetServers(const std::vector<SEndpoint>& servers);
    /**
     * Sends what is due.
     */
    void Poll(std::uint64_t nowUs, const Send& send);
    /**
     * Whether the datagram was an answer of one of the servers (it is done with then).
     */
    bool Take(const std::uint8_t* data, std::size_t size, const SEndpoint& from, std::uint64_t nowUs);

    struct SAnswer
    {
      SEndpoint server;
      SEndpoint outside;
    };
    /**
     * What the servers that answered saw.
     */
    [[nodiscard]] std::vector<SAnswer> Answers() const;

  private:
    struct SServer
    {
      SEndpoint at;
      StunTransactionId id{};
      std::optional<SEndpoint> outside;
      std::uint64_t nextUs = 0;
      int tries = 0; // since the last answer
    };
    std::vector<SServer> mServers;
  };
} // namespace scfa::remote::net
