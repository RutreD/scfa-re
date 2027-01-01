// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_Profile: what debug.profiledata reports, and that a state without a profile has nothing of it.

#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaRuntimeTypes.h"

namespace moho
{
  extern bool lua_Profile;      // LuaObjectBaseLib.inl
  extern bool lua_TailDispatch; // LuaObjectBaseLib.inl
} // namespace moho

namespace
{
  class LuaProfile : public scfa_lua_tests::LuaFixture
  {
  protected:
    void TearDown() override
    {
      moho::lua_Profile = false;
      moho::lua_TailDispatch = tail_;
      LuaFixture::TearDown();
    }

  private:
    bool tail_ = moho::lua_TailDispatch;
  };

  /**
   * `data(f)`: what is reported of the function f.
   */
  constexpr const char* kData = R"lua(
    function data(f)
      local all = debug.profiledata()
      for i = 1, table.getn(all), 7 do
        if all[i] == f then
          return { clocked = all[i + 1], here = all[i + 2], c = all[i + 3], lua = all[i + 4], yielded = all[i + 5],
            calls = all[i + 6] }
        end
      end
      return { calls = 0 }
    end
    function busy(n) local s = 0 for i = 1, n do s = s + i / 3 end return s end
    function leaf(n) return busy(n) + 1 end
    function twice(n) local a = leaf(n) local b = leaf(n) return a + b end
  )lua";

  TEST_F(
    LuaProfile,
    OffItIsEmptyAndNothingIsMeasured
  )
  {
    (void)Run(kData);
    EXPECT_EQ(Num("twice(10) return table.getn(debug.profiledata())"), 0.0);
    EXPECT_EQ(L()->l_G->hookmask, 0);
    EXPECT_EQ(Num("twice(10) return table.getn(debug.profiledata())"), 0.0);
    EXPECT_EQ(L()->l_G->hookmask, 0);
  }

  TEST_F(
    LuaProfile,
    CountsCallsAndDividesTheTime
  )
  {
    for (const bool tail : {false, true}) {
      moho::lua_TailDispatch = tail;
      moho::lua_Profile = true;
      (void)Run(kData);
      EXPECT_EQ(Num("return table.getn(debug.profiledata())"), 0.0); // it begins
      (void)Run("for i = 1, 25 do twice(2000) math.floor(i) type(i) end");
      EXPECT_EQ(Num("return data(twice).calls"), 25.0);
      EXPECT_EQ(Num("return data(leaf).calls"), 50.0);
      EXPECT_EQ(Num("return data(busy).calls"), 50.0);
      EXPECT_EQ(Num("return data(math.floor).calls"), 25.0);
      EXPECT_EQ(Num("return data(math.ceil).calls"), 0.0);
      EXPECT_TRUE(Bool(
        "local d = data(twice) return d.clocked > 0 and d.lua > d.here and d.c == 0 and d.yielded == 0 and "
        "math.abs(d.clocked - d.here - d.lua) < d.clocked / 100"
      ));
      EXPECT_TRUE(Bool("local d, e = data(busy), data(twice) return d.here > e.here and d.clocked <= e.clocked"));
      EXPECT_GE(Num("return data(type).calls"), 25.0);
      moho::lua_Profile = false;
      EXPECT_EQ(Num("return table.getn(debug.profiledata())"), 0.0); // it ends
      EXPECT_EQ(L()->l_G->hookmask, 0);
    }
  }

  TEST_F(
    LuaProfile,
    WaitingInACoroutineIsNotWork
  )
  {
    moho::lua_Profile = true;
    (void)Run(kData);
    (void)Run(R"lua(
      debug.profiledata()
      function waits() busy(10) coroutine.yield() busy(10) return 1 end
      function around() local r = waits() return r end
      local c = coroutine.wrap(around)
      c()
      busy(300000)
      c()
    )lua");
    EXPECT_TRUE(Bool(
      "local d, b = data(waits), data(busy) return d.calls == 1 and data(around).calls == 1 and "
      "d.yielded > b.here / 2 and d.here < d.yielded / 2"
    ));
    EXPECT_TRUE(Bool(
      "local d, w = data(around), data(waits) return d.yielded == w.yielded and d.lua < d.yielded / 2 and "
      "math.abs(d.clocked - d.yielded - d.here - d.lua - d.c) < d.clocked / 100"
    ));
  }

  TEST_F(
    LuaProfile,
    ErrorsAndTailCallsEndTheirFrames
  )
  {
    moho::lua_Profile = true;
    (void)Run(kData);
    (void)Run(R"lua(
      debug.profiledata()
      function fails(n) if n == 0 then error('stop') end fails(n - 1) return 1 end
      function tail(n) if n == 0 then return busy(5) end return tail(n - 1) end
      for i = 1, 10 do pcall(fails, 4) tail(6) end
    )lua");
    EXPECT_EQ(Num("return data(fails).calls"), 50.0);
    EXPECT_EQ(Num("return data(tail).calls"), 70.0);
    EXPECT_TRUE(Bool("local d = data(tail) return d.clocked >= 0 and d.here >= 0"));
    EXPECT_TRUE(Bool("local d = data(pcall) return d.calls == 10 and d.clocked < 60"));
  }

  /**
   * A hook of a script sees the same calls with a profile and without one, and reads back what it has set.
   */
  TEST_F(
    LuaProfile,
    HooksOfScriptsStayAsTheyAre
  )
  {
    constexpr const char* kHooked = R"lua(
      local text = {}
      local function hook(what, line) table.insert(text, what .. tostring(line)) end
      local function f(n) if n > 0 then return 1 + f(n - 1) end return 0 end
      for i, mask in { 'c', 'r', 'cr', 'l', 'crl' } do
        debug.sethook(hook, mask)
        f(2)
        local h, m, n = debug.gethook()
        debug.sethook()
        table.insert(text, m .. n .. tostring(h == hook))
      end
      local h, m, n = debug.gethook()
      table.insert(text, tostring(h) .. m .. n)
      return table.concat(text, ' ')
    )lua";
    const std::string plain = Str(kHooked);
    EXPECT_GT(plain.size(), 200u);
    moho::lua_Profile = true;
    (void)Run("debug.profiledata()");
    EXPECT_EQ(plain, Str(kHooked));
    moho::lua_Profile = false;
    (void)Run("debug.profiledata()");
    EXPECT_EQ(L()->l_G->hookmask, 0);
    EXPECT_EQ(plain, Str(kHooked));
  }

  TEST_F(
    LuaProfile,
    AHookThatIsSetStaysWhenTheProfileBeginsAndEnds
  )
  {
    (void)Run("calls = 0 debug.sethook(function() calls = calls + 1 end, 'c')");
    const int mask = L()->l_G->hookmask;
    ASSERT_NE(mask, 0);
    moho::lua_Profile = true;
    (void)Run("debug.profiledata()");
    EXPECT_NE(L()->l_G->hookmask, mask);
    const double before = Num("return calls");
    EXPECT_GT(Num("math.floor(1) return calls"), before);
    moho::lua_Profile = false;
    (void)Run("debug.profiledata()");
    EXPECT_EQ(L()->l_G->hookmask, mask);
  }
} // namespace
