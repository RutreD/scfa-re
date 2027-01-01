// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "online/ServerReturn.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace scfa::online
{
  namespace
  {
    ServerReturn ReadRoom(
      const ServerRoom& room
    )
    {
      ServerReturn view;
      view.room = room;
      if (room.state == "starting") {
        return view; // its server starts again after a fault: soon a game, or failed
      }
      if (room.state != "game") {
        view.stage = ServerReturn::Stage::Ended; // "lobby" is another game: hosts number theirs from 1 after a restart
        view.why = "It ended while you were away.";
        return view;
      }
      if (room.seatGone) {
        view.stage = ServerReturn::Stage::Refused;
        view.why = room.seatUntil ? "You were away for longer than this match allows."
                                  : "You are out of this game: the server gave your seat up.";
        return view;
      }
      if (room.join.empty()) {
        view.stage = ServerReturn::Stage::Ended; // a match with other players, under a key used before
        view.why = "It ended while you were away.";
        return view;
      }
      view.stage = ServerReturn::Stage::Waiting;
      return view;
    }
  } // namespace

  ServerReturn ServerReturnWatch::Look(
    const RunningMatch& match,
    const std::vector<ServerListing>& listings,
    const Clock::time_point now
  )
  {
    if (match.key != mKey) {
      mKey = match.key;
      mMissingSince.reset();
    }
    for (const ServerListing& listing : listings) {
      for (const ServerRoom& room : listing.lobbies) {
        if (room.key == match.key) {
          mMissingSince.reset();
          return listing.known ? ReadRoom(room) : ServerReturn{};
        }
      }
    }
    const bool onPlayersPc = match.key.starts_with(kPlayerGameKey);
    for (const ServerListing& listing : listings) {
      for (const PlayerGame& game : listing.games) {
        if (onPlayersPc && game.id == match.key.substr(std::strlen(kPlayerGameKey))) {
          mMissingSince.reset();
          ServerReturn view; // "lobby": the list is behind the match, which is on file from its first moment only
          if (listing.known && game.state == "playing") {
            view.stage = ServerReturn::Stage::Waiting;
          }
          return view;
        }
      }
    }
    // Only its own host can say that the match is over; one that doesn't answer may still run it.
    const std::string hostName = match.key.substr(0, match.key.find('/'));
    const bool everyListKnown =
      !listings.empty() && std::all_of(listings.begin(), listings.end(), [](const ServerListing& listing) {
      return listing.known;
    });
    const bool hostAnswers = onPlayersPc
      ? everyListKnown
      : std::any_of(listings.begin(), listings.end(), [&hostName](const ServerListing& listing) {
      return listing.known &&
        std::any_of(listing.hosts.begin(), listing.hosts.end(), [&hostName](const ServerHost& host) {
        return host.name == hostName && host.reachable;
      });
    });
    ServerReturn view;
    if (!hostAnswers) {
      mMissingSince.reset();
      return view;
    }
    if (!mMissingSince) {
      mMissingSince = now;
    }
    if (now - *mMissingSince >= kMissingFor) {
      view.stage = ServerReturn::Stage::Ended;
      view.why = "It ended while you were away.";
    }
    return view;
  }

  double SeatSecondsLeft(
    const ServerRoom& room,
    const std::chrono::steady_clock::time_point now
  )
  {
    if (!room.seatUntil) {
      return -1.0;
    }
    return std::max(0.0, std::chrono::duration<double>(*room.seatUntil - now).count());
  }
} // namespace scfa::online
