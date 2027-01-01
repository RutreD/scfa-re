// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine's hook of FAF's /lua/ui/game/buildmodedata.lua (data/scfa/lua/ui/game/buildmodedata.lua): build mode
// keys for the builders and upgrades FAF's table misses (issue #555). The engine appends the hook to FAF's file, so
// each test runs a stand-in for FAF's file with the hook's source after it, in one chunk.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaBuildModeHook : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_HOOK_LUA_DIR) + "/ui/game/buildmodedata.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      hook_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      // The game's blueprints, as far as the hook asks: every upgrade it adds exists, xsb4204 doesn't (FAF's data).
      Run("__blueprints = { uab4301 = {}, xeb0204 = {}, xrb0204 = {}, xrb0304 = {}, xsb4301 = {}, ueb4301 = {} }");
    }

    /**
     * Runs `fafFile` with the hook appended, as the engine mounts it.
     */
    void RunWithHook(
      const std::string& fafFile
    )
    {
      Run(fafFile + "\n" + hook_);
    }

    std::string hook_;
  };

  /**
   * FAF's file as it is: commander and T3 engineer entries share the tech tables, no drone entries.
   */
  const char* const kFafFile = R"(
    local UEFT1Eng = { ['E'] = 'ueb1103', ['P'] = 'ueb1101' }
    local UEFT2Eng = { ['P'] = 'ueb1201' }
    local UEFT3Eng = { ['P'] = 'ueb1301' }
    local UEFT4Eng = { ['Z'] = 'uel0401' }
    buildModeKeys = {
      ['uel0001'] = { [1] = UEFT1Eng, [2] = UEFT2Eng, [3] = UEFT3Eng, [4] = UEFT4Eng },
      ['uel0105'] = { [1] = UEFT1Eng },
      ['uel0309'] = { [1] = UEFT1Eng, [2] = UEFT2Eng, [3] = UEFT3Eng, [4] = UEFT4Eng },
      ['ueb4202'] = { ['U'] = 'ueb4301' },
      ['xsb4202'] = { ['U'] = 'xsb4204' },
      ['xsb4204'] = { ['U'] = 'xsb4205' },
    })";

  TEST_F(
    LuaBuildModeHook,
    TheDronesGetTheKeysOfWhatTheyBuildLike
  )
  {
    RunWithHook(kFafFile);
    EXPECT_TRUE(Bool("return buildModeKeys['uea0001'] == buildModeKeys['uel0001']"));
    EXPECT_TRUE(Bool("return buildModeKeys['uea0003'] == buildModeKeys['uel0309']"));
    // buildmode.lua reads bmdata[bpid][techLevel][key]: the mass extractor of the issue's picture.
    EXPECT_EQ(Str("return buildModeKeys['uea0001'][1]['E']"), "ueb1103");
    EXPECT_EQ(Str("return buildModeKeys['uea0003'][3]['P']"), "ueb1301");
  }

  TEST_F(
    LuaBuildModeHook,
    AnEntryFafAlreadyHasIsKept
  )
  {
    RunWithHook(std::string(kFafFile) + R"(
      buildModeKeys['uea0001'] = { [1] = { ['E'] = 'own' } })");
    EXPECT_EQ(Str("return buildModeKeys['uea0001'][1]['E']"), "own");
    EXPECT_TRUE(Bool("return buildModeKeys['uea0003'] == buildModeKeys['uel0309']"));
  }

  TEST_F(
    LuaBuildModeHook,
    AFileWithoutTheBuildersAddsNothing
  )
  {
    RunWithHook("buildModeKeys = { ['uel0105'] = { [1] = {} } }");
    EXPECT_TRUE(Bool("return buildModeKeys['uea0001'] == nil and buildModeKeys['uea0003'] == nil"));
  }

  /**
   * buildmode.lua issues bmdata[bpid]['U'] as the upgrade when the selection can build it.
   */
  TEST_F(
    LuaBuildModeHook,
    EveryUpgradeGetsItsKey
  )
  {
    RunWithHook(kFafFile);
    EXPECT_EQ(Str("return buildModeKeys['uab4202']['U']"), "uab4301");
    EXPECT_EQ(Str("return buildModeKeys['xeb0104']['U']"), "xeb0204");
    EXPECT_EQ(Str("return buildModeKeys['xrb0104']['U']"), "xrb0204");
    EXPECT_EQ(Str("return buildModeKeys['xrb0204']['U']"), "xrb0304");
    // FAF's key names xsb4204, which has no blueprint: the shield's real upgrade replaces it.
    EXPECT_EQ(Str("return buildModeKeys['xsb4202']['U']"), "xsb4301");
  }

  TEST_F(
    LuaBuildModeHook,
    AnUpgradeKeyNamingAnExistingUnitIsKept
  )
  {
    Run("__blueprints.own = {}");
    RunWithHook(std::string(kFafFile) + R"(
      buildModeKeys['xsb4202'] = { ['U'] = 'own' }
      buildModeKeys['xeb0104'] = { [1] = { ['E'] = 'xel0105' } })");
    EXPECT_EQ(Str("return buildModeKeys['xsb4202']['U']"), "own");
    EXPECT_EQ(Str("return buildModeKeys['ueb4202']['U']"), "ueb4301");
    // An entry without U keeps its letters and gains U.
    EXPECT_EQ(
      Str("return buildModeKeys['xeb0104'][1]['E'] .. ' ' .. buildModeKeys['xeb0104']['U']"), "xel0105 xeb0204"
    );
  }

  TEST_F(
    LuaBuildModeHook,
    AnUpgradeTheGameDoesntHaveAddsNothing
  )
  {
    Run("__blueprints = { xeb0204 = {} }");
    RunWithHook(kFafFile);
    EXPECT_EQ(Str("return buildModeKeys['xeb0104']['U']"), "xeb0204");
    EXPECT_TRUE(Bool("return buildModeKeys['uab4202'] == nil and buildModeKeys['xrb0104'] == nil"));
    EXPECT_EQ(Str("return buildModeKeys['xsb4202']['U']"), "xsb4204");
  }
} // namespace
