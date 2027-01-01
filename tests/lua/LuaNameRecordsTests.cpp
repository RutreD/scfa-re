// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_NameRecords: reads, writes and method calls by name do the same with the records and without them, also when what
// a record remembers of the last read is wrong.

#include <gtest/gtest.h>

#include <string>

#include "LuaTestSupport.h"
#include "lua/LuaNameRecords.h"
#include "lua/LuaRuntimeTypes.h"

namespace moho
{
  extern bool lua_NameRecords; // LuaObjectBaseLib.inl
  extern bool lua_JoinedOps;   // LuaObjectBaseLib.inl
} // namespace moho

namespace
{
  class LuaNameRecords : public scfa_lua_tests::LuaFixture
  {
  protected:
    void TearDown() override
    {
      moho::lua_NameRecords = records_;
      moho::lua_JoinedOps = joined_;
      LuaFixture::TearDown();
    }

  private:
    bool records_ = moho::lua_NameRecords;
    bool joined_ = moho::lua_JoinedOps;
  };

  constexpr const char* kScript = R"lua(
    local out = {}
    local function say(...) for i = 1, arg.n do table.insert(out, tostring(arg[i])) end end
    local module = { refA = 'keyA', refB = 'keyB', refN = 3, sub = { deep = { deeper = 'end' } } }
    local data = { keyA = 1, keyB = 2, [3] = 'three', sub = 'sub' }
    local base = { inherited = 'from base', refC = 'keyC' }
    base.__index = base
    setmetatable(module, base)
    local function method(self, a) return self.name, a end
    local class = { method = method, name = 'class' }
    class.__index = class
    local object = setmetatable({ own = method }, class)
    local function round(names)
      local r = module.refA
      say(data[module.refA], data[module.refB], data[module.refN], data[module.none], data[module.refC])
      say(module.sub.deep.deeper, module.inherited, module.missing, object.name, object:method(r), object:own(2))
      for i, name in names do module.refA = name say(data[module.refA]) end
      module.refA = r
      if module.sub then say('sub') end
      if not module.none then say('none') end
      module.new = (module.new or 0) + 1
      data.keyB = data.keyB + 1
      object.name = object.name .. '.'
      say(module.new, data.keyB, object.name)
    end
    for i = 1, 5 do
      round({ 'keyB', 'keyA', 'gone' .. i, 'keyC', 'key' .. 'B' })
      if i == 2 then data.keyC = 'now' end
      if i == 3 then module.none = 'keyA' data.keyA = nil end
      if i == 4 then collectgarbage() end
    end
    local function text(f) local fine, message = pcall(f) return string.gsub(tostring(message), '\n.*', '') end
    say(text(function() return module.none.x.y end), text(function() return data[module.sub.gone].x end))
    say(text(function() object:nothing() end), text(function() local n = 5 return n.name end))
    say(string.len(string.format('%s', 'abc')), ('x').len == nil)
    return table.concat(out, ' ')
  )lua";

  TEST_F(
    LuaNameRecords,
    SameTextWithAndWithout
  )
  {
    moho::lua_NameRecords = false;
    const std::string plain = Str(kScript);
    ASSERT_GT(plain.size(), 500u);
    for (const bool joined : {true, false}) {
      moho::lua_JoinedOps = joined;
      moho::lua_NameRecords = true;
      EXPECT_EQ(plain, Str(kScript));
      moho::lua_NameRecords = false;
      EXPECT_EQ(plain, Str(kScript));
    }
  }

#if INTPTR_MAX != INT32_MAX
  /**
   * The hash that a record remembers for a string is only a guess: with every guess wrong the reads are right, and they
   * put the right one there.
   */
  TEST_F(
    LuaNameRecords,
    AWrongGuessFindsTheSame
  )
  {
    moho::lua_NameRecords = true;
    moho::lua_JoinedOps = true;
    const LuaPlus::LuaObject read = Run(R"lua(
      local module = { ref = 'key', other = 'absent' }
      local data = {}
      for i = 1, 200 do data['name' .. i] = i end
      data.key = 'found'
      return function() return data[module.ref], data[module.other] end
    )lua");
    ASSERT_TRUE(read.IsFunction());
    Proto* const proto = static_cast<GCObject*>(read.m_object.value.p)->cl.l.p;
    ASSERT_NE(proto->runConstants, nullptr);
    const auto call = [&] {
      lua_State* const state = L();
      *state->top++ = read.m_object;
      lua_call(state, 0, 2);
      const std::string text = std::string(lua_type(state, -2) == LUA_TSTRING ? lua_tostring(state, -2) : "?") +
        (lua_type(state, -1) == LUA_TNIL ? " nil" : " ?");
      lua_settop(state, -3);
      return text;
    };
    EXPECT_EQ(call(), "found nil");
    int guesses = 0;
    for (std::uint32_t wrong = 1; wrong <= 300; ++wrong) {
      for (int index = 0; index < proto->sizek; ++index) {
        lua::name_records::SRecord& named = lua::name_records::Of(proto->runConstants, index);
        guesses += named.value != 0u ? 1 : 0;
        named.valueHash += wrong;
      }
      ASSERT_EQ(call(), "found nil") << wrong;
    }
    EXPECT_EQ(guesses, 2 * 300);
    for (int index = 0; index < proto->sizek; ++index) {
      const lua::name_records::SRecord& named = lua::name_records::Of(proto->runConstants, index);
      ASSERT_EQ(proto->k[index].tt, LUA_TSTRING);
      EXPECT_EQ(named.name, static_cast<std::uint32_t>(proto->k[index].value.b));
      EXPECT_EQ(named.hash, static_cast<const TString*>(proto->k[index].value.p)->hash);
      EXPECT_EQ(named.valueHash, static_cast<const TString*>(lua::PointerFromBits(named.value))->hash);
    }
  }

  /**
   * `pairs` and `for k, v in t` find the global `next` through the string that a function remembers. When that string
   * was freed, its memory may be another name by now, here that of another global.
   */
  TEST_F(
    LuaNameRecords,
    TheGlobalNextIsToldByItsText
  )
  {
    (void)Run("function asked() local f = pairs({}) local n = 0 for k, v in { 5, 6 } do n = n + v end return f, n end");
    const LuaPlus::LuaObject function = state.GetGlobal("asked");
    Proto* const proto = static_cast<Proto*>(static_cast<GCObject*>(function.m_object.value.p)->cl.l.p);
    EXPECT_EQ(Str("local f, n = asked() return tostring(f == next) .. n"), "true11");
    for (const char* const other : {"type", "next"}) {
      lua_pushstring(L(), other);
      const auto* const string = static_cast<const TString*>((L()->top - 1)->value.p);
      proto->nextName = LuaPointerWord(string);
      proto->nextHash = static_cast<std::uint32_t>(string->hash);
      lua_settop(L(), -2);
      EXPECT_EQ(Str("local f, n = asked() return tostring(f == next) .. n"), "true11") << other;
    }
  }
#endif
} // namespace
