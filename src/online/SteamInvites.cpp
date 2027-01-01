// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see SteamInvites.h.

#include "online/SteamInvites.h"

#include "online/FafReplay.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace scfa::online
{
  namespace
  {
    constexpr std::size_t kLongestGame = 100;
    constexpr std::size_t kLongestPassword = 160; // the launcher's 40 characters, of up to 4 bytes each

    /**
     * Base64 with the two characters that are safe on a command line, unpadded.
     */
    std::string Pack(
      const std::string& bytes
    )
    {
      constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
      std::string out;
      std::uint32_t bits = 0;
      int count = 0;
      for (const char byte : bytes) {
        bits = (bits << 8) | static_cast<std::uint8_t>(byte);
        count += 8;
        while (count >= 6) {
          count -= 6;
          out += kDigits[(bits >> count) & 63];
        }
      }
      if (count > 0) {
        out += kDigits[(bits << (6 - count)) & 63];
      }
      return out;
    }

    std::optional<std::string> Unpack(
      std::string text
    )
    {
      for (char& c : text) {
        if (c == '+' || c == '/' || c == '=' || c == '\r' || c == '\n') {
          return std::nullopt; // never written by Pack
        }
        c = c == '-' ? '+' : c == '_' ? '/' : c;
      }
      auto bytes = DecodeBase64(text);
      if (!bytes) {
        return std::nullopt;
      }
      return std::move(*bytes);
    }

    bool IsDigit(
      const char c
    )
    {
      return c >= '0' && c <= '9';
    }

    /**
     * FAF's numbers are digits; a server game's key is letters, digits and a few signs (player/<id>, <host>/<id>).
     */
    bool IsGame(
      const bool server,
      const std::string_view game
    )
    {
      if (game.empty() || game.size() > kLongestGame) {
        return false;
      }
      return std::all_of(game.begin(), game.end(), [server](const char c) {
        return IsDigit(c) ||
          (server &&
           ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '/' || c == '-' || c == '_' || c == '.'));
      });
    }

    /**
     * The switch, or the whole text of an invite as one argument.
     */
    bool IsInviteArg(
      const std::string_view arg
    )
    {
      const std::string_view name = kSteamJoinSwitch;
      return arg.starts_with(name) && (arg.size() == name.size() || arg[name.size()] == ' ');
    }

    bool IsText(
      const std::string_view text
    )
    {
      return std::none_of(text.begin(), text.end(), [](const char c) {
        return static_cast<std::uint8_t>(c) < 0x20 || c == 0x7F;
      });
    }
  } // namespace

  std::string SteamInviteText(
    const SteamInvite& invite
  )
  {
    if (!IsGame(invite.server, invite.game)) {
      return {};
    }
    std::string text = std::string(kSteamJoinSwitch) + (invite.server ? " server:" : " faf:") + invite.game;
    if (!invite.password.empty() && invite.password.size() <= kLongestPassword) {
      const std::string with = text + ":" + Pack(invite.password);
      if (with.size() < static_cast<std::size_t>(steamapi::kPresenceValueSize)) {
        return with;
      }
    }
    return text;
  }

  std::optional<SteamInvite> ReadSteamInvite(
    std::string_view text
  )
  {
    const std::string start = std::string(kSteamJoinSwitch) + " ";
    if (!text.starts_with(start)) {
      return std::nullopt;
    }
    text.remove_prefix(start.size());
    SteamInvite invite;
    if (text.starts_with("server:")) {
      invite.server = true;
      text.remove_prefix(7);
    } else if (text.starts_with("faf:")) {
      text.remove_prefix(4);
    } else {
      return std::nullopt;
    }
    const std::size_t colon = text.find(':');
    invite.game = std::string(text.substr(0, colon));
    if (!IsGame(invite.server, invite.game)) {
      return std::nullopt;
    }
    if (colon != std::string_view::npos) {
      auto password = Unpack(std::string(text.substr(colon + 1)));
      if (!password || password->empty() || password->size() > kLongestPassword || !IsText(*password)) {
        return std::nullopt;
      }
      invite.password = std::move(*password);
    }
    return invite;
  }

  bool HasInvite(
    const std::vector<std::string>& args
  )
  {
    return std::any_of(args.begin(), args.end(), IsInviteArg);
  }

  std::optional<SteamInvite> InviteInArgs(
    const std::vector<std::string>& args
  )
  {
    const auto at = std::find_if(args.begin(), args.end(), IsInviteArg);
    if (at == args.end()) {
      return std::nullopt;
    }
    if (*at != kSteamJoinSwitch) {
      return ReadSteamInvite(*at);
    }
    return std::next(at) == args.end() ? std::nullopt : ReadSteamInvite(*at + " " + *std::next(at));
  }

  std::vector<std::string> WithoutInvite(
    std::vector<std::string> args
  )
  {
    for (auto at = std::find_if(args.begin(), args.end(), IsInviteArg); at != args.end();
         at = std::find_if(args.begin(), args.end(), IsInviteArg)) {
      const bool alone = *at == kSteamJoinSwitch;
      at = args.erase(at);
      if (alone && at != args.end() && (at->starts_with("faf:") || at->starts_with("server:"))) {
        args.erase(at);
      }
    }
    return args;
  }

  std::vector<SteamFriend> OnlineSteamFriends(
    steamapi::ISteamFriends& friends,
    const std::uint32_t appId
  )
  {
    std::vector<SteamFriend> online;
    const int count = friends.GetFriendCount(steamapi::kFriendsOnly); // -1: nobody is signed in
    for (int i = 0; i < count; ++i) {
      const steamapi::SteamId id = friends.GetFriendByIndex(i, steamapi::kFriendsOnly);
      const int state = id.value != 0 ? friends.GetFriendPersonaState(id) : steamapi::kPersonaOffline;
      if (state == steamapi::kPersonaOffline || state == steamapi::kPersonaInvisible) {
        continue;
      }
      const char* const name = friends.GetFriendPersonaName(id);
      steamapi::FriendGame game;
      const bool playing = friends.GetFriendGamePlayed(id, &game) && game.game == appId;
      online.push_back({id.value, name != nullptr ? name : "", playing});
    }
    std::sort(online.begin(), online.end(), [](const SteamFriend& a, const SteamFriend& b) {
      return a.playing != b.playing ? a.playing : a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    return online;
  }

  void SteamPresence::Show(
    steamapi::ISteamFriends& friends,
    const std::map<std::string, std::string>& values
  )
  {
    if (values == shown_) {
      return;
    }
    for (const auto& [key, value] : shown_) {
      if (!values.contains(key)) {
        (void)friends.SetRichPresence(key.c_str(), nullptr); // takes the key away
      }
    }
    for (const auto& [key, value] : values) {
      const auto before = shown_.find(key);
      if (before == shown_.end() || before->second != value) {
        (void)friends.SetRichPresence(key.c_str(), value.c_str());
      }
    }
    shown_ = values;
  }

  void SteamPresence::Forget()
  {
    shown_.clear();
  }
} // namespace scfa::online
