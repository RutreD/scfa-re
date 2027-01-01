// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Lua side of an exact save (replay keyframes, a rejoin, multiplayer saves). The game that goes on from one has to
// walk every table in the same order as the game that was saved, so both must drop the same objects at the same
// collection: the restore keeps what the saved game would have kept until then.

#include <algorithm>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaGcSweepAfter.h"
#include "lua/LuaGcSwitches.h"
#include "lua/LuaJoinedOps.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/sim/CPlatoon.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimThreadRole.h"
#include "moho/sim/SimWorkerPool.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"

namespace moho
{
  extern bool lua_JoinedOps;
} // namespace moho

namespace
{
  class LuaKeyframe : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run("collectgarbage(1048576)"); // no collection but the ones a test asks for
    }
  };

  /**
   * `t[k] = nil` leaves the key in its slot until the next collection, and setting it again before that reuses the
   * slot. The saved game did not run the collection that ends a restore.
   */
  TEST_F(
    LuaKeyframe,
    RestoreCollectionKeepsTheSlotsOfRemovedKeys
  )
  {
    const char* const removeKeys = R"(
      tables = {}
      for i = 1, 40 do
        tables[i] = {}
        for k = 1, 7 do tables[i]['id' .. i .. '_' .. k] = k end
        for k = 2, 6 do tables[i]['id' .. i .. '_' .. k] = nil end
      end)";
    const char* const orderAfterSettingThemAgain = R"(
      local order = ''
      for i = 1, 40 do
        for k = 6, 2, -1 do tables[i]['id' .. i .. '_' .. k] = k end
        for k = 8, 9 do tables[i]['id' .. i .. '_' .. k] = k end
        for key in tables[i] do order = order .. key .. ' ' end
      end
      return order)";

    Run(removeKeys);
    const std::string expected = Str(orderAfterSettingThemAgain);
    Run("tables = nil collectgarbage() collectgarbage(1048576)");

    Run(removeKeys);
    lua_collectkeepingweaktables(L());
    Run("collectgarbage(1048576)");
    EXPECT_EQ(Str(orderAfterSettingThemAgain), expected);
  }

  /**
   * The keys are kept for that one collection only: the next one frees them, as in the saved game.
   */
  TEST_F(
    LuaKeyframe,
    RemovedKeysGoAtTheNextCollection
  )
  {
    Run("t = {} for i = 1, 20000 do t['a removed key ' .. i] = true end for k in t do t[k] = nil end");
    lua_collectkeepingweaktables(L());
    const int kept = lua_getgccount(L());
    Run("collectgarbage()");
    EXPECT_LT(lua_getgccount(L()), kept - 500);
  }

  /**
   * GetPlatoonUnits' table stays with the platoon after a change makes it out of date, and with it the Lua objects of
   * units that have died: they leave the weak tables that name them only once the platoon lets go of the table.
   */
  TEST_F(
    LuaKeyframe,
    PlatoonKeepsItsOutdatedUnitTable
  )
  {
    moho::CPlatoon saved;
    saved.mLuaUnitList = Run("return {{name = 'dead unit'}}");
    saved.mHasLuaList = false;
    moho::CPlatoon withoutTable;

    const auto text = std::make_shared<std::stringstream>();
    moho::CPlatoon restored;
    moho::CPlatoon restoredWithoutTable;
    restoredWithoutTable.mHasLuaList = true;
    moho::gSimExactArchive.store(true);
    {
      const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateTextWriteArchive(text));
      archive->PreCreatedPtr(scfa::MakeRRef<LuaPlus::LuaState>(&state));
      saved.MemberSerialize(archive.get());
      withoutTable.MemberSerialize(archive.get());
      archive->Close();
    }
    {
      const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(text));
      archive->TrackPointer(scfa::MakeRRef<LuaPlus::LuaState>(&state));
      restored.MemberDeserialize(archive.get());
      restoredWithoutTable.MemberDeserialize(archive.get());
    }
    moho::gSimExactArchive.store(false);

    EXPECT_FALSE(restored.mHasLuaList);
    ASSERT_TRUE(restored.mLuaUnitList.IsTable());
    EXPECT_STREQ(restored.mLuaUnitList[1]["name"].GetString(), "dead unit");
    EXPECT_FALSE(restoredWithoutTable.mHasLuaList);
    EXPECT_EQ(restoredWithoutTable.mLuaUnitList.m_state, nullptr);
  }

  /**
   * Saves a waiting coroutine with a function that uses its local, loads both, drops the coroutine and collects.
   * Returns what the function then finds in the local.
   */
  std::string LocalOfADroppedCoroutineAfterALoad()
  {
    std::string found;
    std::thread sim([&found] {
      moho::tIsSimThread = true;
      LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
      lua_State* const lua = state.GetCState();
      const auto run = [lua](const char* const source) {
        ASSERT_EQ(luaL_loadbuffer(lua, source, std::char_traits<char>::length(source), "=test"), 0);
        ASSERT_EQ(LuaCallProtected(lua, 0, 0), 0) << lua_tostring(lua, -1);
      };
      run(R"(
        collectgarbage(1048576)
        __serialize_name_for_object = {[coroutine.yield] = 'yield', [_G] = 'globals'}
        __serialize_object_for_name = {yield = coroutine.yield, globals = _G}
        pair = {}
        pair[1] = coroutine.create(function()
          local kept = {name = 'kept'}
          pair[2] = function() return kept end
          coroutine.yield()
        end)
        coroutine.resume(pair[1]))");
      const auto text = std::make_shared<std::stringstream>();
      moho::gSimExactArchive.store(true);
      {
        moho::CPlatoon saved; // it has a table to save
        saved.mLuaUnitList = state.GetGlobal("pair");
        const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateTextWriteArchive(text));
        archive->PreCreatedPtr(scfa::MakeRRef<LuaPlus::LuaState>(&state));
        saved.MemberSerialize(archive.get());
        archive->Close();
      }
      run("pair = nil collectgarbage() collectgarbage() collectgarbage(1048576)");
      {
        moho::CPlatoon restored;
        const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(text));
        archive->TrackPointer(scfa::MakeRRef<LuaPlus::LuaState>(&state));
        restored.MemberDeserialize(archive.get());
        state.GetGlobals().SetObject("pair", restored.mLuaUnitList);
      }
      moho::gSimExactArchive.store(false);
      run(R"(
        assert(type(pair[1]) == 'thread' and pair[2]().name == 'kept')
        pair[1] = nil
        collectgarbage()
        others = {}
        for i = 1, 5000 do others[i] = {name = 'other'} end
        found = tostring(pair[2]().name))");
      const LuaPlus::LuaObject name = state.GetGlobal("found");
      found = name.IsString() ? name.GetString() : "";
    });
    sim.join();
    return found;
  }

  /**
   * A function keeps the local of a coroutine that was loaded waiting and is dropped before the next collection, as it
   * does in the saved game.
   */
  TEST_F(
    LuaKeyframe,
    ALoadedCoroutinesLocalStaysForTheFunctionThatUsesIt
  )
  {
    const int workers = moho::sim_Workers;
    const bool update = moho::lua_GcUpdate;
    const bool check = moho::lua_GcCheck;
    moho::lua_GcCheck = true;
    for (const int count : {0, 3}) {
      for (const bool updates : {true, false}) {
        SCOPED_TRACE(std::to_string(count) + (updates ? " workers, marks updated" : " workers, full marks"));
        moho::sim_Workers = count;
        moho::lua_GcUpdate = updates;
        EXPECT_EQ(LocalOfADroppedCoroutineAfterALoad(), "kept");
      }
    }
    moho::sim_Workers = workers;
    moho::lua_GcUpdate = update;
    moho::lua_GcCheck = check;
  }

  /**
   * Saves a coroutine that waits in the middle of joined instructions, loads it with `loader` and lets it end. Returns
   * the save's bytes.
   */
  std::string SavedAndLoaded(
    const bool saver,
    const bool loader
  )
  {
    std::string bytes;
    std::thread sim([&] {
      moho::tIsSimThread = true;
      moho::lua_JoinedOps = saver;
      LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
      lua_State* const lua = state.GetCState();
      const auto run = [lua](const char* const source) {
        ASSERT_EQ(luaL_loadbuffer(lua, source, std::char_traits<char>::length(source), "=test"), 0);
        ASSERT_EQ(LuaCallProtected(lua, 0, 0), 0) << lua_tostring(lua, -1);
      };
      run(R"(
        collectgarbage(1048576)
        __serialize_name_for_object = {[coroutine.yield] = 'yield', [_G] = 'globals'}
        __serialize_object_for_name = {yield = coroutine.yield, globals = _G}
        local yield = coroutine.yield
        local t = {{n = {4, {5}}}, name = {x = 'y', on = true}}
        pair = {}
        pair[1] = coroutine.create(function(a)
          local list, sum = {t.name.x, t[1].n[1], t[1].n[2][1]}, 1
          local got = yield(list[1], a)
          while sum + 1 < 4 do sum = sum + list[2] / 4 end
          if t.name.on == true and list[sum - 1] == 5 - 1 then return got, t.name.x, sum end
        end)
        pair[2] = function(k)
          local on = t.name.on
          for _, v in t do if v.n then on = on and v.x == nil end end
          if on == true then return t[k].n[k], yield end
        end
        pair[3] = function(t, k)
          local on = t.name.on
          for _, v in t do if v.n then on = on and v.x == nil end end
          if on == true then return t[k].n[k] end
        end
        coroutine.resume(pair[1], 2))");
      const auto text = std::make_shared<std::stringstream>();
      moho::gSimExactArchive.store(true);
      {
        moho::CPlatoon saved; // it has a table to save
        saved.mLuaUnitList = state.GetGlobal("pair");
        const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateTextWriteArchive(text));
        archive->PreCreatedPtr(scfa::MakeRRef<LuaPlus::LuaState>(&state));
        saved.MemberSerialize(archive.get());
        archive->Close();
      }
      bytes = text->str();
      run("dumped = string.dump(pair[3]) pair = nil");
      moho::lua_JoinedOps = loader;
      {
        moho::CPlatoon restored;
        const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(text));
        archive->TrackPointer(scfa::MakeRRef<LuaPlus::LuaState>(&state));
        restored.MemberDeserialize(archive.get());
        state.GetGlobals().SetObject("pair", restored.mLuaUnitList);
      }
      moho::gSimExactArchive.store(false);
      const LuaPlus::LuaObject function = state.GetGlobal("pair")[2];
      const Proto& proto = *static_cast<const GCObject*>(function.m_object.value.p)->cl.l.p;
      const auto isJoined = [](const Instruction i) {
        return static_cast<int>(i & 0x3Fu) >= lua::joined_ops::kFirst;
      };
      EXPECT_EQ(std::any_of(proto.code, proto.code + proto.sizecode, isJoined), loader && SCFA_ARCH_64BIT != 0);
      const auto namesValues = [](const Instruction i) { // lua_LoopAhead
        return (i & 0x3Fu) == lua::joined_ops::kLoopOpcode && (i & lua::joined_ops::kLoopNameBits) != 0u;
      };
      EXPECT_EQ(std::any_of(proto.code, proto.code + proto.sizecode, namesValues), loader && SCFA_ARCH_64BIT != 0);
      run(R"(
        assert(dumped == string.dump(pair[3]))
        assert(pair[2](1) == 4)
        local ok, got, name, sum = coroutine.resume(pair[1], 'back')
        assert(ok and got == 'back' and name == 'y' and sum == 3, tostring(got) .. tostring(name) .. tostring(sum)))");
    });
    sim.join();
    return bytes;
  }

  /**
   * Instructions that run as one (lua_JoinedOps) are saved as Lua's compiler wrote them, so a save is the same with and
   * without them, and a function loaded with either goes on the same.
   */
  TEST_F(
    LuaKeyframe,
    JoinedInstructionsAreSavedAsLuaWroteThem
  )
  {
    const bool joined = moho::lua_JoinedOps;
    std::string first;
    for (const bool saver : {false, true}) {
      for (const bool loader : {false, true}) {
        SCOPED_TRACE(std::string(saver ? "joined" : "plain") + " saved, " + (loader ? "joined" : "plain") + " loaded");
        const std::string saved = SavedAndLoaded(saver, loader);
        first = first.empty() ? saved : first;
        EXPECT_FALSE(saved.empty());
        EXPECT_TRUE(saved == first);
      }
    }
    moho::lua_JoinedOps = joined;
  }

  /**
   * lua_GcMarkAtLoad: the marks made at the end of a load change no byte of a save made after it. What only a weak
   * table holds, a dead coroutine and the values above a waiting one's stack stay until the next collection, as without
   * them.
   */
  TEST_F(
    LuaKeyframe,
    MarksAtTheEndOfALoadLeaveTheSameSave
  )
  {
    const int workers = moho::sim_Workers;
    for (const int count : {0, 3}) {
      SCOPED_TRACE(count);
      moho::sim_Workers = count;
      std::thread sim([] {
        moho::tIsSimThread = true;
        LuaPlus::LuaState state(LuaPlus::LuaState::LIB_BASE);
        lua_State* const lua = state.GetCState();
        const auto run = [lua](const char* const source) {
          ASSERT_EQ(luaL_loadbuffer(lua, source, std::char_traits<char>::length(source), "=test"), 0);
          ASSERT_EQ(LuaCallProtected(lua, 0, 0), 0) << lua_tostring(lua, -1);
        };
        run(R"(
          collectgarbage(1048576)
          __serialize_name_for_object = {[coroutine.yield] = 'yield', [_G] = 'globals'}
          __serialize_object_for_name = {yield = coroutine.yield, globals = _G}
          local function deep(n) local a, b, c = {n}, {n}, {n} if n > 0 then return deep(n - 1) + a[1] end return 0 end
          pair = {weak = setmetatable({}, {__mode = 'v'}), keys = setmetatable({}, {__mode = 'k'})}
          for i = 1, 40 do
            pair[i] = coroutine.create(function(a)
              local kept = {name = 'kept' .. i}
              pair.weak[i + 100] = kept
              deep(i)
              coroutine.yield(kept)
              return a
            end)
            coroutine.resume(pair[i], {i})
            pair.weak[i] = {i}
            pair.keys[{i}] = {i}
          end)");
        const auto save = [&state] {
          const auto text = std::make_shared<std::stringstream>();
          moho::gSimExactArchive.store(true);
          {
            moho::CPlatoon saved; // it has a table to save
            saved.mLuaUnitList = state.GetGlobal("pair");
            const std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateTextWriteArchive(text));
            archive->PreCreatedPtr(scfa::MakeRRef<LuaPlus::LuaState>(&state));
            saved.MemberSerialize(archive.get());
            archive->Close();
          }
          moho::gSimExactArchive.store(false);
          return text->str();
        };
        const std::string before = save();
        const auto blocks = lua->l_G->nblocks;
        EXPECT_EQ(lua::MarkLoadedHeap(&state), SCFA_ARCH_64BIT != 0);
        EXPECT_EQ(lua->l_G->nblocks, blocks);
        EXPECT_TRUE(save() == before);
        run(R"(
          for i = 1, 40 do assert(pair.weak[i][1] == i and pair.weak[i + 100].name == 'kept' .. i) end
          for i = 2, 40, 2 do pair[i] = nil end
          collectgarbage()
          for i = 1, 40 do
            assert(pair.weak[i] == nil)
            assert((pair.weak[i + 100] ~= nil) == (math.mod(i, 2) == 1))
          end
          assert(next(pair.keys) == nil)
          for i = 1, 39, 2 do
            local ok, a = coroutine.resume(pair[i])
            assert(ok and a[1] == i)
          end)");
      });
      sim.join();
    }
    moho::sim_Workers = workers;
  }
} // namespace
