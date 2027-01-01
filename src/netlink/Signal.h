// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Signalling of FAF's Java ICE adapter (java-ice-adapter 3.3.14,
// CandidatesMessage / CandidatePacket records) and the ICE server list of
// setIceServers, with their conversion to libjuice's SDP lines.
// docs/LAUNCHER_ADAPTER_CONTRACT.md §2 and §5. Added in our engine
// implementation.

#include "netlink/Json.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::netlink
{
  /**
   * ice4j's CandidateType, written by Jackson as the enum name.
   */
  enum class CandidateType
  {
    Host,            // HOST_CANDIDATE
    ServerReflexive, // SERVER_REFLEXIVE_CANDIDATE
    PeerReflexive,   // PEER_REFLEXIVE_CANDIDATE
    Relayed,         // RELAYED_CANDIDATE
    Local,           // LOCAL_CANDIDATE (old name of host, never sent)
    Stun             // STUN_CANDIDATE (old name of srflx, never sent)
  };

  const char* CandidateTypeName(CandidateType type);
  std::optional<CandidateType> ParseCandidateType(std::string_view name);

  struct Candidate
  {
    std::string foundation;
    std::string protocol = "udp";
    std::int64_t priority = 0;
    std::string ip;
    int port = 0;
    CandidateType type = CandidateType::Host;
    int generation = 0;
    std::string id;
    std::optional<std::string> relAddr; // null in JSON when absent
    int relPort = 0;
  };

  struct CandidatesMessage
  {
    std::int64_t srcId = 0;
    std::int64_t destId = 0;
    std::string password;
    std::string ufrag;
    std::vector<Candidate> candidates;
    /**
     * Issue #322, ours only: the path the sender's player picked ("auto", "relay",
     * "norelay"), for the receiver to follow on this attempt. Sent only to a peer
     * whose ufrag shows it runs our engine: the Java adapter rejects unknown fields.
     */
    std::string fafPath;
    /**
     * Ours only, and only to a peer whose ufrag shows it runs our engine, as fafPath: the sender can carry the game
     * over Steam (LinkOptions::steam) and takes a SteamSignal.
     */
    bool fafSteam = false;
    /**
     * Ours only, sent as fafSteam: which link object of the sender this is. A player who came back after a crash has
     * another one, or none yet in the first offer, and knows nothing of what the earlier one agreed on.
     */
    std::string fafLink;
  };

  /**
   * Steam beside the ICE link: JSON text through iceMsg like a CandidatesMessage, with a "steam" member. Only to a peer
   * that showed it takes one (CandidatesMessage::fafSteam, or a SteamSignal of its own).
   */
  struct SteamSignal
  {
    bool want = false;      // the sender's game runs over Steam
    std::string address;    // the sender's Steam ID; empty while it doesn't want Steam
    std::string publicKey;  // KeyMarkFor's text: keys for game channels that start on Steam; empty: none
    bool haveYours = false; // the sender knows the receiver's address already
    bool iceKeys = false;   // the sender's new game connections use ICE's keys for good, so the receiver's have to
    std::string link;       // as CandidatesMessage::fafLink; empty from a build before it
  };
  std::string ToJson(const SteamSignal& signal, std::int64_t srcId, std::int64_t destId);
  /**
   * None when the text is no such signal.
   */
  [[nodiscard]] std::optional<SteamSignal> SteamSignalFromJson(std::string_view text);

  /**
   * Jackson's output for the records: fields in declaration order, nothing
   * else (the Java side rejects unknown fields).
   */
  std::string ToJson(const CandidatesMessage& msg);
  /**
   * Accepts what Jackson accepts and ignores unknown fields.
   */
  [[nodiscard]] std::expected<CandidatesMessage, std::string> CandidatesMessageFromJson(std::string_view text);

  /**
   * libjuice's "a=candidate:<foundation> <component> <transport> <priority> <ip> <port> typ <type> [raddr <ip> rport
   * <port>]" line, with or without the "a=" prefix.
   */
  std::optional<Candidate> CandidateFromSdp(std::string_view line);
  std::string CandidateToSdp(const Candidate& c);

  struct IceServer
  {
    enum class Kind
    {
      Stun,
      Turn
    };
    Kind kind = Kind::Stun;
    std::string host;
    std::uint16_t port = 3478;
    std::string username;
    std::string credential;
  };

  /**
   * "host:port", as the network panel names a server (#322).
   */
  [[nodiscard]] inline std::string IceServerName(
    const IceServer& s
  )
  {
    return s.host + ":" + std::to_string(s.port);
  }

  /**
   * setIceServers' list of {urls|url, username, credential}. Each URL may be "turn:h:p?transport=udp" or
   * "turn://h:p?transport=udp" (the Java adapter only takes the second, contract §2); stun: likewise.
   */
  std::vector<IceServer> ParseIceServers(const JsonValue& list);
  /**
   * The list itself: `servers` as it is, or an object's "servers" or "iceServers"; null when it holds no list.
   */
  [[nodiscard]] const JsonValue* IceServerList(const JsonValue& servers);
} // namespace scfa::netlink
