// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The shipped 5.0 stop-the-world collector every game state uses (collectgarbage, weak tables,
// roots held from C++).

#include <utility>
#include <memory>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaArena.h"
#include "lua/LuaMemAccounting.h"

namespace
{
  using LuaPlus::LuaObject;
  using LuaPlus::LuaState;

  class LuaGc : public scfa_lua_tests::LuaFixture
  {
  protected:
    int CountKb()
    {
      return lua_getgccount(L());
    }
  };

  TEST_F(
    LuaGc,
    CollectFreesUnreachableObjects
  )
  {
    Run("big = {} for i = 1, 20000 do big[i] = {i, 'payload' .. i} end");
    const int withGarbage = CountKb();
    Run("big = nil collectgarbage()");
    const int afterCollect = CountKb();
    EXPECT_LT(afterCollect, withGarbage);
    EXPECT_LT(afterCollect, withGarbage / 2) << withGarbage << " KB -> " << afterCollect << " KB";
  }

  /**
   * 5.0 weak tables: a weak entry goes when its object is collected; strings, numbers and booleans
   * are values, never weak.
   */
  TEST_F(
    LuaGc,
    WeakTables
  )
  {
    EXPECT_TRUE(Bool(R"(
      local wv = setmetatable({}, {__mode = 'v'})
      local wk = setmetatable({}, {__mode = 'k'})
      local wkv = setmetatable({}, {__mode = 'kv'})
      local keep = {}
      wv[1] = {} wv[2] = keep wv[3] = 'string' wv[4] = 5 wv[5] = true
      wk[{}] = 1 wk[keep] = 2 wk['strkey'] = 3
      wkv[{}] = 'a' wkv['s'] = {} wkv[keep] = keep
      collectgarbage()
      local wkCount = 0
      for k, v in pairs(wk) do wkCount = wkCount + 1 end
      local wkvCount = 0
      for k, v in pairs(wkv) do wkvCount = wkvCount + 1 end
      return wv[1] == nil and wv[2] == keep and wv[3] == 'string' and wv[4] == 5 and wv[5] == true
         and wkCount == 2 and wk[keep] == 2 and wk.strkey == 3
         and wkvCount == 1 and wkv[keep] == keep)"));
  }

  TEST_F(
    LuaGc,
    ReachableGraphsSurvive
  )
  {
    EXPECT_EQ(
      Num(R"(
      local function make()
        local hidden = {count = 0}
        return function() hidden.count = hidden.count + 1 return hidden.count end
      end
      counter = make()
      ring = {} ring.next = {back = ring} ring.next.next = {back = ring.next}
      for i = 1, 3 do collectgarbage() end
      counter() counter()
      return counter() + (ring.next.next.back.back == ring and 100 or 0))"),
      103.0
    );
  }

  TEST_F(
    LuaGc,
    ThresholdAndGcinfo
  )
  {
    Run("collectgarbage(1000000)");
    EXPECT_EQ(Num("local count, threshold = gcinfo() return threshold"), 1000000.0);
    // A threshold below the count collects at once and resets the threshold above the live heap.
    Run("collectgarbage(0)");
    EXPECT_TRUE(Bool("local count, threshold = gcinfo() return threshold >= count"));
  }

  /**
   * When a collection starts follows from this count, so it is the same on every system. A 32-bit build allocates
   * these very sizes (the assertions of LuaMemAccounting.h).
   */
  TEST_F(
    LuaGc,
    MemoryIsCountedInTheSizesOf32Bits
  )
  {
    Run("collectgarbage(1000000)");
    const auto counted = [this] {
      return static_cast<std::uint32_t>(L()->l_G->nblocks);
    };
    std::uint32_t before = counted();
    lua_newtable(L());
    EXPECT_EQ(counted() - before, 36u);
    before = counted();
    Run(R"(
      kept = {}
      for i = 1, 1000 do
        local held = {i, name = 'name' .. i, call = function() return kept, i end}
        kept[i] = setmetatable({next = held}, held)
      end)");
    EXPECT_EQ(counted() - before, 308543u);
  }

#if INTPTR_MAX != INT32_MAX
  TEST_F(
    LuaGc,
    APointerIsTheSame32BitsBothWays
  )
  {
    EXPECT_EQ(lua::PointerBits(nullptr), 0u);
    EXPECT_EQ(lua::PointerFromBits(0u), nullptr);
    for (int at = 0; at < 1000; ++at) {
      lua_newtable(L());
      const void* const table = lua_topointer(L(), -1);
      const std::uint32_t bits = lua::PointerBits(table);
      ASSERT_EQ(lua::PointerFromBits(bits), table);
      ASSERT_GE(bits, 0x01000000u); // where the range starts on Windows and Linux
#if !SCFA_PLATFORM_MACOS            // __PAGEZERO, see LuaArena.h
      ASSERT_EQ(bits, reinterpret_cast<std::uintptr_t>(table));
#endif
      lua_setglobal(L(), ("kept" + std::to_string(at)).c_str());
    }
  }
#endif

  TEST_F(
    LuaGc,
    StringsAreInternedAndCollected
  )
  {
    EXPECT_TRUE(Bool(R"(
      local parts = {}
      for i = 1, 5000 do parts[i] = 'str' .. i end
      parts = nil
      collectgarbage()
      local a = 'str' .. 42
      local b = 'str' .. '42'
      return a == b)"));
  }

} // namespace
