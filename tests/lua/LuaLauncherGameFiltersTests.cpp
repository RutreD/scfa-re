// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The filters of the launcher's Custom games (data/scfa/modules/lua/ui/launcher/gamefilters.lua): which games each lets
// through, the ones the row under the toolbar names, and what stays after Clear all. And the figures the cards work out
// from FAF's ratings (gamecards.lua): the words for a rating range, and two teams' chance to win.

#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaLauncherGameFilters : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LoadLauncherLang();
      Run(R"LUA(
        function LOG() end
        function GetSystemTimeSeconds() return 0 end
        profile, facts = {}, {}
        prefs = { GetFromCurrentProfile = function(key) return profile[key] end,
          SetToCurrentProfile = function(key, value) profile[key] = value end }
        theme = { Colors = {}, Scale = function(n) return n end }
        maps = { small = { size = { 256, 256 } }, big = { size = { 1024, 1024 } },
          odd = { size = { 768, 768 } } }
        widgets = { LocalScenario = function(map) return maps[map] or false end, MapTitle = function(map) return map end,
          PlayerFacts = function(login) return facts[login] or {} end }
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/scfa/modules/lua/ui/launcher/theme.lua' then return theme end
          if path == '/scfa/modules/lua/ui/launcher/widgets.lua' then return widgets end
          if path == '/scfa/modules/lua/ui/launcher/gamecards.lua' then return gamecards end
          if path == '/lua/user/prefs.lua' then return prefs end
          return {}
        end
      )LUA");
      LoadModule("gamecards", std::string(SCFA_LAUNCHER_LUA_DIR) + "/gamecards.lua");
      LoadModule("gamefilters", std::string(SCFA_LAUNCHER_LUA_DIR) + "/gamefilters.lua");
      Run(R"LUA(
        changes, displayOnly = 0, nil
        filters = gamefilters.State(function(only) changes, displayOnly = changes + 1, only end)
        me = { login = 'Me', ratings = { global = { rating = 1200 }, ladder_1v1 = { rating = 300 } } }
        -- An open FAF game of 2 of 8 players on a map this computer has, with `with` changed.
        function Game(with)
          local game = { source = 'faf', state = 'open', visibility = 'public', featuredMod = 'faf', map = 'small',
            players = 2, maxPlayers = 8, simMods = 0, password = false,
            teams = { { team = '2', players = { { login = 'Ann' } } }, { team = '3', players = { { login = 'Bob' } } } } }
          for key, value in with or {} do game[key] = value end
          return game
        end
        function Passes(with) return gamefilters.Passes(Game(with), filters, me) end
        function Names()
          local names = {}
          for _, entry in gamefilters.Active(filters) do table.insert(names, entry[1]) end
          return table.concat(names, '|')
        end
      )LUA");
    }
  };

  TEST_F(
    LuaLauncherGameFilters,
    WithoutFiltersEveryOpenGameShows
  )
  {
    Run(R"LUA(
      assert(Passes() and Passes({ password = true }) and Passes({ simMods = 3 }) and Passes({ players = 8 }))
      assert(Passes({ map = 'unknown' }) and Passes({ source = 'server', featuredMod = '' }))
      assert(not Passes({ state = 'playing' }))
      assert(Passes({ state = 'playing', seated = true }), 'the game the player is in went missing')
      filters:Set('showStarted', true)
      assert(Passes({ state = 'playing' }))
      -- Showing more hides nothing, so the row names no filter.
      assert(Names() == '', Names())
      assert(filters.showMapIcons == true and filters.highlightFriends == false)
    )LUA");
  }

  TEST_F(
    LuaLauncherGameFilters,
    EachFilterHidesWhatItSays
  )
  {
    Run(R"LUA(
      -- What passes and what doesn't with one filter on, which goes off again after.
      local function Check(name, on, off, passes, hidden)
        on()
        assert(Names() == name, Names())
        for i, with in passes do assert(Passes(with), name .. ' hid game ' .. i) end
        for i, with in hidden do assert(not Passes(with), name .. ' let game ' .. i .. ' through') end
        off()
        assert(Names() == '')
      end
      local function Tick(key)
        return function() filters:Set(key, true) end, function() filters:Set(key, false) end
      end
      local function Choice(group, key)
        local function Flip() filters:Toggle(group, key) end
        return Flip, Flip
      end
      local function Rating(key)
        return function() filters:Set('rating', key) end, function() filters:Set('rating', 'any') end
      end
      local function With(name, on, off) return function(passes, hidden) Check(name, on, off, passes, hidden) end end
      local friends = { { team = '-1', players = { { login = 'Cid', friend = true } } } }
      local foes = { { team = '2', players = { { login = 'Eve', foe = true } } } }

      With('Hide private', Tick('hidePrivate'))({ {} }, { { password = true }, { visibility = 'friends' } })
      With('Hide full', Tick('hideFull'))({ {}, { players = 8, seated = true }, { maxPlayers = 0 } }, { { players = 8 } })
      With('Hide sim mods', Tick('hideModded'))({ {} }, { { simMods = 1 } })
      With('Only with friends', Tick('onlyFriends'))({ { teams = friends } }, { {}, { teams = foes } })
      With('Hide games with foes', Tick('hideFoes'))({ {}, { teams = friends } }, { { teams = foes } })
      -- 1200 globally, 300 on the ladder: the rating of the game's own kind counts.
      With('My rating fits', Tick('fits'))(
        { {}, { ratingMin = 1200, ratingMax = 1200 }, { ratingMax = 500, ratingType = 'ladder_1v1' } },
        { { ratingMin = 1201 }, { ratingMax = 1199 }, { ratingMin = 500, ratingType = 'ladder_1v1' } })
      -- A game's range and the chosen one have to meet.
      With('Rating Under 1000', Rating('low'))({ {}, { ratingMin = 800, ratingMax = 1500 } }, { { ratingMin = 1100 } })
      With('Rating 1000 - 1500', Rating('mid'))({ { ratingMin = 1400 } }, { { ratingMax = 900 }, { ratingMin = 1600 } })
      With('Rating 1500+', Rating('high'))({ {}, { ratingMin = 1000 } }, { { ratingMax = 1400 } })
      With('8 seats', Choice('seats', '8'))({ {}, { maxPlayers = 7 } }, { { maxPlayers = 6 }, { maxPlayers = 12 },
        { featuredMod = 'coop' } })
      With('10+ seats', Choice('seats', '10'))({ { maxPlayers = 12 } }, { {} })
      With('Co-op', Choice('seats', 'coop'))({ { featuredMod = 'coop' } }, { {} })
      -- A map that isn't here has no known size.
      With('5 km', Choice('sizes', '5'))({ {} }, { { map = 'big' }, { map = 'unknown' } })
      -- A 15 km map is nearer to 20 km than to 10.
      With('20 km', Choice('sizes', '20'))({ { map = 'big' }, { map = 'odd' } }, { {} })
      With('FAF', Choice('mods', 'faf'))({ {}, { source = 'server', featuredMod = '' } }, { { featuredMod = 'nomads' } })
      With('Other', Choice('mods', 'other'))({ { featuredMod = 'murderparty' } }, { {}, { featuredMod = 'nomads' } })
    )LUA");
  }

  TEST_F(
    LuaLauncherGameFilters,
    ChoicesOfOneGroupAddUpAndTheKindIsAChoiceOfItsOwn
  )
  {
    Run(R"LUA(
      filters:Toggle('sizes', '5')
      assert(not Passes({ map = 'big' }))
      filters:Toggle('sizes', '20')
      assert(Passes() and Passes({ map = 'big' }) and Names() == '5 km|20 km', Names())
      filters:Set('kind', 'server')
      assert(not Passes() and Passes({ source = 'server', featuredMod = '' }))
      assert(Names() == '5 km|20 km', 'the toolbar shows the kind already')
      filters:Set('kind', 'p2p')
      assert(Passes() and not Passes({ source = 'server', featuredMod = '' }))
    )LUA");
  }

  TEST_F(
    LuaLauncherGameFilters,
    TheProfileKeepsThemAndClearAllLeavesHowTheListLooks
  )
  {
    Run(R"LUA(
      filters:Set('showMapIcons', false)
      assert(displayOnly == true)
      filters:Set('highlightFriends', true)
      filters:Set('showStarted', true)
      filters:Set('hideFull', true)
      assert(displayOnly == false)
      filters:Set('rating', 'mid')
      filters:Set('kind', 'server')
      filters:Toggle('mods', 'nomads')
      filters:Toggle('seats', '4')
      local names = Names()
      assert(names == 'Rating 1000 - 1500|4 seats|Nomads|Hide full', names)

      -- The next start of the launcher.
      filters = gamefilters.State(function() changes = changes + 1 end)
      assert(Names() == names and filters.kind == 'server' and filters.showMapIcons == false)
      -- A chip's cross takes off its own filter only.
      gamefilters.Active(filters)[2][2]()
      assert(Names() == 'Rating 1000 - 1500|Nomads|Hide full', Names())

      gamefilters.Clear(filters)
      assert(Names() == '' and filters.kind == 'all')
      assert(filters.showMapIcons == false and filters.highlightFriends and filters.showStarted)
      filters = gamefilters.State(function() end)
      assert(Names() == '' and filters.kind == 'all' and filters.showMapIcons == false)
    )LUA");
  }

  TEST_F(
    LuaLauncherGameFilters,
    AGameSaysWhereItRunsAndAPlayersGameIsNotTakenForAServer
  )
  {
    Run(R"LUA(
      local function Check(with, place, named)
        with.source = with.source or 'server'
        assert(gamecards.Place(with) == place, gamecards.Place(with))
        assert(gamecards.OnNamedServer(with) == named)
      end
      Check({ host = 'ru-1', region = 'Moscow' }, 'ru-1', true)
      Check({ host = 'Ann', byPlayer = true, region = 'Frankfurt' }, 'Frankfurt', false)
      Check({ host = 'Ann', byPlayer = true, region = '' }, 'SERVER', false)
      Check({ host = 'Ann', source = 'faf' }, 'P2P', false)
    )LUA");
  }

  TEST_F(
    LuaLauncherGameFilters,
    ARangeReadsAsWordsAndTwoTeamsHaveAChanceToWin
  )
  {
    Run(R"LUA(
      assert(gamecards.RangeText({}) == 'Any rating')
      assert(gamecards.RangeText({ ratingMin = 1000 }) == '1000+')
      assert(gamecards.RangeText({ ratingMax = 800 }) == 'Under 800')
      assert(gamecards.RangeText({ ratingMin = 1000, ratingMax = 1500 }) == '1000 - 1500')

      local function Team(...) local team = { players = {} }
        for _, login in ipairs(arg) do table.insert(team.players, { login = login }) end
        return team
      end
      local function Near(got, want) assert(math.abs(got - want) < 0.001, got .. ' is not ' .. want) end
      facts.Ann = { ratings = { global = { mean = 1500, deviation = 75 } } }
      facts.Bob = { ratings = { global = { mean = 1300, deviation = 90 } } }
      facts.Cid = { ratings = { ladder_1v1 = { mean = 1300, deviation = 90 } } }
      local chance, quality = gamecards.Balance(Team('Ann'), Team('Bob'), 'global')
      Near(chance, 0.704357)
      Near(quality, 82.1797)
      -- From the other side the chances add up, and the quality is the same.
      local other, same = gamecards.Balance(Team('Bob'), Team('Ann'), '')
      Near(chance + other, 1)
      Near(same, quality)
      Near((gamecards.Balance(Team('Ann', 'Bob'), Team('Bob', 'Ann'), 'global')), 0.5)
      -- No figures without everyone's rating of the game's kind.
      assert(gamecards.Balance(Team('Ann'), Team('Cid'), 'global') == nil)
      assert(gamecards.Balance(Team('Ann'), Team('Nobody'), 'global') == nil)

      -- Only of two teams with every seated player in one of them; watchers don't count.
      local function Numbered(number, ...) local team = Team(unpack(arg)) team.team = number return team end
      local one, two = Numbered('2', 'Ann'), Numbered('3', 'Bob')
      local first, second = gamecards.TwoTeams({ one, two, Numbered('4'), Numbered('-1', 'Cid') })
      assert(first == one and second == two)
      assert(gamecards.TwoTeams({ one, two, Numbered('4', 'Cid') }) == nil)
      assert(gamecards.TwoTeams({ Numbered('1', 'Cid'), one, two }) == nil)
      assert(gamecards.TwoTeams({ one }) == nil)
    )LUA");
  }
} // namespace
