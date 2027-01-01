// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/environment/LobbyEnvironment.h"

#include <algorithm>
#include <charconv>

namespace moho::environment
{
  namespace
  {
    /**
     * A whole number from `low` to `high`, or `otherwise` for text that is none.
     */
    [[nodiscard]] std::uint32_t WholeNumber(
      const std::string_view text,
      const std::uint32_t low,
      const std::uint32_t high,
      const std::uint32_t otherwise
    ) noexcept
    {
      std::uint32_t value = 0U;
      const char* const end = text.data() + text.size();
      const auto [at, problem] = std::from_chars(text.data(), end, value);
      return problem == std::errc{} && at == end && value >= low && value <= high ? value : otherwise;
    }

    /**
     * 0 to 1 from a number, the same on every system.
     */
    [[nodiscard]] float Share(
      std::uint32_t v
    ) noexcept
    {
      v ^= v >> 16U;
      v *= 0x7feb352dU;
      v ^= v >> 15U;
      v *= 0x846ca68bU;
      v ^= v >> 16U;
      return static_cast<float>(v >> 8U) / 16777216.0f;
    }
  } // namespace

  LobbyLook ReadLobbyLook(
    const LobbyOptions& options
  ) noexcept
  {
    LobbyLook look;
    struct FixedKind
    {
      std::string_view key;
      Weather kind;
    };
    constexpr FixedKind kFixed[] = {
      {"clear", Weather::Clear}, {"rain", Weather::Rain}, {"snow", Weather::Snow}, {"storm", Weather::Storm}
    };
    struct TurnsKind
    {
      std::string_view key;
      Turns turns;
    };
    constexpr TurnsKind kTurns[] = {
      {"changing_rain", Turns::Rain},
      {"changing_storm", Turns::Storm},
      {"changing_snow", Turns::Snow},
      {"changing", Turns::RainAndStorm},
      {"changing_all", Turns::All}
    };
    for (const FixedKind& fixed : kFixed) {
      if (options.weather == fixed.key) {
        look.weather = LobbyWeather::Fixed;
        look.kind = fixed.kind;
      }
    }
    for (const TurnsKind& turns : kTurns) {
      if (options.weather == turns.key) {
        look.weather = LobbyWeather::Changing;
        look.turns = turns.turns;
      }
    }
    if (options.weather == "map") {
      look.weather = LobbyWeather::Map;
    }
    look.weatherMinutes = static_cast<float>(WholeNumber(options.weatherMinutes, 1U, 240U, 5U));

    // The hours fit a day whose sun is up from 4:12 to 19:48 (Spec::dayShare's default).
    struct HeldHour
    {
      std::string_view key;
      float hour;
    };
    constexpr HeldHour kHeld[] = {{"morning", 6.6f}, {"noon", 12.0f}, {"evening", 18.4f}, {"night", 0.0f}};
    for (const HeldHour& held : kHeld) {
      if (options.time == held.key) {
        look.time = LobbyTime::Held;
        look.hour = held.hour;
      }
    }
    if (options.time == "cycle") {
      look.time = LobbyTime::Cycle;
      look.hour = 8.0f;
    } else if (options.time == "map") {
      look.time = LobbyTime::Map;
    }
    look.dayMinutes = static_cast<float>(WholeNumber(options.dayMinutes, 2U, 1440U, 30U));
    look.seed = WholeNumber(options.seed, 1U, 0xffffffffU, 0U);
    return look;
  }

  WeatherNow TurnsAt(
    const std::uint32_t seed,
    const Turns turns,
    const float minutes,
    const double gameSeconds
  ) noexcept
  {
    constexpr Weather kAll[] = {Weather::Clear, Weather::Rain, Weather::Storm, Weather::Snow};
    constexpr Weather kRain[] = {Weather::Clear, Weather::Rain};
    constexpr Weather kStorm[] = {Weather::Clear, Weather::Storm};
    constexpr Weather kSnow[] = {Weather::Clear, Weather::Snow};
    const Weather* kinds = kAll; // its first three are rain and storms
    std::uint32_t count = turns == Turns::RainAndStorm ? 3U : 4U;
    if (turns == Turns::Rain || turns == Turns::Storm || turns == Turns::Snow) {
      kinds = turns == Turns::Rain ? kRain : turns == Turns::Storm ? kStorm : kSnow;
      count = 2U;
    }

    const double spell = std::clamp(static_cast<double>(minutes), 1.0, 240.0) * 60.0;
    // A replay left running for days stops changing after this many spells, so the walk below stays short.
    const auto number = static_cast<std::uint32_t>(std::clamp(gameSeconds / spell, 0.0, 4096.0));
    std::uint32_t kind = 0U;
    for (std::uint32_t k = 1U; k <= number; ++k) {
      // one of the others: a step of 1 to count - 1 round the list
      const float pick = Share(seed ^ (k * 0x9e3779b9U));
      kind = (kind + 1U + static_cast<std::uint32_t>(pick * static_cast<float>(count - 1U) * 0.999999f)) % count;
    }
    WeatherNow now;
    now.kind = kinds[kind];
    now.amount = now.kind == Weather::Clear ? 1.0f : 0.6f + 0.7f * Share(seed + number * 0x85ebca6bU);
    return now;
  }
} // namespace moho::environment
