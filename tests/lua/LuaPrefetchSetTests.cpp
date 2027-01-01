// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// CPrefetchSet:Update in a program without graphics: a mod's sim script that names pictures runs on, as in the game.

#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/serialization/CPrefetchSet.h"

namespace
{
  struct LuaPrefetchSet : scfa_lua_tests::LuaFixture
  {
    /**
     * The error of a script that updates a prefetch set with `kinds`; empty: it ran on.
     */
    std::string ErrorWith(
      const std::string& kinds
    )
    {
      lua_pushstring(L(), "UpdateSet");
      lua_pushcclosure(L(), [](lua_State* const lua) -> int {
        moho::CPrefetchSet set;
        LuaPlus::LuaState* const caller = lua->stateUserData;
        set.Update(LuaPlus::LuaObject(LuaPlus::LuaStackObject(caller, 1)), caller);
        return 0;
      }, 0);
      lua_settable(L(), LUA_GLOBALSINDEX);
      Run("message = '' local ok, text = pcall(UpdateSet, " + kinds + ") if not ok then message = tostring(text) end");
      return Str("return message");
    }
  };

  TEST_F(
    LuaPrefetchSet,
    ThePictureKindsNeedNoGraphics
  )
  {
    EXPECT_EQ(ErrorWith("{ d3d_textures = {}, batch_textures = {} }"), "");
  }

  TEST_F(
    LuaPrefetchSet,
    AnUnknownKindIsStillAnError
  )
  {
    EXPECT_NE(
      ErrorWith("{ d3d_textures = {}, sounds = {} }").find("Unknown type of resource in prefetch set: sounds"),
      std::string::npos
    );
  }
} // namespace
