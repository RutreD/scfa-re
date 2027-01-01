// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// LUA_MethodDoesNothing: which method calls the engine can leave out because they would change nothing.
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaCallGate.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "lua/LuaRuntimeTypes.h"

namespace
{
  class LuaEmptyMethod : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * `code` makes the global `object`; whether its method `name` does nothing.
     */
    [[nodiscard]] bool DoesNothing(
      const std::string& code,
      const char* const name = "Method"
    )
    {
      Run(code);
      return moho::LUA_MethodDoesNothing(state.GetGlobal("object"), name);
    }
  };

  TEST_F(
    LuaEmptyMethod,
    AnEmptyBodyDoesNothing
  )
  {
    EXPECT_TRUE(DoesNothing("object = { Method = function(self) end }"));
    EXPECT_TRUE(DoesNothing("object = { Method = function(self, a, b) return end }"));
    EXPECT_TRUE(DoesNothing("object = { Method = function(self) return self end }"));
  }

  TEST_F(
    LuaEmptyMethod,
    ABodyWithAnyStepMayDoSomething
  )
  {
    EXPECT_FALSE(DoesNothing("object = { Method = function(self) self.Count = 1 end }"));
    EXPECT_FALSE(DoesNothing("object = { Method = function(self) print(self) end }"));
    EXPECT_FALSE(DoesNothing("object = { Method = function(self) local a end }"));
    EXPECT_FALSE(DoesNothing("object = { Method = function(self, ...) end }")) << "it makes the table of its arguments";
    EXPECT_FALSE(DoesNothing("object = { Method = print }")) << "a C function";
    EXPECT_FALSE(DoesNothing("object = { Method = 1 }")) << "the call fails and is logged";
    EXPECT_FALSE(DoesNothing("object = { Method = false }"));
  }

  TEST_F(
    LuaEmptyMethod,
    AMissingMethodDoesNothing
  )
  {
    EXPECT_TRUE(DoesNothing("object = {} name = 'Method'"));
    EXPECT_FALSE(DoesNothing("object = {}", "ANameNoScriptHasUsed")) << "the call would make its string";
  }

  TEST_F(
    LuaEmptyMethod,
    TheClassesAreSearchedAsACallDoes
  )
  {
    const std::string classes = "local base = { Method = function(self) %s end } base.__index = base "
                                "local class = setmetatable({}, base) class.__index = class "
                                "object = setmetatable({}, class) ";
    const auto with = [&classes](const std::string& body) {
      std::string code = classes;
      return code.replace(code.find("%s"), 2, body);
    };
    EXPECT_TRUE(DoesNothing(with("")));
    EXPECT_FALSE(DoesNothing(with("self.Count = 1")));
    EXPECT_FALSE(DoesNothing(with("") + "object.Method = function(self) self.Count = 1 end"));
    EXPECT_TRUE(DoesNothing(with("self.Count = 1") + "object.Method = function(self) end"));
    EXPECT_FALSE(DoesNothing("object = setmetatable({}, { __index = function(t, k) return nil end }) name = 'Method'"))
      << "the lookup itself runs a function";
  }

  TEST_F(
    LuaEmptyMethod,
    ACallThatWouldStartACollectionIsNotLeftOut
  )
  {
    ASSERT_TRUE(DoesNothing("object = { Method = function(self) end }"));
    const LuaPlus::LuaObject object = state.GetGlobal("object");
    global_State* const g = L()->l_G;
    const auto threshold = g->GCthreshold;
    g->GCthreshold = g->nblocks;
    EXPECT_FALSE(moho::LUA_MethodDoesNothing(object, "Method"));
    g->GCthreshold = threshold;
    EXPECT_TRUE(moho::LUA_MethodDoesNothing(object, "Method"));
  }

  TEST_F(
    LuaEmptyMethod,
    AHookSeesEveryCall
  )
  {
    ASSERT_TRUE(DoesNothing("object = { Method = function(self) end }"));
    L()->l_G->hookmask = 1;
    EXPECT_FALSE(DoesNothing("object = { Method = function(self) end }"));
    L()->l_G->hookmask = 0;
  }

  TEST_F(
    LuaEmptyMethod,
    WhatIsNoTableIsLeftToTheCall
  )
  {
    EXPECT_FALSE(DoesNothing("object = nil name = 'Method'"));
    EXPECT_FALSE(moho::LUA_MethodDoesNothing(LuaPlus::LuaObject{}, "Method"));
  }
} // namespace
