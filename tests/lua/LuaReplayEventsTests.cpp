// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The replay timeline's key moments (data/scfa/modules/lua/ui/game/replay_events.lua): the lines of the hidden process
// that prepares the replay ahead (src/headless/ReplayMoments.h), and the score as a replay shows it when nothing does.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaReplayEvents : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        clock = 0
        function GetSystemTimeSeconds() clock = clock + 1 return clock end
        written = {}
        running = true
        function GetReplayMomentLines(from)
          local out = {}
          for i = from, table.getn(written) do table.insert(out, written[i]) end
          return out, running
        end
        function Write(...) for i = 1, arg.n do table.insert(written, arg[i]) end end
        function Kinds()
          local out = {}
          for _, m in Moments() do
            table.insert(out, string.format('%s%d@%d%s%s', m.k, m.p, m.t, m.u and (':' .. m.u) or '',
              m.by and ('<' .. m.by) or ''))
          end
          return table.concat(out, ' ')
        end
        function Score(army, cdrLost, cdrKills, expBuilt, massLost)
          return { general = { built = { mass = 1000 }, lost = { mass = massLost or 0 } },
            units = { cdr = { lost = cdrLost, kills = cdrKills }, experimental = { built = expBuilt, lost = 0 } } }
        end)");
      const std::string path = std::string(SCFA_GAME_UI_LUA_DIR) + "/replay_events.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      Run(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()));
    }
  };

  /**
   * Every kind the hidden process writes, with the commander loss credited from the score lines as the live score is.
   */
  TEST_F(
    LuaReplayEvents,
    TheHiddenProcessLinesGiveEveryKindOfMoment
  )
  {
    Run(R"(
      Write('S 100 1 0 0 0 0 1000 0', 'S 100 2 0 0 0 0 1000 0',
        'U 3450 1 t2 ueb0101', 'U 3720 2 t2 urb0101',
        'S 120 1 0 0 0 0 1200 300', 'S 120 2 0 1 0 0 1200 0',
        'S 140 1 1 0 0 0 1200 2300', 'S 140 2 0 1 0 0 1200 0',
        'U 9460 1 x url0402', 'U 9480 1 x url0401', 'N 13950 2 100 200', 'U 18100 2 g xab1401', 'P 20000')
      Poll())");
    EXPECT_TRUE(Bool("return Prepared()"));
    EXPECT_EQ(
      Str("return Kinds()"),
      "c1@140<2 t1@3450:ueb0101 t2@3720:urb0101 x1@9460:url0402 x1@9480:url0401 n2@13950 g2@18100:xab1401"
    );
    EXPECT_EQ(Num("for _, m in Moments() do if m.k == 't' then return m.lv end end"), 2.0);
    EXPECT_EQ(Num("return Furthest()"), 20000.0);
    // the wave: the mass lost from one score to the next, in the stretch it was lost in
    EXPECT_EQ(Num("local list, every = Heat() return table.getn(list)"), 1.0);
    EXPECT_EQ(Num("local list, every = Heat() return list[1].t"), 100.0);
    EXPECT_EQ(Num("local list, every = Heat() return list[1].v"), 2300.0);
    // lines written later are taken on a later poll, once each
    Run("Write('U 21000 2 t3 urb0301') Poll() Poll()");
    EXPECT_EQ(Num("return table.getn(Moments())"), 8.0);
  }

  /**
   * What the score showed before the first line gives way to the lines, and the score is not read again after them.
   */
  TEST_F(
    LuaReplayEvents,
    TheScoreCountsUntilTheHiddenProcessWrites
  )
  {
    Run(R"(
      OnScore({ Score(1, 0, 0, 0), Score(2, 0, 0, 0) }, 10)
      OnScore({ Score(1, 0, 0, 0), Score(2, 1, 0, 0) }, 30)
      OnScore({ Score(1, 0, 0, 1), Score(2, 1, 0, 0) }, 50)
      Poll())");
    EXPECT_FALSE(Bool("return Prepared()"));
    EXPECT_EQ(Str("return Kinds()"), "c2@30 x1@50");
    Run("Write('U 500 1 t2 ueb0101') Poll()");
    EXPECT_TRUE(Bool("return Prepared()"));
    EXPECT_EQ(Str("return Kinds()"), "t1@500:ueb0101");
    Run("OnScore({ Score(1, 1, 0, 0), Score(2, 1, 0, 0) }, 70)");
    EXPECT_EQ(Str("return Kinds()"), "t1@500:ueb0101");
    // a new replay starts over
    Run("Reset() written = {} OnScore({ Score(1, 0, 0, 0) }, 10)");
    EXPECT_FALSE(Bool("return Prepared()"));
  }

  /**
   * The hidden process stopped before the end (turned off, or failed): the score counts past its last line, and a
   * line of it read late for that stretch is not counted twice. While it runs, or once it wrote the end, it doesn't.
   */
  TEST_F(
    LuaReplayEvents,
    TheScoreTakesOverWhereTheHiddenProcessStopped
  )
  {
    Run(R"(
      Write('S 100 1 0 0 0 0 1000 0', 'S 100 2 0 0 0 0 1000 0', 'P 100')
      Poll()
      OnScore({ Score(1, 0, 0, 0), Score(2, 0, 0, 0) }, 200)
      OnScore({ Score(1, 1, 0, 0), Score(2, 0, 0, 0) }, 220))");
    EXPECT_EQ(Str("return Kinds()"), "");
    // just stopped, its last lines may still be on the way: a score now doesn't count yet, and they do
    Run(R"(
      running = false
      Poll()
      OnScore({ Score(1, 0, 0, 0), Score(2, 0, 0, 0) }, 240)
      Write('U 250 1 g xab1401')
      Poll())");
    EXPECT_EQ(Str("return Kinds()"), "g1@250:xab1401");
    Run(R"(
      Poll() Poll() Poll()
      OnScore({ Score(1, 0, 0, 0), Score(2, 0, 0, 0) }, 300)
      OnScore({ Score(1, 1, 0, 0), Score(2, 0, 0, 0) }, 320)
      Write('U 310 2 x url0402')
      Poll())");
    EXPECT_EQ(Str("return Kinds()"), "g1@250:xab1401 c1@320");
    Run(R"(
      Reset() written = {} running = false
      Write('S 100 1 0 0 0 0 1000 0', 'E 100')
      Poll()
      OnScore({ Score(1, 0, 0, 0) }, 200)
      OnScore({ Score(1, 1, 0, 0) }, 220))");
    EXPECT_EQ(Str("return Kinds()"), "");
  }

  /**
   * A jump in the replay leaves a gap: the counts after it are a new start, not a loss, nor a wave.
   */
  TEST_F(
    LuaReplayEvents,
    AScoreAfterAGapMakesNoMoments
  )
  {
    Run(R"(
      OnScore({ Score(1, 0, 0, 0, 0) }, 10)
      OnScore({ Score(1, 1, 0, 2, 5000) }, 900))");
    EXPECT_EQ(Str("return Kinds()"), "");
    EXPECT_EQ(Num("return table.getn(Heat())"), 0.0);
  }

  /**
   * Two experimentals finished two seconds apart are two moments; the same stretch watched again adds none.
   */
  TEST_F(
    LuaReplayEvents,
    CountsCloseTogetherAreSeparateMomentsAndRewatchingAddsNone
  )
  {
    Run(R"(
      OnScore({ Score(1, 0, 0, 0) }, 180)
      OnScore({ Score(1, 0, 0, 1) }, 200)
      OnScore({ Score(1, 0, 0, 2) }, 220))");
    EXPECT_EQ(Str("return Kinds()"), "x1@200 x1@220");
    // back to before them and through again, then a start in the middle of them
    Run(R"(
      OnScore({ Score(1, 0, 0, 0) }, 180)
      OnScore({ Score(1, 0, 0, 1) }, 200)
      OnScore({ Score(1, 0, 0, 2) }, 220)
      OnScore({ Score(1, 0, 0, 0) }, 100)
      OnScore({ Score(1, 0, 0, 2) }, 150))");
    EXPECT_EQ(Str("return Kinds()"), "x1@200 x1@220");
    EXPECT_EQ(Num("local n = 0 for _, m in Moments() do n = n + m.n end return n"), 2.0);
    // the third, seen after a start at the second's counts
    Run(R"(
      OnScore({ Score(1, 0, 0, 2) }, 300)
      OnScore({ Score(1, 0, 0, 3) }, 320))");
    EXPECT_EQ(Str("return Kinds()"), "x1@200 x1@220 x1@320");
  }

  /**
   * The hidden process stopped after an experimental it gave but before its next score: the score that takes over
   * counts that one too, now or a few seconds later, and it is not kept twice; the next one is.
   */
  TEST_F(
    LuaReplayEvents,
    TheScoreTakingOverDoesNotCountTheHiddenProcessExperimentalsAgain
  )
  {
    Run(R"(
      Write('S 190 1 0 0 0 0 1000 0', 'U 200 1 x url0402')
      Poll()
      running = false
      Poll() Poll() Poll() Poll()
      OnScore({ Score(1, 0, 0, 0) }, 220)
      OnScore({ Score(1, 0, 0, 1) }, 240))");
    EXPECT_EQ(Str("return Kinds()"), "x1@200:url0402");
    Run("OnScore({ Score(1, 0, 0, 2) }, 260)");
    EXPECT_EQ(Str("return Kinds()"), "x1@200:url0402 x1@260");
    // a game ender at the last score's own tick (written before it) that the score had not counted yet; and an
    // experimental the last score had counted already
    Run(R"(
      Reset() written = {} running = true
      Write('U 150 2 x url0402', 'U 190 1 g xab1401', 'S 190 1 0 0 0 0 1000 0', 'S 190 2 0 0 1 0 1000 0')
      Poll()
      running = false
      Poll() Poll() Poll() Poll()
      OnScore({ Score(1, 0, 0, 0), Score(2, 0, 0, 1) }, 220)
      OnScore({ Score(1, 0, 0, 1), Score(2, 0, 0, 2) }, 240))");
    EXPECT_EQ(Str("return Kinds()"), "x2@150:url0402 g1@190:xab1401 x2@240");
  }

  /**
   * One tick's score lines read in two polls are one set of counts: an army of the first poll keeps its counts for the
   * credit when the score takes over and for what changes after.
   */
  TEST_F(
    LuaReplayEvents,
    ATickScoreLinesReadInTwoPollsAreOneSetOfCounts
  )
  {
    Run(R"(
      Write('U 150 1 x url0402', 'S 200 1 0 0 1 0 1000 0')
      Poll()
      Write('S 200 2 0 0 0 0 1000 0')
      Poll()
      running = false
      Poll() Poll() Poll() Poll()
      OnScore({ Score(1, 0, 0, 1), Score(2, 0, 0, 0) }, 220)
      OnScore({ Score(1, 0, 0, 2), Score(2, 0, 0, 0) }, 240)
      OnScore({ Score(1, 0, 0, 2), Score(2, 1, 0, 0) }, 260))");
    EXPECT_EQ(Str("return Kinds()"), "x1@150:url0402 x1@240 c2@260");
  }

  /**
   * Two commanders lost close together are two losses, each credited to its own killer; watching again adds none.
   */
  TEST_F(
    LuaReplayEvents,
    CommandersLostCloseTogetherKeepTheirKillersWhenWatchedAgain
  )
  {
    Run(R"(
      function Pass()
        OnScore({ Score(1, 0, 0, 0), Score(2, 0, 0, 0), Score(3, 0, 0, 0) }, 180)
        OnScore({ Score(1, 1, 0, 0), Score(2, 0, 1, 0), Score(3, 0, 0, 0) }, 200)
        OnScore({ Score(1, 1, 0, 0), Score(2, 1, 1, 0), Score(3, 0, 1, 0) }, 220)
      end
      Pass()
      OnScore({ Score(1, 0, 0, 0), Score(2, 0, 0, 0), Score(3, 0, 0, 0) }, 100)
      Pass())");
    EXPECT_EQ(Str("return Kinds()"), "c1@200<2 c2@220<3");
  }

  /**
   * With the eye closed nothing after the playhead shows: a value is dated by the score that saw it, and the wave of a
   * stretch counts only the losses up to the limit it is asked for.
   */
  TEST_F(
    LuaReplayEvents,
    ValuesAndTheWaveCarryTheTickTheyWereSeen
  )
  {
    Run(R"(
      OnScore({ Score(1, 0, 0, 0, 0) }, 120)
      OnScore({ Score(1, 0, 0, 0, 300) }, 140)
      OnScore({ Score(1, 0, 0, 0, 2300) }, 180))");
    EXPECT_EQ(Num("return table.getn(Values()[1])"), 2.0);
    EXPECT_EQ(Num("return Values()[1][1].t"), 140.0);
    EXPECT_EQ(Num("return Values()[1][1].v"), 700.0);
    EXPECT_EQ(Num("return Values()[1][2].t"), 180.0);
    // the eye closed: each stretch gives its latest value already played, not the later one
    EXPECT_EQ(Num("return table.getn(Values(150)[1])"), 1.0);
    EXPECT_EQ(Num("return Values(130)[1][1].t"), 120.0);
    EXPECT_EQ(Num("return Values(130)[1][1].v"), 1000.0);
    // an earlier score of the same stretch, seen again after going back, doesn't replace the later one
    Run("OnScore({ Score(1, 0, 0, 0, 0) }, 110)");
    EXPECT_EQ(Num("return Values()[1][1].t"), 140.0);
    EXPECT_EQ(Num("return Values(115)[1][1].t"), 110.0);
    EXPECT_EQ(Num("local list = Heat() return list[1].v"), 2300.0);
    EXPECT_EQ(Num("local list = Heat(150) return list[1].v"), 300.0);
    EXPECT_EQ(Num("return table.getn(Heat(130))"), 0.0);
  }
} // namespace
