// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_GlobalCache: a function that has remembered where its globals are reads the same as one that looks them up,
// whatever happens to its environment, the environment's metatable and the table behind `__index` in between.

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaGcIncremental.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/sim/SimArchiveMode.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"

#if SCFA_ARCH_64BIT

namespace moho
{
  extern bool lua_GlobalCache;
  extern bool lua_GlobalCacheCheck;
  extern bool lua_TailDispatch;
} // namespace moho

namespace
{
  constexpr const char* kScript = R"lua(
    local lines = {}
    local function out(name, ...)
      local text = name
      for i = 1, arg.n do
        text = text .. ' ' .. (type(arg[i]) == 'table' and 'table' or type(arg[i]) == 'function' and 'function' or tostring(arg[i]))
      end
      table.insert(lines, text)
    end
    local function within(f, e) setfenv(f, e) return f end
    -- Reads until the function remembers, then once more.
    local function warm(f)
      for i = 1, 80 do f() end
      return f()
    end
    local globals = getfenv(1)
    local mt = { __index = globals }
    local function env(t) return setmetatable(t or {}, mt) end

    do -- values change, go and come back
      local read = within(function() return a, b, first, second end, env({ a = 1 }))
      globals.first, globals.second = 10, 20
      out('start', warm(read))
      getfenv(read).a = 2
      globals.first = 11
      out('changed', read())
      getfenv(read).a = nil
      globals.first = nil
      out('gone', read())
      out('still gone', warm(read))
      globals.a = 5
      out('behind it', read())
      getfenv(read).a = false
      globals.first = 12
      out('back', read())
      rawset(getfenv(read), 'first', 'own')
      out('shadowed', read())
      rawset(getfenv(read), 'first', nil)
      out('no longer', read())
      getfenv(read).b = 'late'
      getfenv(read).second = 'late too'
      out('late', warm(read))
      globals.a, globals.first, globals.second = nil, nil, nil
      out('empty', read())
    end

    do -- an environment without a value of its own gets one, loses it and gets it again
      globals.only = 'global'
      local e = env()
      local read = within(function() return only end, e)
      out('global', warm(read))
      e.only = 'own'
      out('own', warm(read))
      e.only = nil
      setmetatable(e, mt) -- everything is looked up again, and the key's node is still there
      out('global again', warm(read))
      e.only = 'own again'
      out('own again', read())
      globals.only = nil
    end

    do -- every key that comes and goes: nodes move, are taken over, and the table grows
      for _, behind in { false, true } do
        local t = {}
        local e = behind and setmetatable({}, { __index = t }) or t
        local read = within(function() return k1, k2, k3, k4, k5, k6, k7, k8, k9, k10, k11, k12, k13, k14, k15, k16 end, e)
        local seed = 3
        for step = 1, 400 do
          seed = math.mod(seed * 171 + 11213, 30269)
          local key = 'k' .. math.mod(seed, 23)
          if math.mod(seed, 5) < 2 then t[key] = nil else t[key] = step end
          if math.mod(step, 3) == 0 then warm(read) end
          out(key, read())
        end
      end
    end

    do -- the same with what is in front of the values, and with the metatable's own keys
      local t = { x = 't.x', y = 't.y' }
      local m = { __index = t }
      local e = setmetatable({}, m)
      local read = within(function() return x, y, z end, e)
      out('behind', warm(read))
      m.__index = { x = 'u.x', z = 'u.z' }
      out('another table', read())
      out('remembered', warm(read))
      m.__index = function(_, key) return 'called ' .. key end
      out('a function', read())
      out('a function still', warm(read))
      m.__index = t
      warm(read)
      local gone = t
      gone = nil -- the slot keeps the table's address beside its type
      m.__index = gone
      out('nothing', read())
      out('nothing still', warm(read))
      m.__index = t
      out('the first again', read())
      out('and again', warm(read))
      for i = 1, 40 do
        m['key' .. i] = i
        out('grown', read())
        warm(read)
      end
      m.__index = { x = 'v.x' }
      out('after that', read())
      setmetatable(e, { __index = { y = 'w.y' } })
      out('another metatable', read())
      warm(read)
      setmetatable(e, nil)
      out('none', read())
      out('none still', warm(read))
      setmetatable(e, m)
      out('one', read())
      setmetatable(t, { __index = { z = 'two steps' } })
      m.__index = t
      out('two steps', warm(read))
      e.z = 'one step'
      out('one step', warm(read))
      e.z = nil
      out('two again', warm(read))
      local plain = { x = 1 }
      setfenv(read, plain)
      out('plain', warm(read))
      out('raw', rawget(e, 'x'), rawget(e, 'y'))
    end

    do -- one function, several environments
      local function make() return function() return name, other end end
      local readers = {}
      for i = 1, 6 do
        readers[i] = within(make(), env({ name = 'env ' .. i, other = math.mod(i, 2) == 0 and i or nil }))
      end
      globals.other = 'global'
      for round = 1, 30 do
        for i = 1, 6 do
          if math.mod(round, 7) == i then warm(readers[i]) end
          out('of many', readers[i]())
        end
      end
      globals.other = nil
      local setfenv, mod = setfenv, math.mod
      local function switches(a, b)
        local text = ''
        for i = 1, 60 do
          setfenv(1, mod(i, 20) < 10 and a or b)
          text = text .. value
        end
        return text
      end
      out('in the middle', switches({ value = 'a' }, { value = 'b' }))
    end

    do -- collections: tables go, and new ones get their addresses
      for i = 1, 60 do
        local behind = { far = 'far ' .. i }
        local reader = function() return near, far end
        setfenv(reader, setmetatable({ near = i }, { __index = behind }))
        out('new', reader())
        warm(reader)
        reader, behind = nil, nil
        if math.mod(i, 2) == 0 then collectgarbage() end
      end
      local kept = function() return thing, held, 1 end
      local weak = setmetatable({ thing = {}, held = {} }, { __mode = 'v' })
      local hold = weak.held
      setfenv(kept, weak)
      warm(kept)
      collectgarbage()
      out('weak', kept())
      for i = 1, 30 do weak['more' .. i] = hold end
      out('weak and grown', kept())
      local source = 'local n = 0 for i = 1, 40 do n = n + one end return n'
      for i = 1, 40 do
        out('loaded', within(loadstring(source), { one = i })())
        if math.mod(i, 10) == 0 then collectgarbage() end
      end
    end

    do -- coroutines, errors, and globals written by the reader
      globals.shared = 0
      local function count() shared = shared + 1 return shared end
      local threads = {}
      for i = 1, 4 do
        threads[i] = coroutine.create(function() while true do count() coroutine.yield(shared) end end)
      end
      for i = 1, 200 do
        local _, value = coroutine.resume(threads[math.mod(i, 4) + 1])
        if math.mod(i, 10) == 0 then out('thread', value, shared) end
      end
      local calls = function() return missing() end
      out('error', pcall(calls))
      for i = 1, 50 do pcall(calls) end
      globals.missing = function() return 'found' end
      out('found', pcall(calls))
      out('found still', warm(calls))
      globals.missing = nil
      out('error again', pcall(calls))
      globals.shared = nil
    end

    do -- the table of the globals itself: a metatable, a first `__index`, keys set without asking it, growth
      globals.there, globals.goes = 'there', 'goes'
      local inFile = within(function() return there, goes, absent, made end, env())
      local direct = within(function() return there, goes, absent, made end, globals)
      local function both(name) out(name, inFile()) out(name, direct()) warm(inFile) warm(direct) end
      both('plain globals')
      both('plain globals still')
      setmetatable(globals, { __index = function(_, key) return 'asked for ' .. key end })
      both('globals that answer')
      rawset(globals, 'absent', 'set')
      both('a key set raw')
      rawset(globals, 'absent', nil)
      globals.goes = nil
      both('keys gone')
      setmetatable(globals, { __newindex = function(t, key, value) rawset(t, key, 'changed ' .. value) end })
      globals.made = 'made'
      both('a key through __newindex')
      for i = 1, 200 do rawset(globals, 'filler' .. i, i) end
      both('grown')
      for i = 1, 200 do rawset(globals, 'filler' .. i, nil) end
      setmetatable(globals, nil)
      both('without the metatable')
      local bare = {}
      local late = within(function() return there, own end, setmetatable({}, bare))
      out('no __index', warm(late))
      rawset(bare, '__index', globals)
      out('a first __index', late())
      rawset(getfenv(late), 'own', 'own')
      out('own', warm(late))
      globals.there, globals.goes, globals.absent, globals.made = nil, nil, nil, nil
    end

    do -- coroutines whose functions have other environments, changed while they wait
      globals.place = 'globals'
      local threads, envs = {}, {}
      for i = 1, 3 do
        envs[i] = env({ place = 'thread ' .. i })
        threads[i] = coroutine.create(within(function()
          while true do
            local text = ''
            for n = 1, 40 do text = place end
            coroutine.yield(text)
          end
        end, envs[i]))
      end
      local function round(name)
        for i = 1, 3 do out(name, coroutine.resume(threads[i])) end
      end
      for i = 1, 5 do round('in turn') end
      envs[1].place = nil
      rawset(envs[2], 'place', 'raw')
      setmetatable(envs[3], { __index = { place = 'unused' } })
      envs[3].place = nil
      round('changed while they waited')
      local function wandering()
        for i = 1, 12 do
          local text = ''
          setfenv(1, envs[math.mod(i, 3) + 1])
          for n = 1, 40 do text = place end
          yield(text)
        end
      end
      for i = 1, 3 do envs[i].yield, envs[i].setfenv, envs[i].math, envs[i].envs = coroutine.yield, setfenv, math, envs end
      setfenv(wandering, envs[1])
      local thread = coroutine.create(wandering)
      for i = 1, 14 do out('wanders', coroutine.resume(thread)) end
      -- A coroutine with its own table of globals: what it loads reads from there.
      local loads = coroutine.create(function()
        local source = 'local text = "" for i = 1, 40 do text = place end return text'
        for i = 1, 4 do
          setfenv(0, i < 3 and { place = 'the thread\'s ' .. i } or globals)
          coroutine.yield(loadstring(source)())
        end
      end)
      for i = 1, 5 do out('loads', coroutine.resume(loads)) end
      out('here', loadstring('return place')())
      globals.place = nil
    end

    -- the collections come at the same allocation
    local gone = {}
    local watch = setmetatable({}, { __mode = 'v' })
    for i = 1, 6000 do
      if watch[1] == nil then
        table.insert(gone, tostring(i))
        watch[1] = { tostring(i) }
      end
      local filler = { i, { i } }
    end
    out('collections', table.concat(gone, ' '))
    return table.concat(lines, '\n')
  )lua";

  class LuaGlobalCache : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      if (!moho::lua_TailDispatch) {
        GTEST_SKIP() << "no lua_TailDispatch in this build";
      }
      moho::lua_GlobalCache = true;
      moho::lua_GlobalCacheCheck = false;
    }

    void TearDown() override
    {
      moho::lua_GlobalCache = cache_;
      moho::lua_GlobalCacheCheck = check_;
      LuaFixture::TearDown();
    }

    static std::string RunIn(
      lua_State* const L,
      const char* const script
    )
    {
      const int top = lua_gettop(L);
      EXPECT_EQ(luaL_loadbuffer(L, script, std::char_traits<char>::length(script), "=test"), 0);
      lua_call(L, 0, 1);
      const char* const text = lua_tostring(L, -1);
      std::string result = text != nullptr ? text : "";
      lua_settop(L, top);
      return result;
    }

    static std::string RunFresh(
      const bool cache,
      const bool check,
      const bool incremental
    )
    {
      moho::lua_GlobalCache = cache;
      moho::lua_GlobalCacheCheck = check;
      LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
      if (incremental) {
        EXPECT_TRUE(lua::IncrementalGcEnable(fresh.GetCState()));
      }
      return RunIn(fresh.GetCState(), kScript);
    }

  private:
    bool cache_ = moho::lua_GlobalCache;
    bool check_ = moho::lua_GlobalCacheCheck;
  };

  void ExpectSame(
    const std::string& expected,
    const std::string& actual,
    const char* const what
  )
  {
    const auto at = static_cast<std::size_t>(std::ranges::mismatch(expected, actual).in1 - expected.begin());
    const std::size_t from = expected.rfind('\n', at) + 1;
    EXPECT_TRUE(expected == actual) << what << ": expected \"" << expected.substr(from, at - from + 40) << "\", read \""
                                    << actual.substr(from, at - from + 40) << "\"";
  }

  TEST_F(
    LuaGlobalCache,
    ReadsWhatTheLookupReads
  )
  {
    for (const bool incremental : {false, true}) {
      const std::string expected = RunFresh(false, false, incremental);
      ASSERT_GT(expected.size(), 20'000u);
      for (const char* const line :
           {"globals that answer there goes asked for absent",
            "a key through __newindex there nil nil changed made",
            "a first __index there nil",
            "wanders true raw",
            "loads true the thread's 1",
            "loads true globals"}) {
        EXPECT_TRUE(expected.contains(line)) << line;
      }
      ExpectSame(expected, RunFresh(true, false, incremental), incremental ? "incremental" : "cache");
      ExpectSame(expected, RunFresh(true, true, incremental), "check mode");
    }
  }

  /**
   * Two states on two threads, as the sim's and the interface's.
   */
  TEST_F(
    LuaGlobalCache,
    StatesOnThreadsKeepTheirOwn
  )
  {
    const std::string expected = RunFresh(false, false, false);
    moho::lua_GlobalCache = true;
    std::array<std::string, 2> read;
    std::array<std::thread, 2> threads;
    for (std::size_t i = 0; i < threads.size(); ++i) {
      threads[i] = std::thread([&read, i] {
        LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
        read[i] = RunIn(fresh.GetCState(), kScript);
      });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
    ExpectSame(expected, read[0], "first thread");
    ExpectSame(expected, read[1], "second thread");
  }

  /**
   * Saves two functions of one prototype after they have remembered, loads them beside the running ones, and returns
   * what all of them read while the globals change, over several loads.
   */
  std::string ReadsAfterLoads(
    const bool cache,
    const bool exact
  )
  {
    moho::lua_GlobalCache = cache;
    LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
    lua_State* const L = state.GetCState();
    const auto run = [L](const char* const source) {
      ASSERT_EQ(luaL_loadbuffer(L, source, std::char_traits<char>::length(source), "=test"), 0);
      ASSERT_EQ(LuaCallProtected(L, 0, 0), 0) << lua_tostring(L, -1);
    };
    run(R"lua(
      __serialize_name_for_object = {}
      __serialize_object_for_name = {}
      behind = { far = 'far' }
      mt = { __index = behind }
      game = { envs = {}, reads = {}, mt = mt }
      local function make() return function() return near, far, late end end
      for i = 1, 2 do
        game.envs[i] = setmetatable({ near = 'near ' .. i }, mt)
        game.reads[i] = make()
        setfenv(game.reads[i], game.envs[i])
      end
      lines = {}
      function read(name, from)
        for i = 1, 2 do
          for n = 1, 40 do from.reads[i]() end
          local near, far, late = from.reads[i]()
          table.insert(lines, name .. ' ' .. tostring(near) .. ' ' .. tostring(far) .. ' ' .. tostring(late))
        end
      end
      read('before', game)
    )lua");
    const auto text = std::make_shared<std::stringstream>();
    moho::gSimExactArchive.store(exact);
    {
      LuaPlus::LuaObject saved = state.GetGlobal("game");
      const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateTextWriteArchive(text));
      archive->PreCreatedPtr(scfa::MakeRRef<LuaPlus::LuaState>(&state));
      archive->Write(scfa::RTypeOf<LuaPlus::LuaObject>(), &saved, scfa::RRef{});
      archive->Close();
    }
    for (int load = 0; load < 4; ++load) {
      run("read('running', game) game.envs[1].near = 'played on' behind.far = 'played on'");
      {
        LuaPlus::LuaObject restored;
        const std::unique_ptr<scfa::ReadArchive> archive(
          scfa::CreateTextReadArchive(std::make_shared<std::stringstream>(text->str()))
        );
        archive->TrackPointer(scfa::MakeRRef<LuaPlus::LuaState>(&state));
        archive->Read(scfa::RTypeOf<LuaPlus::LuaObject>(), &restored, scfa::RRef{});
        state.GetGlobals().SetObject("loaded", restored);
      }
      run(R"lua(
        for i = 1, 2 do
          local near, far, late = loaded.reads[i]()
          table.insert(lines, 'first ' .. tostring(near) .. ' ' .. tostring(far) .. ' ' .. tostring(late))
        end
        read('loaded', loaded)
        read('still running', game)
        loaded.envs[2].late = 'late'
        loaded.mt.__index.far = 'changed'
        loaded.mt.__index.late = 'later'
        read('loaded and changed', loaded)
        read('not the running one', game)
        game, loaded = loaded, nil
        behind = game.mt.__index
        collectgarbage()
        read('gone on', game)
      )lua");
    }
    moho::gSimExactArchive.store(false);
    run("lines = table.concat(lines, '\\n')");
    const LuaPlus::LuaObject lines = state.GetGlobal("lines");
    return lines.IsString() ? lines.GetString() : "";
  }

  /**
   * A loaded game's functions remember nothing yet, and what the running ones remember is not theirs.
   */
  TEST_F(
    LuaGlobalCache,
    ALoadedGameLooksForItself
  )
  {
    for (const bool exact : {false, true}) {
      const std::string expected = ReadsAfterLoads(false, exact);
      ASSERT_TRUE(expected.contains("first near 1 far nil")) << expected;
      ASSERT_TRUE(expected.contains("loaded and changed near 2 changed late")) << expected;
      ExpectSame(expected, ReadsAfterLoads(true, exact), exact ? "exact" : "plain");
    }
  }

  /**
   * That the cache answers at all, and stops when it has to.
   */
  TEST_F(
    LuaGlobalCache,
    RemembersUntilSomethingChanges
  )
  {
    const LuaPlus::LuaObject read = Run(R"lua(
      far = 'far'
      env = setmetatable({ near = 'near' }, { __index = getfenv(1) })
      read = function() return near .. far end
      setfenv(read, env)
      for i = 1, 40 do read() end
      return read
    )lua");
    ASSERT_TRUE(read.IsFunction());
    lua_State* const L = this->L();
    const LClosure& closure = static_cast<GCObject*>(read.m_object.value.p)->cl.l;
    const Proto& proto = *closure.p;
    const auto remembers = [&] {
      return proto.globalEnv == static_cast<const Table*>(closure.g.value.p) &&
        proto.globalEpoch == L->l_G->globalEpoch;
    };
    ASSERT_TRUE(remembers());
    EXPECT_NE(static_cast<const LuaPlus::TObject*>(proto.globalIndex), nullptr);
    int remembered = 0;
    for (int i = 0; i < proto.sizek; ++i) {
      remembered += proto.globalSlots[i] > 1u ? 1 : 0;
    }
    EXPECT_EQ(remembered, 2);

    (void)Run("env.near = 'nearer' far = 'farther' local t = {} for i = 1, 40 do t['k' .. i] = i end");
    EXPECT_TRUE(remembers()) << "other tables' keys, and values";
    for (const char* const change :
         {"env.new = 1",
          "newer = 1",
          "getmetatable(env).other = 1",
          "setmetatable(env, getmetatable(env))",
          "setmetatable(getfenv(1), { __index = function() return 'asked' end })",
          "rawset(getfenv(1), 'raw', 1)",
          "rawset(env, 'raw', 1)",
          "rawset(getmetatable(env), 'raw', 1)",
          "coroutine.resume(coroutine.create(function() env.fromCoroutine = 1 end))",
          "setfenv(read, setmetatable({}, { __index = env }))",
          "setfenv(read, env)",
          "collectgarbage()"}) {
      EXPECT_EQ(Str("for i = 1, 40 do read() end return read()"), "nearerfarther");
      EXPECT_TRUE(remembers()) << change;
      (void)Run(change);
      EXPECT_FALSE(remembers()) << change;
    }

    const LuaPlus::LuaObject metatable = Run("return getmetatable(env)");
    LuaPlus::LuaObject env = Run("for i = 1, 40 do read() end return env");
    EXPECT_TRUE(remembers());
    env.SetMetaTable(metatable);
    EXPECT_FALSE(remembers()) << "a metatable set by the engine";

    (void)Run("for i = 1, 40 do read() end");
    EXPECT_TRUE(remembers());
    env.SetString("fromEngine", "new");
    EXPECT_FALSE(remembers()) << "a key set by the engine";

    ASSERT_TRUE(lua::IncrementalGcEnable(L));
    (void)Run("for i = 1, 40 do read() end");
    EXPECT_TRUE(remembers());
    lua::IncrementalGcFullCycle(L);
    EXPECT_FALSE(remembers()) << "a cycle of the incremental collector";
    lua::IncrementalGcDisable(L);

    // Switched off, it ends with the next collection; switched on again, it is back after a few reads.
    (void)Run("for i = 1, 40 do read() end");
    EXPECT_TRUE(remembers());
    moho::lua_GlobalCache = false;
    (void)Run("collectgarbage() for i = 1, 400 do read() end");
    EXPECT_FALSE(remembers()) << "switched off";
    EXPECT_EQ(proto.globalEnv, nullptr);
    moho::lua_GlobalCache = true;
    EXPECT_EQ(Str("for i = 1, 100 do read() end return read()"), "nearerfarther");
    EXPECT_TRUE(remembers()) << "switched on again";

    // The count of epochs ends rather than starting again.
    L->l_G->globalEpoch = 0xFFFF'FFFEu;
    (void)Run("env.newest = 1 env.newest2 = 1 env.newest3 = 1 for i = 1, 400 do read() end");
    EXPECT_FALSE(remembers());
    EXPECT_EQ(Str("env.near = 'last' return read()"), "lastfarther");
  }

  /**
   * Scripts that change an environment before every call: the function soon looks everything up, and remembers again
   * after a collection.
   */
  TEST_F(
    LuaGlobalCache,
    WaitsLongerWhereEverythingChanges
  )
  {
    const LuaPlus::LuaObject read = Run(R"lua(
      far = 'far'
      envs = {}
      for i = 0, 1 do envs[i] = setmetatable({ near = 'near ' .. i }, { __index = getfenv(1) }) end
      read = function() return near .. far end
      wrong = 0
      collectgarbage()
      for i = 1, 4000 do
        setfenv(read, envs[math.mod(i, 2)])
        if read() ~= 'near ' .. math.mod(i, 2) .. 'far' then wrong = wrong + 1 end
      end
      return read
    )lua");
    ASSERT_TRUE(read.IsFunction());
    const LClosure& closure = static_cast<GCObject*>(read.m_object.value.p)->cl.l;
    const Proto& proto = *closure.p;
    EXPECT_EQ(Str("return tostring(wrong)"), "0");
    EXPECT_GT(proto.globalStarts, 32u);
    EXPECT_LT(proto.globalStarts, 200u);
    (void)Run("collectgarbage() for i = 1, 2000 do read() end");
    EXPECT_EQ(proto.globalEnv, static_cast<const Table*>(closure.g.value.p));
    (void)Run("setfenv(read, envs[1]) read()");
    EXPECT_EQ(proto.globalStarts, 2u) << "the collection's, and the other environment's";
    EXPECT_EQ(Str("for i = 1, 40 do read() end return read()"), "near 1far");
    EXPECT_NE(proto.globalEnv, nullptr);
  }

  /**
   * A read that can't be remembered asks more and more seldom, and the function's other reads still get their turn.
   */
  TEST_F(
    LuaGlobalCache,
    AsksSeldomForWhatIsNotThere
  )
  {
    const LuaPlus::LuaObject read = Run(R"lua(
      there = 'there'
      local reads = 'local a = absent '
      for i = 1, 5 do reads = reads .. reads end
      read = loadstring('return function(more) ' .. string.sub(reads, 18) .. ' if more then a = there end return a end')()
      for i = 1, 4 do read(false) end
      return read
    )lua");
    ASSERT_TRUE(read.IsFunction());
    const Proto& proto = *static_cast<GCObject*>(read.m_object.value.p)->cl.l.p;
    std::uint32_t longest = 0u;
    for (int call = 0; call < 64; ++call) {
      (void)Run("read(false)");
      longest = std::max(longest, proto.globalWait);
    }
    EXPECT_GT(longest, 8u);

    int slot = 0;
    while (slot < proto.sizek &&
           (proto.k[slot].tt != LUA_TSTRING ||
            std::string_view(static_cast<const TString*>(proto.k[slot].value.p)->str) != "there")) {
      ++slot;
    }
    ASSERT_LT(slot, proto.sizek);
    EXPECT_EQ(proto.globalSlots[slot], 0u);
    EXPECT_EQ(Str("for i = 1, 200 do assert(read(true) == 'there') end return tostring(read(false))"), "nil");
    EXPECT_GT(proto.globalSlots[slot], 1u);
  }

  /**
   * lua_GlobalCacheCheck compares each read, also of what has long been remembered.
   */
  TEST_F(
    LuaGlobalCache,
    TheCheckComparesEachRead
  )
  {
    moho::lua_GlobalCacheCheck = true;
    const LuaPlus::LuaObject read = Run("there = 'there' read = function() return there end return read");
    ASSERT_TRUE(read.IsFunction());
    const Proto& proto = *static_cast<GCObject*>(read.m_object.value.p)->cl.l.p;
    (void)Run("for i = 1, 20 do read() end");
    for (int call = 0; call < 40; ++call) {
      (void)Run("read()");
      EXPECT_NE(proto.globalChecked, nullptr);
      EXPECT_EQ(proto.globalWait, 1u) << "the next read is compared";
    }
  }
} // namespace

#endif
