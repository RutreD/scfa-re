// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the easing curves of the interface's transitions and the checks on the
// transition tables Lua passes in (moho/ui/UiTransition.h).

#include <algorithm>
#include <string>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ui/UiTransition.h"

namespace
{
  using moho::UiEase;
  using moho::UiEaseValue;

  /**
   * Reads the transition table that `source` returns, as Control:Transition does.
   */
  bool ReadSpec(
    const char* const source,
    moho::UiTransitionSpec& spec,
    std::string& why
  )
  {
    LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
    lua_State* const L = state.GetCState();
    if (
      luaL_loadbuffer(L, source, std::char_traits<char>::length(source), "=spec") != 0 || LuaCallProtected(L, 0, 1) != 0
    ) {
      why = "lua error";
      return false;
    }
    return moho::UiTransitionSpecFromLua(L, -1, spec, why);
  }

  TEST(
    UiTransition,
    EveryEaseRunsFromZeroToOne
  )
  {
    for (const UiEase ease : {UiEase::Linear, UiEase::In, UiEase::Out, UiEase::InOut, UiEase::Back}) {
      EXPECT_NEAR(UiEaseValue(ease, 0.0f), 0.0f, 1e-6f);
      EXPECT_NEAR(UiEaseValue(ease, 1.0f), 1.0f, 1e-6f);
      // outside the run it holds its ends
      EXPECT_NEAR(UiEaseValue(ease, -1.0f), 0.0f, 1e-6f);
      EXPECT_NEAR(UiEaseValue(ease, 2.0f), 1.0f, 1e-6f);
    }
  }

  TEST(
    UiTransition,
    OutIsFastFirstAndInSlowFirst
  )
  {
    EXPECT_GT(UiEaseValue(UiEase::Out, 0.25f), 0.25f);
    EXPECT_LT(UiEaseValue(UiEase::In, 0.25f), 0.25f);
    EXPECT_NEAR(UiEaseValue(UiEase::InOut, 0.5f), 0.5f, 1e-6f);
    EXPECT_FLOAT_EQ(UiEaseValue(UiEase::Linear, 0.3f), 0.3f);
  }

  TEST(
    UiTransition,
    BackOvershootsThenSettles
  )
  {
    float highest = 0.0f;
    for (int i = 0; i <= 100; ++i) {
      highest = std::max(highest, UiEaseValue(UiEase::Back, static_cast<float>(i) / 100.0f));
    }
    EXPECT_GT(highest, 1.05f);
  }

  TEST(
    UiTransition,
    CurvesNeverStepBackExceptBack
  )
  {
    for (const UiEase ease : {UiEase::Linear, UiEase::In, UiEase::Out, UiEase::InOut}) {
      float previous = 0.0f;
      for (int i = 0; i <= 100; ++i) {
        const float v = UiEaseValue(ease, static_cast<float>(i) / 100.0f);
        EXPECT_GE(v, previous - 1e-6f);
        previous = v;
      }
    }
  }

  TEST(
    UiTransition,
    SpecRefusesValuesThatNeverFinish
  )
  {
    moho::UiTransitionSpec spec;
    std::string why;
    EXPECT_TRUE(ReadSpec("return { alpha = { 0, 1 }, x = 12, seconds = 0.3, delay = 0.1, ease = 'out' }", spec, why))
      << why;
    EXPECT_FLOAT_EQ(spec.mSeconds, 0.3f);
    EXPECT_FLOAT_EQ(spec.mAlpha.mTo, 1.0f);

    // a NaN or infinite target or length would keep the control drawing (and hidden ones alive) for good
    for (const char* const bad : {
           "return { alpha = 0/0 }",
           "return { x = 1/0 }",
           "return { scale = { 0/0, 1 } }",
           "return { alpha = 1, seconds = 1/0 }",
           "return { alpha = 1, delay = 0/0 }",
         }) {
      why.clear();
      EXPECT_FALSE(ReadSpec(bad, spec, why)) << bad;
      EXPECT_NE(why.find("finite"), std::string::npos) << bad << ": " << why;
    }
  }

  TEST(
    UiTransition,
    OneSideScalesAlone
  )
  {
    moho::UiTransitionSpec spec;
    std::string why;
    EXPECT_TRUE(ReadSpec("return { scalex = { 0.03, 1 }, scaley = 0.5 }", spec, why)) << why;
    EXPECT_FLOAT_EQ(spec.mScaleX.mFrom, 0.03f);
    EXPECT_FLOAT_EQ(spec.mScaleX.mTo, 1.0f);
    EXPECT_FLOAT_EQ(spec.mScaleY.mTo, 0.5f);
    EXPECT_FALSE(ReadSpec("return { scalex = 0/0 }", spec, why));
    EXPECT_FALSE(ReadSpec("return { scaley = { 1/0, 1 } }", spec, why));
  }

  TEST(
    UiTransition,
    AHitchDoesNotSwallowTheStart
  )
  {
    // the first frame draws the start, however long building it took, and the second only knows that frame's time
    EXPECT_FLOAT_EQ(moho::UiTransitionStep(0, 0.8f), 0.0f);
    EXPECT_FLOAT_EQ(moho::UiTransitionStep(1, 0.8f), 1.0f / 60.0f);
    EXPECT_FLOAT_EQ(moho::UiTransitionStep(1, 0.005f), 0.005f);
    EXPECT_FLOAT_EQ(moho::UiTransitionStep(2, 0.05f), 0.05f);
    EXPECT_FLOAT_EQ(moho::UiTransitionStep(9, 0.8f), 0.1f);
    EXPECT_FLOAT_EQ(moho::UiTransitionStep(9, -1.0f), 0.0f);
  }
} // namespace
