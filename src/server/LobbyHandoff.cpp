// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "server/LobbyHandoff.h"

#include <algorithm>
#include <utility>

#include "remote/net/RoomSignals.h"

namespace scfa::server
{
  bool CLobbyHandoff::Hold(
    const std::vector<std::int32_t>& players,
    const std::vector<std::int32_t>& inLobby,
    const double now
  )
  {
    if (mState != EState::Open || players.empty()) {
      return false;
    }
    mState = EState::Waiting;
    ++mNumber;
    mSince = now;
    mWasIn = inLobby;
    for (const std::int32_t uid : players) {
      mPlayers.emplace(uid, std::nullopt);
    }
    return true;
  }

  std::string CLobbyHandoff::NotWaiting(
    const std::int64_t number
  ) const
  {
    if (mState != EState::Waiting) {
      return "no launch waits for a game server";
    }
    return number == mNumber ? std::string()
                             : "launch " + std::to_string(mNumber) + " waits, not " + std::to_string(number);
  }

  std::string CLobbyHandoff::Give(
    const std::int64_t number,
    const std::int64_t uid,
    SPlace place
  )
  {
    if (std::string why = NotWaiting(number); !why.empty()) {
      return why;
    }
    const auto player = std::ranges::find(mPlayers, uid, [](const auto& entry) {
      return std::int64_t{entry.first};
    });
    if (player == mPlayers.end()) {
      return "the launch has no player with uid " + std::to_string(uid);
    }
    if (place.address.empty() || place.token.empty()) {
      return "handoff needs a uid, the game server's address and the player's token";
    }
    if (
      place.address.size() > remote::net::kLobbySignalMaxText || place.token.size() > remote::net::kLobbySignalMaxName
    ) {
      return "the address or the token is too long";
    }
    player->second = std::move(place);
    return {};
  }

  bool CLobbyHandoff::Complete() const noexcept
  {
    return mState == EState::Waiting && std::ranges::all_of(mPlayers, [](const auto& player) {
      return player.second.has_value();
    });
  }

  void CLobbyHandoff::Sent(
    const double now
  ) noexcept
  {
    mState = EState::Sent;
    mSince = now;
  }

  void CLobbyHandoff::Drop() noexcept
  {
    mState = EState::Open;
    mPlayers.clear();
  }

  std::string CLobbyHandoff::OffBecause(
    const std::vector<std::int32_t>& inLobby,
    const double now
  ) const
  {
    if (mState != EState::Waiting) {
      return {};
    }
    if (std::ranges::any_of(mPlayers, [&inLobby](const auto& player) {
      return std::ranges::find(inLobby, player.first) == inLobby.end();
    })) {
      return "a player left while the game server was made ready";
    }
    // They have no place in the game that is being started, and would be left behind.
    if (std::ranges::any_of(inLobby, [this](const std::int32_t uid) {
      return std::ranges::find(mWasIn, uid) == mWasIn.end();
    })) {
      return "a player came in while the game server was made ready";
    }
    return now - mSince > kWaitSeconds ? "no game server came in time" : std::string();
  }

  bool CLobbyHandoff::Done(
    const std::vector<std::int32_t>& inLobby,
    const double now
  ) const
  {
    return mState == EState::Sent &&
      (now - mSince > kLeaveSeconds || std::ranges::none_of(mPlayers, [&inLobby](const auto& player) {
      return std::ranges::find(inLobby, player.first) != inLobby.end();
    }));
  }
} // namespace scfa::server
