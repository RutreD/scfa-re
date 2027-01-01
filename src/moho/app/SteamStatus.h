// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (issue #560): the game known to the player's Steam client as Supreme
 * Commander: Forged Alliance (online/SteamLink.h): Steam shows them "In-Game", counts the time played, and its
 * overlay draws over the game.
 *
 * Two profile options, both on unless turned off: scfa_steam_status (the status and the time played) and
 * scfa_steam_overlay (the overlay, which needs the status, and takes effect at the next start since it has to be in
 * the process before the graphics device). `/nosteam` leaves Steam alone for one run, as do test runs
 * (SCFA_ONLINE_AUTOTEST) unless SCFA_STEAM_CLIENT_LIBRARY names a stand-in steamclient (and
 * SCFA_STEAM_OVERLAY_LIBRARY a stand-in overlay).
 */

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace scfa::online
{
  struct SteamFriend;
}

namespace scfa::netlink
{
  class ISidePathSource;
}

namespace moho
{
  /**
   * Leaves Steam alone in this process: the map editor, which runs the game's app inside it, isn't the game.
   */
  void STEAM_Disable();

  /**
   * At start, after the profile is read and before the graphics device (CScApp::Init).
   */
  void STEAM_Start();

  /**
   * Each frame (CScApp::Main); works once a second: the option turned on or off, Steam's messages, a retry.
   */
  void STEAM_Frame();

  /**
   * The connections to other players over Steam (online/SteamNetwork.h) for the game's links; null with /nosteam, in
   * test runs without a stand-in and with net_Steam 0. Any thread, as what it returns.
   */
  [[nodiscard]] std::shared_ptr<scfa::netlink::ISidePathSource> STEAM_Network();

  /**
   * "ready", "starting", "failed" or "off": whether a game can run over Steam now. Starts Steam's networking.
   */
  [[nodiscard]] std::string STEAM_NetworkState();

  /**
   * Whether a Steam client is connected now.
   */
  [[nodiscard]] bool STEAM_Connected();

  /**
   * The player's Steam friends who are online (online/SteamInvites.h); nothing while Steam isn't connected.
   */
  [[nodiscard]] std::optional<std::vector<scfa::online::SteamFriend>> STEAM_Friends();

  /**
   * Sends the friend an invite with this text (SteamInviteText); false when Steam didn't take it.
   */
  [[nodiscard]] bool STEAM_InviteFriend(std::uint64_t person, const std::string& text);

  /**
   * What Steam shows friends about the player's game (its rich presence); empty: only that they play.
   */
  void STEAM_ShowGame(const std::map<std::string, std::string>& values);

  /**
   * A friend's invite the player accepted in Steam, or a friend they joined there.
   */
  struct SteamJoin
  {
    std::string friendName; ///< empty: not known
    std::string text;
  };
  /**
   * Those since the last call.
   */
  [[nodiscard]] std::vector<SteamJoin> STEAM_TakeJoins();

  /**
   * At exit (CScApp::Destroy): Steam no longer shows the game.
   */
  void STEAM_Stop();
} // namespace moho
