// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// The weather and the time of day a lobby's host picks for everyone (docs/playing/LOBBY_WEATHER.md): the game options
// ScfaWeather, ScfaWeatherMinutes, ScfaTimeOfDay, ScfaDayMinutes and ScfaWeatherSeed (data/scfa/lua/ui/lobby), which
// every player's game and the replay carry. Plain text in, plain values out, so the tests can run it.

#include <cstdint>
#include <string_view>

#include "moho/render/environment/EnvironmentModel.h"

namespace moho::environment
{
  /**
   * Who says what falls from the sky.
   */
  enum class LobbyWeather : std::uint8_t
  {
    Own = 0,  // each player's own options
    Fixed,    // one kind all game
    Changing, // kinds that take turns
    Map,      // what the map's file and scripts give
  };

  /**
   * What takes turns with a clear sky.
   */
  enum class Turns : std::uint8_t
  {
    RainAndStorm = 0,
    Rain,
    Storm,
    Snow,
    All,
  };

  /**
   * Who says how the sun stands.
   */
  enum class LobbyTime : std::uint8_t
  {
    Own = 0, // each player's own options
    Held,    // one hour all game
    Cycle,   // a day that passes
    Map,     // what the map's file and scripts give
  };

  struct LobbyLook
  {
    LobbyWeather weather = LobbyWeather::Own;
    Weather kind = Weather::Clear;     // for Fixed
    Turns turns = Turns::RainAndStorm; // for Changing
    float weatherMinutes = 5.0f;       // each spell's length, for Changing
    LobbyTime time = LobbyTime::Own;
    float hour = 12.0f;       // for Held, and where a Cycle starts
    float dayMinutes = 30.0f; // a whole day and night, for Cycle
    std::uint32_t seed = 0U;  // drawn for this game by the host's lobby; 0 when it gave none
  };

  /**
   * The options' values as the lobby wrote them; an empty or unknown one leaves its part to each player.
   */
  struct LobbyOptions
  {
    std::string_view weather;
    std::string_view weatherMinutes;
    std::string_view time;
    std::string_view dayMinutes;
    std::string_view seed;
  };

  [[nodiscard]] LobbyLook ReadLobbyLook(const LobbyOptions& options) noexcept;

  /**
   * The weather `gameSeconds` into a game whose weather takes turns, in spells of `minutes`: a clear sky first, then
   * always another kind than the last. The same for every player of `seed`.
   */
  [[nodiscard]] WeatherNow TurnsAt(std::uint32_t seed, Turns turns, float minutes, double gameSeconds) noexcept;
} // namespace moho::environment
