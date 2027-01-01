// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// How long a match waits for a player who fell out of it, and what the others read meanwhile
// (data/scfa/modules/lua/ui/game/waiting.lua).

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaWaiting : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = SCFA_GAME_UI_LUA_DIR "/waiting.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
      Run(R"(
        function Player(stage, away, silent, progress)
          return { connected = true, quiet = stage and stage ~= 'lost' and 0 or 9000, rejoinStage = stage,
            awaySeconds = away, rejoinSilent = silent, rejoinProgress = progress }
        end
        function Said(client, since)
          return StageText(client, since or 0, function(text, ...)
            return arg.n > 0 and string.format(text, unpack(arg)) or text
          end, function(seconds) return seconds .. 's' end)
        end
        options = { DisconnectionDelay02 = '90', ScfaRejoinWait = '120' }
      )");
    }
  };

  /**
   * The link is back, so nobody is quiet any more, and still the match stands: the window has to stay.
   */
  TEST_F(
    LuaWaiting,
    APlayerOnTheWayBackIsStillWaitedFor
  )
  {
    Run(R"(
      for _, stage in { 'transfer', 'loading', 'catchingUp' } do
        assert(IsReturning(Player(stage, 10)) and IsAway(Player(stage, 10)), stage)
      end
      assert(IsAway(Player('lost', 10)) and not IsReturning(Player('lost', 10)))
      assert(not IsAway(Player('back', 10)))
      assert(not IsAway({ connected = true, quiet = 100 }))
      local own = Player('catchingUp', 10)
      own['local'] = true
      assert(not IsAway(own), 'the returning player has a screen of their own')
      local ejected = Player('lost', 10)
      ejected.connected = false
      assert(not IsAway(ejected))
    )");
  }

  TEST_F(
    LuaWaiting,
    TheLobbysWaitCountsAllAbsencesTogether
  )
  {
    Run(R"(
      -- The window has just opened for the second crash: what counts is the player's total.
      local away, unlock, force = Times(Player('lost', 100), options, 0)
      assert(away == 100 and unlock == 90 and force == 120)
      assert(not IsOver(Player('lost', 100), away, force))
      assert(IsOver(Player('lost', 121), 121, 120))
      -- A wait shorter than the delay ends both at once.
      away, unlock, force = Times(Player('lost', 1), { DisconnectionDelay02 = '90', ScfaRejoinWait = '60' }, 0)
      assert(unlock == 60 and force == 60)
      -- A lobby without the option.
      away, unlock, force = Times(Player('lost', 1), { DisconnectionDelay02 = '10' }, 0)
      assert(unlock == 10 and force == 300)
      away, unlock, force = Times(Player('lost', 1), nil, 0)
      assert(unlock == 90 and force == 300)
      -- Off: FAF's rule.
      away, unlock, force = Times(Player('lost', 1), { DisconnectionDelay02 = '90', ScfaRejoinWait = '0' }, 0)
      assert(unlock == 90 and force == 175)
    )");
  }

  TEST_F(
    LuaWaiting,
    AGameThatTakesNobodyBackKeepsFafsRule
  )
  {
    Run(R"(
      local away, unlock, force = Times({ connected = true, quiet = 9000 }, options, 40)
      assert(away == 40 and unlock == 85 and force == 170)
      away, unlock, force = Times({ connected = true, quiet = 9000 }, { DisconnectionDelay02 = '10' }, 40)
      assert(unlock == 5 and force == 85)
    )");
  }

  /**
   * Someone who is nearly back when the time runs out gets one more minute, not another wait.
   */
  TEST_F(
    LuaWaiting,
    TheLastStretchIsShortAndNeedsReports
  )
  {
    Run(R"(
      assert(not IsOver(Player('catchingUp', 150, 1), 150, 120))
      assert(IsOver(Player('catchingUp', 181, 1), 181, 120))
      assert(IsOver(Player('catchingUp', 121, 6), 121, 120), 'stopped reporting')
      assert(not IsOver(Player('loading', 121, 20), 121, 120), 'a map can load without a word')
    )");
  }

  TEST_F(
    LuaWaiting,
    TheRowSaysWhatHappens
  )
  {
    Run(R"(
      assert(Said(Player('transfer', 9, 0, 0.456)) == 'Step 1 of 2: receiving the game, 45%')
      assert(Said(Player('transfer', 9, 0)) == 'Step 1 of 2: receiving the game')
      assert(Said(Player('loading', 9, 0), 12) == 'Step 2 of 2: loading the map, 12s')
      assert(Said(Player('catchingUp', 9, 0, 1)) == 'Catching up, 100%')
      assert(Said(Player('catchingUp', 9, 8, 0.5)) == 'No answer for 8s')
      local last = 0
      for _, client in { Player('transfer', 9), Player('transfer', 9, 0, 1), Player('loading', 9),
          Player('catchingUp', 9, 0, 0.2), Player('catchingUp', 9, 0, 1) } do
        assert(Share(client) >= last, 'the bar never goes back')
        last = Share(client)
      end
      assert(last == 1)
    )");
  }

  /**
   * A player who was defeated early and stays to watch must not cost somebody else the way back.
   */
  TEST_F(
    LuaWaiting,
    AWatchingPlayersGameVotesOnlyAfterThePlayers
  )
  {
    Run(R"(
      local function Here() return { connected = true, quiet = 0 } end
      -- 1 watches after a defeat, 2 and 4 play, 3 is away, 5 has left, 6 only ever watched (no army).
      local clients = { Here(), Here(), Player('lost', 100), Here(), { connected = false }, Here() }
      local armies = { { outOfGame = true }, { outOfGame = false }, { outOfGame = false }, { outOfGame = false },
        { outOfGame = false } }
      local function Votes(by, away)
        clients[3].ejectedBy = by
        return WatcherVotes(clients[3], 3, clients, armies, away or 100, 90)
      end
      assert(not Votes(nil) and not Votes({}), 'nobody has given up on the player')
      assert(not Votes({ 2 }) and not Votes({ 2, 6 }), 'one still waits')
      assert(Votes({ 2, 4 }), 'both have: the vote must not hang on who watches')
      assert(not Votes({ 2, 4 }, 80), 'not before it unlocks')
      -- With the others gone or away too, the wait ends by its time alone.
      clients[2].quiet, clients[4].connected = 9000, false
      assert(not Votes({}))
      -- A game nobody can come back to keeps FAF's rule.
      clients[3].awaySeconds = nil
      assert(Votes({}) and not Votes({}, 80))
      assert(OnlyWatches(1, armies) and OnlyWatches(6, armies) and not OnlyWatches(2, armies))
      assert(not OnlyWatches(1, {}) and not OnlyWatches(nil, armies), 'nothing is known')
    )");
  }
} // namespace
