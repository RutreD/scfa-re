// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/LiveOptions.h"
#include "platform/NumberText.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

// Added in our engine implementation (issue #720): see LiveOptions.h.

namespace scfa::headless
{
  namespace
  {
    void ReadSeconds(
      const ArgReader& args,
      const char* const name,
      double& value
    )
    {
      if (std::string seconds; ReadTextOption(args, name, seconds)) {
        value = std::atof(seconds.c_str());
      }
    }
  } // namespace

  ArgReader ReadArgsFrom(
    std::vector<std::string> args
  )
  {
    return
      [given =
         std::move(args)](const char* const name, const std::size_t count, std::vector<std::string>* const values) {
      const auto at = std::ranges::find(given, std::string(name));
      if (at == given.end() || static_cast<std::size_t>(given.end() - at) <= count) {
        return false;
      }
      if (values != nullptr) {
        values->assign(at + 1, at + 1 + static_cast<std::ptrdiff_t>(count));
      }
      return true;
    };
  }

  bool ReadTextOption(
    const ArgReader& args,
    const char* const name,
    std::string& value
  )
  {
    std::vector<std::string> values;
    if (!args(name, 1, &values) || values.empty()) {
      return false;
    }
    value = std::move(values[0]);
    return true;
  }

  bool ReadNumberOption(
    const ArgReader& args,
    const char* const name,
    int& value,
    bool& bad
  )
  {
    std::string text;
    if (!ReadTextOption(args, name, text)) {
      return false;
    }
    char* end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') {
      bad = true;
      return false;
    }
    value = static_cast<int>(parsed);
    return true;
  }

  std::expected<void, std::string> ReadLiveOptions(
    const ArgReader& args,
    SLiveOptions& live,
    bool& bad
  )
  {
    (void)ReadTextOption(args, "--live-match", live.matchPath);
    bad = !ReadNumberOption(args, "--live-uid", live.uid, bad) || bad;
    (void)ReadTextOption(args, "--live-signal-dir", live.signalDir);
    (void)ReadTextOption(args, "--live-bind", live.bindAddress);
    (void)ReadTextOption(args, "--live-tunnel", live.tunnel);
    live.ownLinks = args("--live-own-links", 0, nullptr);
    (void)ReadTextOption(args, "--live-ice-servers", live.iceServersPath);
    live.forceRelay = args("--live-relay", 0, nullptr);
    ReadSeconds(args, "--live-connect-seconds", live.connectSeconds);
    (void)ReadTextOption(args, "--orders", live.ordersPath);
    (void)ReadTextOption(args, "--order-log", live.orderLogPath);
    (void)ReadTextOption(args, "--beat-log", live.beatLogPath);
    (void)ReadTextOption(args, "--link-log", live.linkLogPath);
    (void)ReadNumberOption(args, "--stop-beat", live.stopBeat, bad);
    (void)ReadTextOption(args, "--record", live.recordPath);
    (void)ReadTextOption(args, "--record-seal", live.recordSeal);
    (void)ReadTextOption(args, "--live-carried-orders", live.carriedOrdersPath);
    (void)ReadNumberOption(args, "--live-quit-beat", live.quitBeat, bad);
    (void)ReadNumberOption(args, "--live-beat-work-ms", live.beatWorkMs, bad);
    (void)ReadNumberOption(args, "--live-host-alter-beat", live.hostAlterBeat, bad);
    (void)ReadNumberOption(args, "--live-alter-state-beat", live.alterStateBeat, bad);
    (void)ReadTextOption(args, "--live-host-listen", live.hostListen);
    live.ownSeat = args("--live-own-seat", 0, nullptr);
    (void)ReadNumberOption(args, "--live-window", live.window, bad);
    (void)ReadTextOption(args, "--live-window-start", live.windowStart);
    if (live.window != 0 && (!live.ownSeat || live.windowStart.empty())) {
      return std::unexpected("--live-window needs --live-own-seat and --live-window-start");
    }
    ReadSeconds(args, "--live-wait-players", live.waitPlayersSeconds);
    // The own seat's player is a game window that joins at --live-host-listen and gives the orders itself.
    if (live.ownSeat && live.hostListen.empty()) {
      return std::unexpected("--live-own-seat needs --live-host-listen, where this player's game joins");
    }
    if (live.ownSeat && args("--orders", 0, nullptr)) {
      return std::unexpected("--live-own-seat and --orders: this player's game gives its orders");
    }
    (void)ReadNumberOption(args, "--live-takeover-port", live.takeoverPort, bad);
    (void)ReadTextOption(args, "--live-takeover-from", live.takeoverFrom);
    ReadSeconds(args, "--live-takeover-seconds", live.takeoverSeconds);
    (void)ReadTextOption(args, "--live-host-digests", live.hostDigests);
    live.hostBeatClock = args("--live-host-beat-clock", 0, nullptr);
    if (std::vector<std::string> leave; args("--live-carried-leave", 2, &leave) && leave.size() == 2) {
      live.carriedLeaveUid = platform::ReadInt(leave[0].c_str());
      live.carriedLeaveBeat = std::atoi(leave[1].c_str());
    }
    ReadSeconds(args, "--live-carried-gone-seconds", live.carriedGoneSeconds);
    live.keepEjected = args("--live-keep-ejected", 0, nullptr);
    ReadSeconds(args, "--live-eject-seconds", live.ejectSeconds);
    return {};
  }
} // namespace scfa::headless
