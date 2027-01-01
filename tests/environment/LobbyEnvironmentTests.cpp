// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The lobby's weather and time of day (src/moho/render/environment/LobbyEnvironment.h): what the options' keys mean,
// that unknown ones leave a player's own look, and that changing weather changes.

#include <set>

#include <gtest/gtest.h>

#include "moho/render/environment/LobbyEnvironment.h"

namespace
{
  using namespace moho::environment;

  LobbyLook Read(
    const std::string_view weather,
    const std::string_view minutes = "5",
    const std::string_view time = "own",
    const std::string_view day = "30",
    const std::string_view seed = ""
  )
  {
    return ReadLobbyLook({weather, minutes, time, day, seed});
  }

  TEST(
    LobbyEnvironment,
    NothingSetLeavesEachPlayersOwn
  )
  {
    for (const std::string_view key : {"", "own", "OWN", "hail", "3"}) {
      const LobbyLook look = ReadLobbyLook({key, key, key, key, key});
      EXPECT_EQ(look.weather, LobbyWeather::Own) << key;
      EXPECT_EQ(look.time, LobbyTime::Own) << key;
    }
  }

  TEST(
    LobbyEnvironment,
    EveryKeyOfTheLobbyIsRead
  )
  {
    EXPECT_EQ(Read("clear").weather, LobbyWeather::Fixed);
    EXPECT_EQ(Read("clear").kind, Weather::Clear);
    EXPECT_EQ(Read("rain").kind, Weather::Rain);
    EXPECT_EQ(Read("snow").kind, Weather::Snow);
    EXPECT_EQ(Read("storm").kind, Weather::Storm);
    EXPECT_EQ(Read("changing").turns, Turns::RainAndStorm);
    EXPECT_EQ(Read("changing_rain").turns, Turns::Rain);
    EXPECT_EQ(Read("changing_storm").turns, Turns::Storm);
    EXPECT_EQ(Read("changing_snow").turns, Turns::Snow);
    EXPECT_EQ(Read("changing_all").turns, Turns::All);
    EXPECT_EQ(Read("changing_all").weather, LobbyWeather::Changing);
    EXPECT_EQ(Read("map").weather, LobbyWeather::Map);
    EXPECT_EQ(Read("changing", "15").weatherMinutes, 15.0f);

    EXPECT_EQ(Read("own", "5", "night").time, LobbyTime::Held);
    EXPECT_EQ(Read("own", "5", "night").hour, 0.0f);
    EXPECT_EQ(Read("own", "5", "noon").hour, 12.0f);
    EXPECT_EQ(Read("own", "5", "cycle", "20").time, LobbyTime::Cycle);
    EXPECT_EQ(Read("own", "5", "cycle", "20").dayMinutes, 20.0f);
    EXPECT_EQ(Read("own", "5", "map").time, LobbyTime::Map);
  }

  TEST(
    LobbyEnvironment,
    MorningAndEveningHaveALowSunOverTheHorizon
  )
  {
    const Spec day;
    const Light map{{0.3f, 0.8f, 0.5f}, {1.0f, 1.0f, 1.0f}, {0.2f, 0.2f, 0.2f}, {0.1f, 0.1f, 0.1f}};
    for (const std::string_view key : {"morning", "evening"}) {
      const Sky sky = SkyAt(day, map, Read("own", "5", key).hour);
      EXPECT_EQ(sky.moon, 0.0f) << key;
      EXPECT_GT(sky.sunHeight, 0.05f) << key;
      EXPECT_LT(sky.sunHeight, 0.6f) << key;
    }
    EXPECT_EQ(SkyAt(day, map, Read("own", "5", "night").hour).moon, 1.0f);
  }

  TEST(
    LobbyEnvironment,
    WrongNumbersGiveTheDefaults
  )
  {
    for (const std::string_view text : {"", "0", "-5", "abc", "7 ", "1e9", "99999999999999"}) {
      EXPECT_EQ(Read("changing", text).weatherMinutes, 5.0f) << text;
      EXPECT_EQ(Read("own", "5", "cycle", text).dayMinutes, 30.0f) << text;
      EXPECT_EQ(Read("changing", "5", "own", "30", text).seed, 0U) << text;
    }
    EXPECT_EQ(Read("changing", "5", "own", "30", "123456").seed, 123456U);
  }

  TEST(
    LobbyEnvironment,
    ChangingWeatherStartsClearAndChangesWithEverySpell
  )
  {
    for (const Turns turns : {Turns::RainAndStorm, Turns::Rain, Turns::Storm, Turns::Snow, Turns::All}) {
      std::set<Weather> kinds;
      Weather last = TurnsAt(9U, turns, 5.0f, 0.0).kind;
      EXPECT_EQ(last, Weather::Clear);
      EXPECT_EQ(TurnsAt(9U, turns, 5.0f, 299.9).kind, Weather::Clear);
      for (int spell = 1; spell < 200; ++spell) {
        const WeatherNow now = TurnsAt(9U, turns, 5.0f, 300.0 * spell + 1.0);
        EXPECT_NE(now.kind, last) << spell;
        EXPECT_EQ(TurnsAt(9U, turns, 5.0f, 300.0 * spell + 298.0).kind, now.kind);
        EXPECT_GE(now.amount, 0.1f);
        EXPECT_LE(now.amount, 3.0f);
        kinds.insert(now.kind);
        last = now.kind;
      }
      EXPECT_EQ(kinds.size(), turns == Turns::RainAndStorm ? 3U : turns == Turns::All ? 4U : 2U);
      EXPECT_EQ(kinds.count(Weather::Clear), 1U);
      EXPECT_EQ(kinds.count(Weather::Snow), turns == Turns::Snow || turns == Turns::All ? 1U : 0U);
      EXPECT_EQ(kinds.count(Weather::Rain), turns == Turns::Storm || turns == Turns::Snow ? 0U : 1U);
      EXPECT_EQ(kinds.count(Weather::Storm), turns == Turns::Rain || turns == Turns::Snow ? 0U : 1U);
    }
  }

  TEST(
    LobbyEnvironment,
    AnotherGameHasAnotherOrder
  )
  {
    int same = 0;
    for (int spell = 1; spell <= 60; ++spell) {
      const double at = 120.0 * spell + 1.0;
      same += TurnsAt(1U, Turns::All, 2.0f, at).kind == TurnsAt(2U, Turns::All, 2.0f, at).kind ? 1 : 0;
      EXPECT_EQ(TurnsAt(1U, Turns::All, 2.0f, at).kind, TurnsAt(1U, Turns::All, 2.0f, at).kind);
    }
    EXPECT_LT(same, 45);
    EXPECT_NO_FATAL_FAILURE((void)TurnsAt(1U, Turns::All, 2.0f, 1.0e12));
    EXPECT_EQ(TurnsAt(1U, Turns::All, 2.0f, -50.0).kind, Weather::Clear);
  }
} // namespace
