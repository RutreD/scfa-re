// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_SortByKeys: random programs around a table.sort give the same table, error, stack slots, memory, collections and
// survivors of a collection whether the order function runs or only its numbers are read.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "lua/LuaRuntimeTypes.h"

namespace moho
{
  extern bool lua_FastSort;
  extern bool lua_SortByKeys;
  extern std::atomic<std::uint32_t> gLuaSortsByKeys;
} // namespace moho

namespace
{
  std::string sSeen;           // what a program shows of itself
  std::ptrdiff_t sCleared = 0; // the stack's slots below this one hold only what the program put there

  /**
   * A value by its kind and what it says, as objects lie at other addresses in each run.
   */
  std::string Shown(
    const LuaPlus::TObject& value
  )
  {
    switch (value.tt) {
    case LUA_TNIL:
      return ".";
    case LUA_TBOOLEAN:
      return value.value.b != 0 ? "y" : "n";
    case LUA_TNUMBER:
      return std::to_string(std::bit_cast<std::uint32_t>(value.value.n));
    case LUA_TTABLE: {
      const Table* const table = static_cast<const Table*>(value.value.p);
      const Node* const nodes = table->node;
      for (int index = 0; index < 1 << table->lsizenode; ++index) {
        if (
          nodes[index].KeyIs(LUA_TSTRING) &&
          std::string_view(static_cast<const TString*>(nodes[index].KeyValue().p)->str) == "id"
        ) {
          return '#' + Shown(nodes[index].i_val);
        }
      }
      return "T";
    }
    default:
      return 't' + std::to_string(value.tt);
    }
  }

  /**
   * Nil in every slot above the top: a stack that has grown holds there what that memory held before.
   */
  void ClearAbove(
    lua_State* const L
  )
  {
    for (LuaPlus::TObject* slot = L->top; slot < L->stack + L->stacksize; ++slot) {
      slot->tt = LUA_TNIL;
    }
    sCleared = L->stacksize;
  }

  /**
   * wipe(): room enough on the stack for what follows, all of it nil.
   */
  int Wipe(
    lua_State* const L
  )
  {
    luaL_checkstack(L, 150, "");
    ClearAbove(L);
    return 0;
  }

  /**
   * near(bytes): the next collection comes after that many more bytes.
   */
  int Near(
    lua_State* const L
  )
  {
    ClearAbove(L);
    L->l_G->GCthreshold = L->l_G->nblocks + static_cast<lu_mem>(lua_tonumber(L, 1));
    return 0;
  }

  /**
   * left(): how many more calls fit below the limit of nested calls, or many while the array for them can still grow.
   */
  int Left(
    lua_State* const L
  )
  {
    constexpr int kLargest = 4096;
    lua_pushnumber(L, L->size_ci >= kLargest ? static_cast<float>(L->end_ci - L->ci) : static_cast<float>(kLargest));
    return 1;
  }

  /**
   * nested(): how many more calls out of C functions fit below their limit.
   */
  int Nested(
    lua_State* const L
  )
  {
    constexpr int kMost = 200;
    lua_pushnumber(L, static_cast<float>(kMost - L->nCcalls));
    return 1;
  }

  /**
   * arraysize(table, size): the array part ends there, whatever stands behind.
   */
  int ArraySize(
    lua_State* const L
  )
  {
    static_cast<Table*>(L->base[0].value.p)->sizearray = static_cast<int>(lua_tonumber(L, 2));
    return 0;
  }

  /**
   * finish(list, count), called where the sort was: notes the slots that the sort left, the memory, the next collection
   * and the list, empties the list and makes a collection due.
   */
  int Finish(
    lua_State* const L
  )
  {
    constexpr std::ptrdiff_t kSlots = 90;
    global_State* const g = L->l_G;
    sSeen += "slots";
    const std::ptrdiff_t end = std::min(L->stack + std::min<std::ptrdiff_t>(sCleared, L->stacksize) - L->base, kSlots);
    for (std::ptrdiff_t slot = 2; slot < end; ++slot) {
      sSeen += ' ' + Shown(L->base[slot]);
    }
    sSeen += " memory " + std::to_string(g->nblocks) + ' ' + std::to_string(g->GCthreshold) + " list";
    const int count = static_cast<int>(lua_tonumber(L, 2));
    for (int index = 1; index <= count; ++index) {
      lua_rawgeti(L, 1, index);
      sSeen += ' ' + Shown(L->top[-1]);
      lua_settop(L, -2);
    }
    for (int index = 1; index <= count; ++index) {
      lua_pushnil(L);
      lua_rawseti(L, 1, index);
    }
    g->GCthreshold = g->nblocks;
    return 0;
  }

  /**
   * note(text)
   */
  int Note(
    lua_State* const L
  )
  {
    const char* const text = lua_tostring(L, 1);
    sSeen += std::string(" note ") + (text != nullptr ? text : "?");
    return 0;
  }

  // `go` has registers enough for what a sort leaves. The new table starts the collection that `finish` made due, which
  // keeps what the registers above still hold; then the elements that are left are named.
  constexpr const char* kFrame = R"lua(
    local weak, weakest = setmetatable({}, { __mode = 'v' }), {}
    local list, count = {}, 0
    local function make(at, element)
      if type(element) == 'table' then
        element.id = at
        weak[at] = element
      end
      return element
    end
    local hits = 0
    local function go(protected)
      if hits < 0 then
        local a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t, u, v, w, x, y, z = 1
      end
      if protected then
        local ok, message = pcall(sort, list, order)
        finish(list, count)
        note(tostring(ok) .. ' ' .. string.gsub(tostring(message), '0x%x+', ''))
      else
        sort(list, order)
        finish(list, count)
      end
      local new = {}
      local left = ''
      for at = 1, table.getn(weakest) do
        left = left .. (weak[at] and 'k' or '-')
      end
      note(left .. ' hits ' .. hits)
    end
  )lua";

  // Readable ones first. `v`, `i` and [1] are the element's numbers and tables.
  constexpr std::array kOrders{
    "function(a, b) return a.v < b.v end",
    "function(a, b) return a.v > b.v end",
    "function(a, b) return b.v < a.v end",
    "function(a, b) return a.i.v < b.i.v end",
    "function(a, b) return a.i.v > b.i.v end",
    "function(a, b) return a.i.j[2] > b.i.j[2] end",
    "function(a, b) return a.i.j.k.v < b.i.j.k.v end",
    "function(a, b) return a[1] < b[1] end",
    "function(a, b) return a[1][1] < b[1][1] end",
    "function(a, b) return a[1][1] > b[1][1] end",
    "function(a, b) return a < b end",
    "function(a, b) return a > b end",
    "function(a, b) if a.v < b.v then return true end return false end",
    "function(a, b) if a.v > b.v then return true else return false end end",
    "function(a, b) local x, y = a.i, b.i return x.v < y.v end",
    "function(a, b) local x, y, z = b, a return x.v < y.v end",
    // these have to run
    "function(a, b) return a.v <= b.v end",
    "function(a, b) return a.v >= b.v end",
    "function(a, b) return not (a.v < b.v) end",
    "function(a, b) if a.v < b.v then return false end return true end",
    "function(a, b) if a.v < b.v then return true end return true end",
    "function(a, b) if a.v < b.v then return false end return false end",
    "function(a, b) if a.v < b.v then return 1 end end",
    "function(a, b) return a.v < b.i.v end",
    "function(a, b) return a.i.v < b.v end",
    "function(a, b) return a[1] < b.v end",
    "function(a, b) return a.v < a.v end",
    "function(a, b) return a[b] < b[b] end",
    "function(a, b) return a.v < 5 end",
    "function(a, b) return (a.v or 0) < (b.v or 0) end",
    "function(a, b) return a.v + 0 < b.v end",
    "function(a, b) return a.v < b.v, 1 end",
    "function(a, b, c) return a.v < b.v end",
    "function(a) return a.v < 5 end",
    "function(...) return arg[1].v < arg[2].v end",
    "function(a, b) hits = hits + 1 return a.v < b.v end",
    "function(a, b) a.w = b.v return a.v < b.v end",
    "function(a, b) a, b = b, a return a.v < b.v end",
    "function(a, b) local a = {} return b.v < 5 end",
    "function(a, b) for at = 1, 2 do if a.v < b.v then return true end end return false end",
    "function(a, b) return a.i.j.k.l.v < b.i.j.k.l.v end",
    "function(a, b) local t = list return a.v < b.v end",
    "function(a, b) return rawequal(a, b) end",
    "function(a, b) local c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t, u, v, w, x, y, z, A, B, C, D, E, F, G, "
    "H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z return a.v < b.v end",
  };
  constexpr int kReadable = 16;

  class Program
  {
  public:
    explicit Program(
      const unsigned int seed
    )
      : mRandom(seed)
      , mSeed(seed)
    {}

    [[nodiscard]] std::string Text()
    {
      // every order function in turn, and one that can be read between them
      const std::size_t order =
        mSeed % 2 == 0 ? mSeed / 2 % kOrders.size() : static_cast<std::size_t>(Below(kReadable));
      const std::string_view orderText = kOrders[order];
      const bool plainNumbers = orderText.find("a.") == orderText.npos && orderText.find("a[") == orderText.npos;
      const bool nested = orderText.find("][1]") != orderText.npos;
      const int count = One(4) ? Below(10) : One(12) ? 200 + Below(200) : Below(60);
      mRange = One(3) ? 3 : 1000;
      mOdd = One(3);
      std::string text = kFrame;
      text += "for at = 1, " + std::to_string(count) + " do weakest[at] = at end\n";
      std::vector<int> places(static_cast<std::size_t>(count));
      for (int at = 0; at < count; ++at) {
        places[static_cast<std::size_t>(at)] = at + 1;
      }
      if (One(12)) { // elements in the table's hash part
        std::ranges::shuffle(places, mRandom);
      }
      if (plainNumbers && One(3)) { // the array part ends inside the list, and numbers of other tables lie behind it
        text += NumbersBeside();
        places.clear();
      }
      const int strange = One(3) && count > 0 ? 1 + Below(count) : 0;
      for (const int at : places) {
        const std::string place = std::to_string(at);
        text += "list[" + place + "] = " +
          (at == strange    ? Strange(at)
             : plainNumbers ? Number()
                            : "make(" + place + ", " + Element(nested) + ")") +
          '\n';
      }
      if (One(20)) {
        text += "list.v, list.i, list.id = 4, { v = 6 }, 0\n";
      }
      if (One(15)) {
        text += "list.n = " + std::to_string(std::max(0, count + Below(7) - 3)) + '\n';
      }
      if (One(30)) {
        text += "setmetatable(list, { __index = function() return 1 end, __newindex = function() end })\n";
      }
      text += "count = " + std::to_string(std::max(count, 8) + 4) + '\n';
      text += "order = " + std::string(orderText) + '\n';
      const bool hook = One(10);
      if (hook) {
        constexpr std::array kHooks{"'c'", "'r'", "'l'", "'', 3"};
        text += std::string("debug.sethook(function() hits = hits + 1 end, ") +
          kHooks[static_cast<std::size_t>(Below(4))] + ")\n";
      }
      std::string call = One(2) ? "go(true)" : "note(tostring(pcall(go, false)))";
      if (One(12)) { // near the end of the calls that C allows
        call = "local function deep(n) if n == 0 then " + call + " else pcall(deep, n - 1) end end deep(" +
          std::to_string(80 + Below(119)) + ")";
      }
      if (One(4)) { // a stack that has to grow
        const std::string bytes = std::to_string(Below(700));
        text += "coroutine.wrap(function() near(" + bytes + ") " + call + " end)()\n";
      } else {
        if (One(6)) {
          text += "near(" + std::to_string(Below(3000)) + ")\n";
        } else {
          text += "wipe() ";
        }
        text += call + '\n';
      }
      return hook ? text + "debug.sethook()\n" : text;
    }

  private:
    [[nodiscard]] int Below(
      const int end
    )
    {
      return static_cast<int>(mRandom() % static_cast<unsigned int>(end));
    }

    [[nodiscard]] bool One(
      const int in
    )
    {
      return Below(in) == 0;
    }

    [[nodiscard]] std::string Number()
    {
      if (mOdd && One(6)) {
        constexpr std::array kOdd{"0/0", "-(0/0)", "1/0", "-1/0", "0", "-0", "0 * -1", "1e-44"};
        return kOdd[static_cast<std::size_t>(Below(static_cast<int>(kOdd.size())))];
      }
      return std::to_string(Below(mRange)) + (One(4) ? ".25" : "");
    }

    [[nodiscard]] std::string Element(
      const bool nested
    )
    {
      const std::string first = nested ? "{ " + Number() + " }" : Number();
      return "{ " + first + ", v = " + Number() + ", i = { v = " + Number() + ", j = { 1, " + Number() +
        ", k = { v = " + Number() + ", l = { v = " + Number() + " } } } } }";
    }

    /**
     * A list of four numbers in its array part and four in its hash part, among arrays of that size.
     */
    [[nodiscard]] std::string NumbersBeside()
    {
      const auto four = [this] {
        std::string numbers;
        for (int number = 0; number < 4; ++number) {
          numbers += Number() + ", ";
        }
        return numbers;
      };
      std::string text = "local beside = {}\n";
      text += "for at = 1, 30 do beside[at] = { " + four() + "} end\n";
      text += "list = { " + four() + "[5] = " + Number() + ", [6] = " + Number() + ", [7] = " + Number() +
        ", [8] = " + Number() + " }\n";
      return text + "for at = 31, 60 do beside[at] = { " + four() + "} end\n";
    }

    /**
     * An element that isn't like the others.
     */
    [[nodiscard]] std::string Strange(
      const int at
    )
    {
      const std::string place = std::to_string(at);
      switch (Below(12)) {
      case 0:
        return "make(" + place + ", {})";
      case 1:
        return "make(" + place + ", { 'x', v = 'x', i = { v = 'x' } })";
      case 2:
        return "setmetatable(make(" + place +
          ", {}), { __index = { 3, v = 3, i = { v = 3, j = { 1, 2, k = { v = 1 } } } } })";
      case 3:
        return "setmetatable(make(" + place + ", {}), { __index = function() hits = hits + 1 return 3 end })";
      case 4:
      case 5:
        return "list"; // the list is its own element
      case 6:
        return "nil";
      case 7:
        return "'text'";
      case 8:
        return "5";
      case 9:
        return "setmetatable(make(" + place + ", { 1, v = 2, i = 3 }), { __lt = function(a, b) return false end })";
      default:
        return "list[" + std::to_string(at > 1 ? at - 1 : 1) + "]"; // twice in the list
      }
    }

    std::mt19937 mRandom;
    unsigned int mSeed;
    int mRange = 1000;
    bool mOdd = false;
  };

  class LuaSortByKeys : public ::testing::Test
  {
  protected:
    void TearDown() override
    {
      moho::lua_FastSort = fast_;
      moho::lua_SortByKeys = keys_;
    }

    /**
     * What `program` shows of itself in a Lua state of its own.
     */
    static std::string Seen(
      const std::string& program,
      const bool fast,
      const bool keys
    )
    {
      moho::lua_FastSort = fast;
      moho::lua_SortByKeys = keys;
      sSeen.clear();
      LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
      lua_State* const L = state.GetCState();
      lua_register(L, "wipe", &Wipe);
      lua_register(L, "near", &Near);
      lua_register(L, "arraysize", &ArraySize);
      lua_register(L, "left", &Left);
      lua_register(L, "nested", &Nested);
      lua_register(L, "finish", &Finish);
      lua_register(L, "note", &Note);
      const std::string text = "local sort, order = table.sort\n" + program;
      EXPECT_EQ(luaL_loadbuffer(L, text.c_str(), text.size(), "=test"), 0) << text;
      if (LuaCallProtected(L, 0, 0) != 0) {
        const char* const message = lua_tostring(L, -1);
        sSeen += std::string(" failed ") + (message != nullptr ? message : "?");
      }
      return sSeen;
    }

  private:
    bool fast_ = moho::lua_FastSort;
    bool keys_ = moho::lua_SortByKeys;
  };

  TEST_F(
    LuaSortByKeys,
    RandomPrograms
  )
  {
    constexpr unsigned int kPrograms = 600;
    const char* const first = std::getenv("SCFA_SORT_FIRST_PROGRAM");
    const char* const programs = std::getenv("SCFA_SORT_PROGRAMS");
    const unsigned int from = first != nullptr ? static_cast<unsigned int>(std::atoi(first)) : 1u;
    const unsigned int count = programs != nullptr ? static_cast<unsigned int>(std::atoi(programs)) : kPrograms;
    unsigned int read = 0;
    unsigned int unlike = 0; // programs that don't show the same twice, whatever sorts
    for (unsigned int seed = from; seed < from + count; ++seed) {
      const std::string text = Program(seed).Text();
      const std::string plain = Seen(text, false, false);
      if (Seen(text, false, false) != plain) {
        ++unlike;
        continue;
      }
      ASSERT_EQ(Seen(text, true, false), plain) << "without numbers read, program " << seed << ":\n" << text;
      const std::uint32_t before = moho::gLuaSortsByKeys.load();
      ASSERT_EQ(Seen(text, true, true), plain) << "program " << seed << ":\n" << text;
      read += moho::gLuaSortsByKeys.load() != before ? 1u : 0u;
    }
    RecordProperty("read", static_cast<int>(read));
    std::printf("%u programs, %u sorted by their numbers, %u unlike themselves\n", count, read, unlike);
    EXPECT_GT(read, count / 5u);
    EXPECT_LT(unlike, count / 20u);
  }

  /**
   * The order function has no room for its call: an error at the first comparison, and the table as it was.
   */
  TEST_F(
    LuaSortByKeys,
    NoRoomForTheCall
  )
  {
    constexpr std::array kLimits{
      std::pair{"left()", "down()"},                        // of frames
      std::pair{"nested()", "note(tostring(pcall(down)))"}, // of calls out of C functions
    };
    for (const auto& [room, deeper] : kLimits) {
      int refused = 0;
      for (int calls = 1; calls <= 14; ++calls) {
        std::string text = kFrame;
        text += "for at = 1, 20 do weakest[at] = at list[at] = make(at, { v = 30 - at }) end count = 20\n";
        text += "order = function(a, b) return a.v < b.v end\n";
        text += std::string("local function down() if ") + room + " <= " + std::to_string(calls) +
          " then wipe() go(true) else " + deeper + " end end\n";
        text += "note(tostring(pcall(down)))\n";
        const std::string plain = Seen(text, false, false);
        EXPECT_EQ(Seen(text, true, false), plain) << room << calls;
        EXPECT_EQ(Seen(text, true, true), plain) << room << calls;
        refused += plain.find("note false") != plain.npos && plain.find("list #") != plain.npos ? 1 : 0;
      }
      EXPECT_GT(refused, 0) << room;
    }
  }

  /**
   * The list is one of its elements, and the number read from it is one of an element that moves.
   */
  TEST_F(
    LuaSortByKeys,
    ListAmongItsElements
  )
  {
    for (int seed = 0; seed < 40; ++seed) {
      std::mt19937 random(static_cast<unsigned int>(seed));
      std::string text = kFrame;
      const unsigned int own = 2 + random() % 19;
      for (unsigned int at = 1; at <= 20; ++at) {
        const std::string place = std::to_string(at);
        text += "weakest[" + place + "] = " + place + " list[" + place + "] = ";
        text += at == own ? std::string("list\n")
                          : "make(" + place + ", { { v = " + std::to_string(random() % 50) +
            " }, v = " + std::to_string(random() % 50) + " })\n";
      }
      text += "count = 20 order = function(a, b) return a[1].v < b[1].v end wipe() go(true)\n";
      const std::string plain = Seen(text, false, false);
      EXPECT_EQ(Seen(text, true, false), plain) << seed;
      EXPECT_EQ(Seen(text, true, true), plain) << seed;
    }
  }

  /**
   * More elements than the array part has: those behind it are absent, though numbers stand in that memory.
   */
  TEST_F(
    LuaSortByKeys,
    ArrayShorterThanTheList
  )
  {
    std::string text = kFrame;
    text += "list = { 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, n = 12 } count = 8\n";
    text += "order = function(a, b) return a < b end arraysize(list, 8) wipe() go(true) arraysize(list, 16)\n";
    const std::string plain = Seen(text, false, false);
    EXPECT_NE(plain.find("note false"), plain.npos) << plain;
    EXPECT_EQ(Seen(text, true, false), plain);
    EXPECT_EQ(Seen(text, true, true), plain);
  }
} // namespace
