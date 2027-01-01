// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Command-line option lookup (moho/misc/StartupHelpers.cpp): CFG_GetArgOption, CFG_GetArgs and the alias helpers the
// window and adapter options go through. Each test swaps the C runtime's __argc/__argv for its own list and restores
// them afterwards.
//
// Lua's GetCommandLineArg logs the option it looks up as text.

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>
#include <gtest/gtest.h>

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/misc/StartupHelpers.h"

namespace
{
  class ArgsFixture : public ::testing::Test
  {
  protected:
    void TearDown() override
    {
      if (mSwapped) {
        __argc = mSavedArgc;
        __argv = mSavedArgv;
      }
    }

    void SetArgs(
      std::initializer_list<const char*> args
    )
    {
      if (!mSwapped) {
        mSavedArgc = __argc;
        mSavedArgv = __argv;
        mSwapped = true;
      }
      mStorage.assign(args.begin(), args.end());
      mPointers.clear();
      for (const char* arg : mStorage) {
        mPointers.push_back(const_cast<char*>(arg));
      }
      mPointers.push_back(nullptr);
      __argc = static_cast<int>(mStorage.size());
      __argv = mPointers.data();
    }

  private:
    bool mSwapped = false;
    int mSavedArgc = 0;
    char** mSavedArgv = nullptr;
    std::vector<const char*> mStorage;
    std::vector<char*> mPointers;
  };

  /**
   * Registered while it lives (LogTarget(true)); keeps the messages that hold `part`.
   */
  class LogCapture final : public scfa::LogTarget
  {
  public:
    explicit LogCapture(
      std::string part
    )
      : scfa::LogTarget(true)
      , mPart(std::move(part))
    {}

    void OnMessage(
      const scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      const int
    ) override
    {
      std::string text = message.c_str();
      if (text.contains(mPart)) {
        mSeen.push_back(std::move(text));
      }
    }

    std::vector<std::string> mSeen;

  private:
    std::string mPart;
  };
} // namespace

TEST_F(
  ArgsFixture,
  FindsAnOptionIgnoringCase
)
{
  SetArgs({"game.exe", "/windowed", "1024", "768", "/NoSound"});
  EXPECT_TRUE(moho::CFG_GetArgOption("/nosound", 0, nullptr));
  EXPECT_TRUE(moho::CFG_GetArgOption("/WINDOWED", 0, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOption("/nomovie", 0, nullptr));
  // argv[0], the program, is never an option.
  EXPECT_FALSE(moho::CFG_GetArgOption("game.exe", 0, nullptr));
}

TEST_F(
  ArgsFixture,
  CopiesTheFollowingArguments
)
{
  SetArgs({"game.exe", "/windowed", "1024", "768", "/nosound"});
  fa::vector<fa::string> args;
  args.push_back(fa::string("stale"));
  ASSERT_TRUE(moho::CFG_GetArgOption("/windowed", 2, &args));
  ASSERT_EQ(args.size(), 2u);
  EXPECT_STREQ(args[0].c_str(), "1024");
  EXPECT_STREQ(args[1].c_str(), "768");

  // Fewer arguments than asked for after the option: no match, and the vector is left alone.
  args.clear();
  args.push_back(fa::string("kept"));
  EXPECT_FALSE(moho::CFG_GetArgOption("/nosound", 1, &args));
  ASSERT_EQ(args.size(), 1u);
  EXPECT_STREQ(args[0].c_str(), "kept");
  EXPECT_TRUE(moho::CFG_GetArgOption("/windowed", 3, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOption("/windowed", 4, nullptr));
}

TEST_F(
  ArgsFixture,
  AnOptionTooCloseToTheEndIsSkipped
)
{
  SetArgs({"game.exe", "/map", "SCMP_001", "/log"});
  fa::vector<fa::string> args;
  ASSERT_TRUE(moho::CFG_GetArgOption("/map", 1, &args));
  ASSERT_EQ(args.size(), 1u);
  EXPECT_STREQ(args[0].c_str(), "SCMP_001");
  EXPECT_FALSE(moho::CFG_GetArgOption("/log", 1, nullptr));
  EXPECT_TRUE(moho::CFG_GetArgOption("/log", 0, nullptr));

  // The same option twice: the first one with enough arguments after it wins.
  SetArgs({"game.exe", "/map", "A", "/x", "/map", "B"});
  ASSERT_TRUE(moho::CFG_GetArgOption("/map", 2, &args));
  ASSERT_EQ(args.size(), 2u);
  EXPECT_STREQ(args[0].c_str(), "A");
  ASSERT_TRUE(moho::CFG_GetArgOption("/map", 1, &args));
  EXPECT_STREQ(args[0].c_str(), "A");
}

TEST_F(
  ArgsFixture,
  EmptyOrNullOptionNeverMatches
)
{
  SetArgs({"game.exe", "/a"});
  EXPECT_FALSE(moho::CFG_GetArgOption(nullptr, 0, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOption("", 0, nullptr));
}

TEST_F(
  ArgsFixture,
  GetArgsJoinsWithSingleSpaces
)
{
  SetArgs({"game.exe", "/init", "init_faf.lua", "/log", "x.log"});
  EXPECT_STREQ(moho::CFG_GetArgs().c_str(), "/init init_faf.lua /log x.log");
  SetArgs({"game.exe"});
  EXPECT_STREQ(moho::CFG_GetArgs().c_str(), "");
}

TEST_F(
  ArgsFixture,
  AliasesTryEveryPrefix
)
{
  const moho::CfgAliasSet& prefixes = moho::CFG_GetOptionPrefixes();
  ASSERT_GT(prefixes.count, 0u);
  for (std::size_t i = 0; i < prefixes.count; ++i) {
    const fa::string option = scfa::STR_Printf("%smaximized", prefixes.values[i]);
    SetArgs({"game.exe", option.c_str()});
    EXPECT_TRUE(moho::CFG_HasMaximizeOption()) << option.c_str();
  }
  SetArgs({"game.exe", "maximize"});
  EXPECT_FALSE(moho::CFG_HasMaximizeOption());
  SetArgs({"game.exe", "/windowed"});
  EXPECT_FALSE(moho::CFG_HasMaximizeOption());
}

TEST_F(
  ArgsFixture,
  AliasesCopyTheirArguments
)
{
  SetArgs({"game.exe", "-Window", "800", "600"});
  fa::vector<fa::string> args;
  ASSERT_TRUE(moho::CFG_GetArgOptionAliases(moho::CFG_GetWindowedOptionAliases(), 2, &args));
  ASSERT_EQ(args.size(), 2u);
  EXPECT_STREQ(args[0].c_str(), "800");
  EXPECT_STREQ(args[1].c_str(), "600");
  EXPECT_FALSE(moho::CFG_GetArgOptionAliases(moho::CFG_GetWindowedOptionAliases(), 3, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOptionAliases(moho::CFG_GetFullscreenOptionAliases(), 0, nullptr));

  SetArgs({"game.exe", "/adapter", "1"});
  EXPECT_TRUE(moho::CFG_GetArgOptionAliases(moho::CFG_GetAdapterOptionAliases(), 1, &args));
  ASSERT_EQ(args.size(), 1u);
  EXPECT_STREQ(args[0].c_str(), "1");

  const moho::CfgAliasSet empty{nullptr, 0};
  EXPECT_FALSE(moho::CFG_GetArgOptionAliases(empty, 0, nullptr));
}

TEST_F(
  ArgsFixture,
  ComposedAliasesJoinLeftAndRight
)
{
  // "/dualhead", "+multimonitor", "-twodisplay": every prefix, left alias and right alias combination.
  for (const char* option : {"/dualhead", "+multimonitor", "-twodisplay", "\\multimon"}) {
    SetArgs({"game.exe", option});
    EXPECT_TRUE(
      moho::CFG_GetArgOptionComposedAliases(
        moho::CFG_GetDualOptionAliases(), moho::CFG_GetHeadOptionAliases(), 0, nullptr
      )
    ) << option;
  }
  SetArgs({"game.exe", "/dual"});
  EXPECT_FALSE(
    moho::CFG_GetArgOptionComposedAliases(
      moho::CFG_GetDualOptionAliases(), moho::CFG_GetHeadOptionAliases(), 0, nullptr
    )
  );
  const moho::CfgAliasSet empty{nullptr, 0};
  EXPECT_FALSE(moho::CFG_GetArgOptionComposedAliases(empty, moho::CFG_GetHeadOptionAliases(), 0, nullptr));
}

TEST_F(
  ArgsFixture,
  GetCommandLineArgLogsTheOptionAsText
)
{
  // As the format, "%d" printed an argument that was never passed and "%%" one '%'.
  SetArgs({"game.exe", "/nosound"});
  const std::string option = "/argtest-%d-%%";
  LogCapture log("/argtest-");
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
  lua_State* const L = state.GetCState();
  lua_pushstring(L, option.c_str());
  lua_pushnumber(L, 0);

  ASSERT_EQ(moho::cfunc_GetCommandLineArgL(&state), 1);
  EXPECT_FALSE(lua_toboolean(L, -1)) << "the option is not on the command line";
  ASSERT_EQ(log.mSeen.size(), 1U);
  EXPECT_EQ(log.mSeen[0], option);
}

TEST_F(
  ArgsFixture,
  GetCommandLineArgGivesLuaNoSecret
)
{
  // The upload token, the server token and the launcher's nonce are for this client alone: Lua gets false for each,
  // in any case, and the values of another option stop before them.
  SetArgs({"game.exe", "/telemetrytoken", "T1", "/servertoken", "T2", "/scfahandoff", "127.0.0.1:1", "N3", "/a", "x"});
  LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
  lua_State* const L = state.GetCState();
  for (const char* option : {"/telemetrytoken", "/ServerToken", "/SCFAHANDOFF"}) {
    lua_settop(L, 0);
    lua_pushstring(L, option);
    lua_pushnumber(L, 1);
    ASSERT_EQ(moho::cfunc_GetCommandLineArgL(&state), 1) << option;
    EXPECT_TRUE(lua_isboolean(L, -1) && !lua_toboolean(L, -1)) << option << " reached Lua";
  }

  SetArgs({"game.exe", "/a", "x", "/servertoken", "T2"});
  lua_settop(L, 0);
  lua_pushstring(L, "/a");
  lua_pushnumber(L, 3);
  ASSERT_EQ(moho::cfunc_GetCommandLineArgL(&state), 1);
  ASSERT_TRUE(lua_istable(L, -1));
  lua_rawgeti(L, -1, 1);
  EXPECT_STREQ(lua_tostring(L, -1), "x");
  lua_pop(L, 1);
  lua_rawgeti(L, -1, 2);
  EXPECT_TRUE(lua_isnil(L, -1)) << "the run of values went past /servertoken: " << lua_tostring(L, -1);
}

TEST_F(
  ArgsFixture,
  GpgNetAndAHandoffFromTheCommandLineOnlyWhenTheStartupCheckAllowsThem
)
{
  SetArgs(
    {"game.exe",
     "/init",
     "init_faf.lua",
     "/gpgnet",
     "127.0.0.1:7237",
     "/scfahandoff",
     "127.0.0.1:7238",
     "n0nce",
     "/nosound"}
  );
  moho::CFG_ClearLaunchArgs();
  // Until the startup check (moho/app/OutsideLaunch.cpp) allows it, an outside program can't hand the game over
  // through its command line, in any build. Other switches still work.
  moho::CFG_SetExternalLaunchLinkAllowed(false);
  moho::CFG_SetLegacyGpgNetAllowed(false);
  EXPECT_FALSE(moho::CFG_GetArgOption("/scfahandoff", 2, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOption("/SCFAHANDOFF", 0, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOption("/gpgnet", 1, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOption("/GPGNET", 0, nullptr));
  EXPECT_TRUE(moho::CFG_GetArgOption("/init", 1, nullptr));
  EXPECT_TRUE(moho::CFG_GetArgOption("/nosound", 0, nullptr));

  // The legacy launch allowed: the command line's GPGNet address, and still no handoff.
  moho::CFG_SetLegacyGpgNetAllowed(true);
  {
    fa::vector<fa::string> values;
    ASSERT_TRUE(moho::CFG_GetArgOption("/gpgnet", 1, &values));
    ASSERT_EQ(values.size(), 1u);
    EXPECT_STREQ(values[0].c_str(), "127.0.0.1:7237");
    EXPECT_TRUE(moho::CFG_LegacyGpgNetAllowed());
  }
  EXPECT_FALSE(moho::CFG_GetArgOption("/scfahandoff", 2, nullptr));
  moho::CFG_SetLegacyGpgNetAllowed(false);

  // The handoff allowed, with its address and nonce; the command line's GPGNet stays unanswered.
  moho::CFG_SetExternalLaunchLinkAllowed(true);
  {
    fa::vector<fa::string> values;
    ASSERT_TRUE(moho::CFG_GetArgOption("/scfahandoff", 2, &values));
    ASSERT_EQ(values.size(), 2u);
    EXPECT_STREQ(values[0].c_str(), "127.0.0.1:7238");
    EXPECT_STREQ(values[1].c_str(), "n0nce");
  }
  EXPECT_FALSE(moho::CFG_GetArgOption("/gpgnet", 1, nullptr));
  EXPECT_FALSE(moho::CFG_GetArgOption("/GPGNET", 0, nullptr));
  moho::CFG_SetExternalLaunchLinkAllowed(false);

  // The in-game launcher's match switches carry FAF's lobby script's marker (online/LaunchArgs.cpp).
  moho::CFG_SetLaunchArgs({"/gpgnet", "in-process"});
  fa::vector<fa::string> values;
  ASSERT_TRUE(moho::CFG_GetArgOption("/gpgnet", 1, &values));
  ASSERT_EQ(values.size(), 1u);
  EXPECT_STREQ(values[0].c_str(), "in-process");
  moho::CFG_ClearLaunchArgs();
}
