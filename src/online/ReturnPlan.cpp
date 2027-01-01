// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "online/ReturnPlan.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <string_view>
#include <system_error>
#include <utility>

namespace scfa::online
{
  using link::LinkArg;
  using link::LinkMessage;

  namespace
  {
    constexpr std::string_view kSeatKeyStart = "seat_";
    constexpr std::string_view kSeatKeyEnd = ".key";
    constexpr int kUsualWait = 300;
    /**
     * The other games notice an absence a little later than it began. The way back stays open that much longer.
     */
    constexpr std::int64_t kWaitSlack = 15;

    /**
     * 300: "5 minutes", 60: "minute", 90: "90 seconds".
     */
    std::string WaitText(
      const int seconds
    )
    {
      if (seconds % 60 != 0) {
        return std::to_string(seconds) + " seconds";
      }
      return seconds == 60 ? "minute" : std::to_string(seconds / 60) + " minutes";
    }

    /**
     * The seconds away at `now`, all absences together; the clock may have been set back since.
     */
    std::int64_t AwaySeconds(
      const RunningMatch& match,
      const std::int64_t now
    )
    {
      return match.awayUsed + std::max<std::int64_t>(0, now - match.aliveUnix);
    }

    template <typename TNumber>
    bool ReadWhole(
      const std::string_view text,
      TNumber& out
    )
    {
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out);
      return !text.empty() && error == std::errc{} && end == text.data() + text.size();
    }

    /**
     * How many values follow the switch `arg` that a returning game doesn't take over; -1 for any other.
     */
    int DroppedValues(
      const std::string& arg
    )
    {
      if (arg == "/savereplay") {
        return 1;
      }
      if (arg == "/rejoin") {
        return 3;
      }
      return arg == "/nativenetrelay" ? 0 : -1;
    }
  } // namespace

  int RejoinWaitSeconds(
    const std::string& option
  )
  {
    constexpr int kMostWait = 24 * 3600;
    int seconds = 0;
    return ReadWhole(std::string_view(option), seconds) && seconds >= 0 ? std::min(seconds, kMostWait) : kUsualWait;
  }

  double SeatSecondsLeft(
    const RunningMatch& match,
    const std::int64_t now
  )
  {
    if (match.waitLimit <= 0 || match.aliveUnix <= 0 || now <= 0) {
      return -1.0;
    }
    return static_cast<double>(std::max<std::int64_t>(0, match.waitLimit - AwaySeconds(match, now)));
  }

  void EndAbsence(
    RunningMatch& match,
    const std::int64_t now
  )
  {
    if (match.aliveUnix > 0) {
      match.awayUsed = static_cast<int>(AwaySeconds(match, now));
    }
    match.aliveUnix = now;
  }

  bool GameIsGone(
    bool& ran,
    const bool runs
  )
  {
    ran = ran || runs;
    return ran && !runs;
  }

  bool GamesKnown(
    const bool playing,
    const double listAge
  )
  {
    constexpr double kListsSettle = 5.0;
    return listAge >= 0.0 && (playing || listAge >= kListsSettle);
  }

  ReturnAnswer DecideReturn(
    const RunningMatch& match,
    const ReturnFacts& facts
  )
  {
    if (match.kind != RunningMatch::Kind::Peers || match.key.empty()) {
      return {};
    }
    if (!facts.account.empty() && facts.account != match.account) {
      return {}; // another player's match
    }
    if (facts.returning) {
      return {ReturnStage::Returning, {}};
    }
    if (facts.gamesKnown && !facts.playing) {
      return {ReturnStage::Ended, "The match is over."};
    }
    const double left = SeatSecondsLeft(match, facts.now);
    const bool usedUp = left == 0.0 && AwaySeconds(match, facts.now) >= match.waitLimit + kWaitSlack;
    if (usedUp || (left == 0.0 && !facts.refused.empty())) {
      return {
        ReturnStage::Refused,
        "You can't come back to this match: you were away longer than the " + WaitText(match.waitLimit) +
          " it waits for one player."
      };
    }
    if (!facts.refused.empty()) {
      return {ReturnStage::Refused, facts.refused};
    }
    if (!match.CanReturn()) {
      return {
        ReturnStage::Refused,
        "You can't come back to this match: a player has the original game or another version, or the match hadn't "
        "started for everyone yet."
      };
    }
    if (!facts.keyThere) {
      return {
        ReturnStage::Refused, "You can't come back to this match: the key to your seat is gone from this computer."
      };
    }
    return {ReturnStage::Waiting, facts.failed};
  }

  std::string ReturnPeers(
    const RunningMatch& match
  )
  {
    std::string out;
    for (const RunningMatchPeer& peer : match.peers) {
      out += (out.empty() ? "" : ",") + std::to_string(peer.id) + "=" + std::to_string(peer.source);
    }
    return out;
  }

  std::vector<std::string> BuildReturnArgs(
    const RunningMatch& match,
    const ReturnLocal& local
  )
  {
    std::vector<std::string> args;
    for (std::size_t i = 0; i < match.args.size(); ++i) {
      if (const int values = DroppedValues(match.args[i]); values >= 0) {
        i += static_cast<std::size_t>(values);
        continue;
      }
      args.push_back(match.args[i]);
    }
    if (local.replayPort != 0) {
      args.push_back("/savereplay");
      args.push_back(
        "gpgnet://127.0.0.1:" + std::to_string(local.replayPort) + "/" + match.key + "/" +
        (match.login.empty() ? std::string("player") : match.login) + ".SCFAreplay"
      );
    }
    if (local.forceRelay) {
      args.push_back("/nativenetrelay");
    }
    args.push_back("/rejoin");
    args.push_back(ReturnPeers(match));
    args.push_back(std::to_string(match.source));
    args.push_back("0"); // any free port: the players' links don't use it
    return args;
  }

  std::vector<LinkMessage> ReturnLinkMessages(
    const RunningMatch& match,
    const std::string& iceServersJson
  )
  {
    std::int32_t own = 0;
    (void)ReadWhole(match.account, own);
    std::vector<LinkMessage> out;
    out.push_back({"IceServers", {LinkArg::Str(iceServersJson)}});
    out.push_back(
      {"CreateLobby", {LinkArg::Int(0), LinkArg::Int(0), LinkArg::Str(match.login), LinkArg::Int(own), LinkArg::Int(1)}}
    );
    for (const bool host : {true, false}) {
      for (const RunningMatchPeer& peer : match.peers) {
        if (peer.host != host) {
          continue;
        }
        const auto id = static_cast<std::int32_t>(peer.id);
        if (host) {
          out.push_back({"JoinGame", {LinkArg::Str(peer.login), LinkArg::Int(id)}});
        } else {
          out.push_back(
            {"ConnectToPeer", {LinkArg::Str(peer.login), LinkArg::Int(id), LinkArg::Int(peer.offer ? 1 : 0)}}
          );
        }
      }
    }
    return out;
  }

  std::optional<SeatPlaces> ReadRejoinOffer(
    const LinkMessage& message
  )
  {
    if (message.command != "RejoinOffer" || message.args.size() < 2 || message.args.size() > 3) {
      return std::nullopt;
    }
    SeatPlaces places;
    if (!ReadWhole(std::string_view(message.args[0].text), places.own) || places.own < 0) {
      return std::nullopt;
    }
    const std::string_view list = message.args[1].text;
    for (std::size_t begin = 0; begin < list.size();) {
      const std::size_t end = std::min(list.find(',', begin), list.size());
      const std::string_view entry = list.substr(begin, end - begin);
      const std::size_t equals = entry.find('=');
      std::pair<std::int64_t, int> player{};
      if (
        equals == std::string_view::npos || !ReadWhole(entry.substr(0, equals), player.first) ||
        !ReadWhole(entry.substr(equals + 1), player.second) || player.second < 0
      ) {
        return std::nullopt;
      }
      places.players.push_back(player);
      begin = end + 1;
    }
    return places;
  }

  std::filesystem::path SeatKeyFile(
    const std::filesystem::path& folder,
    const std::string& uid,
    const std::string& player
  )
  {
    std::string name(kSeatKeyStart);
    for (const char c : uid + "_" + player) { // FAF's numbers, from the network
      if ((c >= '0' && c <= '9') || c == '_') {
        name.push_back(c);
      }
    }
    return folder / (name + std::string(kSeatKeyEnd));
  }

  void DropOldSeatKeys(
    const std::filesystem::path& folder,
    const std::filesystem::path& keep
  )
  {
    std::error_code error;
    std::vector<std::filesystem::path> old;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
      const std::filesystem::path& file = it->path();
      if (file.filename() == keep.filename() || file.extension() != std::filesystem::path(kSeatKeyEnd)) {
        continue;
      }
      if (!file.stem().native().starts_with(std::filesystem::path(kSeatKeyStart).native())) {
        continue;
      }
      std::error_code unread;
      const auto written = std::filesystem::last_write_time(file, unread);
      if (!unread && now - written > std::chrono::hours(24)) {
        old.push_back(file);
      }
    }
    for (const std::filesystem::path& file : old) {
      std::filesystem::remove(file, error);
    }
  }
} // namespace scfa::online
