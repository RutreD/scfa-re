// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issues #233, #274): the peer links in the
// game itself (native mode). The in-game launcher passes each peer's ICE signalling
// over the launcher link, and this module runs one netlink::Link per peer behind a
// peer transport (#232) at the address netlink::EngineAddressFor gives that peer.
// The lobby, the connection and the packets are the game's own; only the path of
// each datagram changes. Messages: src/netlink/EngineLinks.h.

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "netlink/PathChoice.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace moho
{
  /**
   * Issue #322: one peer link as the network panel shows it.
   */
  struct SNetlinkPeerInfo
  {
    std::int64_t id = 0;
    std::string login;
    std::string state; // netlink::LinkStateName
    bool connected = false;
    std::string localType; // the selected pair's candidate types ("host", "srflx", "prflx", "relay")
    std::string remoteType;
    double rttMs = -1;   // the offerer's echo, else the lane's RTT, the game channel's or the game packets'; -1: none
    bool onLane = false; // the redundant lane (#240)
    bool laneEncrypted = false; // #289
    bool gameChannel = false;   // net_GameChannel: connections to this peer use the game channel
    bool gameChannelEncrypted = false;
    std::uint32_t attempts = 0;
    scfa::netlink::PathChoice choice; // the path picked in the panel (#322)
    /**
     * The game protocol's own counts on this link (netlink/GameCounters.h).
     */
    std::uint64_t sent = 0;
    std::uint64_t resends = 0; // sent again because no acknowledgement came
    std::uint64_t copies = 0;  // sent twice on purpose while the link resends (net_DuplicateGapMs)
    std::uint64_t received = 0;
    std::uint64_t lost = 0;
    double lossPercent = 0;
    bool onSteam = false; // the game's datagrams go over Steam; localType and remoteType are the spare ICE link's
    bool steamRelayed = false;

    /**
     * Whether the way the game's datagrams take goes through a relay.
     */
    [[nodiscard]] bool Relayed() const
    {
      return connected && (onSteam ? steamRelayed : localType == "relay" || remoteType == "relay");
    }
  };

  struct SNetlinkSnapshot
  {
    /**
     * "native" (#274), or empty: this game runs no peer links of its own.
     */
    std::string mode;
    /**
     * The launcher's ICE adapter runs them. With neither there is no ICE: a LAN game, or a game alone.
     */
    bool adapterLinks = false;
    std::vector<SNetlinkPeerInfo> peers;
    /**
     * The latest network log lines (NETLINK: and NET:), oldest first.
     */
    std::vector<std::string> log;
    /**
     * The ICE servers new links use, "host:port" (IceServerName).
     */
    std::vector<std::string> turnServers;
    std::vector<std::string> stunServers;
    bool steamGame = false;  // the host runs this game over Steam
    bool forceRelay = false; // /nativenetrelay: relayed candidates only, whatever the choice
  };

  /**
   * A copy of the game's peer links and recent network log lines. Any thread.
   */
  [[nodiscard]] SNetlinkSnapshot NETLINK_GetSnapshot();

  /**
   * Starts keeping network log lines for NETLINK_GetSnapshot. Called by the
   * modes that run links and by the panel; idempotent. Any thread.
   */
  void NETLINK_KeepLogLines();

  /**
   * Issue #321: drops the link to that peer and connects again (Link::Reconnect); issue #322: with a choice, on that
   * path from now on. False when no link to it exists. Any thread.
   */
  bool NETLINK_ReconnectPeer(std::int64_t id, const scfa::netlink::PathChoice* choice = nullptr);

  /**
   * Whether the next game this player hosts runs over Steam. The other players' links learn it from the host's.
   */
  void NETLINK_HostOnSteam(bool steam);

  class CLauncherLink;
  struct SNetCommandArg;

  /**
   * This player's own id, from the launcher's CreateLobby; 0 before that. Any thread.
   */
  [[nodiscard]] std::int64_t NETLINK_LocalId();
  void NETLINK_SetLocalId(std::int64_t id);

  /**
   * Closes every link (launcher link shut down).
   */
  void NETLINK_Shutdown();
  /**
   * Ends the WebRTC library's threads. Once, when the program ends, after NETLINK_Shutdown.
   */
  void NETLINK_EndLibrary();

  /**
   * Issue #274, native mode (net_NativeNet, or /nativenet): no ICE adapter; the launcher talks to the game directly and
   * the game links every peer itself (docs/network/LAUNCHER_NATIVE_NETWORK.md).
   */
  [[nodiscard]] bool NATIVENET_Enabled();

  /**
   * What this game's own links are made with, for a program that makes links to the same players.
   */
  struct SNativeNetSetup
  {
    std::string iceServers;  // JSON as the launcher sent it, credentials included; empty: none
    std::string bindAddress; // empty: every interface
    bool forceRelay = false;
  };

  /**
   * Nothing when this game has no links of its own: a LAN game, or a launcher's adapter runs them. Any thread.
   */
  [[nodiscard]] std::optional<SNativeNetSetup> NATIVENET_GetSetup();

  /**
   * After GameState Idle (CLauncherLink::Connected). Main thread.
   */
  void NATIVENET_Start();

  /**
   * A command from the launcher, before PullTask dispatches it. In native mode IceServers and IceMsg are taken here
   * (true).
   */
  bool NATIVENET_HandleCommand(const fa::string& name, fa::vector<SNetCommandArg>& args);

  /**
   * A command the game sends to the launcher (CLauncherLink::WriteCommand*):
   * GameEnded stops link restarts. Any thread.
   */
  void NATIVENET_OnGameMessage(const char* name);
} // namespace moho
