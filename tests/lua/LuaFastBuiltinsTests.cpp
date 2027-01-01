// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_FastBuiltins, lua_InlineNext, lua_QuickCalls and lua_TailDispatch: the same script gives the same text with and
// without them.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaRuntimeTypes.h"

namespace moho
{
  extern bool lua_FastBuiltins;
  extern bool lua_InlineNext;
  extern bool lua_QuickCalls;
  extern bool lua_TailDispatch;
} // namespace moho

namespace
{
  /**
   * Every case is a function whose results, or error, go into the text; `dump` also shows a function's locals.
   */
  constexpr const char* kScript = R"lua(
    local out = {}
    local function show(v)
      if type(v) == 'number' then return string.format('%.9g', v) end
      if type(v) == 'string' or type(v) == 'boolean' or type(v) == 'nil' then return tostring(v) end
      return type(v)
    end
    local function case(name, f, ...)
      local r = { pcall(f, unpack(arg)) }
      local text = name .. ':' .. table.getn(r)
      for i = 1, 8 do text = text .. ' ' .. show(r[i]) end
      table.insert(out, text)
    end
    local values = { 1, -1, 0, -0.0, 2.5, -2.5, 1e30, -1e30, 1e-30, 16777217, 1/0, -1/0, 0/0, '7.75', ' -3.2 ', 'x', '', true, false, {}, print,
      function() end, newproxy(), coroutine.create(function() end) }
    for i = 1, 24 do
      local v = values[i]
      case('type' .. i, function() local a, b, c = type(v) return a, b, c end)
      case('typetail' .. i, function() return type(v) end)
      case('typearg' .. i, function() return show(type(v)), type(type(v)) end)
      case('type2 ' .. i, function() local a = type(v, 1) return a, type(1, v), type(nil, nil, v) end)
      case('floor' .. i, function() local a, b = math.floor(v) return a, b end)
      case('floortail' .. i, function() return math.floor(v, 9.5) end)
      case('abs' .. i, function() local a, b = math.abs(v) return a, b, 1 / math.abs(v) end)
      for name, f in { sin = math.sin, cos = math.cos, atan = math.atan, sqrt = math.sqrt } do
        case(name .. i, function() local a, b = f(v) return a, b end)
        case(name .. 'tail' .. i, function() return f(v, 9.5) end)
      end
      for name, f in { min = math.min, max = math.max } do
        case(name .. 'one' .. i, function() local a, b = f(v) return a, b end)
        case(name .. 'first' .. i, function() return f(v, 2, -7) end)
        case(name .. 'last' .. i, function() return show(f(2, -7, v)), f(v, v) end)
        case(name .. 'zero' .. i, function() return 1 / f(0, v), 1 / f(v, -0.0) end)
      end
      case('statement' .. i, function() type(v) math.floor(v) math.abs(v) return v end)
      case('next' .. i, function() return next(v) end)
      case('nextkey' .. i, function() return next({ 5, 6, 7, k = 8 }, v) end)
      case('for' .. i, function() local n = 0 for k, w in v do n = n + 1 end return n end)
      case('pairs' .. i, function() local n = 0 for k, w in pairs(v) do n = n + 1 end return n end)
    end
    case('type0', function() return type() end)
    case('floor0', function() return math.floor() end)
    case('abs0', function() return math.abs() end)
    case('next0', function() return next() end)
    case('min0', function() return math.min() end)
    case('max0', function() return math.max() end)
    case('sin0', function() return math.sin() end)
    case('pairs0', function() return pairs() end)
    case('pairs4', function() local t = { 1 } local f, s, c, more = pairs(t, 'x') return f == next, s == t, c, more end)
    case('pairs1', function() local f = pairs({}) return f == next end)
    case('pairsopen', function() return unpack({ pairs({ 3 }) }) end)
    case('nextgone', function()
      local old = next
      local t = { 1, 2 }
      next = function() return nil end
      local n = 0
      for k, v in pairs(t) do n = n + 1 end
      for k, v in t do n = n + 1 end
      next = nil
      local fine, text = pcall(function() for k, v in t do n = n + 1 end end)
      next = old
      for k, v in pairs(t) do n = n + 1 end
      for k, v in t do n = n + 1 end
      return n, fine, text
    end)
    case('forkinds', function()
      local t, r = { 1, nil, 3, x = 1, y = 2, [2.5] = 3, [-1] = 4, [true] = 5, [1e9] = 6 }, ''
      for k, v in t do r = r .. tostring(k) .. '=' .. v .. ' ' end
      for k in t do r = r .. tostring(k) .. ' ' end
      return r
    end)
    case('fornested', function()
      local t, r = { a = 1, b = 2, c = 3, d = 4, 5, 6 }, ''
      for k in t do for q, w in t do if k == q then r = r .. tostring(k) .. w end end end
      return r
    end)
    case('forgrow', function() -- a new table under the running loop: the old key's node moves
      local t, n = { a = 1, b = 2, c = 3 }, 0
      for k, v in t do t[k] = nil t[k] = v n = n + 1 end
      return n
    end)
    case('forcollect', function()
      local t, n = {}, 0
      for i = 1, 40 do t['key' .. i] = i end
      for k, v in t do t[k] = nil n = n + v if v == 20 then collectgarbage() end end
      return n, next(t)
    end)
    case('callyield', function()
      local c = coroutine.wrap(function(a) local x, y = coroutine.yield(a, 1) return coroutine.yield(x, y, 2) end)
      local a, b, d = c('in')
      local e, f, g = c(3, 4)
      return a, b, d, e, f, g
    end)
    case('hookinside', function()
      local calls, returns = 0, 0
      local function hook(what) if what == 'call' then calls = calls + 1 else returns = returns + 1 end end
      local function inner(n) if n > 0 then return 1 + inner(n - 1) end return 0 end
      debug.sethook(hook, 'c')
      local a = inner(3) + math.floor(2.5)
      type(a)
      debug.sethook(hook, 'r')
      a = a + inner(2) + math.abs(-1)
      debug.sethook()
      inner(5)
      return a, calls, returns
    end)
    case('typeopen', function(...) return type(unpack(arg)) end, 1, 'a', {})
    case('typeopen0', function(...) return type(unpack(arg)) end)
    case('nextextra', function() return next({ 5, 6 }, 1, 'more', 'still') end)
    case('nextnil', function() local a, b, c, d = next({}) return a, b, c, d end)
    case('nextone', function() local a = next({ x = 1 }) return a end)
    case('nextlast', function() local t = { x = 1 } return next(t, 'x') end)
    case('nexthole', function() return next({ nil, nil, 3 }) end)
    case('nextcond', function() if next({}) == nil then return 'empty' end return 'full' end)
    case('nextwalk', function()
      local t, n, s = { 1, 2, 3, a = 4, b = 5, [2.5] = 6, [true] = 7 }, 0, 0
      local k, v = next(t)
      while k ~= nil do n = n + 1 s = s + v t[k] = nil k, v = next(t, k) end
      return n, s, next(t)
    end)
    case('for1', function() local r = '' for k in { 10, nil, 30, x = 'y' } do r = r .. tostring(k) end return r end)
    case('for3', function() local r = '' for k, v, w in { 10, 20 } do r = r .. k .. v .. tostring(w) end return r end)
    case('fornext', function() local r = '' for k, v in next, { 10, 20, 30 }, 1 do r = r .. k .. v end return r end)
    case('forbadkey', function() for k, v in next, { 10 }, 'none' do end end)
    case('forerase', function() local t, n = { 1, 2, 3, a = 1, b = 2, c = 3 }, 0 for k in t do t[k] = nil n = n + 1 end return n, next(t) end)
    case('replaced', function()
      local old = type
      type = function(v) return 'mine' end
      local a = type(1)
      type = old
      return a, type(1)
    end)
    case('meta', function()
      local t = setmetatable({}, { __call = function(self, v) return 'called', v end, __eq = function() return true end,
        __lt = function() return true end, __index = function(s, k) return k end })
      local u = setmetatable({}, getmetatable(t))
      return t(1), type(t), t == u, t < u, t.key
    end)
    local function deep(n) if n == 0 then return type(n) end local a = type(n) local r = deep(n - 1) return a .. string.len(r) end
    case('deep', deep, 150)
    case('overflow', function() local function f(n) return 1 + f(type(n)) end return pcall(f, 1) and 'fine' or 'stopped' end)
    case('coroutine', function()
      local c = coroutine.wrap(function(a) for i = 1, 3 do a = coroutine.yield(type(a), math.floor(i + 0.5)) end return next({ a }) end)
      return c(1), c('a'), c({}), c(nil), type(c)
    end)
    case('hook', function()
      local n, calls = 0, 0
      debug.sethook(function(what) if what == 'line' then n = n + 1 else calls = calls + 1 end end, 'crl')
      local a = type(1)
      local b = math.floor(1.5)
      for k in { 1, 2 } do a = a .. k end
      debug.sethook()
      return a, b, n, calls
    end)
    case('locals', function()
      local a, b = type({}), math.floor(9.75)
      local name, value = debug.getlocal(1, 1)
      return name, value, debug.getinfo(1, 'l').currentline
    end)
    return table.concat(out, '\n')
  )lua";

  class LuaFastBuiltins : public scfa_lua_tests::LuaFixture
  {
  protected:
    static void SetInPlace(
      const bool inPlace
    )
    {
      moho::lua_FastBuiltins = inPlace;
      moho::lua_InlineNext = inPlace;
      moho::lua_QuickCalls = inPlace;
    }

    std::string With(
      const bool inPlace,
      const bool tail
    )
    {
      SetInPlace(inPlace);
      moho::lua_TailDispatch = tail;
      return Str(kScript);
    }

    void TearDown() override
    {
      moho::lua_FastBuiltins = builtins_;
      moho::lua_InlineNext = next_;
      moho::lua_QuickCalls = quick_;
      moho::lua_TailDispatch = tail_;
      LuaFixture::TearDown();
    }

  private:
    bool builtins_ = moho::lua_FastBuiltins;
    bool next_ = moho::lua_InlineNext;
    bool quick_ = moho::lua_QuickCalls;
    bool tail_ = moho::lua_TailDispatch;
  };

  TEST_F(
    LuaFastBuiltins,
    SameTextWithAndWithout
  )
  {
    const std::string plain = With(false, false);
    ASSERT_GT(plain.size(), 5000u);
    EXPECT_EQ(plain, With(true, false));
    EXPECT_EQ(plain, With(false, true));
    EXPECT_EQ(plain, With(true, true));
    SetInPlace(false);
    moho::lua_QuickCalls = true; // each call with a frame, by its short form
    EXPECT_EQ(plain, Str(kScript));
  }

  /**
   * What a call leaves on the stack, stale slots above the top too: the collector reads those. Every case runs on a
   * thread of its own that begins at a chosen distance from the stack's end, once with calls and once in place.
   */
  constexpr const char* kStackCases = R"lua(
    local t = { 5, 6, k = 7 }
    local empty = {}
    local seen = function(a, b, c) end
    return {
      { function(v) local a = type(v) end, t },
      { function(v) local a, b, c = type(v) end, 1 },
      { function(v) type(v) end, 'text' },
      { function(v) return type(v) end, t },
      { function(v) return type(v), type(nil) end, true },
      { function(v) local a = type(v, 'second') end, 1 },
      { function(v) return type(1, 2, v) end, t },
      { function(v) return type(type(v)) end, t },
      { function(v) seen(type(v)) end, t },
      { function(v) seen(v, type(v, 1)) end, t },
      { function(v) return type() end, 1 },
      { function(v) return next(v) end, t },
      { function(v) local k = next(v) end, t },
      { function(v) local a, b, c, d = next(v) end, t },
      { function(v) return next(v) end, empty },
      { function(v) local a, b = next(v) end, empty },
      { function(v) return next(v, 2) end, t },
      { function(v) return next(v, 'k') end, t },
      { function(v) return next(v, 1, 'more', 'still') end, t },
      { function(v) return next(v, 'gone') end, t },
      { function(v) return next(v, 3) end, t },
      { function(v) return next(v) end, 5 },
      { function(v) return next() end, t },
      { function(v) seen(next(v)) end, t },
      { function(v) for k, w in next, v do end end, t },
      { function(v) for k in v do end end, t },
      { function(v) for k, w, x in next, v, 1 do end end, t },
      { function(v) for k in next, v, 'gone' do end end, t },
      { function(v) return math.floor(v) end, 2.75 },
      { function(v) local a, b = math.floor(v) end, -2.75 },
      { function(v) math.floor(v) end, 2.75 },
      { function(v) return math.floor(v, 'second') end, 2.75 },
      { function(v) return math.floor(v) end, '2.75' },
      { function(v) return math.floor(v) end, t },
      { function(v) return math.abs(v) end, -2.75 },
      { function(v) return math.floor(math.abs(v)) end, -2.75 },
      { function(v) seen(1, math.abs(v)) end, -2.75 },
      { function(v) do local a, b, c, d = 1, 1, 1, 1 end local k, w = next(v) end, t }, -- a key left in the slot
      { function(v) do local a, b, c, d = 'k', 'k', 'k', 'k' end seen(next(v)) end, t },
      { function(v) return math.sin(v) end, 2.75 },
      { function(v) local a, b = math.cos(v, 'second') end, 2.75 },
      { function(v) math.atan(v) end, 2.75 },
      { function(v) return math.sqrt(v) end, 2.75 },
      { function(v) return math.sqrt(v) end, '2.75' },
      { function(v) return math.sin(v) end, t },
      { function(v) return math.min(v, 1, 5) end, 2.75 },
      { function(v) local a, b = math.max(1, v) end, 2.75 },
      { function(v) seen(math.max(v)) end, 2.75 },
      { function(v) return math.min(1, 2, v) end, t },
      { function(v) return pairs(v) end, t },
      { function(v) local f, s = pairs(v, 1, 2) end, t },
      { function(v) local a, b, c, d, e = pairs(v) end, t },
      { function(v) pairs(v) end, t },
      { function(v) return pairs(v) end, 5 },
      { function(v) for k, w in pairs(v) do end end, t },
      { function(v) for k in pairs(v) do end end, t },
      { function(v) for k, w in v do seen(k, w) end end, t },
      { function(v) for k, w in v do end end, empty },
      { function(v) for k in v do end end, empty },
      { function(v) for k, w in next, v, 2 do end end, t },
      { function(v) for k, w in next, v, 'k' do end end, t },
      { function(v) for k in next, v, 'k' do end end, t },
      { function(v) for k, w in v do break end end, t },
      { function(v) if type(v) == 'table' then seen(v) end end, t },
      { function(v) if type(v) == 'table' then seen(v) end end, 1 },
      { function(v) local a = type(v) ~= 'number' end, 1 },
      { function(v) return type(v) == v end, 'string' },
    }
  )lua";

  struct StackAfter
  {
    std::vector<unsigned char> slots;
    std::ptrdiff_t top = 0;
    std::ptrdiff_t size = 0;
    bool failed = false;

    bool operator==(const StackAfter&) const = default;
  };

  /**
   * The tag and the value of the slot that byte `at` belongs to.
   */
  std::string At(
    const StackAfter& after,
    const std::size_t at
  )
  {
    std::array<std::uint32_t, 2> words{};
    if (at < after.slots.size()) {
      std::memcpy(words.data(), after.slots.data() + (at & ~std::size_t{7}), sizeof(words));
    }
    return std::to_string(words[0]) + ":" + std::to_string(words[1]);
  }

  /**
   * Runs `function(argument)` with `room` free slots before the stack's end.
   */
  StackAfter RunNearTheEnd(
    lua_State* const L,
    const LuaPlus::TObject& function,
    const LuaPlus::TObject& argument,
    const std::ptrdiff_t room
  )
  {
    const int before = lua_gettop(L);
    lua_State* const thread = lua_newthread(L);
    const std::ptrdiff_t size = thread->stacksize;
    for (LuaPlus::TObject* slot = thread->stack; slot < thread->stack + size; ++slot) {
      if (slot >= thread->top) {
        slot->tt = LUA_TNUMBER;
        slot->value.n = 777.0f;
      } else if (slot->tt == LUA_TNIL) { // a new stack's first nil has any value beside its tag
        slot->value.p = nullptr;
      }
    }
    thread->top = std::max(thread->top, thread->stack_last - room);
    *thread->top++ = function;
    *thread->top++ = argument;
    StackAfter after;
    try {
      lua_call(thread, 1, LUA_MULTRET);
    } catch (...) { // the error's text is new each time, and what it left is gone with the thread
      after.failed = true;
    }
    after.size = thread->stacksize;
    if (!after.failed) {
      after.top = thread->top - thread->stack;
      const auto* const bytes = reinterpret_cast<const unsigned char*>(thread->stack);
      // A grown stack's new slots hold whatever that memory held.
      const std::ptrdiff_t compared = std::max(after.top, std::min<std::ptrdiff_t>(thread->stacksize, size));
      after.slots.assign(bytes, bytes + sizeof(LuaPlus::TObject) * static_cast<std::size_t>(compared));
    }
    lua_settop(L, before);
    return after;
  }

  TEST_F(
    LuaFastBuiltins,
    SameStackSlots
  )
  {
    const LuaPlus::LuaObject cases = Run(kStackCases);
    ASSERT_TRUE(cases.IsTable());
    L()->l_G->GCthreshold = 0xFFFFFFFFu; // a collection clears the slots above a thread's top
    // The stack a new thread has decides how far from its end a call can begin.
    int run = 0;
    int failed = 0;
    int grown = 0;
    for (int index = 1; index <= 67; ++index) {
      const LuaPlus::LuaObject one = cases[index];
      ASSERT_TRUE(one.IsTable()) << index;
      const LuaPlus::LuaObject function = one[1];
      const LuaPlus::LuaObject argument = one[2];
      for (std::ptrdiff_t room = 3; room <= 45; ++room) {
        SetInPlace(false);
        const StackAfter called = RunNearTheEnd(L(), function.m_object, argument.m_object, room);
        SetInPlace(true);
        const StackAfter inPlace = RunNearTheEnd(L(), function.m_object, argument.m_object, room);
        const std::size_t differs =
          std::ranges::mismatch(called.slots, inPlace.slots).in1 - called.slots.begin(); // the first byte
        ASSERT_TRUE(called == inPlace) << "case " << index << ", " << room << " slots: slot "
                                       << differs / sizeof(LuaPlus::TObject) << " of "
                                       << called.slots.size() / sizeof(LuaPlus::TObject) << " differs ("
                                       << At(called, differs) << " and " << At(inPlace, differs) << "), top "
                                       << called.top << " and " << inPlace.top << ", size " << called.size << " and "
                                       << inPlace.size;
        ++run;
        failed += called.failed ? 1 : 0;
        grown += called.size > 45 ? 1 : 0;
      }
    }
    EXPECT_EQ(run, 67 * 43);
    EXPECT_EQ(failed, 10 * 43); // the cases that raise an error do so both ways
    EXPECT_GT(grown, 0);
  }
} // namespace
