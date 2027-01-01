// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A match's switches from the in-game launcher (moho::CFG_SetLaunchArgs, .plans/ingame-launcher WP4): read by
// CFG_GetArgOption as if they were on the command line, and gone once cleared.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "moho/app/TestInputLaunchPath.h"
#include "moho/misc/StartupHelpers.h"

namespace
{
  struct LaunchArgsTest : testing::Test
  {
    void TearDown() override
    {
      moho::CFG_ClearLaunchArgs();
    }
  };
} // namespace

TEST_F(
  LaunchArgsTest,
  NoneSetMeansTheCommandLineAlone
)
{
  EXPECT_FALSE(moho::CFG_HasLaunchArgs());
  EXPECT_FALSE(moho::CFG_GetArgOption("/gpgnet", 1, nullptr));
}

TEST_F(
  LaunchArgsTest,
  SetSwitchesReadAsCommandLineSwitches
)
{
  moho::CFG_SetLaunchArgs({"/init", "init_faf.lua", "/gpgnet", "127.0.0.1:52114", "/mean", "1512.5", "/nativenet"});
  EXPECT_TRUE(moho::CFG_HasLaunchArgs());

  fa::vector<fa::string> values;
  ASSERT_TRUE(moho::CFG_GetArgOption("/gpgnet", 1, &values));
  ASSERT_EQ(values.size(), 1u);
  EXPECT_STREQ(values[0].c_str(), "127.0.0.1:52114");

  // Case-insensitive, as on the command line.
  ASSERT_TRUE(moho::CFG_GetArgOption("/MEAN", 1, &values));
  EXPECT_STREQ(values[0].c_str(), "1512.5");

  EXPECT_TRUE(moho::CFG_GetArgOption("/nativenet", 0, nullptr));
  // Not enough values after the last switch.
  EXPECT_FALSE(moho::CFG_GetArgOption("/nativenet", 1, &values));
  EXPECT_FALSE(moho::CFG_GetArgOption("/rejoin", 0, nullptr));
}

TEST_F(
  LaunchArgsTest,
  ClearedSwitchesAreGone
)
{
  moho::CFG_SetLaunchArgs({"/gpgnet", "127.0.0.1:1"});
  ASSERT_TRUE(moho::CFG_GetArgOption("/gpgnet", 1, nullptr));
  moho::CFG_ClearLaunchArgs();
  EXPECT_FALSE(moho::CFG_HasLaunchArgs());
  EXPECT_FALSE(moho::CFG_GetArgOption("/gpgnet", 1, nullptr));
}

TEST_F(
  LaunchArgsTest,
  TheNextGameHasNoWayBackOfTheMatchBefore
)
{
  moho::CFG_SetLaunchArgs({"/rejoinkeyfile", "seat.key", "/rejoinoffer", "/rejoin", "2=1", "0", "0"});
  ASSERT_TRUE(moho::CFG_GetArgOption("/rejoinoffer", 0, nullptr));
  moho::CFG_ClearLaunchArgs();
  for (const char* const option : {"/rejoinkeyfile", "/rejoinoffer", "/rejoin"}) {
    EXPECT_FALSE(moho::CFG_GetArgOption(option, 0, nullptr)) << option;
  }
}

TEST_F(
  LaunchArgsTest,
  ASecondMatchReplacesTheFirstOnesSwitches
)
{
  moho::CFG_SetLaunchArgs({"/gpgnet", "127.0.0.1:1", "/mean", "1000"});
  moho::CFG_SetLaunchArgs({"/gpgnet", "127.0.0.1:2"});
  fa::vector<fa::string> values;
  ASSERT_TRUE(moho::CFG_GetArgOption("/gpgnet", 1, &values));
  EXPECT_STREQ(values[0].c_str(), "127.0.0.1:2");
  EXPECT_FALSE(moho::CFG_GetArgOption("/mean", 1, nullptr));
}

TEST_F(
  LaunchArgsTest,
  TestInputDispatchesOnceForAPresentOptionEvenWithoutAPath
)
{
  struct TestInputLaunchCase
  {
    std::vector<std::string> launchArgs;
    std::vector<std::string> expectedPaths;
  };

  const TestInputLaunchCase cases[]{
    {{"/nosound"}, {}},
    {{"/testinput"}, {""}},
    {{"/TESTINPUT", ""}, {""}},
    {{"/testinput", "script.txt"}, {"script.txt"}},
    {{"/testinput", "/script.txt"}, {"/script.txt"}},
    {{"/testinput", "/tmp/input scripts/test.txt"}, {"/tmp/input scripts/test.txt"}},
    {{"/testinput", R"(C:\input scripts\test.txt)"}, {R"(C:\input scripts\test.txt)"}},
    {{"/testinput", "C:/test.txt"}, {"C:/test.txt"}},
    {{"/testinput", R"(\\server\share\test.txt)"}, {R"(\\server\share\test.txt)"}},
  };

  for (const auto& [launchArgs, expectedPaths] : cases) {
    SCOPED_TRACE(testing::PrintToString(launchArgs));
    moho::CFG_SetLaunchArgs(launchArgs);
    std::vector<std::string> startedPaths;
    moho::StartTestInputFromLaunchArgs([&startedPaths](const char* path) {
      ASSERT_NE(path, nullptr);
      startedPaths.emplace_back(path);
    });
    EXPECT_EQ(startedPaths, expectedPaths);
  }
}
