// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// ui_ScriptSeconds: an interface script that never comes back is ended with an error that names its place, whatever the
// loop is made of; a script that is only long, one that waits for the engine and one that isn't the interface's go on.

#include "LuaTestSupport.h"

#include "lua/LuaPrimitives.h"
#include "lua/LuaScriptWatch.h"
#include "platform/ThreadUsage.h"

#include <chrono>
#include <gtest/gtest.h>
#include <string>
#include <thread>

namespace moho
{
  extern float ui_ScriptSeconds;
  extern bool lua_TailDispatch; // LuaObjectBaseLib.inl
} // namespace moho

namespace
{
  using scfa_lua_tests::Contains;

  /**
   * The first minute after `Watch` allows six times this, and an end halves the next one's down to a second at least,
   * or to the limit itself when that is shorter.
   */
  constexpr float kLimit = 0.05f;
  constexpr double kLongerThanAnyLimit = 0.05 * 6 + 0.4;

  /**
   * Keeps the thread busy for `arg 1` seconds inside one engine function.
   */
  int Work(
    lua_State* const state
  )
  {
    const platform::ThreadClock clock = platform::ThreadClock::OfThisThread();
    const double end = clock.Seconds() + lua_tonumber(state, 1);
    while (clock.Seconds() < end) {}
    return 0;
  }

  int Sleep(
    lua_State* const state
  )
  {
    std::this_thread::sleep_for(std::chrono::duration<double>(lua_tonumber(state, 1)));
    return 0;
  }

  class LuaScriptWatch : public scfa_lua_tests::LuaFixture
  {
  protected:
    LuaScriptWatch()
    {
      moho::ui_ScriptSeconds = kLimit;
      lua::script_watch::WatchThisThread();
      lua::script_watch::Watch(L());
      lua_pushcclosure(L(), &Work, 0);
      lua_setglobal(L(), "work");
      lua_pushcclosure(L(), &Sleep, 0);
      lua_setglobal(L(), "sleep");
    }

    ~LuaScriptWatch() override
    {
      moho::ui_ScriptSeconds = 5.0f;
      moho::lua_TailDispatch = mTailDispatch;
    }

    /**
     * `source` ends, with the error, at line `line` of it, in each form of the interpreter.
     */
    void ExpectStopped(
      const std::string& source,
      const int line
    )
    {
      for (const bool tail : {false, true}) {
        moho::lua_TailDispatch = tail;
        const std::uint32_t before = lua::script_watch::Stops();
        const std::string error = ErrorOf(source);
        EXPECT_TRUE(Contains(error, "test(" + std::to_string(line) + "): stopped"))
          << source << "\nlua_TailDispatch " << tail << ": " << error;
        EXPECT_EQ(lua::script_watch::Stops(), before + 1) << source;
      }
      moho::lua_TailDispatch = mTailDispatch;
    }

  private:
    bool mTailDispatch = moho::lua_TailDispatch;
  };

  TEST_F(
    LuaScriptWatch,
    EveryKindOfEndlessLoopIsStopped
  )
  {
    ExpectStopped("local a = 1\nwhile true do end", 2);
    ExpectStopped("local a = 1\nwhile true do a = a + 1 end", 2);
    ExpectStopped("local a = 1\nrepeat a = a * 1 until a == 2", 2);
    ExpectStopped("\n\nfor i = 1, 2, 0.00000001 do end", 3);
    ExpectStopped("local t = {}\nwhile true do t.x = 1 t[1] = t.x end", 2);
    ExpectStopped("\nlocal function f(x) return x end while true do f(1) end", 2);
    ExpectStopped("local function f() return 1 end local function g()\nreturn g() end\ng()", 2);
    ExpectStopped("while true do local s = 'a' .. 'b' end", 1);
    ExpectStopped("while true do type(1) end", 1); // an engine function that the interpreter runs in place
    ExpectStopped("while true do string.len('a') end", 1);
    ExpectStopped("local t = {1}\nwhile true do for k, v in t do end end", 2);
  }

  TEST_F(
    LuaScriptWatch,
    ALoopInACoroutineIsStopped
  )
  {
    const std::uint32_t before = lua::script_watch::Stops();
    const std::string error =
      Str("local ok, why = coroutine.resume(coroutine.create(function()\nwhile true do end end)) return why");
    EXPECT_TRUE(Contains(error, "test(2): stopped")) << error;
    EXPECT_EQ(lua::script_watch::Stops(), before + 1);
  }

  TEST_F(
    LuaScriptWatch,
    AScriptThatCatchesTheErrorIsStoppedToo
  )
  {
    ExpectStopped("local function f()\nwhile true do end end\nwhile true do pcall(f) end", 3);
  }

  TEST_F(
    LuaScriptWatch,
    AThreadThatLoadsAGameIsWatchedBesideTheInterface
  )
  {
    for (const bool tail : {false, true}) {
      moho::lua_TailDispatch = tail;
      const std::uint32_t before = lua::script_watch::Stops();
      std::string error;
      std::uint32_t loadingStops = 0;
      bool watchedAfter = true;
      std::thread loading([&] {
        const std::string source = "local a = 1\nwhile true do a = a + 1 end";
        LuaPlus::LuaState other(LuaPlus::LuaState::LIB_BASE);
        lua_State* const loader = other.GetCState();
        {
          const lua::script_watch::LoadingScope scope(loader);
          const std::uint32_t loadingBefore = lua::script_watch::Stops();
          if (
            luaL_loadbuffer(loader, source.c_str(), source.size(), "=test") == 0 && LuaCallProtected(loader, 0, 0) != 0
          ) {
            error = lua_tostring(loader, -1);
          }
          loadingStops = lua::script_watch::Stops() - loadingBefore;
        }
        watchedAfter = lua::script_watch::Watching(loader);
      });
      // Long enough to run beside the loop above, and in many short calls: none of them is ended for it.
      for (int round = 0; round < 200; ++round) {
        EXPECT_EQ(Num("local n = 0 for i = 1, 20000 do n = n + 1 end return n"), 20000.0);
      }
      loading.join();
      EXPECT_TRUE(Contains(error, "test(2): stopped")) << error;
      EXPECT_EQ(loadingStops, 1u);
      EXPECT_FALSE(watchedAfter);
      EXPECT_EQ(lua::script_watch::Stops(), before);
    }
  }

  TEST_F(
    LuaScriptWatch,
    TheStateWorksOnAfterwards
  )
  {
    for (int round = 0; round < 3; ++round) {
      ExpectStopped("while true do end", 1);
      EXPECT_EQ(Num("local n = 0 for i = 1, 1000 do n = n + 1 end return n"), 1000.0);
    }
  }

  TEST_F(
    LuaScriptWatch,
    ALongCallOfTheEngineIsNotStopped
  )
  {
    const std::uint32_t before = lua::script_watch::Stops();
    EXPECT_EQ(Num("work(" + std::to_string(kLongerThanAnyLimit) + ") return 7"), 7.0);
    EXPECT_EQ(Num("sleep(" + std::to_string(kLongerThanAnyLimit) + ") return 7"), 7.0);
    EXPECT_EQ(lua::script_watch::Stops(), before);
  }

  TEST_F(
    LuaScriptWatch,
    ManyShortCallsAreNotAddedUp
  )
  {
    const std::uint32_t before = lua::script_watch::Stops();
    const platform::ThreadClock clock = platform::ThreadClock::OfThisThread();
    const double end = clock.Seconds() + kLongerThanAnyLimit;
    while (clock.Seconds() < end) {
      ASSERT_EQ(Num("local n = 0 for i = 1, 1000 do n = n + 1 end return n"), 1000.0);
    }
    EXPECT_EQ(lua::script_watch::Stops(), before);
  }

  TEST_F(
    LuaScriptWatch,
    ZeroSecondsAndOtherStatesAreNotWatched
  )
  {
    const std::string busy = "local n = 0 for i = 1, 16000000 do n = n + 1 end return 7";
    const std::uint32_t before = lua::script_watch::Stops();
    LuaPlus::LuaState other(LuaPlus::LuaState::LIB_BASE);
    EXPECT_FALSE(lua::script_watch::Watching(other.GetCState())); // as the simulation's
    EXPECT_TRUE(lua::script_watch::Watching(L()));
    std::thread([&] {
      EXPECT_FALSE(lua::script_watch::Watching(L()));
    }).join();
    moho::ui_ScriptSeconds = 0.0f;
    EXPECT_FALSE(lua::script_watch::Watching(L()));
    EXPECT_EQ(Num(busy), 7.0);
    EXPECT_EQ(lua::script_watch::Stops(), before);
  }

  TEST_F(
    LuaScriptWatch,
    HooksOfAWatchedStateStillRun
  )
  {
    EXPECT_GT(
      Num(
        "local n = 0 debug.sethook(function() n = n + 1 end, '', 100) for i = 1, 10000 do end debug.sethook() return n"
      ),
      50.0
    );
    EXPECT_EQ(lua_gethookmask(L()), 0);
    EXPECT_TRUE(lua::script_watch::Watching(L()));
    EXPECT_EQ(Num("debug.sethook(function() end, '', 100) return 1"), 1.0);
    ExpectStopped("while true do end", 1);
    EXPECT_EQ(Num("debug.sethook() return 1"), 1.0);
  }

  TEST_F(
    LuaScriptWatch,
    CallsAndErrorsInsideOneAnotherGiveTheSame
  )
  {
    EXPECT_EQ(
      Str(
        "local t = {3, 1, 2} table.sort(t, function(a, b) return a < b end)"
        " local ok, why = pcall(function() error('no', 0) end)"
        " local c = coroutine.wrap(function(a) local b = coroutine.yield(a + 1) return b * 2 end)"
        " return t[1] .. t[2] .. t[3] .. tostring(ok) .. string.sub(why, 1, 2) .. c(1) .. c(5)"
      ),
      "123falseno210"
    );
  }
} // namespace
