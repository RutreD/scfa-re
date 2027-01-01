// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Added in our engine implementation, server mode (plan WP2.12, WP2.13; design research/WP2.13-lobby-relay-design.md):
// what the server tells a participant's game about the lobby, as FAF's lobby server tells it over launcher link today
// (`HostGame`, `JoinGame`, `ConnectToPeer`, `DisconnectFromPeer`, moho/net/LauncherLink.cpp). They travel as
// `ESeatMessage::Lobby` frames from uid 0, the server. One participant, the logical host, gets `Host`: its unchanged
// FAF lobby runs the host's logic and its `CMatchLobby` is the lobby's network host. Every other gets `Join` with the
// logical host's uid, and `ConnectToPeer` for each other participant; every connection is a virtual one over the
// channel to the server.
//
// Wire form: kind byte, flags byte, varint uid, then two strings (varint length, bytes): `name`, `text`.

namespace scfa::remote::net
{
  enum class ERoomSignal : std::uint8_t
  {
    /**
     * Make the lobby as its host: `name` is this player's, `text` the map's scenario file (may be empty).
     */
    Host = 1,
    /**
     * Make the lobby and join the host: `name` is this player's, `uid` the host's, `text` the host's name.
     */
    Join = 2,
    /**
     * Connect to another participant: `uid` and `name` are theirs.
     */
    ConnectToPeer = 3,
    /**
     * A participant left: `uid` is theirs.
     */
    DisconnectFromPeer = 4,
    /**
     * To the host (plan WP2.14): the server won't launch what it asked for; `text` says why.
     */
    LaunchRefused = 5,
    /**
     * To everyone in the lobby (plan WP2.14): the server is starting the match.
     */
    Launching = 6,
    /**
     * To everyone in the lobby: the game is on another map now, which its host picked; `text` is its scenario file.
     */
    MapTaken = 7,
    /**
     * To the host: the server can't play the map it picked; `text` says why. The game stays on the map before.
     */
    MapRefused = 8,
    /**
     * To one in the lobby: `text` is a line for its chat.
     */
    Notice = 9,
    /**
     * To everyone in the lobby (issue #854): the launch is taken, and the game starts on another server once that is
     * ready; `text` says so. The lobby goes on until then.
     */
    LaunchHeld = 10,
    /**
     * To one in the lobby (issue #854): the game starts on another server. `text` is its address (host:port), `name`
     * the player's token there and `uid` their id.
     */
    Handoff = 11,
  };

  /**
   * Player to server (plan WP2.14): a `Lobby` frame to uid 0 whose message is this byte, then the game configuration
   * `CMatchLobby::LaunchGame` was given, in the lobby's own Lua byte form (`LuaObject::ToByteStream`).
   */
  constexpr std::uint8_t kLobbyLaunchRequest = 16;
  /**
   * Player to server, likewise: the host picked a map; the byte, then its scenario file as the lobby names it.
   */
  constexpr std::uint8_t kLobbyMapPick = 17;
  /**
   * Player to server, likewise (issue #854): the sender's lobby told the others of a change to the game's setup.
   */
  constexpr std::uint8_t kLobbySetupChange = 18;

  enum ELobbySignalFlags : std::uint8_t
  {
    kLobbySignalAutoLobby =
      1u, // `Host`, `Join`: FAF's automatch lobby (autolobby.lua) instead of the custom game lobby
    kLobbySignalOrganised =
      2u, // `Host`, `Join` (plan WP17.6): an organiser-run lobby; the screen shows it and changes nothing
    kLobbySignalSimMods = 4u, // `Host`, `Join`: the server plays sim mods (`--allow-sim-mods`); without it, none
  };

  struct SRoomSignal
  {
    ERoomSignal kind = ERoomSignal::Host;
    std::uint8_t flags = 0;
    std::int32_t uid = 0;
    std::string name;
    std::string text;
  };

  constexpr std::size_t kLobbySignalMaxName = 256;
  constexpr std::size_t kLobbySignalMaxText = 1024;

  /**
   * The message (after the frame's kind and uid).
   */
  [[nodiscard]] std::vector<std::uint8_t> EncodeRoomSignal(const SRoomSignal& signal);
  /**
   * False for an unknown kind, a negative uid, a string over its limit, or bytes left over.
   */
  [[nodiscard]] bool DecodeRoomSignal(std::span<const std::uint8_t> message, SRoomSignal& out);

  /**
   * The message of a launch request: `kLobbyLaunchRequest`, then the configuration's bytes.
   */
  [[nodiscard]] std::vector<std::uint8_t> EncodeLaunchRequest(std::span<const std::uint8_t> configuration);
  /**
   * True for a launch request; `configuration` is then its bytes.
   */
  [[nodiscard]] bool
  IsLaunchRequest(std::span<const std::uint8_t> message, std::span<const std::uint8_t>& configuration);

  /**
   * The message of a map pick: `kLobbyMapPick`, then `scenario`.
   */
  [[nodiscard]] std::vector<std::uint8_t> EncodeMapPick(std::string_view scenario);
  /**
   * True for a map pick of at most `kLobbySignalMaxText` bytes; `scenario` is then its scenario file.
   */
  [[nodiscard]] bool IsMapPick(std::span<const std::uint8_t> message, std::string& scenario);

  /**
   * Whether a message of FAF's lobby script changes what the game starts with: its `Type`, and the keys of its
   * `Options`. The game's title and a player's Ready don't.
   */
  [[nodiscard]] bool ChangesLobbySetup(std::string_view type, std::span<const std::string> options);
  [[nodiscard]] std::vector<std::uint8_t> EncodeSetupChange();
  [[nodiscard]] bool IsSetupChange(std::span<const std::uint8_t> message);

  /**
   * The folder of a map by its scenario file: "scmp_009" for "/maps/scmp_009/scmp_009_scenario.lua". Empty for any
   * other path: one that isn't a `_scenario.lua` right in a folder of /maps, or that leaves it.
   */
  [[nodiscard]] std::string MapFolderOf(std::string_view scenario);
} // namespace scfa::remote::net
