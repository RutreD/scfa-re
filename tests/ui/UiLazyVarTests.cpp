// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: when the engine may leave out a set of a layout value (moho/ui/UiLazyVar.h).

#include <string>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ui/UiLazyVar.h"

namespace
{
  /**
   * Whether the table `source` returns counts as holding `value` plainly.
   */
  bool Holds(
    const char* const source,
    const float value
  )
  {
    LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
    lua_State* const L = state.GetCState();
    if (
      luaL_loadbuffer(L, source, std::char_traits<char>::length(source), "=lazyvar") != 0 ||
      LuaCallProtected(L, 0, 1) != 0
    ) {
      ADD_FAILURE() << "lua error in: " << source;
      return false;
    }
    const LuaPlus::LuaObject table(&state, -1);
    const int top = lua_gettop(L);
    const bool holds = moho::UiLazyVarHoldsPlain(&state, table, value);
    EXPECT_EQ(lua_gettop(L), top) << "the check left values on the Lua stack";
    return holds;
  }

  /**
   * Stand-ins for the engine's own OnDirty handler and for some other C function. Their bodies differ, as a linker
   * may give two functions with the same code one address.
   */
  int EngineHook(
    lua_State*
  )
  {
    return 0;
  }

  int OtherHook(
    lua_State* const L
  )
  {
    lua_pushnumber(L, 7);
    return 1;
  }

  /**
   * Whether a set of the table `source` returns would call no OnDirty handler; the script sees the two hooks above
   * as the globals EngineHook (a closure with one upvalue, as the engine's is) and OtherHook.
   */
  bool CallsNothing(
    const std::string& source
  )
  {
    LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
    lua_State* const L = state.GetCState();
    lua_pushstring(L, "EngineHook");
    lua_pushnumber(L, 1);
    lua_pushcclosure(L, &EngineHook, 1);
    lua_settable(L, LUA_GLOBALSINDEX);
    lua_pushstring(L, "OtherHook");
    lua_pushcclosure(L, &OtherHook, 0);
    lua_settable(L, LUA_GLOBALSINDEX);
    if (luaL_loadbuffer(L, source.c_str(), source.size(), "=lazyvar") != 0 || LuaCallProtected(L, 0, 1) != 0) {
      ADD_FAILURE() << "lua error in: " << source;
      return false;
    }
    const LuaPlus::LuaObject table(&state, -1);
    const int top = lua_gettop(L);
    const bool nothing = moho::UiLazyVarSetCallsNothing(&state, table, &EngineHook);
    EXPECT_EQ(lua_gettop(L), top) << "the check left values on the Lua stack";
    return nothing;
  }

  TEST(
    UiLazyVar,
    APlainNumberIsHeld
  )
  {
    // FAF's lazyvar.lua: value in slot 1, used-by table in slot 6
    EXPECT_TRUE(Holds("local v = { 12.5 } v[5] = {} v[6] = {} return v", 12.5f));
    // the original game's: value in slot 1, named fields
    EXPECT_TRUE(Holds("local v = { 12.5 } v.uses = {} v.used_by = {} return v", 12.5f));
    EXPECT_TRUE(Holds("return { 0 }", 0.0f));
  }

  TEST(
    UiLazyVar,
    AnotherNumberIsNotHeld
  )
  {
    EXPECT_FALSE(Holds("return { 12.5 }", 12.0f));
    // a zero of the other sign is another value
    EXPECT_FALSE(Holds("return { 0 }", -0.0f));
  }

  TEST(
    UiLazyVar,
    AValueWithAFunctionBehindItIsNotHeld
  )
  {
    // FAF's lazyvar.lua keeps the function in slot 4, the original game's in `compute`
    EXPECT_FALSE(Holds("local v = { 12.5 } v[4] = function() return 12.5 end return v", 12.5f));
    EXPECT_FALSE(Holds("local v = { 12.5 } v.compute = function() return 12.5 end return v", 12.5f));
  }

  TEST(
    UiLazyVar,
    ADirtyOrOddValueIsNotHeld
  )
  {
    // dirty: slot 1 is nil until the value is worked out
    EXPECT_FALSE(Holds("local v = {} v[4] = function() return 1 end return v", 1.0f));
    EXPECT_FALSE(Holds("return {}", 0.0f));
    EXPECT_FALSE(Holds("return { '12.5' }", 12.5f));
    EXPECT_FALSE(Holds("return 12.5", 12.5f));
  }

  TEST(
    UiLazyVar,
    ASetWithNobodyListeningCallsNothing
  )
  {
    EXPECT_TRUE(CallsNothing("local v = { 1 } v[6] = {} return v"));
    EXPECT_TRUE(CallsNothing("local v = { 1 } v.used_by = {} return v"));
    // users without a handler, in both layouts
    EXPECT_TRUE(CallsNothing("local u = { 2 } u[6] = {} local v = { 1 } v[6] = { [u] = true } return v"));
    EXPECT_TRUE(CallsNothing("local u = { 2 } u.used_by = {} local v = { 1 } v.used_by = { [u] = true } return v"));
    EXPECT_FALSE(CallsNothing("return 1"));
  }

  TEST(
    UiLazyVar,
    AnOnDirtyHandlerIsHeard
  )
  {
    // the value's own handler, set on the table or reached through its metatable
    EXPECT_FALSE(CallsNothing("local v = { 1 } v[6] = {} v.OnDirty = function() end return v"));
    EXPECT_FALSE(
      CallsNothing("local v = { 1 } v[6] = {} return setmetatable(v, { __index = { OnDirty = function() end } })")
    );
    // a held user's handler, and one two steps away
    const std::string user = "local u = { 2 } u[6] = {} u.OnDirty = function() end ";
    EXPECT_FALSE(CallsNothing(user + "local v = { 1 } v[6] = { [u] = true } return v"));
    EXPECT_FALSE(
      CallsNothing(user + "local m = { 3 } m[6] = { [u] = true } local v = { 1 } v[6] = { [m] = true } return v")
    );
    EXPECT_FALSE(CallsNothing(
      "local u = { 2 } u.used_by = {} u.OnDirty = function() end local v = { 1 } v.used_by = { [u] = true } return v"
    ));
  }

  TEST(
    UiLazyVar,
    TheEnginesOwnHandlerDoesNotCount
  )
  {
    EXPECT_TRUE(CallsNothing("local v = { 1 } v[6] = {} v.OnDirty = EngineHook return v"));
    EXPECT_FALSE(CallsNothing("local v = { 1 } v[6] = {} v.OnDirty = OtherHook return v"));
    // a control's observer among the users, and a script's handler behind it
    const std::string observer = "local o = { 2 } o[6] = {} o.OnDirty = EngineHook ";
    EXPECT_TRUE(CallsNothing(observer + "local v = { 1 } v[6] = { [o] = true } return v"));
    EXPECT_FALSE(CallsNothing(
      observer +
      "local u = { 3 } u[6] = {} u.OnDirty = function() end o[6][u] = true "
      "local v = { 1 } v[6] = { [o] = true } return v"
    ));
  }

  TEST(
    UiLazyVar,
    AHandlerBehindAValueNotHeldIsNotCalled
  )
  {
    // lazyvar.lua stops at a user that waits to be worked out: its handler was called when it lost its value
    EXPECT_TRUE(
      CallsNothing("local u = {} u[6] = {} u.OnDirty = function() end local v = { 1 } v[6] = { [u] = true } return v")
    );
    EXPECT_TRUE(CallsNothing(
      "local u = { 2 } u[6] = {} u.OnDirty = function() end local m = {} m[6] = { [u] = true } "
      "local v = { 1 } v[6] = { [m] = true } return v"
    ));
  }

  TEST(
    UiLazyVar,
    ALongChainOfUsersIsNotFollowedToItsEnd
  )
  {
    const std::string chain = "local v = { 1 } v[6] = {} local last = v "
                              "for i = 1, N do local u = { i } u[6] = {} last[6][u] = true last = u end return v";
    const auto with = [&chain](const int users) {
      std::string source = chain;
      source.replace(source.find('N'), 1, std::to_string(users));
      return source;
    };
    // the value itself counts as one
    EXPECT_TRUE(CallsNothing(with(moho::kUiLazyVarWalkLimit - 1)));
    EXPECT_FALSE(CallsNothing(with(moho::kUiLazyVarWalkLimit)));
  }
} // namespace
