// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A script of a simulation that was left is ended wherever it is, in each form of the interpreter, while the scripts of
// other threads and those that run afterwards go on as if nothing had been asked.

#include "LuaTestSupport.h"

#include "lua/LuaScriptEnd.h"

#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <thread>

namespace moho
{
  extern bool lua_TailDispatch; // LuaObjectBaseLib.inl
} // namespace moho

namespace
{
  using scfa_lua_tests::Contains;

  constexpr const char* kEnded = "ended, because the game was left";

  class LuaScriptEnd : public scfa_lua_tests::LuaFixture
  {
  protected:
    ~LuaScriptEnd() override
    {
      moho::lua_TailDispatch = mTailDispatch;
    }

    /**
     * Runs `source` on a thread of its own with a state of its own, asks for its end after a moment, gives its error.
     */
    static std::string EndedWith(
      const std::string& source
    )
    {
      lua::script_end::SWish wish;
      std::atomic<bool> runs{false};
      std::string error;
      std::thread sim([&] {
        const lua::script_end::ThreadScope scope(wish);
        LuaPlus::LuaState own(LuaPlus::LuaState::LIB_BASE);
        lua_State* const state = own.GetCState();
        if (luaL_loadbuffer(state, source.c_str(), source.size(), "=test") == 0) {
          runs = true;
          if (LuaCallProtected(state, 0, 0) != 0) {
            error = lua_tostring(state, -1);
          }
        }
      });
      while (!runs) {
        std::this_thread::yield();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      {
        const lua::script_end::Request request(wish);
        sim.join();
      }
      EXPECT_GE(wish.ended.load(), 1u) << source;
      return error;
    }

    void ExpectEnded(
      const std::string& source
    )
    {
      for (const bool tail : {false, true}) {
        moho::lua_TailDispatch = tail;
        const std::string error = EndedWith(source);
        EXPECT_TRUE(Contains(error, kEnded)) << source << "\nlua_TailDispatch " << tail << ": " << error;
      }
    }

  private:
    bool mTailDispatch = moho::lua_TailDispatch;
  };

  TEST_F(
    LuaScriptEnd,
    EveryKindOfEndlessLoopEnds
  )
  {
    ExpectEnded("while true do end");
    ExpectEnded("local a = 1 repeat a = a * 1 until a == 2");
    ExpectEnded("for i = 1, 2, 0.000000001 do end");
    ExpectEnded("local function f(x) return x end while true do f(1) end");
    ExpectEnded("local function g() return g() end g()");
    ExpectEnded("while true do type(1) end");
    ExpectEnded("local t = {{a = {b = true}}} while true do if t[1].a.b == true then t[1].a.c = t[1].a.d end end");
    ExpectEnded("local t = {1} while true do for k, v in t do end end");
  }

  TEST_F(
    LuaScriptEnd,
    AScriptThatCatchesErrorsEndsToo
  )
  {
    ExpectEnded("local function f() while true do end end while true do pcall(f) end");
    ExpectEnded("while true do coroutine.resume(coroutine.create(function() while true do end end)) end");
  }

  /**
   * A line or count hook has an instruction table of its own.
   */
  TEST_F(
    LuaScriptEnd,
    AScriptWithADebugHookEndsToo
  )
  {
    ExpectEnded("debug.sethook(function() end, 'l') while true do end");
    ExpectEnded("debug.sethook(function() end, '', 100) while true do end");
  }

  TEST_F(
    LuaScriptEnd,
    OtherThreadsAndLaterScriptsGoOn
  )
  {
    for (const bool tail : {false, true}) {
      moho::lua_TailDispatch = tail;
      lua::script_end::SWish other;
      lua::script_end::SWish mine;
      const lua::script_end::ThreadScope scope(mine);
      const std::string count = "local n = 0 for i = 1, 20000 do n = n + 1 end return n";
      std::atomic<bool> stop{false};
      std::thread asks([&] {
        while (!stop) { // on and off beside the running script
          const lua::script_end::Request request(other);
          std::this_thread::yield();
        }
      });
      for (int round = 0; round < 200; ++round) {
        EXPECT_EQ(Num(count), 20000.0);
      }
      stop = true;
      asks.join();
      EXPECT_EQ(other.ended.load(), 0u);
      EXPECT_EQ(mine.ended.load(), 0u);

      {
        const lua::script_end::Request request(mine);
        EXPECT_TRUE(Contains(ErrorOf(count), kEnded));
      }
      EXPECT_EQ(Num(count), 20000.0);
    }
  }
} // namespace
