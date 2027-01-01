// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1042): the `/con` list, and which of it may run before the graphics
// device exists.
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "moho/console/CConAlias.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"

namespace
{
  int gValue = 0;
  /**
   * Each call of the function: its arguments, and the variable's value at that moment.
   */
  std::vector<std::string> gCalls;

  void Record(
    const fa::vector<fa::string>& args
  )
  {
    std::string call;
    for (const fa::string& arg : args) {
      call += std::string(arg.c_str()) + " ";
    }
    gCalls.push_back(call + "@" + std::to_string(gValue));
  }

  moho::TConVar<int> gVariable("test_StartupVariable", "", &gValue);
  moho::CConFunc gFunction("test_StartupFunction", "", &Record);
  moho::CConAlias gAlias("test_StartupAlias", "", "test_StartupFunction");

  void Reset()
  {
    gValue = 0;
    gCalls.clear();
  }
} // namespace

TEST(
  StartupCommands,
  VariablesFirstThenTheRest
)
{
  Reset();
  const char* const list = "test_StartupFunction a b;test_StartupVariable=7";

  moho::CON_ExecuteStartupCommands(list, moho::CON_IsVariable);
  EXPECT_EQ(gValue, 7);
  EXPECT_TRUE(gCalls.empty());

  gValue = 1;
  moho::CON_ExecuteStartupCommands(list, [](const char* const name) {
    return !moho::CON_IsVariable(name);
  });
  EXPECT_EQ(gCalls, std::vector<std::string>{"test_StartupFunction a b @1"});
  EXPECT_EQ(gValue, 1);
}

TEST(
  StartupCommands,
  AllWantedKeepsTheOrder
)
{
  Reset();

  moho::CON_ExecuteStartupCommands(
    ";test_StartupVariable=3; test_StartupFunction x;  ;test_StartupVariable 4;test_StartupFunction=y;",
    [](const char*) {
    return true;
  }
  );
  EXPECT_EQ(gCalls, (std::vector<std::string>{"test_StartupFunction x @3", "test_StartupFunction y @4"}));
  EXPECT_EQ(gValue, 4);
}

TEST(
  StartupCommands,
  OnlyAVariableIsAVariable
)
{
  EXPECT_TRUE(moho::CON_IsVariable("test_StartupVariable"));
  EXPECT_FALSE(moho::CON_IsVariable("test_StartupFunction"));
  EXPECT_FALSE(moho::CON_IsVariable("test_StartupAlias"));
  EXPECT_FALSE(moho::CON_IsVariable("test_StartupUnknown"));
}
