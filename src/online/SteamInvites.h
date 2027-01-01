// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation: invites to a game's lobby through Steam. A friend the player picks gets an
 * invite whose text names the game and carries its password, so they need not be told it; it goes to that friend
 * alone. Steam's own Join Game button in the friends list takes its text from the player's rich presence, which every
 * friend can read: that one never holds the password, and the launcher asks for it.
 *
 * When a friend accepts, Steam gives the text to their running game (SteamLink::SetOnJoin), or starts Forged Alliance
 * with it on the command line; hence its form, `+scfa_join <game>`.
 */

#include "online/SteamInterfaces.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::online
{
  /**
   * The command line switch an invite's text starts with.
   */
  inline constexpr const char* kSteamJoinSwitch = "+scfa_join";

  /**
   * The game an invite is to.
   */
  struct SteamInvite
  {
    bool server = false; ///< a game in the launcher's list of server games, by its key; else FAF's, by its number
    std::string game;
    std::string password; ///< empty: none, or the friend is asked for it
    /**
     * Not in the text: the game has a password, known here or not, and FAF lets only the host's friends in.
     */
    bool locked = false;
    bool friendsOnly = false;
  };

  /**
   * The invite as Steam's text; without the password when it doesn't fit, empty when even that doesn't.
   */
  [[nodiscard]] std::string SteamInviteText(const SteamInvite& invite);
  /**
   * A text as SteamInviteText writes it. Anything else, which any Steam friend could send, is refused.
   */
  [[nodiscard]] std::optional<SteamInvite> ReadSteamInvite(std::string_view text);

  /**
   * Whether Steam started the game with an invite, one of ours or not.
   */
  [[nodiscard]] bool HasInvite(const std::vector<std::string>& args);
  /**
   * The invite Steam started the game with, if it did; its text is two arguments, or one when it came in quotes.
   */
  [[nodiscard]] std::optional<SteamInvite> InviteInArgs(const std::vector<std::string>& args);
  /**
   * A command line for another start of the game, without the invite: that one is for this start alone.
   */
  [[nodiscard]] std::vector<std::string> WithoutInvite(std::vector<std::string> args);

  struct SteamFriend
  {
    std::uint64_t id = 0;
    std::string name;
    bool playing = false; ///< Steam shows them in Forged Alliance; the original game counts too, and ignores invites
  };

  /**
   * The player's friends who are online, those in the game first, then by name.
   */
  [[nodiscard]] std::vector<SteamFriend> OnlineSteamFriends(steamapi::ISteamFriends& friends, std::uint32_t appId);

  /**
   * What Steam shows about the player's game, by rich presence key; only what changed is sent.
   */
  class SteamPresence
  {
  public:
    void Show(steamapi::ISteamFriends& friends, const std::map<std::string, std::string>& values);
    /**
     * A new connection to Steam, which knows nothing yet.
     */
    void Forget();

  private:
    std::map<std::string, std::string> shown_;
  };
} // namespace scfa::online
