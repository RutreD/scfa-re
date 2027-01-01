// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_FastSort: table.sort makes the same comparisons in the same order, leaves the same tables, errors, memory and
// stack slots with and without it.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaRuntimeTypes.h"

namespace moho
{
  extern bool lua_FastSort;
  extern bool lua_TailDispatch;
} // namespace moho

namespace
{
  /**
   * Every case sorts a table and writes down what its order function was asked, the table afterwards and the error.
   */
  constexpr const char* kScript = R"lua(
    local out = {}
    local seed = 7
    local function random(n) -- the same numbers every time
      seed = math.mod(seed * 171 + 11213, 30269)
      return math.mod(seed, n) + 1
    end
    local function show(v)
      if type(v) == 'table' then return 't' .. tostring(rawget(v, 'k')) end
      return (string.gsub(tostring(v), '0x%x+', 'x'))
    end
    local asked
    local function noted(f)
      return function(a, b)
        table.insert(asked, show(a) .. '<' .. show(b))
        return f(a, b)
      end
    end
    local function case(name, t, f, last)
      asked = {}
      local ok, err = pcall(table.sort, t, f)
      local text = name .. ' ' .. tostring(ok) .. ' ' .. show(err) .. ' asked '
        .. table.getn(asked) .. ' ' .. table.concat(asked, ' ') .. ' left'
      for i = -2, (last or table.getn(t)) + 3 do text = text .. ' ' .. show(rawget(t, i)) end
      table.insert(out, text)
    end
    local function numbers(n, range)
      local t = {}
      for i = 1, n do t[i] = random(range or 1000) end
      return t
    end
    local function objects(n, range)
      local t = {}
      for i = 1, n do t[i] = { k = random(range or 1000) } end
      return t
    end
    local less = function(a, b) return a < b end
    local byKey = function(a, b) return a.k < b.k end

    for _, n in { 0, 1, 2, 3, 4, 5, 7, 12, 40, 150 } do
      for _, range in { 1, 3, 1000 } do
        case('plain', numbers(n, range))
        case('less', numbers(n, range), noted(less))
        case('greater', numbers(n, range), noted(function(a, b) return a > b end))
        case('or equal', numbers(n, range), noted(function(a, b) return a <= b end))
        case('field', objects(n, range), noted(byKey))
        case('any', numbers(n, range), noted(function() return random(2) == 1 end))
        case('nil', numbers(n, range), noted(function(a, b) if a < b then return 'yes' end end))
        case('nothing', numbers(n, range), noted(function() end))
        case('true', numbers(n, range), noted(function() return true end))
        case('zero', numbers(n, range), noted(function(a, b) return a < b and 0 end))
      end
    end
    local words = {}
    for i = 1, 60 do words[i] = string.rep(string.char(96 + random(5)), random(4)) end
    case('words', words)
    case('mixed', { 'b', 2, 'a', 1, 'c', 3, 'a' })
    case('nan', { 3, 0/0, 1, 0/0, 2, 5, 4 })
    case('tables', { {}, {}, {} })
    case('nils in the middle', { 3, nil, 1, 2 })

    local mt = { __lt = function(a, b) table.insert(asked, show(a) .. '<' .. show(b)) return a.k < b.k end }
    local t = objects(40)
    for _, v in t do setmetatable(v, mt) end
    case('__lt', t)
    case('__lt from an order function', t, function(a, b) return b < a end)
    mt.__lt = function(a, b) error('no order') end
    case('__lt that fails', t)
    case('table with a metatable', setmetatable(numbers(30), { __index = function() return 1 end,
      __newindex = function() error('never asked') end }), noted(less))

    -- not in the array: single keys, and a count from outside
    local far = {}
    for i = 40, 1, -1 do far[i] = random(100) end
    case('hash', far, noted(less))
    local short = { 5, 4, 3, 2, 1 }
    table.setn(short, 8)
    case('longer than it is', short, noted(function(a, b) return tostring(a) < tostring(b) end), 8)
    short = { 5, 4, 3, 2, 1 }
    table.setn(short, 3)
    case('shorter than it is', short, noted(less), 5)
    case('n as a field', { 9, 8, 7, 6, n = 3 }, noted(less), 5)
    for _, n in { 0/0, 1099511627776, -1e300, 1e300, -2147483649, -1, 0, 2.9 } do
      case('n without a place in an int', { 9, 8, 7, 6, n = n }, noted(less), 5)
    end

    -- an order function that changes the table it sorts
    for _, change in {
      function(t) t[random(30)] = nil end,
      function(t) t[random(30)] = random(100) end,
      function(t) t[100 + random(500)] = random(100) end,
      function(t) for i = 1, 200 do t[1000 + i] = i end for i = 1, 200 do t[1000 + i] = nil end end,
      function(t) table.remove(t) end,
      function(t) table.insert(t, 1, 50) end,
      function(t) setmetatable(t, { __index = function() return 0 end }) end,
    } do
      local t, calls = numbers(30, 100), 0
      case('changed', t, noted(function(a, b)
        calls = calls + 1
        if math.mod(calls, 9) == 0 then change(t) end
        return (a or 0) < (b or 0)
      end), 40)
    end

    -- order functions of every kind
    case('varargs', numbers(20), function(...) table.insert(asked, arg.n .. arg[1] .. arg[2]) return arg[1] < arg[2] end)
    case('more parameters', numbers(20), noted(function(a, b, c, d) return c == nil and d == nil and a < b end))
    case('fewer parameters', numbers(20), function(a) return a < 500 end)
    case('more results', numbers(20), function(a, b) return a < b, 1, 2, 3 end)
    case('C function', numbers(9), rawequal)
    case('C function that fails', numbers(9), string.rep)
    case('callable', numbers(20), setmetatable({}, { __call = function(self, a, b) return a < b end }))
    case('not callable', numbers(9), {})
    case('a number', numbers(9), 5)
    case('false', numbers(9), false)
    case('nothing to do', { 1 }, 5)
    case('tail call', objects(20), function(a, b) return byKey(b, a) end)
    case('closure', numbers(20), noted(function(a, b) local f = function() return a < b end return f() end))
    case('goes round', numbers(20), function(a, b) for i = 1, 3 do if a < b then return true end end return false end)

    -- errors, at a chosen comparison
    for _, at in { 1, 2, 3, 4, 17 } do
      local calls = 0
      case('fails', numbers(20), noted(function(a, b)
        calls = calls + 1
        if calls == at then error('stop at ' .. at) end
        return a < b
      end))
      calls = 0
      case('fails with a table', numbers(20), function(a, b)
        calls = calls + 1
        if calls == at then error({}) end
        return a < b
      end)
      calls = 0
      case('compares nil', numbers(20), function(a, b)
        calls = calls + 1
        if calls == at then return a < nil end
        return a < b
      end)
    end
    local kept
    case('a captured variable closes', numbers(9), function(a, b)
      kept = function() return a end
      if a > 100 then error('out') end
      return a < b
    end)
    table.insert(out, show(kept and kept()))

    -- coroutines: a sort inside one works, a yield out of an order function does not
    local c = coroutine.create(function() case('in a coroutine', numbers(20), noted(less)) return 'done' end)
    table.insert(out, show(coroutine.resume(c)) .. coroutine.status(c))
    c = coroutine.create(function() table.sort({ 3, 2, 1 }, function(a, b) coroutine.yield(a) return a < b end) end)
    local ok, err = coroutine.resume(c)
    table.insert(out, show(ok) .. show(err) .. coroutine.status(c))
    case('runs coroutines', numbers(20), function(a, b)
      return coroutine.wrap(function() coroutine.yield(a < b) end)()
    end)

    -- sorts inside sorts, down to the end of the C stack
    local function nested(depth)
      local t = { 3, 1, 2 }
      table.sort(t, function(a, b) if depth > 0 then nested(depth - 1) end return a < b end)
      return t[1] .. t[2] .. t[3]
    end
    table.insert(out, nested(4))
    local reached = 0
    local function endless(n)
      reached = math.max(reached, n)
      table.sort({ 2, 1 }, function(a, b) endless(n + 1) return a < b end)
    end
    ok, err = pcall(endless, 1)
    table.insert(out, show(ok) .. show(err) .. reached)
    local function deep(n) if n == 0 then return 0 end return 1 + deep(n - 1) end
    case('a deep order function', numbers(12), function(a, b) return deep(300) == 300 and a < b end)

    -- what a script can see of the frames
    case('traceback', numbers(4), function(a, b)
      table.insert(asked, debug.traceback('here'))
      local info = debug.getinfo(2, 'nSl')
      table.insert(asked, tostring(info.what) .. tostring(info.name) .. tostring(info.currentline))
      return a < b
    end)
    local lines, calls, returns = 0, 0, 0
    debug.sethook(function(what)
      if what == 'line' then lines = lines + 1 elseif what == 'call' then calls = calls + 1 else returns = returns + 1 end
    end, 'crl')
    table.sort(numbers(30), function(a, b)
      local x = a
      return x < b
    end)
    debug.sethook()
    table.insert(out, lines .. ' ' .. calls .. ' ' .. returns)
    local counted = 0
    debug.sethook(function() counted = counted + 1 end, '', 7)
    table.sort(numbers(30), less)
    debug.sethook()
    table.insert(out, 'counted ' .. counted)
    case('sets a hook', numbers(9), function(a, b)
      debug.sethook(function() table.insert(asked, 'hook') debug.sethook() end, 'l')
      return a < b
    end)

    return table.concat(out, '\n')
  )lua";

  /**
   * Collections fall between the same comparisons. This has a state of its own, as an error leaves a few bytes more or
   * less from one run to the next, with and without lua_FastSort.
   */
  constexpr const char* kGarbageScript = R"lua(
    local out, seed = {}, 7
    local t = {}
    for i = 1, 150 do
      seed = math.mod(seed * 171 + 11213, 30269)
      t[i] = seed
    end
    local weak = setmetatable({}, { __mode = 'v' })
    local grown, n = {}, 0
    for round = 1, 60 do
      table.sort(t, function(a, b)
        local gone = weak[1] == nil
        if gone then weak[1] = { string.rep('x', 200) } end
        table.insert(out, gone and 'g' or '-')
        local less = math.mod(a * round, 1009) < math.mod(b * round, 1009)
        if n == 1024 then grown, n = {}, 0 end
        n = n + 1
        grown[n] = true -- a table that grows starts no collection: the one after the call does
        return less
      end)
    end
    return table.concat(out)
  )lua";

  class LuaTableSort : public scfa_lua_tests::LuaFixture
  {
  protected:
    void TearDown() override
    {
      moho::lua_FastSort = fast_;
      moho::lua_TailDispatch = tail_;
      LuaFixture::TearDown();
    }

  private:
    bool fast_ = moho::lua_FastSort;
    bool tail_ = moho::lua_TailDispatch;
  };

  TEST_F(
    LuaTableSort,
    SameComparisonsTablesAndErrors
  )
  {
    struct Outcome
    {
      std::string text;
      std::size_t bytes;
    };
    const auto run = [](const char* const script, const bool fast, const bool tail) {
      moho::lua_FastSort = fast;
      moho::lua_TailDispatch = tail;
      LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
      lua_State* const L = fresh.GetCState();
      EXPECT_EQ(luaL_loadbuffer(L, script, std::char_traits<char>::length(script), "=test"), 0);
      lua_call(L, 0, 1);
      const char* const text = lua_tostring(L, -1);
      return Outcome{text != nullptr ? text : "", static_cast<std::size_t>(L->l_G->nblocks)};
    };
    for (const char* const script : {kScript, kGarbageScript}) {
      const Outcome plain = run(script, false, true);
      ASSERT_GT(plain.text.size(), 10'000u);
      if (script == kGarbageScript) {
        ASSERT_GT(std::ranges::count(plain.text, 'g'), 5);
      }
      for (const bool tail : {true, false}) {
        const Outcome fast = run(script, true, tail);
        const auto at = static_cast<std::size_t>(std::ranges::mismatch(plain.text, fast.text).in1 - plain.text.begin());
        const std::size_t from = plain.text.rfind('\n', at) + 1;
        ASSERT_EQ(plain.text.size(), at) << "tail " << tail << ", first difference in: "
                                         << plain.text.substr(from, std::min<std::size_t>(at - from + 60, 400))
                                         << "\nand: "
                                         << fast.text.substr(from, std::min<std::size_t>(at - from + 60, 400));
        EXPECT_EQ(plain.text.size(), fast.text.size());
        if (script == kGarbageScript) {
          EXPECT_EQ(plain.bytes, fast.bytes);
        }
      }
    }
  }

  /**
   * The collector reads the slots above a stack's top too. A sort that starts at any distance from the stack's end
   * leaves the same slots and has the stack grow the same.
   */
  TEST_F(
    LuaTableSort,
    SameStackSlots
  )
  {
    struct After
    {
      std::vector<unsigned char> slots;
      std::ptrdiff_t top = 0;
      std::ptrdiff_t size = 0;
      std::ptrdiff_t frames = 0;

      bool operator==(const After&) const = default;
    };
    const LuaPlus::LuaObject cases = Run(R"lua(
      local deep = function(n, f) if n == 0 then return 0 end return 1 + f(n - 1, f) end
      return {
        false,
        function(a, b) return a < b end,
        function(a, b) return a > b, a, b end,
        function(...) return arg[1] < arg[2] end,
        function(a, b) local c, d, e, f, g, h, i, j, k, l, m, n = a, b, a, b, a, b, a, b, a, b, a, b return c < n end,
        function(a, b) return deep(12, deep) == 12 and a < b end,
        function(a, b) if a == nil then local c, d, e, f, g, h = a, b, a, b, a, b return h end return a < b end,
        loadstring('return function(a, b) local c' .. string.rep(', d', 45) .. ' = a return c < b end')(),
      }
    )lua");
    ASSERT_TRUE(cases.IsTable());
    const LuaPlus::LuaObject sort = Run("return table.sort");
    lua_State* const L = this->L();
    L->l_G->GCthreshold = 0xFFFFFFFFu; // a collection clears the slots above a thread's top
    const auto run = [&](const LuaPlus::LuaObject& order, const std::ptrdiff_t room, const bool fast) {
      moho::lua_FastSort = fast;
      const LuaPlus::LuaObject table = Run("return { 9, 4, 7, 1, 8, 2, 6, 3, 5, 7, 7, 1 }");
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
      *thread->top++ = sort.m_object;
      const std::ptrdiff_t tableAt = thread->top - thread->stack;
      *thread->top++ = table.m_object;
      if (order.IsFunction()) {
        *thread->top++ = order.m_object;
      }
      lua_call(thread, order.IsFunction() ? 2 : 1, 0);
      After after;
      after.size = thread->stacksize;
      after.frames = thread->size_ci;
      after.top = thread->top - thread->stack;
      // A grown stack's new slots hold what that memory held. The sorted table and those of `...` are new each time.
      const std::ptrdiff_t compared = std::max(after.top, std::min<std::ptrdiff_t>(thread->stacksize, size));
      for (LuaPlus::TObject* slot = thread->stack + tableAt; slot < thread->stack + compared; ++slot) {
        if (slot->tt == LUA_TTABLE) {
          slot->value.p = nullptr;
        }
      }
      const auto* const bytes = reinterpret_cast<const unsigned char*>(thread->stack);
      after.slots.assign(bytes, bytes + sizeof(LuaPlus::TObject) * static_cast<std::size_t>(compared));
      lua_settop(L, before);
      return after;
    };
    int grown = 0;
    for (int index = 1; index <= 8; ++index) {
      const LuaPlus::LuaObject order = cases[index];
      for (std::ptrdiff_t room = 4; room <= 70; ++room) {
        const After plain = run(order, room, false);
        const After fast = run(order, room, true);
        ASSERT_TRUE(plain == fast) << "order function " << index << ", " << room << " slots: first byte "
                                   << std::ranges::mismatch(plain.slots, fast.slots).in1 - plain.slots.begin() << " of "
                                   << plain.slots.size() << ", top " << plain.top << " and " << fast.top << ", size "
                                   << plain.size << " and " << fast.size << ", frames " << plain.frames << " and "
                                   << fast.frames;
        grown += plain.size > 45 ? 1 : 0;
      }
    }
    EXPECT_GT(grown, 0);
  }
} // namespace
