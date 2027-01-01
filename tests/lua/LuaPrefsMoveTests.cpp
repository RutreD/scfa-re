// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The engine hook on /lua/userInit.lua (data/scfa/lua/userInit.lua) moves the preferences the engine saved as
// fafre_<name> before 2026-12-08 to scfa_<name>, in the options and in every profile, once.

#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  class LuaPrefsMove : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * Runs userInit.lua over the preferences `prefs` (a Lua table constructor) sets up.
     */
    void RunUserInit(
      const std::string& prefs
    )
    {
      std::ifstream in(SCFA_USER_INIT_LUA, std::ios::binary);
      ASSERT_TRUE(in.good()) << SCFA_USER_INIT_LUA;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      Run("prefs = " + prefs + R"(
        writes = 0
        function GetPreference(key) return prefs[key] end
        function SetPreference(key, value) prefs[key] = value writes = writes + 1 end
      )");
      Run(source);
    }
  };

  TEST_F(
    LuaPrefsMove,
    OldKeysMoveInOptionsAndEveryProfile
  )
  {
    RunUserInit(R"({
      options = { fafre_auto_update = false, fafre_reduce_motion = true, other = 1 },
      profile = { current = 1, profiles = { { fafre_launcher_view = 'list', name = 'a' }, { fafre_key_presets = { x = 1 } } } },
    })");
    EXPECT_EQ(Str("return tostring(prefs.options.scfa_auto_update)"), "false");
    EXPECT_TRUE(Bool("return prefs.options.scfa_reduce_motion"));
    EXPECT_TRUE(Bool("return prefs.options.fafre_auto_update == nil and prefs.options.fafre_reduce_motion == nil"));
    EXPECT_EQ(Num("return prefs.options.other"), 1);
    EXPECT_EQ(Str("return prefs.profile.profiles[1].scfa_launcher_view"), "list");
    EXPECT_EQ(Str("return prefs.profile.profiles[1].name"), "a");
    EXPECT_EQ(Num("return prefs.profile.profiles[2].scfa_key_presets.x"), 1);
    EXPECT_TRUE(Bool("return prefs.profile.profiles[2].fafre_key_presets == nil"));
    EXPECT_EQ(Num("return writes"), 2);
  }

  TEST_F(
    LuaPrefsMove,
    ANewKeyAlreadySetWinsAndNothingIsWrittenWhenNothingMoves
  )
  {
    RunUserInit("{ options = { fafre_lobby = false, scfa_lobby = true } }");
    EXPECT_TRUE(Bool("return prefs.options.scfa_lobby"));
    EXPECT_TRUE(Bool("return prefs.options.fafre_lobby == nil"));
    EXPECT_EQ(Num("return writes"), 1);

    RunUserInit("{ options = { scfa_lobby = true }, profile = { profiles = { {} } } }");
    EXPECT_EQ(Num("return writes"), 0);

    RunUserInit("{}");
    EXPECT_EQ(Num("return writes"), 0);
  }

  /**
   * Issue #572: the Options screen keeps its values in each profile's options. A release that skipped them left the
   * player's choice under fafre_, and FAF's options logic saved the default under scfa_: the old choice still moves
   * over a default, never over a value the player set since, and a key with no filled-in default keeps the new value.
   */
  TEST_F(
    LuaPrefsMove,
    ProfileOptionsMoveAndAnOldChoiceReplacesAFilledInDefault
  )
  {
    RunUserInit(R"({
      profile = { current = 1, profiles = {
        { name = 'a', options = { fafre_menu_battle = false, scfa_menu_battle = true, fafre_auto_update = false,
                                  fafre_reduce_motion = false, scfa_reduce_motion = true,
                                  fafre_lobby = false, scfa_lobby = true, other = 2 } },
        { name = 'b', options = { fafre_reduce_motion = true, scfa_reduce_motion = false } },
        { name = 'c' },
      } },
    })");
    EXPECT_EQ(Str("return tostring(prefs.profile.profiles[1].options.scfa_menu_battle)"), "false");
    EXPECT_EQ(Str("return tostring(prefs.profile.profiles[1].options.scfa_auto_update)"), "false");
    EXPECT_TRUE(Bool("return prefs.profile.profiles[1].options.scfa_reduce_motion"));
    EXPECT_TRUE(Bool("return prefs.profile.profiles[1].options.scfa_lobby"));
    EXPECT_EQ(Num("return prefs.profile.profiles[1].options.other"), 2);
    EXPECT_TRUE(Bool("return prefs.profile.profiles[2].options.scfa_reduce_motion"));
    EXPECT_TRUE(Bool(R"(
      for _, one in prefs.profile.profiles do
        for k in one.options or {} do
          if string.sub(k, 1, 6) == 'fafre_' then return false end
        end
      end
      return true
    )"));
    EXPECT_EQ(Num("return writes"), 1);

    RunUserInit("{ profile = { profiles = { { options = { scfa_menu_battle = false } } } } }");
    EXPECT_EQ(Num("return writes"), 0);
  }
} // namespace
