// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #722): the choice of who simulates in a game where the slower PCs are
// carried (issue #717).

#include "moho/net/CarryChoice.h"

#include <algorithm>

namespace moho
{
  namespace
  {
    struct SHost
    {
      std::int32_t uid = 0;
      std::uint32_t speed = 0;
      std::uint32_t room = 0; // carried players its upload still has room for
      std::uint32_t carrying = 0;
    };

    /**
     * A player that announced no speed is taken to be just fast enough, as plain P2P takes everyone to be.
     */
    [[nodiscard]] std::uint32_t SpeedOf(
      const SCarryPlayer& player,
      const SCarryRules& rules
    ) noexcept
    {
      return player.simSpeedPermille != 0u ? player.simSpeedPermille : rules.neededSpeedPermille;
    }

    [[nodiscard]] SCarryChoice Plain(
      const ECarryReason reason
    )
    {
      SCarryChoice choice;
      choice.reason = reason;
      return choice;
    }
  } // namespace

  SCarryChoice ChooseCarryPlan(
    const std::span<const SCarryPlayer> players,
    const SCarryRules& rules
  )
  {
    if (!rules.enabled) {
      return Plain(ECarryReason::ModeOff);
    }
    if (std::ranges::any_of(players, [](const SCarryPlayer& player) {
      return !player.hasMode;
    })) {
      return Plain(ECarryReason::PlayerWithoutMode);
    }
    const std::size_t minSimulating = std::max<std::size_t>(rules.minSimulating, 1u);
    if (players.size() <= minSimulating) {
      return Plain(ECarryReason::TooFewPlayers);
    }

    // Fastest first; the uid settles a tie, so every player's game gets the same order.
    std::vector<SCarryPlayer> order(players.begin(), players.end());
    std::ranges::sort(order, [&rules](const SCarryPlayer& a, const SCarryPlayer& b) {
      const std::uint32_t speedA = SpeedOf(a, rules);
      const std::uint32_t speedB = SpeedOf(b, rules);
      return speedA != speedB ? speedA > speedB : a.uid < b.uid;
    });
    std::size_t fast = 0;
    while (fast < order.size() && SpeedOf(order[fast], rules) >= rules.neededSpeedPermille) {
      ++fast;
    }
    if (fast == order.size()) {
      return Plain(ECarryReason::EveryoneFastEnough);
    }

    // The fast PCs simulate. With too few of them the fastest of the rest do too: the game then runs at their speed,
    // which is still the best this lobby can do.
    const std::size_t simulating = std::max(fast, minSimulating);
    std::vector<SHost> hosts;
    hosts.reserve(simulating);
    for (std::size_t index = 0; index < simulating; ++index) {
      const SCarryPlayer& player = order[index];
      const std::uint64_t upload = player.uploadKbps != 0u ? player.uploadKbps : rules.unmeasuredUploadKbps;
      const std::uint64_t share = upload * std::min<std::uint32_t>(rules.uploadSharePercent, 100u) / 100u;
      SHost host;
      host.uid = player.uid;
      host.speed = SpeedOf(player, rules);
      host.room = rules.kbpsPerCarried != 0u ? static_cast<std::uint32_t>(share / rules.kbpsPerCarried) : 0u;
      hosts.push_back(host);
    }

    SCarryChoice choice;
    choice.reason = ECarryReason::Split;
    std::uint64_t roomOfAll = 0;
    std::uint32_t mostRoom = 0;
    for (const SHost& host : hosts) {
      choice.simulating.push_back(host.uid);
      roomOfAll += host.room;
      mostRoom = std::max(mostRoom, host.room);
    }
    choice.holdsAfterHostLoss = roomOfAll - mostRoom >= order.size() - simulating;
    // Each carried player goes to the host with the most room left; then the one carrying fewest, then the fastest.
    std::vector<std::int32_t> carriedUids;
    for (std::size_t index = simulating; index < order.size(); ++index) {
      carriedUids.push_back(order[index].uid);
    }
    std::ranges::sort(carriedUids);
    for (const std::int32_t uid : carriedUids) {
      SHost* best = nullptr;
      for (SHost& host : hosts) {
        if (host.room == 0u) {
          continue;
        }
        if (best == nullptr || host.room > best->room || (host.room == best->room && host.carrying < best->carrying)) {
          best = &host; // equal room and load: the earlier host is the faster one
        }
      }
      if (best == nullptr) {
        return Plain(ECarryReason::TooLittleUpload);
      }
      --best->room;
      ++best->carrying;
      choice.carried.push_back({uid, best->uid});
    }
    return choice;
  }

  const char* CarryReasonText(
    const ECarryReason reason
  ) noexcept
  {
    switch (reason) {
    case ECarryReason::Split:
      return "the fastest PCs simulate and carry the others";
    case ECarryReason::ModeOff:
      return "the host turned carried players off";
    case ECarryReason::PlayerWithoutMode:
      return "a player's game can't play with carried players";
    case ECarryReason::TooFewPlayers:
      return "too few players for carried players";
    case ECarryReason::EveryoneFastEnough:
      return "every PC is fast enough";
    case ECarryReason::TooLittleUpload:
      return "the fast PCs' upload can't carry the others";
    case ECarryReason::TooFewCanSimulate:
      return "too few PCs can simulate";
    case ECarryReason::LinksRelayed:
      return "a player's game is linked through a relay";
    case ECarryReason::OwnPrograms:
      return "each in a program beside its window";
    }
    return "";
  }
} // namespace moho
