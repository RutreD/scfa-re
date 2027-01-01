// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_QuickTables: a list that grows by its next element, and a number that the engine changes in it, leave the same
// table as the general way: the sizes of both parts, the free node and every key and value in its place. Also the slot
// that a name of the engine finds, when the string found last is not that name any more. lua_QuickRehash: a table that
// gets another size has every node where the search for each entry puts it.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "LuaTestSupport.h"
#include "lua/LuaRuntimeTypes.h"

namespace moho
{
  extern bool lua_QuickTables; // LuaObjectBaseLib.inl
  extern bool lua_QuickRehash; // LuaObjectBaseLib.inl
  extern bool lua_NameRecords; // LuaObjectBaseLib.inl
} // namespace moho

namespace
{
  class LuaQuickTables : public scfa_lua_tests::LuaFixture
  {
  protected:
    void TearDown() override
    {
      moho::lua_QuickTables = quick_;
      moho::lua_QuickRehash = true;
      moho::lua_NameRecords = records_;
      LuaFixture::TearDown();
    }

  private:
    bool quick_ = moho::lua_QuickTables;
    bool records_ = moho::lua_NameRecords;
  };

  void Append(
    std::string& text,
    const int tag,
    const LuaPlus::Value& value
  )
  {
    text += std::to_string(tag);
    if (tag == LUA_TNUMBER) {
      text += '=' + std::to_string(value.n);
    } else if (tag == LUA_TSTRING) {
      text += '=' + std::string(static_cast<const TString*>(value.p)->str);
    }
    text += ' ';
  }

  /**
   * Both parts of the table, slot by slot.
   */
  std::string Shape(
    const LuaPlus::LuaObject& object
  )
  {
    const Table* const table = static_cast<const Table*>(object.m_object.value.p);
    const Node* const nodes = table->node;
    std::string text = std::to_string(table->sizearray) + '/' + std::to_string(table->lsizenode) + '/' +
      std::to_string(static_cast<const Node*>(table->firstfree) - nodes) + '/' + std::to_string(table->flags) + ": ";
    for (int index = 0; index < table->sizearray; ++index) {
      Append(text, table->array[index].tt, table->array[index].value);
    }
    for (int index = 0; index < 1 << table->lsizenode; ++index) {
      text += '[';
      if (nodes[index].i_val.tt != LUA_TNIL) {
        Append(text, nodes[index].KeyTag(), nodes[index].KeyValue());
      }
      Append(text, nodes[index].i_val.tt, nodes[index].i_val.value);
      text += ']';
    }
    return text;
  }

  struct Step
  {
    int what = 0;
    int key = 0;
    float value = 0.0f;
  };

  TEST_F(
    LuaQuickTables,
    ListsGrowTheSameWay
  )
  {
    std::mt19937 random(7u);
    const auto below = [&](const int end) {
      return static_cast<int>(random() % static_cast<unsigned int>(end));
    };
    for (int round = 0; round < 400; ++round) {
      std::vector<Step> steps;
      const int first = below(6);
      int next = 1;
      for (int count = below(80); count >= 0; --count) {
        const int what = below(24);
        // Mostly the next element, else a hole, a far key, a name, a removed element or a changed one.
        if (what < 17) {
          steps.push_back({0, next++, static_cast<float>(below(1000))});
        } else if (what < 18) {
          steps.push_back({0, next + 1 + below(9), 1.5f});
        } else if (what < 19) {
          steps.push_back({1, below(5), 2.5f});
        } else if (what < 21) {
          steps.push_back({2, 1 + below(next), 0.0f});
        } else {
          steps.push_back({3, below(next + 3), static_cast<float>(below(99))});
        }
      }
      std::vector<std::string> plain;
      for (const bool quick : {false, true}) {
        moho::lua_QuickTables = quick;
        LuaPlus::LuaObject table;
        table.AssignNewTable(&state, first, 0u);
        std::size_t at = 0;
        for (const Step& step : steps) {
          lua_State* const raw = L();
          if (step.what == 0) {
            table.PushStack(&state);
            lua_pushnumber(raw, step.value);
            lua_rawseti(raw, -2, step.key);
            lua_settop(raw, -2);
          } else if (step.what == 1) {
            table.SetNumber(("name" + std::to_string(step.key)).c_str(), step.value);
          } else if (step.what == 2) {
            table.PushStack(&state);
            lua_pushnil(raw);
            lua_rawseti(raw, -2, step.key);
            lua_settop(raw, -2);
          } else {
            table.SetNumber(step.key, step.value);
          }
          const std::string shape = Shape(table);
          if (quick) {
            ASSERT_EQ(plain[at], shape) << "round " << round << " step " << at;
          } else {
            plain.push_back(shape);
          }
          ++at;
        }
      }
    }
  }

  /**
   * Whether both tables have the same keys, values and links in the same nodes.
   */
  void ExpectSameNodes(
    const LuaPlus::LuaObject& first,
    const LuaPlus::LuaObject& second
  )
  {
    const Table* const a = static_cast<const Table*>(first.m_object.value.p);
    const Table* const b = static_cast<const Table*>(second.m_object.value.p);
    ASSERT_EQ(a->sizearray, b->sizearray);
    ASSERT_EQ(a->lsizenode, b->lsizenode);
    ASSERT_EQ(a->flags, b->flags);
    const Node* const nodesA = a->node;
    const Node* const nodesB = b->node;
    ASSERT_EQ(static_cast<const Node*>(a->firstfree) - nodesA, static_cast<const Node*>(b->firstfree) - nodesB);
    for (int at = 0; at < a->sizearray; ++at) {
      ASSERT_EQ(a->array[at].tt, b->array[at].tt) << at;
      ASSERT_EQ(a->array[at].value.p, b->array[at].value.p) << at;
    }
    for (int at = 0; at < 1 << a->lsizenode; ++at) {
      const Node& left = nodesA[at];
      const Node& right = nodesB[at];
      ASSERT_EQ(left.KeyTag(), right.KeyTag()) << at;
      if (left.KeyTag() == LUA_TNIL) {
        ASSERT_EQ(left.i_val.tt, right.i_val.tt) << at;
        continue;
      }
      ASSERT_EQ(left.KeyValue().p, right.KeyValue().p) << at;
      ASSERT_EQ(left.i_val.tt, right.i_val.tt) << at;
      ASSERT_EQ(
        left.i_val.tt == LUA_TNUMBER ? left.i_val.value.n : 0.0f,
        right.i_val.tt == LUA_TNUMBER ? right.i_val.value.n : 0.0f
      ) << at;
      ASSERT_EQ(
        left.Next() != nullptr ? left.Next() - nodesA : -1, right.Next() != nullptr ? right.Next() - nodesB : -1
      ) << at;
    }
  }

  /**
   * Tables with keys of every kind, of a few entries and of thousands, which lose entries and grow again: at their
   * size, at a larger or a smaller one, and with elements that go to the array part and back.
   */
  TEST_F(
    LuaQuickTables,
    ATableOfAnotherSizeHasTheSameNodes
  )
  {
    lua_State* const raw = L();
    std::mt19937 random(23u);
    const auto below = [&](const int end) {
      return static_cast<int>(random() % static_cast<unsigned int>(end));
    };
    LuaPlus::LuaObject keys = Run(R"lua(
      local keys = {}
      for i = 1, 9000 do
        local kind = math.mod(i, 9)
        if kind < 3 then keys[i] = {} elseif kind < 5 then keys[i] = 'key' .. i elseif kind == 5 then keys[i] = i / 3
        elseif kind == 6 then keys[i] = function() return i end elseif kind == 7 then keys[i] = i else keys[i] = -i end
      end
      keys[1], keys[2], keys[3] = true, false, math.sin
      return keys
    )lua");
    LuaPlus::LuaObject tables[2];
    const auto empty = [&] {
      for (LuaPlus::LuaObject& table : tables) {
        table.AssignNewTable(&state, 0, 0u);
      }
    };
    const auto store = [&](const int key, const bool present, const float value) {
      for (const bool quick : {false, true}) {
        moho::lua_QuickRehash = quick;
        tables[quick ? 1 : 0].PushStack(&state);
        keys.PushStack(&state);
        lua_rawgeti(raw, -1, key);
        if (present) {
          lua_pushnumber(raw, value);
        } else {
          lua_pushnil(raw);
        }
        lua_rawset(raw, -4);
        lua_settop(raw, -3);
      }
    };

    // Each size on purpose. Which nodes the keys get, and how large a table is that loses entries, depends on where
    // the keys lie in memory; a table that only gains keys without an array part doubles whenever its last node goes.
    for (int bits = 2; bits <= 13; ++bits) {
      empty();
      int key = 0;
      for (int entry = 0; entry < 3 << (bits - 2); ++entry) {
        ++key;
        key += key % 9 == 7 ? 1 : 0; // the whole numbers from 1 on, which go to the array part
        store(key, true, static_cast<float>(entry));
      }
      ASSERT_EQ(static_cast<const Table*>(tables[0].m_object.value.p)->lsizenode, bits);
      ASSERT_NO_FATAL_FAILURE(ExpectSameNodes(tables[0], tables[1])) << "bits " << bits;
    }

    for (const int most : {3, 20, 200, 700, 3000, 9000}) {
      for (int round = 0; round < (most < 1000 ? 40 : 6); ++round) {
        empty();
        for (int pass = 0; pass < 3; ++pass) {
          for (int entry = most / 2 + below(most); entry > 0; --entry) {
            store(1 + below(most), true, static_cast<float>(below(5000)));
          }
          ASSERT_NO_FATAL_FAILURE(ExpectSameNodes(tables[0], tables[1])) << "most " << most << " round " << round;
          for (int entry = below(most); entry > 0; --entry) {
            store(1 + below(most), false, 0.0f);
          }
        }
        lua_setgcthreshold(raw, 0); // nothing keeps the names of entries that are gone but the nodes
      }
    }
  }

  /**
   * The engine's store is a script's store: a metatable's __newindex has its say for an absent element only.
   */
  TEST_F(
    LuaQuickTables,
    TheEnginesNumbersGoThroughTheMetatable
  )
  {
    for (const bool quick : {false, true}) {
      moho::lua_QuickTables = quick;
      LuaPlus::LuaObject table = Run(R"lua(
        return setmetatable({ 1, 2, nil, 4 }, { __newindex = function(t, k, v) rawset(t, 'seen', k * 100 + v) end })
      )lua");
      table.SetNumber(2, 7.0f);
      EXPECT_TRUE(table["seen"].IsNil());
      EXPECT_EQ(table[2].GetNumber(), 7.0);
      table.SetNumber(3, 5.0f);
      EXPECT_EQ(table["seen"].GetNumber(), 305.0);
      EXPECT_TRUE(table[3].IsNil());
    }
  }

  /**
   * Each way that a script reads t[number], against rawget: numbers at the ends of the array, between two elements, out
   * of every int's range and none at all, in tables with a list, with a hash part and with both.
   */
  TEST_F(
    LuaQuickTables,
    ANumberIsFoundWhereverItIs
  )
  {
    for (const bool quick : {false, true}) {
      moho::lua_QuickTables = quick;
      EXPECT_EQ(
        Str(R"lua(
        local huge = 1
        for i = 1, 130 do huge = huge * 2 end
        local numbers = { 0, -0, 1, 2, 3, 4, 5, 7, 8, 9, 16, 17, 100, 101, 1.5, 0.5, 0.99999994, 3.9999998, 8.000001,
          -1, -2, -100, 16777216, 16777218, 2147483520, 2147483648, 4294967296, 4294967297, -2147483648, huge, -huge,
          huge - huge }
        local tables = { {}, { 1 }, { 1, 2, 3 }, { 1, nil, 3, nil, 5, 6, nil, 8 }, { [0] = 5, [-1] = 6, [1.5] = 7 },
          { 1, 2, 3, [100] = 4, [101] = 5, [3.9999998] = 6, [16777216] = 7, [4294967296] = 8, [huge] = 9 }, {} }
        for i = 1, 300 do tables[7][i * 3] = i end
        local wrong, found = '', 0
        for which, t in tables do
          for i, x in numbers do
            local real = rawget(t, x)
            local zero, u = 0, t
            local at = { u, t }
            if t[x] ~= real then wrong = wrong .. ' register ' .. which .. ':' .. tostring(x) end
            if t[x + zero] ~= real then wrong = wrong .. ' sum ' .. which .. ':' .. tostring(x) end
            if at[1][x] ~= real then wrong = wrong .. ' second ' .. which .. ':' .. tostring(x) end
            if real ~= nil then found = found + 1 end
          end
          for i = -5, 950 do
            if t[i] ~= rawget(t, i) then wrong = wrong .. ' ' .. which .. ':' .. i end
          end
          if t[1] ~= rawget(t, 1) or t[3] ~= rawget(t, 3) or t[8] ~= rawget(t, 8) or t[9] ~= rawget(t, 9) or
            t[1.5] ~= rawget(t, 1.5) or t[0] ~= rawget(t, 0) or t[100] ~= rawget(t, 100) then
            wrong = wrong .. ' constant ' .. which
          end
        end
        return wrong .. ';' .. (found == 24 and 'found' or found)
      )lua"),
        ";found"
      );
    }
  }

  /**
   * A constructor gives the same table at once as element by element: with holes, more than one batch, names, the
   * results of a call at the end and too many of them for the size that it was made with.
   */
  TEST_F(
    LuaQuickTables,
    AConstructorGivesTheSameTable
  )
  {
    std::string numbers;
    for (int count = 1; count <= 70; ++count) {
      numbers += std::to_string(count) + (count % 9 == 0 ? ", nil, " : ", ");
    }
    for (const std::string& text :
         {std::string("1, 2, 3"),
          std::string("1, nil, 'c'"),
          std::string("nil, nil"),
          std::string("{}, 2; x = 5, 7"),
          std::string("(three())"),
          std::string("three()"),
          std::string("1, three()"),
          std::string("[1] = 9, 5, 6"),
          std::string("[4] = 1, three()"),
          numbers,
          numbers + "three()"}) {
      std::string plain;
      for (const bool quick : {false, true}) {
        moho::lua_QuickTables = quick;
        const LuaPlus::LuaObject table =
          Run(("local function three() return 'a', 'b', 'c' end local t = { " + text +
               " } for i, v in t do if type(v) == 'table' then t[i] = 'table' end end return t")
                .c_str());
        if (quick) {
          EXPECT_EQ(plain, Shape(table)) << text;
        } else {
          plain = Shape(table);
        }
      }
    }
  }

  TEST_F(
    LuaQuickTables,
    ANameOfTheEngineIsToldByItsText
  )
  {
    moho::lua_NameRecords = true;
    LuaPlus::LuaObject table = Run("return { here = 1, ['here\\0'] = 2, other = 3 }");
    char name[] = "here"; // one address, which gets other texts below
    for (int again = 0; again < 3; ++again) {
      const LuaPlus::TObject* const slot = table.RawSlotByName(name);
      ASSERT_NE(slot, nullptr);
      EXPECT_EQ(slot->value.n, 1.0f);
    }
    std::memcpy(name, "gone", 4);
    EXPECT_TRUE(table.RawSlotByName(name) == nullptr || table.RawSlotByName(name)->tt == LUA_TNIL);
    std::memcpy(name, "here", 4);
    EXPECT_EQ(table.RawSlotByName(name)->value.n, 1.0f);
    table.SetNumber("here", 4.0f);
    EXPECT_EQ(table.RawSlotByName(name)->value.n, 4.0f);
    table.SetNil("here");
    EXPECT_TRUE(table.RawSlotByName(name) == nullptr || table.RawSlotByName(name)->tt == LUA_TNIL);
    char longer[] = "_c_object"; // 7 to 15 letters are compared by two reads
    const LuaPlus::LuaObject object = Run("return { _c_object = 5 }");
    for (std::size_t at = 0u; at + 1u < sizeof(longer); ++at) {
      const LuaPlus::TObject* const slot = object.RawSlotByName(longer);
      ASSERT_NE(slot, nullptr);
      EXPECT_EQ(slot->value.n, 5.0f);
      ++longer[at];
      const LuaPlus::TObject* const other = object.RawSlotByName(longer);
      EXPECT_TRUE(other == nullptr || other->tt == LUA_TNIL) << longer;
      --longer[at];
    }
    const LuaPlus::LuaObject empty = Run("return {}");
    EXPECT_TRUE(empty.RawSlotByName(name) == nullptr || empty.RawSlotByName(name)->tt == LUA_TNIL);
  }
} // namespace
