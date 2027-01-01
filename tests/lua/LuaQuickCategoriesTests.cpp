// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_QuickCategories: a sum, difference or intersection of two categories in a script has the same words, the same
// first word and the same universe as with the copies in between, also of a category with itself and of empty ones.

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <string>
#include <vector>

#include "LuaTestSupport.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/containers/BVIntSet.h"
#include "moho/entity/EntityCategoryReflection.h"

namespace moho
{
  extern bool lua_QuickCategories; // EntityCategoryReflection.cpp
} // namespace moho

namespace
{
  class LuaQuickCategories : public scfa_lua_tests::LuaFixture
  {
  protected:
    void TearDown() override
    {
      moho::lua_QuickCategories = quick_;
      LuaFixture::TearDown();
    }

  private:
    bool quick_ = moho::lua_QuickCategories;
  };

  std::string Text(
    const LuaPlus::LuaObject& object
  )
  {
    const auto* const set =
      static_cast<const moho::EntityCategorySet*>(static_cast<Udata*>(object.m_object.value.p)->Payload());
    std::string text = std::to_string(reinterpret_cast<std::uintptr_t>(set->mUniverse.mRules)) + ' ' +
      std::to_string(set->mBits.mFirstWordIndex);
    for (const unsigned int word : set->mBits.mWords) {
      text += ' ' + std::to_string(word);
    }
    return text;
  }

  TEST_F(
    LuaQuickCategories,
    TheSameWords
  )
  {
    std::mt19937 random(11u);
    int notEmpty = 0;
    for (int round = 0; round < 3000; ++round) {
      LuaPlus::LuaObject operands[2];
      for (LuaPlus::LuaObject& operand : operands) {
        moho::EntityCategorySet set{};
        set.mUniverse.mRules = reinterpret_cast<moho::RRuleGameRules*>(&operand); // told apart, never read
        const unsigned int first = random() % 300u;
        const unsigned int span = 1u + random() % 200u;
        for (unsigned int count = random() % 40u; count != 0u; --count) {
          (void)set.mBits.Add(first + random() % span);
        }
        (void)moho::func_NewEntityCategory(&state, &operand, &set);
      }
      const LuaPlus::LuaObject& left = operands[0];
      const LuaPlus::LuaObject& right = operands[round % 10 == 0 ? 0 : 1];
      const std::string before = Text(left) + '|' + Text(right);
      for (const lua_CFunction operation :
           {&moho::cfunc_EntityCategory__add, &moho::cfunc_EntityCategory__sub, &moho::cfunc_EntityCategory__mul}) {
        std::string plain;
        for (const bool quick : {false, true}) {
          moho::lua_QuickCategories = quick;
          lua_pushcclosure(L(), operation, 0);
          left.PushStack(&state);
          right.PushStack(&state);
          lua_call(L(), 2, 1);
          const std::string made = Text(LuaPlus::LuaObject(&state, -1));
          lua_settop(L(), -2);
          if (quick) {
            ASSERT_EQ(plain, made) << "round " << round;
            notEmpty += made.find(' ', made.find(' ') + 1u) != std::string::npos ? 1 : 0;
          } else {
            plain = made;
          }
        }
      }
      ASSERT_EQ(before, Text(left) + '|' + Text(right));
    }
    EXPECT_GT(notEmpty, 5000);
  }
} // namespace
