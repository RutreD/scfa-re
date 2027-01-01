// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: values no script means to give (no table where a list belongs, an infinite
// position or length, no object) are Lua errors or harmless, never a crash or an endless loop.
// tools/lua-badcalls finds such calls in a real game.

#include <limits>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/effects/rendering/IEffect.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/serialization/CPrefetchSet.h"
#include "../sim/LoneUnit.h"

namespace moho
{
  extern bool lua_FastTableLength;
  int cfunc_IEffectResizeEmitterCurve(lua_State* luaContext);
} // namespace moho

namespace
{
  using LuaPlus::LuaObject;
  using LuaPlus::LuaState;
  using scfa_lua_tests::Contains;

  int CountOfArgument(
    lua_State* const L
  )
  {
    lua_pushnumber(L, static_cast<float>(LuaObject(LuaState::CastState(L), 1).GetCount()));
    return 1;
  }

  int LengthOfArgument(
    lua_State* const L
  )
  {
    lua_pushnumber(L, static_cast<float>(LuaObject(LuaState::CastState(L), 1).GetN()));
    return 1;
  }

  class LuaBadArguments : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      lua_register(L(), "count_of", &CountOfArgument);
      lua_register(L(), "length_of", &LengthOfArgument);
    }
  };

  TEST_F(
    LuaBadArguments,
    OnlyATableHasALength
  )
  {
    for (const char* const read : {"count_of", "length_of"}) {
      const std::string name(read);
      EXPECT_EQ(Num("return " + name + "({1, 2, 3})"), 3.0);
      for (const char* const value : {"nil", "true", "5", "'text'", "print", "function() end"}) {
        EXPECT_TRUE(Contains(ErrorOf(name + "(" + value + ")"), "get length of")) << name << ' ' << value;
      }
    }
  }

  TEST_F(
    LuaBadArguments,
    AnEndlessListIsEmpty
  )
  {
    for (const char* const read : {"count_of", "length_of"}) {
      const std::string name(read);
      for (const char* const length : {"1 / 0", "-1 / 0", "0 / 0", "-7"}) {
        EXPECT_EQ(Num("return " + name + "({n = " + length + "})"), 0.0) << name << ' ' << length;
      }
      EXPECT_EQ(Num("return " + name + "({n = 1000000})"), 1000000.0);
    }
  }

  TEST_F(
    LuaBadArguments,
    TheTableFunctionsEndOnAnEndlessList
  )
  {
    EXPECT_EQ(Num("local calls = 0 table.foreachi({n = 1 / 0}, function() calls = calls + 1 end) return calls"), 0.0);
    EXPECT_TRUE(Bool("return table.remove({n = 1 / 0}, 1) == nil"));
    EXPECT_TRUE(Bool("table.sort({n = 1 / 0}, function() return false end) return true"));
  }

  TEST_F(
    LuaBadArguments,
    TablePositionsBelowEveryIntAreRefused
  )
  {
    const bool saved = moho::lua_FastTableLength;
    for (const bool fast : {false, true}) {
      moho::lua_FastTableLength = fast;
      EXPECT_TRUE(Contains(ErrorOf("table.insert({1, 2}, -1 / 0, 'x')"), "position out of range")) << fast;
      EXPECT_TRUE(Contains(ErrorOf("table.remove({1, 2}, -1 / 0)"), "position out of range")) << fast;
      EXPECT_EQ(Str("local t = {'a'} table.insert(t, -2, 'x') return t[-2] .. table.getn(t)"), "x2") << fast;
    }
    moho::lua_FastTableLength = saved;
  }

  TEST_F(
    LuaBadArguments,
    ATextTooLongForAnyGameIsNotRepeated
  )
  {
    EXPECT_TRUE(Contains(ErrorOf("string.rep(string.rep('x', 70000), 1000000000)"), "resulting string too large"));
    EXPECT_TRUE(Contains(ErrorOf("string.rep('xy', 2147483520)"), "resulting string too large"));
    EXPECT_TRUE(Contains(ErrorOf("string.rep('x', 2147483520)"), "resulting string too large"));
    EXPECT_EQ(Str("return string.rep('x', 1 / 0) .. string.rep('x', -1 / 0)"), ""); // as in the original game
    EXPECT_EQ(Num("return string.len(string.rep('x', 1000000))"), 1000000.0);
    EXPECT_EQ(Str("return string.rep('', 2147483647)"), "");
    EXPECT_EQ(Str("return string.rep('ab', -1) .. string.rep('ab', 0) .. string.rep('ab', 3)"), "ababab");
  }

  TEST_F(
    LuaBadArguments,
    UnpackOfAnEndlessSpanIsAnError
  )
  {
    EXPECT_TRUE(Contains(ErrorOf("table.unpack({1, 2}, -1 / 0)"), "too many results to unpack"));
    EXPECT_TRUE(Contains(ErrorOf("table.unpack({1, 2}, -1 / 0, 2147483520)"), "too many results to unpack"));
    EXPECT_EQ(Num("local a, b = table.unpack({1, 2}) return b"), 2.0);
  }

  TEST_F(
    LuaBadArguments,
    AnEngineFunctionHasNoLocalsToList
  )
  {
    EXPECT_TRUE(Contains(ErrorOf("debug.listlocals(print, 1)"), "Lua function expected"));
  }

  TEST_F(
    LuaBadArguments,
    TheFirstUpvalueIsOne
  )
  {
    (void)Run("local held = 7 function holder() return held end");
    EXPECT_EQ(Num("local name, value = debug.getupvalue(holder, 1) return value"), 7.0);
    for (const char* const index : {"0", "-1", "-2", "-1 / 0", "2"}) {
      const std::string at(index);
      EXPECT_TRUE(Bool("return debug.getupvalue(holder, " + at + ") == nil")) << at;
      EXPECT_TRUE(Bool("return debug.setupvalue(holder, " + at + ", 9) == nil")) << at;
    }
    EXPECT_EQ(Num("return holder()"), 7.0);
  }

  TEST_F(
    LuaBadArguments,
    AScriptTaskWithoutATickEnds
  )
  {
    const auto unit = scfa::tests::LoneUnit();
    const LuaObject none;
    (void)Run("meta = {}");
    unit->CreateLuaObject(state.GetGlobal("meta"), none, none, none);
    EXPECT_EQ(unit->CScriptObject::TaskTick(), -1); // 0 asks for another tick at once
  }

  TEST_F(
    LuaBadArguments,
    AnEffectWithoutCurvesHasNoneToResize
  )
  {
    moho::IEffect effect;
    const LuaObject none;
    (void)Run("meta = {}");
    effect.CreateLuaObject(state.GetGlobal("meta"), none, none, none);
    lua_register(L(), "ResizeEmitterCurve", &moho::cfunc_IEffectResizeEmitterCurve);
    effect.mLuaObj.PushStack(&state);
    lua_setglobal(L(), "effect");
    EXPECT_TRUE(Bool("return ResizeEmitterCurve(effect, 'SIZE_CURVE', 5) == effect"));
  }

  TEST_F(
    LuaBadArguments,
    NoStackIsThatLarge
  )
  {
    lua_pushnumber(L(), 1.0f); // with a used slot, a sum in 32 bits would wrap round
    EXPECT_EQ(lua_checkstack(L(), std::numeric_limits<int>::max()), 0);
    EXPECT_NE(lua_checkstack(L(), 10), 0);
    lua_pop(L(), 1);
  }

  TEST_F(
    LuaBadArguments,
    APrefetchSetFunctionNeedsItsObject
  )
  {
    lua_register(L(), "Update", &moho::cfunc_CPrefetchSetUpdate);
    lua_register(L(), "Reset", &moho::cfunc_CPrefetchSetReset);
    EXPECT_TRUE(Contains(ErrorOf("Update({}, {})"), "A game object is required"));
    EXPECT_TRUE(Contains(ErrorOf("Reset({})"), "A game object is required"));
  }

  TEST_F(
    LuaBadArguments,
    AnEntityWithoutABlueprintHasNoShooterCap
  )
  {
    const auto unit = scfa::tests::LoneUnit();
    const LuaObject none;
    (void)Run("meta = {}");
    unit->CreateLuaObject(state.GetGlobal("meta"), none, none, none);
    ASSERT_EQ(unit->BluePrint, nullptr);
    lua_register(L(), "ReachedMaxShooters", &moho::cfunc_EntityReachedMaxShooters);
    unit->mLuaObj.PushStack(&state);
    lua_setglobal(L(), "unit");
    EXPECT_FALSE(Bool("return ReachedMaxShooters(unit)"));
  }
} // namespace
