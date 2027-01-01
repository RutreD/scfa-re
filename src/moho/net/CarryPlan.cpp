// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CarryPlan.h"

#include <algorithm>
#include <cstring>

// Added in our engine implementation: see CarryPlan.h.

namespace moho
{
  namespace
  {
    constexpr std::size_t kMaxPlayers = 64;
    constexpr std::size_t kMaxTokenBytes = 128;

    template <class T>
    void Put(
      std::vector<char>& out,
      const T value
    )
    {
      const char* const bytes = reinterpret_cast<const char*>(&value);
      out.insert(out.end(), bytes, bytes + sizeof(T));
    }

    void PutText(
      std::vector<char>& out,
      const std::string& text
    )
    {
      const std::size_t size = std::min(text.size(), kMaxTokenBytes);
      Put(out, static_cast<std::uint8_t>(size));
      out.insert(out.end(), text.begin(), text.begin() + static_cast<std::ptrdiff_t>(size));
    }

    /**
     * Reads from a payload; `ok` stays false once a read went past its end.
     */
    struct SReader
    {
      const char* at;
      std::size_t left;
      bool ok = true;

      template <class T>
      [[nodiscard]] T Take()
      {
        T value{};
        if (!ok || left < sizeof(T)) {
          ok = false;
          return value;
        }
        std::memcpy(&value, at, sizeof(T));
        at += sizeof(T);
        left -= sizeof(T);
        return value;
      }

      [[nodiscard]] std::string TakeText()
      {
        const std::size_t size = Take<std::uint8_t>();
        if (!ok || left < size) {
          ok = false;
          return {};
        }
        std::string text(at, size);
        at += size;
        left -= size;
        return text;
      }
    };

    [[nodiscard]] SCarryPlan PlainPlan(
      const std::uint32_t id,
      const ECarryReason reason
    )
    {
      SCarryPlan plan;
      plan.id = id;
      plan.reason = reason;
      return plan;
    }
  } // namespace

  bool SCarryPlan::Simulates(
    const std::int32_t uid
  ) const noexcept
  {
    return std::ranges::any_of(simulating, [uid](const SCarryPlanHost& host) {
      return host.uid == uid;
    });
  }

  std::int32_t SCarryPlan::HostOf(
    const std::int32_t uid
  ) const noexcept
  {
    if (Simulates(uid)) {
      return uid;
    }
    for (const SCarryAssignment& entry : carried) {
      if (entry.uid == uid) {
        return entry.hostUid;
      }
    }
    return 0;
  }

  std::int32_t SCarryPlan::SecondHostOf(
    const std::int32_t uid
  ) const noexcept
  {
    const std::int32_t host = HostOf(uid);
    if (host == 0) {
      return 0;
    }
    // The next simulating player after its host, in the plan's order, so the carried players of one host spread.
    for (std::size_t index = 0; index < simulating.size(); ++index) {
      if (simulating[index].uid == host && simulating.size() > 1u) {
        return simulating[(index + 1u) % simulating.size()].uid;
      }
    }
    return 0;
  }

  std::uint16_t SCarryPlan::PortOf(
    const std::int32_t uid
  ) const noexcept
  {
    for (const SCarryPlanHost& host : simulating) {
      if (host.uid == uid) {
        return host.port;
      }
    }
    return 0;
  }

  /**
   * The plan with somebody carried, or the plain one with the reason why nobody is.
   */
  [[nodiscard]] static SCarryPlan PlanCarried(
    const std::span<const SCarryLobbyPlayer> players,
    const SCarryRules& rules,
    const std::uint32_t id,
    std::string (*const makeToken)()
  )
  {
    // A carried PC joins its host at the address of their lobby link, and a relay's link has the relay's: such a
    // lobby's game travels over the lobby's links, or is a plain one.
    const bool relayed = std::ranges::any_of(players, [](const SCarryLobbyPlayer& player) {
      return player.announced && player.offer.relayed;
    });
    // Only when every player's game can: one that can't would join at an address, which a relay doesn't give it.
    const bool everyoneOverLinks = std::ranges::all_of(players, [](const SCarryLobbyPlayer& player) {
      return player.announced && player.offer.overLinks;
    });
    if (rules.enabled && relayed && (rules.tunnel == 0 || !everyoneOverLinks)) {
      return PlainPlan(id, ECarryReason::LinksRelayed);
    }
    std::vector<SCarryPlayer> asked;
    asked.reserve(players.size());
    for (const SCarryLobbyPlayer& player : players) {
      SCarryPlayer entry;
      entry.uid = player.uid;
      entry.hasMode = player.announced;
      // A PC that can't simulate is the slowest there is for the choice: it is carried or nobody is.
      entry.simSpeedPermille = player.offer.canSimulate ? player.offer.simSpeedPermille : 1u;
      entry.uploadKbps = player.offer.uploadKbps;
      asked.push_back(entry);
    }
    const SCarryChoice choice = ChooseCarryPlan(asked, rules);
    if (choice.Plain()) {
      return PlainPlan(id, choice.reason);
    }
    SCarryPlan plan;
    plan.id = id;
    plan.reason = choice.reason;
    for (const std::int32_t uid : choice.simulating) {
      const auto player = std::ranges::find(players, uid, &SCarryLobbyPlayer::uid);
      if (player == players.end() || !player->offer.canSimulate || player->offer.port == 0u) {
        return PlainPlan(id, ECarryReason::TooFewCanSimulate);
      }
      plan.simulating.push_back({uid, player->offer.port});
    }
    plan.carried = choice.carried;
    for (const SCarryLobbyPlayer& player : players) {
      plan.tokens[player.uid] = makeToken();
    }
    plan.tunnel = everyoneOverLinks && (rules.tunnel == 2 || (rules.tunnel == 1 && relayed));
    return plan;
  }

  /**
   * Whether a game that carries nobody travels over the lobby's links. Alone there is nobody to link to.
   */
  [[nodiscard]] static bool ProgramsOverLinks(
    const std::span<const SCarryLobbyPlayer> players,
    const SCarryRules& rules
  )
  {
    return players.size() > 1u &&
      (rules.tunnel == 2 || std::ranges::any_of(players, [](const SCarryLobbyPlayer& player) {
      return player.offer.relayed;
    }));
  }

  std::vector<std::int32_t> WithoutOwnProgram(
    const std::span<const SCarryLobbyPlayer> players,
    const SCarryRules& rules
  )
  {
    // The lobby's links end with the window. A game over them outlives it only by links of the programs' own.
    const bool overLinks = ProgramsOverLinks(players, rules);
    std::vector<std::int32_t> without;
    for (const SCarryLobbyPlayer& player : players) {
      const SCarryOffer& offer = player.offer;
      const bool can = player.announced && offer.ownPrograms && offer.canSimulate && offer.port != 0u &&
        (!overLinks || (rules.tunnel != 0 && offer.overLinks && offer.programLinks));
      if (!can) {
        without.push_back(player.uid);
      }
    }
    return without;
  }

  SCarryPlan MakeCarryPlan(
    const std::span<const SCarryLobbyPlayer> players,
    const SCarryRules& rules,
    const std::uint32_t id,
    std::string (*const makeToken)()
  )
  {
    SCarryPlan plan = PlanCarried(players, rules, id, makeToken);
    if (plan.Active() || !rules.ownPrograms || !WithoutOwnProgram(players, rules).empty()) {
      return plan;
    }
    plan.reason = ECarryReason::OwnPrograms;
    plan.tunnel = ProgramsOverLinks(players, rules);
    for (const SCarryLobbyPlayer& player : players) {
      plan.simulating.push_back({player.uid, player.offer.port});
      plan.tokens[player.uid] = makeToken();
    }
    return plan;
  }

  /**
   * The bits of an offer's last byte.
   */
  constexpr std::uint8_t kOfferCanSimulate = 1u;
  constexpr std::uint8_t kOfferRelayed = 2u;
  constexpr std::uint8_t kOfferOverLinks = 4u;
  constexpr std::uint8_t kOfferOwnPrograms = 8u;
  constexpr std::uint8_t kOfferProgramLinks = 16u;

  std::vector<char> WriteCarryOffer(
    const SCarryOffer& offer
  )
  {
    std::vector<char> out;
    Put(out, offer.simSpeedPermille);
    Put(out, offer.uploadKbps);
    Put(out, offer.port);
    Put(
      out,
      static_cast<std::uint8_t>(
        (offer.canSimulate ? kOfferCanSimulate : 0u) | (offer.relayed ? kOfferRelayed : 0u) |
        (offer.overLinks ? kOfferOverLinks : 0u) | (offer.ownPrograms ? kOfferOwnPrograms : 0u) |
        (offer.programLinks ? kOfferProgramLinks : 0u)
      )
    );
    return out;
  }

  bool ReadCarryOffer(
    const char* const payload,
    const std::size_t size,
    SCarryOffer& out
  )
  {
    SReader reader{payload, size};
    SCarryOffer offer;
    offer.simSpeedPermille = reader.Take<std::uint32_t>();
    offer.uploadKbps = reader.Take<std::uint32_t>();
    offer.port = reader.Take<std::uint16_t>();
    const std::uint8_t flags = reader.Take<std::uint8_t>();
    offer.canSimulate = (flags & kOfferCanSimulate) != 0u;
    offer.relayed = (flags & kOfferRelayed) != 0u;
    offer.overLinks = (flags & kOfferOverLinks) != 0u;
    offer.ownPrograms = (flags & kOfferOwnPrograms) != 0u;
    offer.programLinks = (flags & kOfferProgramLinks) != 0u;
    if (!reader.ok) {
      return false;
    }
    out = offer;
    return true;
  }

  std::vector<char> WriteCarryPlan(
    const SCarryPlan& plan,
    const std::int32_t forUid
  )
  {
    std::vector<char> out;
    Put(out, plan.id);
    Put(out, static_cast<std::uint8_t>(plan.reason));
    Put(out, static_cast<std::uint8_t>(std::min(plan.simulating.size(), kMaxPlayers)));
    for (std::size_t index = 0; index < plan.simulating.size() && index < kMaxPlayers; ++index) {
      Put(out, plan.simulating[index].uid);
      Put(out, plan.simulating[index].port);
    }
    Put(out, static_cast<std::uint8_t>(std::min(plan.carried.size(), kMaxPlayers)));
    for (std::size_t index = 0; index < plan.carried.size() && index < kMaxPlayers; ++index) {
      Put(out, plan.carried[index].uid);
      Put(out, plan.carried[index].hostUid);
    }
    const bool all = plan.Simulates(forUid);
    std::vector<std::pair<std::int32_t, const std::string*>> tokens;
    for (const auto& [uid, token] : plan.tokens) {
      if ((all || uid == forUid) && tokens.size() < kMaxPlayers) {
        tokens.emplace_back(uid, &token);
      }
    }
    Put(out, static_cast<std::uint8_t>(tokens.size()));
    for (const auto& [uid, token] : tokens) {
      Put(out, uid);
      PutText(out, *token);
    }
    Put(out, static_cast<std::uint8_t>(plan.tunnel ? 1u : 0u));
    return out;
  }

  bool ReadCarryPlan(
    const char* const payload,
    const std::size_t size,
    SCarryPlan& out
  )
  {
    SReader reader{payload, size};
    SCarryPlan plan;
    plan.id = reader.Take<std::uint32_t>();
    const std::uint8_t reason = reader.Take<std::uint8_t>();
    if (reason > static_cast<std::uint8_t>(ECarryReason::OwnPrograms)) {
      return false;
    }
    plan.reason = static_cast<ECarryReason>(reason);
    const std::size_t simulating = reader.Take<std::uint8_t>();
    for (std::size_t index = 0; reader.ok && index < simulating; ++index) {
      SCarryPlanHost host;
      host.uid = reader.Take<std::int32_t>();
      host.port = reader.Take<std::uint16_t>();
      plan.simulating.push_back(host);
    }
    const std::size_t carried = reader.Take<std::uint8_t>();
    for (std::size_t index = 0; reader.ok && index < carried; ++index) {
      SCarryAssignment entry;
      entry.uid = reader.Take<std::int32_t>();
      entry.hostUid = reader.Take<std::int32_t>();
      plan.carried.push_back(entry);
    }
    const std::size_t tokens = reader.Take<std::uint8_t>();
    for (std::size_t index = 0; reader.ok && index < tokens; ++index) {
      const std::int32_t uid = reader.Take<std::int32_t>();
      plan.tokens[uid] = reader.TakeText();
    }
    if (!reader.ok) {
      return false;
    }
    // The plan's flags. A host whose game knows none ends its plan before them: no flag is set then.
    if (reader.left > 0u) {
      plan.tunnel = (reader.Take<std::uint8_t>() & 1u) != 0u;
    }
    // A plan with programs names at least two simulating players with ports (a host alone tells nobody), carries
    // somebody or says that it doesn't, and has a simulating host for each carried player.
    if (plan.Active() || plan.Carries()) {
      if (plan.Carries() == (plan.reason == ECarryReason::OwnPrograms)) {
        return false;
      }
      if (plan.simulating.size() < 2u) {
        return false;
      }
      for (const SCarryPlanHost& host : plan.simulating) {
        if (host.uid <= 0 || host.port == 0u) {
          return false;
        }
      }
      for (const SCarryAssignment& entry : plan.carried) {
        if (entry.uid <= 0 || !plan.Simulates(entry.hostUid) || plan.Simulates(entry.uid)) {
          return false;
        }
      }
    }
    out = std::move(plan);
    return true;
  }

  std::string CarryPlanText(
    const SCarryPlan& plan,
    std::string (*const nameOf)(std::int32_t uid, void* context),
    void* const context
  )
  {
    if (!plan.Carries()) {
      return std::string("Every PC simulates this game: ") + CarryReasonText(plan.reason) + ".";
    }
    std::string text = "Simulating:";
    for (std::size_t index = 0; index < plan.simulating.size(); ++index) {
      text += index == 0u ? " " : ", ";
      text += nameOf(plan.simulating[index].uid, context);
    }
    text += ". Carried:";
    for (std::size_t index = 0; index < plan.carried.size(); ++index) {
      text += index == 0u ? " " : ", ";
      text += nameOf(plan.carried[index].uid, context) + " by " + nameOf(plan.carried[index].hostUid, context);
    }
    text += plan.tunnel ? ". The PCs reach each other over the lobby's links." : ".";
    return text;
  }
} // namespace moho
