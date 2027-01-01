// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The benchmark's battles (data/scfa/modules/lua/sim/benchmark.lua): what a run is compared with only holds while each
// scene has the same units for its whole length, as many as docs/playing/BENCHMARK.md says.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaBenchmark : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        function LOG() end
        ScenarioInfo = { size = { 1024, 1024 } }
        Sync = {}
        wet = function() return false end
        function GetTerrainHeight() return 10 end
        function GetSurfaceHeight(x, z) return wet(x, z) and 20 or 10 end
        function SetAlliance(a, b, how) alliance = a .. ' ' .. b .. ' ' .. how end
        units, patrols = {}, {}
        function CreateUnitHPR(id, army, x, y, z)
          if id == missing then return nil end
          local unit = { id = id, army = army, x = x, z = z }
          function unit:SetCanTakeDamage(on) self.safe = not on end
          function unit:SetCanBeKilled(on) self.immortal = not on end
          function unit:BeenDestroyed() return self.gone end
          function unit:Destroy() self.gone = true end
          table.insert(units, unit)
          return unit
        end
        function IssuePatrol(list, to) table.insert(patrols, { units = table.getn(list), x = to[1] }) end
        function Standing(army)
          local count = 0
          for _, unit in units do
            if not unit.gone and (not army or unit.army == army) then count = count + 1 end
          end
          return count
        end
      )");
      std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../../sim/benchmark.lua", std::ios::binary);
      ASSERT_TRUE(in.good());
      Run({std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()});
    }
  };

  TEST_F(
    LuaBenchmark,
    TheScenesHaveTheUnitsThePageSays
  )
  {
    EXPECT_EQ(Num("return table.getn(kScenes)"), 2.0);
    EXPECT_EQ(Num("return Size(1)"), 100.0);
    EXPECT_EQ(Num("return Size(2)"), 240.0);
  }

  TEST_F(
    LuaBenchmark,
    TwoEqualSidesThatCannotDiePatrolThroughEachOther
  )
  {
    Run("Show(1)");
    EXPECT_EQ(Num("return Standing('ARMY_1')"), 50.0);
    EXPECT_EQ(Num("return Standing('ARMY_2')"), 50.0);
    EXPECT_EQ(Str("return alliance"), "ARMY_1 ARMY_2 Enemy");
    EXPECT_TRUE(
      Bool("for _, unit in units do if not (unit.safe and unit.immortal) then return false end end return true")
    );
    // each side starts on its own half and goes to the other's place and back
    EXPECT_TRUE(
      Bool("for _, unit in units do if (unit.army == 'ARMY_1') ~= (unit.x < 512) then return false end end return true")
    );
    EXPECT_EQ(Num("return table.getn(patrols)"), 4.0);
    EXPECT_TRUE(Bool("return patrols[1].x > 512 and patrols[2].x < 512 and patrols[3].x < 512 and patrols[4].x > 512"));
    EXPECT_EQ(Num("return patrols[1].units"), 50.0);
    EXPECT_EQ(Str("return Sync.ScfaBenchmarkScene.scene .. ' ' .. Sync.ScfaBenchmarkScene.units"), "1 100");
  }

  TEST_F(
    LuaBenchmark,
    ASceneTakesThePlaceOfTheLast
  )
  {
    Run("Show(1) Show(2)");
    EXPECT_EQ(Num("return Standing()"), 240.0);
    Run("Show(1)");
    EXPECT_EQ(Num("return Standing()"), 100.0);
    Run("Sync = {} Show(0)");
    EXPECT_EQ(Num("return Standing()"), 0.0);
    EXPECT_TRUE(Bool("return Sync.ScfaBenchmarkScene == nil"));
  }

  /**
   * Anyone who hosts can set the game option, and any client can send the callback.
   */
  TEST_F(
    LuaBenchmark,
    AGameWithAPlayerGetsNoUnits
  )
  {
    Run("ScenarioInfo.ArmySetup = { ARMY_1 = { Human = false }, ARMY_2 = { Human = true } } Show(1)");
    EXPECT_EQ(Num("return Standing()"), 0.0);
    Run("ScenarioInfo.ArmySetup.ARMY_2.Human = false Show(1)");
    EXPECT_EQ(Num("return Standing()"), 100.0);
    Run("Show('x') Show(nil)");
    EXPECT_EQ(Num("return Standing()"), 0.0);
  }

  /**
   * The count that goes to the result is of the units made, so a mod that takes one away shows.
   */
  TEST_F(
    LuaBenchmark,
    AMissingBlueprintIsNotCounted
  )
  {
    Run("missing = 'uel0111' Show(1)");
    EXPECT_EQ(Num("return Sync.ScfaBenchmarkScene.units"), 94.0);
  }

  TEST_F(
    LuaBenchmark,
    UnitsStandOnDryGround
  )
  {
    Run("wet = function(x, z) return z > 520 end Show(1)");
    EXPECT_TRUE(Bool("for _, unit in units do if unit.z > 520 then return false end end return true"));
  }
} // namespace
