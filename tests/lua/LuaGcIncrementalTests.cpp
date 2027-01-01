// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The incremental collector the two UI Lua states are created with (src/lua/LuaGcIncremental.h): cycles in steps,
// weak tables, barriers against changes between steps, allocation pacing, the hand-over of the displayed state.

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <gtest/gtest.h>

#include "lua/LuaArena.h"
#include "lua/LuaError.h"
#include "lua/LuaGcIncremental.h"
#include "lua/LuaGcSwitches.h"
#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "scfa/core/reflection/Reflection.h"
#if SCFA_PLATFORM_WINDOWS
#include "moho/ui/CUIManager.h"
#endif

namespace moho
{
  extern bool lua_FastTableLength;
} // namespace moho

namespace
{
  using LuaPlus::LuaObject;
  using LuaPlus::LuaState;

  /**
   * Runs `source` in `state` and returns its first result (nil when it returns nothing); an error fails the test.
   */
  LuaObject RunIn(
    LuaState& state,
    const std::string& source
  )
  {
    lua_State* const L = state.GetCState();
    const int top = lua_gettop(L);
    if (luaL_loadbuffer(L, source.data(), source.size(), "=test") != 0 || LuaCallProtected(L, 0, 1) != 0) {
      const char* const message = lua_tostring(L, -1);
      ADD_FAILURE() << (message != nullptr ? message : "(no message)") << "\nin: " << source;
      lua_settop(L, top);
      return LuaObject(&state);
    }
    LuaObject result(&state, -1);
    lua_settop(L, top);
    return result;
  }

#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  /**
   * For one test the memory range all Lua states share has room: what the tests before it took may have brought the
   * range near its end, and then a frame step starts a cycle of its own.
   */
  struct RoomInTheRange
  {
    const std::uint32_t pressure = lua::gArenaPressure.exchange(0u);
    const std::uint32_t refusals = lua::gArenaRefusals;

    ~RoomInTheRange()
    {
      lua::gArenaPressure = pressure;
      lua::gArenaRefusals = refusals;
    }
  };
#endif

  /**
   * Every test runs with `lua_GcPrefetch` on and off: off, marking has no queue and no trail of the C++-held values.
   */
  class IncrementalGc : public ::testing::TestWithParam<bool>
  {
  protected:
#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
    RoomInTheRange mRoom;
#endif
    std::unique_ptr<LuaState> mState = std::make_unique<LuaState>(LuaState::LIB_BASE, true);

    void SetUp() override
    {
      moho::lua_GcPrefetch = GetParam();
    }

    void TearDown() override
    {
      moho::lua_GcPrefetch = true;
    }

    [[nodiscard]] lua_State* L() const
    {
      return mState->GetCState();
    }

    LuaObject Run(
      const std::string& source
    )
    {
      return RunIn(*mState, source);
    }

    double Num(
      const std::string& source
    )
    {
      const LuaObject result = Run(source);
      EXPECT_TRUE(result.IsNumber()) << source;
      return result.IsNumber() ? result.GetNumber() : 0.0;
    }

    bool Bool(
      const std::string& source
    )
    {
      const LuaObject result = Run(source);
      EXPECT_TRUE(result.IsBoolean()) << source;
      return result.IsBoolean() && result.GetBoolean();
    }

    [[nodiscard]] lua::IncrementalGcPhase Phase() const
    {
      return lua::IncrementalGcGetPhase(L());
    }

    [[nodiscard]] lua::IncrementalGcStats Stats() const
    {
      return lua::IncrementalGcGetStats(L());
    }

    /**
     * No allocation step until asked: the cycle is driven by the test alone.
     */
    void HoldAllocationSteps()
    {
      lua::IncrementalGcFullCycle(L());
      L()->l_G->GCthreshold = 0xFFFFFFFFu;
    }

    /**
     * Steps of `work` units until the cycle under way ends; the number of steps it took.
     */
    int FinishCycle(
      const std::size_t work
    )
    {
      int steps = 0;
      while (Phase() != lua::IncrementalGcPhase::Pause && steps < 10000000) {
        ++steps;
        if (lua::IncrementalGcStep(L(), work)) {
          break;
        }
      }
      return steps;
    }

    /**
     * Weak tables with collectable and non-collectable entries; `CheckWeak` reads them after a collection.
     */
    void BuildWeak()
    {
      Run(R"(
        keep = {}
        wv = setmetatable({}, {__mode = 'v'})
        wk = setmetatable({}, {__mode = 'k'})
        wkv = setmetatable({}, {__mode = 'kv'})
        wv[1] = {} wv[2] = keep wv[3] = 'string' wv[4] = 5 wv[5] = true
        wk[{}] = 1 wk[keep] = 2 wk['strkey'] = 3
        wkv[{}] = 'a' wkv['s'] = {} wkv[keep] = keep
        garbage = {} for i = 1, 2000 do garbage[i] = {i, 'g' .. i} end
        garbage = nil)");
    }

    bool CheckWeak()
    {
      return Bool(R"(
        local wkCount = 0
        for k, v in pairs(wk) do wkCount = wkCount + 1 end
        local wkvCount = 0
        for k, v in pairs(wkv) do wkvCount = wkvCount + 1 end
        return wv[1] == nil and wv[2] == keep and wv[3] == 'string' and wv[4] == 5 and wv[5] == true
           and wkCount == 2 and wk[keep] == 2 and wk.strkey == 3
           and wkvCount == 1 and wkv[keep] == keep)");
    }
  };

  INSTANTIATE_TEST_SUITE_P(Prefetch, IncrementalGc, ::testing::Bool(), [](const ::testing::TestParamInfo<bool>& info) {
    return std::string(info.param ? "On" : "Off");
  });

  /**
   * A state asks for the collector when it is made; a plain one keeps the shipped collector, whose objects are never
   * black, so its barriers never fire.
   */
  TEST_P(
    IncrementalGc,
    OnlyAStateCreatedForItUsesIt
  )
  {
    EXPECT_TRUE(lua::IncrementalGcUsed(L()));
    LuaState plain(LuaState::LIB_BASE);
    EXPECT_FALSE(lua::IncrementalGcUsed(plain.GetCState()));
    EXPECT_EQ(plain.GetCState()->l_G->incrementalGc, 0u);
    RunIn(plain, "t = {} for i = 1, 3000 do t[i] = {i} end t = nil collectgarbage()");
    const lua::IncrementalGcStats plainStats = lua::IncrementalGcGetStats(plain.GetCState());
    EXPECT_EQ(plainStats.cyclesStarted, 0u);
    for (GCObject* object = plain.GetCState()->l_G->rootgc; object != nullptr; object = object->gch.next) {
      ASSERT_EQ(object->gch.marked & lua::igc::kColourBits, 0u);
    }
    EXPECT_NE(L()->l_G->incrementalGc & lua::igc::kStateOn, 0u);
    Run("t = {} for i = 1, 3000 do t[i] = {i} end t = nil collectgarbage()");
    EXPECT_GE(Stats().fullCycles, 1u);
  }

  TEST_P(
    IncrementalGc,
    FullCycleFreesGarbageAndClearsWeakEntries
  )
  {
    Run("big = {} for i = 1, 20000 do big[i] = {i, 'payload' .. i} end");
    const int withGarbage = lua_getgccount(L());
    Run("big = nil collectgarbage()");
    const int afterCollect = lua_getgccount(L());
    EXPECT_LT(afterCollect, withGarbage / 2) << withGarbage << " KB -> " << afterCollect << " KB";
    EXPECT_GE(Stats().fullCycles, 1u);

    BuildWeak();
    Run("collectgarbage()");
    EXPECT_TRUE(CheckWeak());
    EXPECT_EQ(
      Num(R"(
      local function make() local hidden = {count = 0} return function() hidden.count = hidden.count + 1 return hidden.count end end
      counter = make()
      ring = {} ring.next = {back = ring} ring.next.next = {back = ring.next}
      for i = 1, 3 do collectgarbage() end
      counter() counter()
      return counter() + (ring.next.next.back.back == ring and 100 or 0))"),
      103.0
    );
  }

#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  /**
   * The range every Lua state shares is 2 GB at most: garbage goes before it is full, not after the game failed.
   */
  TEST_P(
    IncrementalGc,
    AFillingMemoryRangeStartsACollection
  )
  {
    constexpr std::size_t kReserved = 2uz << 30;
    EXPECT_EQ(lua::ArenaPressureAt(kReserved / 4u * 3u, kReserved), 0u);
    EXPECT_EQ(lua::ArenaPressureAt(kReserved / 32u * 25u, kReserved), 1u);
    EXPECT_EQ(lua::ArenaPressureAt(kReserved - 1u, kReserved), 7u);
    EXPECT_EQ(lua::ArenaPressureAt(kReserved, kReserved), lua::kArenaAllTaken);

    const std::uint32_t refusalsBefore = lua::gArenaRefusals.load();
    const auto frame = [this](const float seconds = 1.0f / 60.0f) {
      lua::IncrementalGcFrameStep(L(), seconds);
      L()->l_G->GCthreshold = 0xFFFFFFFFu; // the test alone starts cycles
    };
    HoldAllocationSteps();
    frame();
    ASSERT_EQ(Stats().pressureCycles, 0u) << "room is left";

    // Near the end: a cycle starts, once for each step the range grew.
    lua::gArenaPressure = 1;
    frame();
    EXPECT_NE(Phase(), lua::IncrementalGcPhase::Pause);
    EXPECT_EQ(Stats().pressureCycles, 1u);
    lua::gArenaPressure = 2; // it grew on while that one runs: the next one follows it
    frame();
    EXPECT_EQ(Stats().pressureCycles, 1u);
    FinishCycle(1u << 20);
    frame();
    EXPECT_EQ(Stats().pressureCycles, 2u);
    FinishCycle(1u << 20);
    frame();
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Pause) << "the range has not grown since";

    // All of it taken: this frame frees everything it can.
    const auto junk = [this] {
      Run("local junk = {} for i = 1, 20000 do junk[i] = {i} end");
    };
    const lu_mem live = L()->l_G->nblocks;
    junk();
    ASSERT_GT(L()->l_G->nblocks, live + 1000000u);
    lua::gArenaPressure = lua::kArenaAllTaken;
    frame();
    EXPECT_LT(L()->l_G->nblocks, live + 100000u);
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Pause);
    EXPECT_EQ(Stats().pressureCycles, 3u);

    // The range stays taken from now on, so the heap's own growth has to start the next cycles.
    Run("local grown = {} for i = 1, 4500000 do grown[i] = i end"); // a table of 64 MB
    lua::gArenaPressure = lua::kArenaAllTaken;                      // the real range grew for it and stored its own
    ASSERT_GT(L()->l_G->nblocks, live + (60u << 20u));
    frame();
    EXPECT_NE(Phase(), lua::IncrementalGcPhase::Pause);
    EXPECT_EQ(Stats().pressureCycles, 4u);
    FinishCycle(1u << 20);
    EXPECT_LT(L()->l_G->nblocks, live + 100000u);
    frame();
    EXPECT_EQ(Stats().pressureCycles, 4u);

    // A refused allocation: a whole cycle in the next frame, at most once in half a minute.
    static ReallocFunction sShipped = nullptr;
    sShipped = L()->l_G->reallocFunc;
    lua_pushcfunction(L(), [](lua_State* const state) -> int {
      state->l_G->reallocFunc = [](void*, int, int, void*, const char*, unsigned int) -> void* {
        return nullptr;
      };
      try {
        lua_newtable(state);
      } catch (const lua_MemError&) {
        state->l_G->reallocFunc = sShipped;
        throw;
      }
      return 0;
    });
    EXPECT_NE(LuaCallProtected(L(), 0, 0), 0);
    L()->l_G->reallocFunc = sShipped;
    lua_settop(L(), 0);
    EXPECT_EQ(lua::gArenaRefusals.load(), refusalsBefore + 1u);
    frame(31.0f);
    junk();
    lua::gArenaPressure = lua::kArenaAllTaken;
    ++lua::gArenaRefusals;
    const std::uint64_t cycles = Stats().pressureCycles;
    frame();
    EXPECT_EQ(Stats().pressureCycles, cycles) << "the first refusal ran one just now";
    frame(31.0f);
    EXPECT_LT(L()->l_G->nblocks, live + 100000u);
    EXPECT_EQ(Stats().pressureCycles, cycles + 1u);
  }
#endif

  /**
   * The UI manager's request starts a cycle once the heap has grown a quarter over what the last cycle left alive, or
   * the twelfth time in a row; a cycle, however it began, starts the count again.
   */
  TEST_P(
    IncrementalGc,
    APeriodicRequestWaitsForGrowthOrTheTwelfthAsk
  )
  {
    HoldAllocationSteps();
    Run("kept = {} for i = 1, 4000 do kept[i] = {i} end");
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(1u << 20);
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    const lua::IncrementalGcStats settled = Stats();
    ASSERT_GT(settled.estimate, 0u);
    ASSERT_LT(L()->l_G->nblocks, settled.estimate + settled.estimate / 8u);

    for (int ask = 0; ask < 11; ++ask) {
      lua::IncrementalGcPeriodicRequest(L());
      ASSERT_EQ(Phase(), lua::IncrementalGcPhase::Pause) << ask;
    }
    EXPECT_EQ(Stats().skippedRequests, settled.skippedRequests + 11u);
    lua::IncrementalGcPeriodicRequest(L());
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Propagate);
    EXPECT_EQ(Stats().requestedCycles, settled.requestedCycles + 1u);
    lua::IncrementalGcPeriodicRequest(L()); // one is running: nothing to pass over
    EXPECT_EQ(Stats().skippedRequests, settled.skippedRequests + 11u);
    FinishCycle(1u << 20);
    L()->l_G->GCthreshold = 0xFFFFFFFFu;

    // A cycle that a plain request began starts the count again too.
    for (int ask = 0; ask < 5; ++ask) {
      lua::IncrementalGcPeriodicRequest(L());
    }
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(1u << 20);
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    for (int ask = 0; ask < 11; ++ask) {
      lua::IncrementalGcPeriodicRequest(L());
      ASSERT_EQ(Phase(), lua::IncrementalGcPhase::Pause) << ask;
    }
    EXPECT_EQ(Stats().skippedRequests, settled.skippedRequests + 27u);

    // Grown by more than a quarter: the next request starts a cycle, with asks to spare.
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(1u << 20);
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    const lu_mem live = Stats().estimate;
    lua::IncrementalGcPeriodicRequest(L());
    ASSERT_EQ(Phase(), lua::IncrementalGcPhase::Pause);
    Run("local junk = {} for i = 1, 4000 do junk[i] = {i} end");
    ASSERT_GT(L()->l_G->nblocks, live + live / 4u);
    const std::uint64_t requested = Stats().requestedCycles;
    lua::IncrementalGcPeriodicRequest(L());
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Propagate);
    EXPECT_EQ(Stats().requestedCycles, requested + 1u);
    EXPECT_EQ(Stats().skippedRequests, settled.skippedRequests + 28u);
    FinishCycle(1u << 20);
    EXPECT_LT(L()->l_G->nblocks, live + live / 4u);
  }

  /**
   * The UI manager's count of passed requests starts again after a whole collection and after a cycle the heap's
   * threshold began, and both leave the live size the next request compares with.
   */
  TEST_P(
    IncrementalGc,
    AFullOrThresholdCycleStartsThePeriodicCountAgain
  )
  {
    HoldAllocationSteps();
    Run("kept = {} for i = 1, 4000 do kept[i] = {i} end");
    lua::IncrementalGcFullCycle(L());
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    const auto passEleven = [this] {
      for (int ask = 0; ask < 11; ++ask) {
        lua::IncrementalGcPeriodicRequest(L());
        ASSERT_EQ(Phase(), lua::IncrementalGcPhase::Pause) << ask;
      }
    };

    for (int ask = 0; ask < 7; ++ask) {
      lua::IncrementalGcPeriodicRequest(L());
    }
    ASSERT_EQ(Phase(), lua::IncrementalGcPhase::Pause);
    lua::IncrementalGcFullCycle(L()); // `collectgarbage()` from the UI's Lua
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    passEleven();

    // The heap passes its threshold: a step begins the cycle, not a request.
    const lua::IncrementalGcStats before = Stats();
    L()->l_G->GCthreshold = 0u;
    (void)lua::IncrementalGcStep(L(), 4096u);
    FinishCycle(1u << 20);
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    ASSERT_EQ(Stats().thresholdCycles, before.thresholdCycles + 1u);
    ASSERT_EQ(Stats().requestedCycles, before.requestedCycles);
    passEleven();
    lua::IncrementalGcPeriodicRequest(L());
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Propagate);
    EXPECT_EQ(Stats().requestedCycles, before.requestedCycles + 1u);
    FinishCycle(1u << 20);
  }

  /**
   * A state no cycle has run in yet compares with its size when it was made, so the first request collects what
   * loading left behind.
   */
  TEST(
    IncrementalGcFirstRequest,
    AStateThatHasGrownSinceItWasMadeStartsItsFirstCycleAtOnce
  )
  {
    LuaState state(LuaState::LIB_NONE, true); // no library: nothing has run a cycle in it yet
    lua_State* const L = state.GetCState();
    ASSERT_TRUE(lua::IncrementalGcUsed(L));
    L->l_G->GCthreshold = 0xFFFFFFFFu;
    RunIn(state, "loaded = {} for i = 1, 4000 do loaded[i] = {i} end");
    const lua::IncrementalGcStats before = lua::IncrementalGcGetStats(L);
    ASSERT_EQ(before.cyclesStarted, 0u);
    ASSERT_EQ(lua::IncrementalGcGetPhase(L), lua::IncrementalGcPhase::Pause);
    lua::IncrementalGcPeriodicRequest(L);
    EXPECT_EQ(lua::IncrementalGcGetPhase(L), lua::IncrementalGcPhase::Propagate);
    EXPECT_EQ(lua::IncrementalGcGetStats(L).skippedRequests, before.skippedRequests);
  }

  TEST_P(
    IncrementalGc,
    SmallStepsEndLikeAFullCycleAndWaitWhenPaused
  )
  {
    HoldAllocationSteps();
    BuildWeak();
    const int before = lua_getgccount(L());
    const std::uint64_t cyclesBefore = Stats().cyclesFinished;
    lua::IncrementalGcRequestCycle(L());
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Propagate);
    const int steps = FinishCycle(256);
    EXPECT_GT(steps, 10);
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Pause);
    EXPECT_EQ(Stats().cyclesFinished, cyclesBefore + 1u);
    EXPECT_LT(lua_getgccount(L()), before);
    EXPECT_TRUE(CheckWeak());

    // Paused: a step with no request does nothing until the heap passes its threshold.
    const lua::IncrementalGcStats paused = Stats();
    EXPECT_FALSE(lua::IncrementalGcStep(L(), 1u << 20));
    lua::IncrementalGcFrameStep(L(), 1.0f / 60.0f);
    EXPECT_EQ(Phase(), lua::IncrementalGcPhase::Pause);
    EXPECT_EQ(Stats().steps, paused.steps);
    EXPECT_EQ(Stats().cyclesStarted, paused.cyclesStarted);
    L()->l_G->GCthreshold = L()->l_G->nblocks; // the heap has grown
    EXPECT_FALSE(lua::IncrementalGcStep(L(), 64u));
    EXPECT_NE(Phase(), lua::IncrementalGcPhase::Pause);
    EXPECT_EQ(Stats().cyclesStarted, paused.cyclesStarted + 1u);
    FinishCycle(1u << 16);
  }

  /**
   * Tables, closures and upvalues rewritten between steps, with step sizes from tiny to large, survive intact.
   */
  TEST_P(
    IncrementalGc,
    ChangesBetweenStepsSurvive
  )
  {
    Run(R"(
      world = {}
      for i = 1, 200 do world[i] = {id = i, child = {id = -i}, fresh = {owner = i, round = 0}} end
      counters = {}
      for i = 1, 50 do
        local hidden = {n = i}
        counters[i] = function(d) hidden.n = hidden.n + d return hidden.n end
      end
      accumulators = {}
      for i = 1, 30 do
        local total = 0
        local box = {v = 0}
        accumulators[i] = function(v) if v then total = total + v box = {v = total} end return total, box end
      end
      rounds = 0)");
    const char* const mutate = R"(
      rounds = rounds + 1
      local r = rounds
      for i = 1, 200 do
        local a = world[i]
        local k = i * 7 + r
        local j = k - math.floor(k / 200) * 200 + 1
        local b = world[j]
        a.child, b.child = b.child, a.child
        a.fresh = {owner = a.id, round = r}
      end
      for i = 1, 50 do counters[i](1) end
      for i = 1, 30 do accumulators[i](i) end
      local junk = {} for i = 1, 300 do junk[i] = {i, 'j' .. i} end)";
    const char* const check = R"(
      local r = rounds
      local seen = {}
      for i = 1, 200 do
        local a = world[i]
        if a.id ~= i or a.fresh.owner ~= i or a.fresh.round ~= r then return false end
        seen[a.child.id] = (seen[a.child.id] or 0) + 1
      end
      for i = 1, 200 do if seen[-i] ~= 1 then return false end end
      for i = 1, 50 do if counters[i](0) ~= i + r then return false end end
      for i = 1, 30 do
        local total, box = accumulators[i]()
        if total ~= i * r or box.v ~= total then return false end
      end
      return true)";

    for (const std::size_t work : {64u, 512u, 4096u, 32768u}) {
      for (int cycle = 0; cycle < 3; ++cycle) {
        lua::IncrementalGcRequestCycle(L());
        int guard = 0;
        while (Phase() != lua::IncrementalGcPhase::Pause && guard++ < 200000) {
          if (lua::IncrementalGcStep(L(), work)) {
            break;
          }
          Run(mutate);
        }
        ASSERT_TRUE(Bool(check)) << "work " << work << ", cycle " << cycle;
      }
    }
    Run("collectgarbage()");
    EXPECT_TRUE(Bool(check));
  }

  /**
   * Black objects of `g` that hold a white one: what a missed write barrier leaves behind while a cycle marks. A
   * black weak table may hold white objects on its weak side, but no white string (strings are never cleared).
   */
  int BlackHoldingWhite(
    const global_State* const g
  )
  {
    const auto white = [](const LuaPlus::TObject& value, const bool weak) {
      return value.tt >= LUA_TSTRING && (!weak || value.tt == LUA_TSTRING) &&
        (static_cast<const GCObject*>(value.value.p)->gch.marked & lua::igc::kWhiteBits) != 0u;
    };
    int count = 0;
    for (const GCObject* object = g->rootgc; object != nullptr; object = object->gch.next) {
      if ((object->gch.marked & lua::igc::kBlack) == 0u) {
        continue;
      }
      if (object->gch.tt == LUA_TUPVALUE) {
        count += white(*object->uv.v, false) ? 1 : 0;
      } else if (object->gch.tt == LUA_TTABLE) {
        const Table& table = object->h;
        const bool weakKeys = (table.marked & lua::igc::kTableWeakKeys) != 0u;
        const bool weakValues = (table.marked & lua::igc::kTableWeakValues) != 0u;
        for (int index = 0; index < table.sizearray; ++index) {
          count += white(table.array[index], weakValues) ? 1 : 0;
        }
        for (int index = 0; index < 1 << table.lsizenode; ++index) {
          const Node& node = table.node[index];
          count += node.i_val.tt != LUA_TNIL && (white(node.i_val, weakValues) || white(node.Key(), weakKeys)) ? 1 : 0;
        }
      }
    }
    return count;
  }

  /**
   * Every kind of store while a cycle marks leaves no black object holding a white one, which the sweep would free.
   */
  TEST_P(
    IncrementalGc,
    NoStoreLeavesABlackObjectHoldingAWhiteOne
  )
  {
    HoldAllocationSteps();
    Run(R"(
      holders = {}
      for i = 1, 60 do
        local kept = {0}
        holders[i] = {list = {1, 2, 3}, map = {}, set = function(v) kept = v end, get = function() return kept end}
      end
      serial = 0)");
    lua::IncrementalGcRequestCycle(L());
    int stores = 0;
    while (stores < 40) { // the stores give the cycle more to mark than its steps do, so it wouldn't end by itself
      (void)lua::IncrementalGcStep(L(), 200u);
      if (Phase() != lua::IncrementalGcPhase::Propagate) {
        break;
      }
      L()->l_G->GCthreshold = 0xFFFFFFFFu; // the stores' own allocations take no step
      Run(R"(
        serial = serial + 1
        for i = 1, 60 do
          local h = holders[i]
          h.map['k' .. serial] = {serial}
          h.list[1] = {serial}
          table.insert(h.list, 'v' .. serial)
          rawset(h.map, {serial}, true)
          h.set({serial})
        end)");
      ++stores;
      ASSERT_EQ(BlackHoldingWhite(L()->l_G), 0) << "after store round " << stores;
    }
    EXPECT_GT(stores, 10);
    FinishCycle(256u);
    EXPECT_TRUE(Bool("for i = 1, 60 do if holders[i].get()[1] ~= serial then return false end end return true"));
  }

  /**
   * A state that gets no frames collects through its allocations alone, as Lua 5.1's allocation debt drives it.
   */
  TEST_P(
    IncrementalGc,
    AllocationAloneKeepsTheHeapBounded
  )
  {
    Run("collectgarbage()");
    const lua::IncrementalGcStats before = Stats();
    const double peakKb = Num(R"(
      local peak = 0
      for chunk = 1, 40 do
        for i = 1, 5000 do local t = {i} end
        local count = gcinfo()
        if count > peak then peak = count end
      end
      return peak)");
    EXPECT_LT(peakKb, 3.0 * 1024.0);
    EXPECT_GT(Stats().allocationSteps, before.allocationSteps);
    EXPECT_GT(Stats().cyclesFinished, before.cyclesFinished);
  }

#if SCFA_PLATFORM_WINDOWS
  /**
   * The front end keeps collecting when the session's state takes over the frames, the cycle it was in included.
   */
  TEST(
    IncrementalGcDisplayed,
    FrontEndKeepsCollectingAfterTheSessionTakesOver
  )
  {
    LuaState front(LuaState::LIB_BASE, true);
    LuaState session(LuaState::LIB_BASE, true);
    moho::CUIManager manager;
    manager.SetFrameLuaState(&front);
    EXPECT_TRUE(lua::IncrementalGcGetStats(front.GetCState()).framed);

    lua_State* const L = front.GetCState();
    lua::IncrementalGcFullCycle(L);
    L->l_G->GCthreshold = 0xFFFFFFFFu;
    RunIn(front, "prefs = {} for i = 1, 3000 do prefs[i] = {i, 'p' .. i} end");
    lua::IncrementalGcRequestCycle(L);
    for (int step = 0; step < 4; ++step) {
      (void)lua::IncrementalGcStep(L, 256u);
    }
    ASSERT_NE(lua::IncrementalGcGetPhase(L), lua::IncrementalGcPhase::Pause);
    const std::uint64_t finishedBefore = lua::IncrementalGcGetStats(L).cyclesFinished;

    manager.SetFrameLuaState(&session);
    EXPECT_FALSE(lua::IncrementalGcGetStats(L).framed);
    EXPECT_TRUE(lua::IncrementalGcGetStats(session.GetCState()).framed);

    // Only preference reads and their garbage from here on, no frames.
    const double peakKb = RunIn(front, R"(
      local peak = 0
      for chunk = 1, 40 do
        for i = 1, 5000 do local t = {prefs[i - math.floor(i / 3000) * 3000 + 1][1]} end
        local count = gcinfo()
        if count > peak then peak = count end
      end
      return peak)")
                            .GetNumber();
    EXPECT_GT(lua::IncrementalGcGetStats(L).cyclesFinished, finishedBefore);
    EXPECT_LT(peakKb, 4.0 * 1024.0);
    EXPECT_EQ(RunIn(front, "return prefs[2999][1]").GetNumber(), 2999.0);

    manager.SetFrameLuaState(nullptr);
    EXPECT_FALSE(lua::IncrementalGcGetStats(session.GetCState()).framed);
  }
#endif

  TEST_P(
    IncrementalGc,
    CollectgarbageInAFramedStateFreesWeakEntries
  )
  {
    lua::IncrementalGcSetDisplayed(L());
    lua::IncrementalGcRequestCycle(L());
    (void)lua::IncrementalGcStep(L(), 128u);
    BuildWeak();
    Run("collectgarbage()");
    EXPECT_TRUE(CheckWeak());
    lua::IncrementalGcSetDisplayed(nullptr);
  }

  /**
   * Coroutines with open upvalues survive steps between resumes, and a closure keeps its open upvalue's value after
   * the suspended coroutine it points into is collected.
   */
  TEST_P(
    IncrementalGc,
    CoroutinesWithOpenUpvaluesSurviveSteps
  )
  {
    Run(R"(
      cos = {}
      for i = 1, 20 do
        local id = i -- Lua 5.0's loop variable is one for the whole loop
        cos[i] = coroutine.create(function()
          local data = {value = id * 10}
          local function bump() data.value = data.value + 1 return data.value end
          for k = 1, 30 do coroutine.yield(bump(), {k}) end
          return data.value
        end)
      end
      do
        local co = coroutine.create(function()
          local x = {v = 42}
          orphan = function() return x.v end
          coroutine.yield()
        end)
        coroutine.resume(co)
      end)");
    for (int round = 1; round <= 30; ++round) {
      if (Phase() == lua::IncrementalGcPhase::Pause) {
        lua::IncrementalGcRequestCycle(L());
      }
      (void)lua::IncrementalGcStep(L(), round % 2 == 0 ? 128u : 2048u);
      ASSERT_TRUE(Bool(
        R"(
        local r = )" +
        std::to_string(round) + R"(
        for i = 1, 20 do
          local ok, value, box = coroutine.resume(cos[i])
          if not ok or value ~= i * 10 + r or box[1] ~= r then return false end
        end
        local junk = {} for i = 1, 200 do junk[i] = {i} end
        return orphan() == 42)"
      )) << "round "
         << round;
    }
    FinishCycle(1u << 12);
    Run("collectgarbage() collectgarbage()");
    EXPECT_EQ(Num("return orphan()"), 42.0);
  }

  /**
   * A C function whose one upvalue it replaces (with its argument) or returns: lua_replace of a table.
   */
  int SwapUpvalue(
    lua_State* const L
  )
  {
    if (lua_gettop(L) >= 1) {
      lua_pushvalue(L, 1);
      lua_replace(L, lua_upvalueindex(1));
      return 0;
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    return 1;
  }

  /**
   * The lobby's hazard: a table moved by lua_replace during the sweep, after the sweep passed it, is scanned by the
   * next cycle, so what it holds stays alive.
   */
  TEST_P(
    IncrementalGc,
    LuaReplaceDuringTheSweepIsScannedNextCycle
  )
  {
    HoldAllocationSteps();
    lua_pushnil(L());
    lua_pushcclosure(L(), &SwapUpvalue, 1);
    {
      const LuaObject closure(mState.get(), -1);
      mState->GetGlobals().SetObject("holder", closure);
    }
    lua_settop(L(), -2);

    for (int round = 1; round <= 24; ++round) {
      lua::IncrementalGcRequestCycle(L());
      // Into the sweep, at a different place each round.
      while (Phase() == lua::IncrementalGcPhase::Propagate) {
        (void)lua::IncrementalGcStep(L(), 512u);
      }
      for (int step = 0; step < round * 3 && Phase() != lua::IncrementalGcPhase::Pause; ++step) {
        (void)lua::IncrementalGcStep(L(), 64u);
      }
      Run("holder({inner = {value = " + std::to_string(round) + ", text = 'v' .. " + std::to_string(round) + "}})");
      FinishCycle(256u);
      // The next cycles, with garbage that reuses freed memory.
      for (int cycle = 0; cycle < 2; ++cycle) {
        Run("local junk = {} for i = 1, 500 do junk[i] = {i, i} end");
        lua::IncrementalGcRequestCycle(L());
        FinishCycle(256u);
      }
      ASSERT_EQ(Num("return holder().inner.value"), static_cast<double>(round)) << "round " << round;
      ASSERT_TRUE(Bool("return holder().inner.text == 'v' .. " + std::to_string(round)));
    }
  }

  TEST_P(
    IncrementalGc,
    LuaObjectRootsHeldFromCppSurvive
  )
  {
    LuaObject held;
    held.AssignNewTable(mState.get(), 0, 0);
    held.SetString("name", "kept");
    {
      LuaObject inner;
      inner.AssignNewTable(mState.get(), 0, 0);
      inner.SetNumber("n", 5.0f);
      held.SetObject("inner", inner);
    }
    Run("local junk = {} for i = 1, 3000 do junk[i] = {i} end collectgarbage()");

    lua::IncrementalGcRequestCycle(L());
    for (int step = 0; step < 6; ++step) {
      (void)lua::IncrementalGcStep(L(), 128u);
    }
    // Made while the cycle runs, held only from C++.
    LuaObject late;
    late.AssignNewTable(mState.get(), 0, 0);
    {
      LuaObject child;
      child.AssignNewTable(mState.get(), 0, 0);
      child.SetNumber("n", 9.0f);
      late.SetObject("t", child);
    }
    Run("local junk = {} for i = 1, 3000 do junk[i] = {i} end");
    FinishCycle(512u);
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(512u);
    Run("collectgarbage()");

    EXPECT_STREQ(held.GetByName("name").GetString(), "kept");
    EXPECT_EQ(held.GetByName("inner").GetByName("n").GetNumber(), 5.0);
    EXPECT_EQ(late.GetByName("t").GetByName("n").GetNumber(), 9.0);
  }

  /**
   * table.insert's length fast path gives the same answers with lua_FastTableLength on and off while cycles run.
   */
  TEST_P(
    IncrementalGc,
    TableLengthFastPathAgreesDuringCycles
  )
  {
    const char* const fill = R"(
      local results = {}
      for size = 1, 60 do
        local t = {}
        for i = 1, size do table.insert(t, i * 2) end
        table.insert(t, 1, -1)
        local junk = {} for i = 1, 50 do junk[i] = {i} end
        results[size] = table.getn(t) * 1000 + t[1] + t[size + 1]
      end
      local sum = 0
      for size = 1, 60 do sum = sum + results[size] end
      return sum)";
    const bool saved = moho::lua_FastTableLength;
    double answers[2] = {0.0, 0.0};
    for (int pass = 0; pass < 2; ++pass) {
      moho::lua_FastTableLength = pass == 0;
      for (int round = 0; round < 20; ++round) {
        if (Phase() == lua::IncrementalGcPhase::Pause) {
          lua::IncrementalGcRequestCycle(L());
        }
        (void)lua::IncrementalGcStep(L(), 192u);
        const double answer = Num(fill);
        if (round == 0) {
          answers[pass] = answer;
        }
        ASSERT_EQ(answer, answers[pass]) << "pass " << pass << ", round " << round;
      }
    }
    moho::lua_FastTableLength = saved;
    EXPECT_EQ(answers[0], answers[1]);
  }

  /**
   * The table a global of `state` holds.
   */
  Table* GlobalTable(
    LuaState& state,
    const char* const name
  )
  {
    lua_State* const L = state.GetCState();
    lua_pushstring(L, name);
    lua_gettable(L, LUA_GLOBALSINDEX);
    Table* const table =
      lua_type(L, -1) == LUA_TTABLE ? static_cast<Table*>(const_cast<void*>(lua_topointer(L, -1))) : nullptr;
    lua_settop(L, -2);
    return table;
  }

  [[nodiscard]] bool IsBlackTable(
    const Table* const table
  )
  {
    return table != nullptr && (table->marked & lua::igc::kBlack) != 0u;
  }

  /**
   * Weak tables stay black once traversed, so a store into one after that must send it back through its barrier: the
   * strong side of a new entry is kept, its weak side is cleared when nothing else holds it, at every moment between
   * the traversal and the atomic phase (the checks before it included).
   */
  TEST_P(
    IncrementalGc,
    WeakTablesStoredIntoAfterTheirTraversal
  )
  {
    HoldAllocationSteps();
    Run(R"(
      wv = setmetatable({}, {__mode = 'v'})
      wk = setmetatable({}, {__mode = 'k'})
      wkv = setmetatable({}, {__mode = 'kv'})
      live = {}
      pad = {} for i = 1, 4000 do pad[i] = {i, {i}} end
      serial = 0
      function store()
        serial = serial + 1
        local s = serial
        local kept = {id = s}
        live[s] = kept
        wv[s] = {gone = s}                 -- nothing else holds the value
        wv[-s] = kept
        wv['s' .. s] = 'text' .. s
        wk[{gone = s}] = {s}               -- nothing else holds the key
        wk[kept] = {payload = {deep = s}}  -- the value is held by this entry alone
        wkv[kept] = kept
        wkv[{gone = s}] = kept
        wkv[-s] = {gone = s}
      end
      function check()
        local nv, nk, nkv = 0, 0, 0
        for k, v in pairs(wv) do nv = nv + 1 end
        for k, v in pairs(wk) do nk = nk + 1 end
        for k, v in pairs(wkv) do nkv = nkv + 1 end
        if nv ~= 2 * serial or nk ~= serial or nkv ~= serial then return 'counts ' .. nv .. ' ' .. nk .. ' ' .. nkv .. ' of ' .. serial end
        for s = 1, serial do
          local kept = live[s]
          if wv[s] ~= nil or wv[-s] ~= kept or wv['s' .. s] ~= 'text' .. s then return 'wv ' .. s end
          if wk[kept].payload.deep ~= s then return 'wk ' .. s end
          if wkv[kept] ~= kept or wkv[-s] ~= nil then return 'wkv ' .. s end
        end
        return 'ok'
      end)");
    const auto allBlack = [this] {
      return IsBlackTable(GlobalTable(*mState, "wv")) && IsBlackTable(GlobalTable(*mState, "wk")) &&
        IsBlackTable(GlobalTable(*mState, "wkv"));
    };
    // One single step a call, so a store can be placed a chosen number of steps before the atomic phase: `storeAt`
    // steps after the three tables turned black (never, when negative). Returns the steps from there to the phase's
    // end.
    const auto cycle = [this, &allBlack](const int storeAt) {
      lua::IncrementalGcRequestCycle(L());
      int sinceBlack = -1;
      int guard = 0;
      while (Phase() == lua::IncrementalGcPhase::Propagate && guard++ < 2000000) {
        if (sinceBlack < 0 && allBlack()) {
          sinceBlack = 0;
        }
        if (sinceBlack >= 0 && sinceBlack == storeAt) {
          L()->l_G->GCthreshold = 0xFFFFFFFFu;
          Run("store()");
          EXPECT_EQ(BlackHoldingWhite(L()->l_G), 0) << "store " << storeAt << " steps after the traversal";
        }
        (void)lua::IncrementalGcStep(L(), 1u);
        sinceBlack += sinceBlack >= 0 ? 1 : 0;
      }
      FinishCycle(256u);
      return sinceBlack;
    };
    Run("collectgarbage()");
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    const int steps = cycle(-1); // the last of them is the atomic phase
    ASSERT_GT(steps, 8);
    int stored = 0;
    for (const int beforeAtomic : {1, 2, 3, 4, 6, 9, 17, steps / 2, steps}) {
      const int serialBefore = static_cast<int>(Num("return serial"));
      const int now = cycle(-1); // the heap as the store cycle will find it
      (void)cycle(std::max(0, now - beforeAtomic));
      stored += static_cast<int>(Num("return serial")) - serialBefore;
      // The entries with a dead side went in this cycle; what was kept survives memory being reused.
      ASSERT_STREQ(Run("return check()").GetString(), "ok") << beforeAtomic << " steps before the atomic phase";
      Run("local junk = {} for i = 1, 3000 do junk[i] = {i, 'j' .. i} end");
      (void)cycle(-1);
      ASSERT_STREQ(Run("return check()").GetString(), "ok") << beforeAtomic << " steps, after the next cycle";
    }
    EXPECT_EQ(stored, 9);
    EXPECT_EQ(Stats().userdataWalks, 0u);
  }

  /**
   * A weak table made strong after its traversal keeps what it holds, and one made weak loses it a cycle later.
   */
  TEST_P(
    IncrementalGc,
    WeakModeChangedDuringACycle
  )
  {
    HoldAllocationSteps();
    Run(R"(
      weakMeta = {__mode = 'v'}
      becomesStrong = setmetatable({}, weakMeta)
      becomesWeak = {}
      for i = 1, 50 do becomesStrong[i] = {i} becomesWeak[i] = {i} end
      pad = {} for i = 1, 3000 do pad[i] = {i} end)");
    lua::IncrementalGcRequestCycle(L());
    int guard = 0;
    while (
      guard++ < 200000 &&
      !(IsBlackTable(GlobalTable(*mState, "becomesStrong")) && IsBlackTable(GlobalTable(*mState, "becomesWeak")))) {
      (void)lua::IncrementalGcStep(L(), 64u);
      ASSERT_EQ(Phase(), lua::IncrementalGcPhase::Propagate);
    }
    L()->l_G->GCthreshold = 0xFFFFFFFFu;
    Run("setmetatable(becomesStrong, nil) setmetatable(becomesWeak, weakMeta)");
    FinishCycle(64u);
    Run("local junk = {} for i = 1, 3000 do junk[i] = {i, 'j' .. i} end");
    EXPECT_TRUE(Bool("for i = 1, 50 do if becomesStrong[i][1] ~= i then return false end end return true"));
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(256u);
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(256u);
    EXPECT_TRUE(Bool("for i = 1, 50 do if becomesStrong[i][1] ~= i then return false end end return true"));
    EXPECT_TRUE(Bool("for i = 1, 50 do if becomesWeak[i] ~= nil then return false end end return true"));
  }

  /**
   * The check before the atomic phase leaves it only the weak tables with something to remove.
   */
  TEST_P(
    IncrementalGc,
    AtomicPhaseClearsOnlyTheWeakTablesWithDeadEntries
  )
  {
    HoldAllocationSteps();
    Run(R"(
      held = {}
      tables = {}
      for i = 1, 400 do
        local t = setmetatable({}, {__mode = 'v'})
        for j = 1, 4 do local v = {i, j} held[i * 4 + j] = v t[j] = v end
        tables[i] = t
      end
      for i = 1, 5 do tables[i * 50][9] = {} end)");
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(256u);
    const lua::IncrementalGcStats stats = Stats();
    EXPECT_GE(stats.weakTablesListed, 400u);
    EXPECT_GE(stats.weakTablesCleared, 5u);
    EXPECT_LE(stats.weakTablesCleared, 10u);
    EXPECT_TRUE(Bool(R"(
      for i = 1, 400 do
        for j = 1, 4 do if tables[i][j] ~= held[i * 4 + j] then return false end end
        if tables[i][9] ~= nil then return false end
      end
      return true)"));
  }

  /**
   * A table too big for one step is traversed in pieces; stores into it while that goes on lose nothing.
   */
  TEST_P(
    IncrementalGc,
    BigTablesAreTraversedInPieces
  )
  {
    HoldAllocationSteps();
    Run(R"(
      bigList = {} for i = 1, 30000 do bigList[i] = {i} end
      bigMap = {} for i = 1, 30000 do bigMap['k' .. i] = {i} end
      bigWeak = setmetatable({}, {__mode = 'k'})
      for i = 1, 6000 do bigWeak[bigList[i]] = {i} end
      for i = 1, 100 do bigWeak[{}] = i end
      round = 0)");
    const lua::IncrementalGcStats before = Stats();
    for (int cycle = 0; cycle < 3; ++cycle) {
      lua::IncrementalGcRequestCycle(L());
      int guard = 0;
      while (Phase() != lua::IncrementalGcPhase::Pause && guard++ < 2000000) {
        if (lua::IncrementalGcStep(L(), 256u)) {
          break;
        }
        if (cycle > 0 && Phase() == lua::IncrementalGcPhase::Propagate && guard % 3 == 0) {
          L()->l_G->GCthreshold = 0xFFFFFFFFu;
          Run(R"(
            round = round + 1
            local i = round - math.floor(round / 30000) * 30000 + 1
            bigList[i] = {i}
            bigMap['k' .. i] = {i}
            bigMap['new' .. round] = {round}
            bigWeak[bigList[i]] = {i})");
        }
      }
      Run("local junk = {} for i = 1, 3000 do junk[i] = {i, 'j' .. i} end");
    }
    const lua::IncrementalGcStats after = Stats();
    EXPECT_GT(after.tablePieces, before.tablePieces + 20u);
    EXPECT_GT(after.tableScansDropped, before.tableScansDropped);
    lua::IncrementalGcRequestCycle(L());
    FinishCycle(1024u);
    EXPECT_TRUE(Bool(R"(
      for i = 1, 30000 do
        if bigList[i][1] ~= i or bigMap['k' .. i][1] ~= i then return false end
      end
      for r = 1, round do if bigMap['new' .. r][1] ~= r then return false end end
      local weak = 0
      for k, v in pairs(bigWeak) do weak = weak + 1 if k[1] ~= v[1] then return false end end
      local added = round + 1 - 6000
      if added < 0 then added = 0 end
      return weak == 6000 + added)"));
  }

  /**
   * Keys of `t[k] = nil` entries that died are forgotten in pieces after the atomic phase, before anything is freed.
   */
  TEST_P(
    IncrementalGc,
    DeadRemovedKeysAreForgottenBeforeTheSweep
  )
  {
    HoldAllocationSteps();
    Run(R"(
      holders = {}
      for i = 1, 300 do
        local t = {}
        for j = 1, 40 do t[{j}] = j end
        for k in pairs(t) do t[k] = nil end
        t.name = 'n' .. i
        holders[i] = t
      end)");
    lua::IncrementalGcRequestCycle(L());
    int forgetSteps = 0;
    int guard = 0;
    while (Phase() != lua::IncrementalGcPhase::Pause && guard++ < 2000000) {
      forgetSteps += Phase() == lua::IncrementalGcPhase::ForgetKeys ? 1 : 0;
      if (lua::IncrementalGcStep(L(), 256u)) {
        break;
      }
      if (Phase() == lua::IncrementalGcPhase::ForgetKeys) {
        L()->l_G->GCthreshold = 0xFFFFFFFFu;
        Run("for i = 1, 300, 7 do holders[i][{i}] = i end"); // the program goes on between the pieces
      }
    }
    EXPECT_GT(forgetSteps, 1);
    int danglingKeys = 0;
    int tables = 0;
    lua_pushstring(L(), "holders");
    lua_gettable(L(), LUA_GLOBALSINDEX);
    for (int holder = 1; holder <= 300; ++holder) {
      lua_rawgeti(L(), -1, holder);
      const Table* const table = static_cast<const Table*>(lua_topointer(L(), -1));
      lua_settop(L(), -2);
      ASSERT_NE(table, nullptr);
      ++tables;
      for (int index = 0; index < 1 << table->lsizenode; ++index) {
        const Node& node = table->node[index];
        danglingKeys += node.i_val.tt == LUA_TNIL && node.KeyTag() > LUA_TSTRING ? 1 : 0;
      }
    }
    lua_settop(L(), -2);
    EXPECT_EQ(tables, 300);
    EXPECT_EQ(danglingKeys, 0);
    Run("local junk = {} for i = 1, 3000 do junk[i] = {i} end");
    EXPECT_TRUE(Bool(R"(
      for i = 1, 300 do
        local t = holders[i]
        local n = 0
        for k, v in pairs(t) do n = n + 1 end
        local want = 1
        if math.mod(i - 1, 7) == 0 then want = 2 end
        if t.name ~= 'n' .. i or n < want then return false end
      end
      return true)"));
  }

  /**
   * A userdata payload whose destructor (the finalizer) reports the id it was given.
   */
  struct CountedPayload
  {
    int id = 0;
  };

  std::map<int, int>& FinalizedIds()
  {
    static std::map<int, int> ids;
    return ids;
  }

  class CountedPayloadType final : public scfa::RType
  {
  public:
    CountedPayloadType()
    {
      size_ = static_cast<int>(sizeof(CountedPayload));
      ctorRefFunc_ = &Construct;
      dtrFunc_ = &Destroy;
    }

    [[nodiscard]] const char* GetName() const override
    {
      return "IncrementalGcCountedPayload";
    }

    static CountedPayloadType& Instance()
    {
      static CountedPayloadType type;
      return type;
    }

  private:
    static scfa::RRef Construct(
      void* const payload
    )
    {
      static_cast<CountedPayload*>(payload)->id = 0;
      return scfa::RRef{payload, &Instance()};
    }

    static void Destroy(
      void* const payload
    )
    {
      ++FinalizedIds()[static_cast<CountedPayload*>(payload)->id];
    }
  };

  /**
   * A new userdata with a finalizer, stored as `table[id]` when `table` is given; otherwise only `out` holds it.
   */
  void NewCounted(
    LuaState& state,
    LuaObject* const table,
    const int id,
    LuaObject* const out = nullptr
  )
  {
    LuaObject userdata;
    const scfa::RRef ref = userdata.AssignNewUserData(&state, &CountedPayloadType::Instance());
    static_cast<CountedPayload*>(ref.mObj)->id = id;
    if (table != nullptr) {
      table->SetObject(id, userdata);
    }
    if (out != nullptr) {
      *out = userdata;
    }
  }

  /**
   * Finalizers run once each, for exactly the userdata nothing holds, whether a userdata was made before the check
   * that precedes the atomic phase or during it, dropped next to others or alone, or held again only from C++.
   */
  TEST_P(
    IncrementalGc,
    FinalizersRunOnceForExactlyTheUnreachedUserdata
  )
  {
    HoldAllocationSteps();
    int nextId = 1;
    std::map<int, int> expected;
    for (int round = 0; round < 6; ++round) {
      FinalizedIds().clear();
      expected.clear();
      {
        LuaObject kept;
        kept.AssignNewTable(mState.get(), 0, 0);
        mState->GetGlobals().SetObject("kept", kept);
        // Made before the cycle: runs of dropped neighbours, the newest and the oldest among them.
        const int first = nextId;
        const int count = 700;
        for (int index = 0; index < count; ++index) {
          NewCounted(*mState, &kept, nextId++);
        }
        for (int index = 0; index < count; ++index) {
          const int pattern = index % 11;
          if (index == 0 || index == count - 1 || pattern == 3 || pattern == 4 || pattern == 5 || pattern == 9) {
            kept.SetNil(first + index);
            expected[first + index] = 1;
          }
        }
        Run("pad = {} for i = 1, 2000 do pad[i] = {i} end");
        lua::IncrementalGcRequestCycle(L());
        std::vector<LuaObject> heldFromCpp;
        int guard = 0;
        const int every = 1 + round * 3;
        while (Phase() == lua::IncrementalGcPhase::Propagate && guard++ < 200000) {
          (void)lua::IncrementalGcStep(L(), round % 2 == 0 ? 96u : 900u);
          if (Phase() != lua::IncrementalGcPhase::Propagate || guard % every != 0) {
            continue;
          }
          L()->l_G->GCthreshold = 0xFFFFFFFFu;
          // Made while the cycle marks: one kept, one dropped at once, one held from C++ alone.
          NewCounted(*mState, &kept, nextId++);
          expected[nextId] = 1;
          NewCounted(*mState, nullptr, nextId++);
          heldFromCpp.emplace_back();
          NewCounted(*mState, nullptr, nextId++, &heldFromCpp.back());
        }
        FinishCycle(256u);
        ASSERT_EQ(FinalizedIds(), expected) << "round " << round;
        EXPECT_EQ(Stats().userdataWalks, 0u);
        EXPECT_LT(Stats().userdataLooked, static_cast<std::uint64_t>(nextId - first)) << "round " << round;

        // The finalized ones are freed by the next cycle and nothing runs twice; what C++ held goes once released.
        for (const LuaObject& held : heldFromCpp) {
          expected[static_cast<CountedPayload*>(held.GetUserData().mObj)->id] = 1;
        }
        heldFromCpp.clear();
        Run("local junk = {} for i = 1, 2000 do junk[i] = {i, 'j' .. i} end");
        lua::IncrementalGcRequestCycle(L());
        FinishCycle(512u);
        ASSERT_EQ(FinalizedIds(), expected) << "round " << round << ", after the next cycle";
        lua::IncrementalGcRequestCycle(L());
        FinishCycle(512u);
        ASSERT_EQ(FinalizedIds(), expected) << "round " << round << ", after two more cycles";
        int alive = 0;
        for (const GCObject* object = L()->l_G->rootudata; object != nullptr; object = object->gch.next) {
          alive += object->u.type == &CountedPayloadType::Instance() ? 1 : 0;
        }
        EXPECT_EQ(alive, (nextId - first) - static_cast<int>(expected.size())) << "round " << round;
      }
      mState->GetGlobals().SetNil("kept");
      Run("collectgarbage() collectgarbage()");
    }
    FinalizedIds().clear();
  }

  /**
   * Black userdata of `g` whose metatable is white.
   */
  int BlackUserdataWithWhiteMetatable(
    const global_State* const g
  )
  {
    int count = 0;
    for (const GCObject* object = g->rootudata; object != nullptr; object = object->gch.next) {
      const Table* const metatable = object->u.metatable;
      const bool black = (object->gch.marked & lua::igc::kBlack) != 0u;
      count += black && metatable != nullptr && (metatable->marked & lua::igc::kWhiteBits) != 0u ? 1 : 0;
    }
    return count;
  }

  /**
   * A new userdata stored into a black upvalue is marked at once, and its metatable before the program goes on.
   */
  TEST_P(
    IncrementalGc,
    AUserdataStoredIntoABlackUpvalueHasItsMetatableMarkedAtOnce
  )
  {
    HoldAllocationSteps();
    Run(R"(
      local kept = {0}
      set = function(v) kept = v end
      get = function() return kept end
      pad = {}
      for i = 1, 500 do pad[i] = {i} end)");
    lua::IncrementalGcRequestCycle(L());
    int barrierStores = 0;
    for (int guard = 0; guard < 100000 && Phase() == lua::IncrementalGcPhase::Propagate; ++guard) {
      (void)lua::IncrementalGcStep(L(), 256u);
      if (Phase() != lua::IncrementalGcPhase::Propagate) {
        break;
      }
      L()->l_G->GCthreshold = 0xFFFFFFFFu; // the stores' own allocations take no step
      if (guard % 4 != 3) {
        continue;
      }
      LuaObject userdata;
      (void)userdata.AssignNewUserData(mState.get(), &CountedPayloadType::Instance());
      LuaObject metatable;
      metatable.AssignNewTable(mState.get(), 0, 0);
      userdata.SetMetaTable(metatable);
      mState->GetGlobals().SetObject("u", userdata);
      const std::uint64_t barriers = Stats().barriers;
      Run("set(u)");
      if (Stats().barriers != barriers) {
        ++barrierStores;
        ASSERT_EQ(BlackUserdataWithWhiteMetatable(L()->l_G), 0) << "store " << barrierStores;
      }
    }
    EXPECT_GT(barrierStores, 3);
    FinishCycle(256u);
    EXPECT_TRUE(Bool("return rawequal(get(), u)"));
    EXPECT_TRUE(mState->GetGlobals().GetByName("u").GetMetaTable().IsTable());
  }

  /**
   * The second walk over the values C++ holds prefetches from the first one's trail and marks the same things, with
   * LuaObjects made and destroyed in between.
   */
  TEST_P(
    IncrementalGc,
    LuaObjectRootsSurviveAsTheirListChanges
  )
  {
    HoldAllocationSteps();
    struct Root
    {
      std::unique_ptr<LuaObject> object;
      int id;
    };
    std::vector<Root> roots;
    int serial = 0;
    const auto add = [this, &roots, &serial] {
      roots.push_back({std::make_unique<LuaObject>(), ++serial});
      LuaObject& object = *roots.back().object;
      object.AssignNewTable(mState.get(), 0, 0);
      LuaObject child;
      child.AssignNewTable(mState.get(), 0, 0);
      child.SetNumber("id", static_cast<float>(serial));
      object.SetObject("child", child);
    };
    for (int index = 0; index < 3000; ++index) {
      add();
    }
    for (int round = 0; round < 5; ++round) {
      lua::IncrementalGcRequestCycle(L());
      (void)lua::IncrementalGcStep(L(), 2048u);
      L()->l_G->GCthreshold = 0xFFFFFFFFu;
      // Between the cycle's first walk and the atomic phase's: a run destroyed, others spread out, new ones made.
      roots.erase(roots.begin() + 100 * round, roots.begin() + 100 * round + 40 + 300 * (round % 2));
      for (std::size_t index = roots.size(); index > 7; index -= 7) {
        roots.erase(roots.begin() + static_cast<std::ptrdiff_t>(index - 1));
      }
      for (int index = 0; index < 500 + 900 * (round % 2); ++index) {
        add();
      }
      FinishCycle(1024u);
      Run("local junk = {} for i = 1, 3000 do junk[i] = {i, 'j' .. i} end");
      lua::IncrementalGcRequestCycle(L());
      FinishCycle(1024u);
      for (const Root& root : roots) {
        ASSERT_TRUE(root.object->IsTable());
        ASSERT_EQ(root.object->GetByName("child").GetByName("id").GetNumber(), static_cast<double>(root.id));
      }
    }
  }

  /**
   * A requested cycle advances a little every frame and takes the same time at any frame rate: longer than the wait
   * for the next 5-second request, which starts nothing while the cycle runs.
   */
  TEST_P(
    IncrementalGc,
    FramesSpreadARequestedCycleOverTheSameTimeAtAnyFrameRate
  )
  {
    Run(R"(
      keep = {}
      for i = 1, 20000 do keep[i] = {i, name = 'n' .. i} end
    )");
    lua::IncrementalGcSetDisplayed(L());
    for (const float fps : {30.0f, 60.0f, 240.0f}) {
      HoldAllocationSteps();
      const lua::IncrementalGcStats before = Stats();
      lua::IncrementalGcRequestCycle(L());
      ASSERT_EQ(Phase(), lua::IncrementalGcPhase::Propagate) << fps;
      float seconds = 0.0f;
      float sinceRequest = 0.0f;
      std::uint64_t frames = 0;
      while (Phase() != lua::IncrementalGcPhase::Pause && seconds < 60.0f) {
        seconds += 1.0f / fps;
        sinceRequest += 1.0f / fps;
        if (sinceRequest > 5.0f) {
          sinceRequest = 0.0f;
          lua::IncrementalGcRequestCycle(L());
        }
        lua::IncrementalGcFrameStep(L(), 1.0f / fps);
        ++frames;
      }
      const lua::IncrementalGcStats after = Stats();
      EXPECT_EQ(after.cyclesFinished, before.cyclesFinished + 1u) << fps;
      EXPECT_EQ(after.requestedCycles, before.requestedCycles + 1u) << fps;
      EXPECT_GT(seconds, 5.0f) << fps;
      EXPECT_LT(seconds, 12.0f) << fps;
      EXPECT_GT(after.frameSteps - before.frameSteps, 100u) << fps;
      EXPECT_LE(after.frameSteps - before.frameSteps, frames) << fps;
      EXPECT_EQ(after.allocationSteps, before.allocationSteps) << fps;
    }
    lua::IncrementalGcSetDisplayed(nullptr);
  }

  /**
   * A state closed in the middle of a cycle tears down as the shipped one does.
   */
  TEST(
    IncrementalGcTeardown,
    CloseWithACycleUnderWay
  )
  {
    for (int phaseSteps = 0; phaseSteps < 60; phaseSteps += 7) {
      auto state = std::make_unique<LuaState>(LuaState::LIB_BASE, true);
      lua_State* const L = state->GetCState();
      RunIn(*state, "t = {} for i = 1, 2000 do t[i] = {i, 's' .. i} end t = nil");
      lua::IncrementalGcRequestCycle(L);
      for (int step = 0; step < phaseSteps; ++step) {
        (void)lua::IncrementalGcStep(L, 512u);
      }
      state.reset();
    }
  }
} // namespace
