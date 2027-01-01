// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "online/PortMapping.h"
#include "remote/net/Stun.h"
#include "remote/net/UdpSocket.h"

// Added in our engine implementation (issue #802): whether other players can reach a server game the player hosts.
// Public STUN servers (RFC 8489 Binding) say which outside address and port this computer's datagrams leave from; the
// router's port mapping (PortMapping.h) says what it forwards. Together they tell a forwarded port from one behind a
// second router or the provider's shared address (carrier-grade NAT), where no forward on the home router helps.

namespace scfa::online
{
  using remote::net::SStunMapped;

  struct SStunAnswer
  {
    std::string server; ///< as asked: "name:port"
    bool answered = false;
    SStunMapped mapped;
    std::string error; ///< why not, when it didn't answer
  };
  using FoundAddresses = std::expected<std::vector<remote::net::SEndpoint>, std::string>;
  using StunLookup = std::function<FoundAddresses(const std::string& name)>;
  /**
   * The addresses of every "name:port" in `names`, each looked up on a thread of its own that nobody waits for past
   * `limit` or once `stop` is set (the system's resolver can block for many seconds); none for one still under way.
   */
  [[nodiscard]] std::vector<std::optional<FoundAddresses>> LookUpAll(
    const std::vector<std::string>& names,
    std::chrono::milliseconds limit,
    const std::atomic<bool>* stop = nullptr,
    const StunLookup& lookup = remote::net::ResolveEndpoints
  );
  /**
   * Asks every server in `servers` ("name:port") from one IPv4 socket on a free port, resending every half second,
   * until all have answered, `limit` passes or `stop` is set. Blocks. A name that `lookup` hasn't found after half of
   * `limit` is left out, so one slow name takes no time from the others.
   */
  [[nodiscard]] std::vector<SStunAnswer> RunStunCheck(
    const std::vector<std::string>& servers,
    std::chrono::milliseconds limit,
    const std::atomic<bool>* stop = nullptr,
    StunLookup lookup = remote::net::ResolveEndpoints
  );

  enum class EHostReach
  {
    Unknown, ///< nothing could be checked
    Open,    ///< the port is forwarded, or this computer has the outside address
    Closed,  ///< no forward: players can't join unless one is made by hand
    Behind,  ///< forwarded, but another router or the provider's NAT is in front
    Through, ///< not forwarded, but both games sending at once get most players through
  };

  /**
   * Why, for the line the player reads (the launcher words it in the player's language).
   */
  enum class EReachCause
  {
    None,
    Direct,              ///< this computer has a public address
    Forwarded,           ///< the router forwards the port
    ForwardedCarrierNat, ///< forwarded, but the router's outside address is the provider's shared one
    ForwardedDoubleNat,  ///< forwarded, but another router is in front
    NotForwarded,        ///< the router didn't forward it (one made by hand may still be there)
    NotYet,              ///< the router hasn't answered
    MappingOff,          ///< the player turned the game's forward off
    Meeting,             ///< the network lets nobody in by itself, but players and server can meet (SeatMeeting.h)
  };

  struct SHostReach
  {
    EHostReach reach = EHostReach::Unknown;
    std::string host;       ///< the outside address to list; empty: the master fills in the one it sees
    std::uint16_t port = 0; ///< the outside port to list
    EReachCause cause = EReachCause::None;
    std::string protocol; ///< the router's: "UPnP", "NAT-PMP", "PCP"
    std::string text;     ///< one line for the log, in English
  };
  /**
   * The network gives a socket one outside address and port for every destination: at least two STUN servers answered
   * and saw the same. Only then can a player send to what a STUN server saw.
   */
  [[nodiscard]] bool OneOutsideAddress(const std::vector<SStunAnswer>& stun);
  /**
   * `stun` with `spare`'s answer left out when two others answered: a player whose VPN lets some countries' addresses
   * around it is seen there at another address, which would count as a network that players can't get through.
   */
  [[nodiscard]] std::vector<SStunAnswer> WithoutUnneededSpare(std::vector<SStunAnswer> stun, const std::string& spare);
  /**
   * `reach`, said as `Meeting` when nothing lets players in but `OneOutsideAddress` holds.
   */
  [[nodiscard]] SHostReach WithMeeting(SHostReach reach, const std::vector<SStunAnswer>& stun);
  /**
   * "host:port", an IPv6 `host` in brackets, as join lines and the master server read it.
   */
  [[nodiscard]] std::string JoinHostPort(const std::string& host, std::uint16_t port);
  /**
   * The English line for `cause` (the log's; the launcher has its own, translated).
   */
  [[nodiscard]] std::string ReachText(EReachCause cause, std::uint16_t port, const std::string& protocol);
  /**
   * What the listing says and the player is told, for a server on `port`: `publicHost` (set by hand) wins; else the
   * address the STUN servers agree on, else the router's. Behind the provider's shared address no IPv4 one helps, so
   * the master fills in the one it sees, which can be IPv6. `mappingOn` false: the player turned port mapping off.
   */
  [[nodiscard]] SHostReach DecideHostReach(
    std::uint16_t port,
    const std::string& publicHost,
    bool mappingOn,
    const SPortMappingResult& mapping,
    const std::vector<SStunAnswer>& stun
  );
} // namespace scfa::online
