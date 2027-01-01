// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_DeepIndex, lua_QuickReturns and lua_TypeTests: chains of `__index` tables, returns below a function whose locals
// a closure uses, and type tests give the same text with each of them alone, with all and with none.

#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace moho
{
  extern bool lua_DeepIndex;
  extern bool lua_QuickReturns;
  extern bool lua_TailDispatch;
  extern bool lua_TypeTests;
} // namespace moho

namespace
{
  constexpr const char* kChains = R"lua(
    local out = {}
    local function say(...)
      local text = ''
      for i = 1, arg.n do text = text .. (type(arg[i]) == 'table' and 'table' or tostring(arg[i])) .. ' ' end
      table.insert(out, text)
    end
    local function chain(length, last)
      local at = last
      for i = 1, length do
        at = setmetatable({ ['own' .. i] = i }, { __index = at })
      end
      return at
    end
    local calls = 0
    local asked = setmetatable({}, { __index = function(t, k) calls = calls + 1 return k .. calls end })
    local fails = setmetatable({}, { __index = function(t, k) error('no ' .. k, 0) end })
    local function read(t)
      local key, other = 'name', 'gone'
      local a, b, c, d = t.name, t[key], t.gone, t[other]
      local e = t.name and 1 or 2
      local f = 0
      if t.gone then f = 1 end
      if not t.gone then f = f + 2 end
      if t.gone == nil then f = f + 4 end
      local g = t[3]
      return a, b, c, d, e, f, g, t.own1, t.own2, t.own17
    end
    local function method(t) return t:name(1) end
    local function environment(t)
      local f = function() local a = name local b = gone return a, b end
      setfenv(f, t)
      return f()
    end
    for round = 1, 3 do
      for length = 0, 24 do
        for which, last in { { name = 'far' }, {}, { name = false }, asked, fails, 'text', 7 } do
          local t = chain(length, last)
          for again = 1, 2 do
            say(length, which, pcall(read, t))
            say(length, which, pcall(method, t))
            if type(t) == 'table' then say(length, which, pcall(environment, t)) end
          end
        end
      end
    end
    for size = 1, 20 do -- a ring of tables: the general way's error
      local first = setmetatable({}, {})
      getmetatable(first).__index = chain(size - 1, first)
      say('ring', size, pcall(read, first))
      say('ring', size, pcall(method, first))
    end
    do -- a table at the end that gets and loses what is behind it
      local last = setmetatable({}, {})
      local t = chain(3, last)
      say('none', read(t))
      getmetatable(last).__index = { name = 'late' }
      say('late', read(t))
      getmetatable(last).__index = nil
      say('gone', read(t))
      rawset(getmetatable(last), '__index', { name = 'raw' })
      say('raw', read(t))
      setmetatable(last, { __index = { gone = 'other' } })
      say('other', read(t))
      setmetatable(last, nil)
      say('nil', read(t))
      last.name = 'here'
      say('here', read(t))
      last.name = nil
      say('away', read(t))
      collectgarbage()
      say('collected', read(t))
    end
    return table.concat(out, '\n')
  )lua";

  constexpr const char* kReturns = R"lua(
    local out = {}
    local function say(...)
      local text = ''
      for i = 1, arg.n do text = text .. tostring(arg[i]) .. ' ' end
      table.insert(out, text)
    end
    local function wipe(a, b, c, d, e, f) a, b, c, d, e, f = 9, 9, 9, 9, 9, 9 return a end
    local function first(a, b) return function() a = a + 1 return a, b end end
    local function second(a, b) return function() b = b + 1 return a, b end end
    local function none() end
    local function one(x) return x end
    local function many(x) return x, x, x, 4 end
    local function pass(...) return unpack(arg) end
    local function work(depth)
      local kept, name = depth, 'kept'
      local function bump(n) kept = kept + n return kept, n end
      local late = {}
      for i = 1, 3 do
        local each = i * 10
        late[i] = function() each = each + 1 return each + kept end
        local a, b, c = none(i)
        local d, e = one(i)
        local f, g = many(i)
        say(a, b, c, d, e, f, g, bump(i))
        say(one(each), (many(each)), pass(many(each)))
      end
      local f, s = first(1, 2), second(3, 4)
      wipe()
      say('closed', f())
      say('closed', s())
      wipe()
      say('closed', f())
      say('closed', s())
      if depth > 0 then
        local deeper = work(depth - 1)
        say('deeper', deeper[1](), deeper[2](), deeper[3](), kept)
      end
      if coroutine.running and coroutine.running() then say('back', coroutine.yield(kept, name)) end
      say('late', late[1](), late[2](), late[3](), kept)
      local ok, text = pcall(function() local mine = kept error(one(mine) .. name, 0) end)
      say(ok, text, kept)
      return late
    end
    work(3)
    for turn = 1, 2 do
      local co = coroutine.create(function(d) local outer = d local f = function() return outer end work(d) return f() end)
      for i = 1, 6 do say(coroutine.resume(co, 2)) end
    end
    local events = {}
    local function hook(what) table.insert(events, what) end
    local held = 1
    local function hold() return held end
    debug.sethook(hook, 'cr')
    one(hold())
    debug.sethook()
    say(table.concat(events, ' '))
    local function deep(n) local mine = n local f = function() return mine end if n == 0 then return f end return deep(n - 1), f() end
    say(type(deep(120)), (deep(50))())
    return table.concat(out, '\n')
  )lua";

  constexpr const char* kTypes = R"lua(
    local out = {}
    local values = { 1, 'text', true, false, {}, print, function() end, newproxy(), coroutine.create(function() end) }
    values[0] = nil
    local mine = 'num' .. 'ber'
    for i = 0, 10 do
      local v = values[i]
      local r = ''
      if type(v) == 'nil' then r = r .. 'a' end
      if type(v) == 'number' then r = r .. 'b' else r = r .. 'B' end
      if type(v) ~= 'number' then r = r .. 'c' end
      if type(v) == 'string' then r = r .. 'd' end
      if type(v) == 'boolean' then r = r .. 'e' end
      if type(v) == 'table' then r = r .. 'f' end
      if type(v) == 'function' then r = r .. 'g' end
      if type(v) == 'userdata' then r = r .. 'h' end
      if type(v) == 'thread' then r = r .. 'i' end
      if type(v) == 'cfunction' then r = r .. 'j' end
      if type(v) == mine then r = r .. 'k' end
      if 'number' == type(v) then r = r .. 'l' end
      if type(v) == 5 then r = r .. 'm' end
      if type(v) == nil then r = r .. 'n' end
      if type(v) == true then r = r .. 'o' end
      if type(v) == type(i) then r = r .. 'p' end
      if type(v) == 'table' or type(v) == 'string' then r = r .. 'q' end
      if not (type(v) == 'table') then r = r .. 'r' end
      local equal, kept = type(v) == 'number', type(v)
      local x = type(v, 'number') == 'number'
      local y = type(v)
      if v == 'number' then r = r .. 's' end -- not what was just asked for
      while type(v) == 'number' do v = 'done' end
      table.insert(out, r .. tostring(equal) .. kept .. tostring(x) .. y .. type(v))
    end
    local old = type
    type = function(v) return 'number' end
    if type('x') == 'number' then table.insert(out, 'replaced') end
    type = old
    if type('x') == 'number' then table.insert(out, 'not put back') end
    type = nil
    local ok, text = pcall(function() if type(1) == 'number' then return 1 end end)
    type = old
    table.insert(out, tostring(ok) .. text)
    -- a global, a move and a call that don't belong together: no argument; often, until the global's place is known
    local function bare(f) local w = f local g = print local a = w() return a end
    local function tested(f) local w = f local g = print local a = w() == 'nil' return a end
    for turn = 1, 200 do
      local fine, name = pcall(bare, turn < 100 and newproxy or type)
      if turn > 98 then table.insert(out, tostring(fine) .. type(name)) end
      fine, name = pcall(tested, turn < 100 and newproxy or type)
      if turn > 98 then table.insert(out, tostring(fine) .. type(name)) end
    end
    local seen = 0
    debug.sethook(function() seen = seen + 1 end, 'cr')
    if type(1) == 'number' then seen = seen + 100 end
    debug.sethook()
    table.insert(out, tostring(seen))
    local function deep(n) if type(n) == 'number' and n > 0 then return 1 + deep(n - 1) end return 0 end
    table.insert(out, tostring(deep(180)))
    table.insert(out, tostring(pcall(function() local function f(n) if type(n) == 'number' then return 1 + f(n + 1) end end f(1) end)))
    return table.concat(out, '\n')
  )lua";

  class LuaShortWays : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LuaFixture::SetUp();
      moho::lua_TailDispatch = true;
    }

    static void Set(
      const int ways
    )
    {
      moho::lua_DeepIndex = (ways & 1) != 0;
      moho::lua_QuickReturns = (ways & 2) != 0;
      moho::lua_TypeTests = (ways & 4) != 0;
    }

    void Compare(
      const char* const script,
      const std::size_t least
    )
    {
      Set(0);
      const std::string plain = Str(script);
      EXPECT_GT(plain.size(), least) << plain;
      for (const int ways : {1, 2, 4, 7}) {
        Set(ways);
        const std::string shortened = Str(script);
        std::size_t at = 0;
        while (at < plain.size() && at < shortened.size() && plain[at] == shortened[at]) {
          ++at;
        }
        const std::size_t from = at < 80 ? 0 : at - 80;
        EXPECT_TRUE(plain == shortened) << "ways " << ways << "\nplain " << plain.substr(from, 200) << "\nshort "
                                        << shortened.substr(from, 200);
      }
    }

    void TearDown() override
    {
      moho::lua_DeepIndex = deep_;
      moho::lua_QuickReturns = returns_;
      moho::lua_TypeTests = types_;
      moho::lua_TailDispatch = tail_;
      LuaFixture::TearDown();
    }

  private:
    bool deep_ = moho::lua_DeepIndex;
    bool returns_ = moho::lua_QuickReturns;
    bool types_ = moho::lua_TypeTests;
    bool tail_ = moho::lua_TailDispatch;
  };

  TEST_F(
    LuaShortWays,
    ChainsOfIndexTables
  )
  {
    Compare(kChains, 20000u);
  }

  TEST_F(
    LuaShortWays,
    ReturnsBelowACapturedLocal
  )
  {
    Compare(kReturns, 1500u);
  }

  TEST_F(
    LuaShortWays,
    TypeTests
  )
  {
    Compare(kTypes, 150u);
  }
} // namespace
