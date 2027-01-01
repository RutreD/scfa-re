// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the checks on the shape layer tables Lua passes to Bitmap:SetShapes
// (moho/ui/UiShape.h).

#include <string>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "lua/LuaPrimitives.h"
#include "moho/ui/UiShape.h"

namespace
{
  /**
   * Reads the shape layer table that `source` returns, as Bitmap:SetShapes does.
   */
  bool ReadLayer(
    const char* const source,
    moho::UiShapeLayer& layer,
    std::string& why
  )
  {
    LuaPlus::LuaState state{LuaPlus::LuaState::LIB_BASE};
    lua_State* const L = state.GetCState();
    if (
      luaL_loadbuffer(L, source, std::char_traits<char>::length(source), "=layer") != 0 ||
      LuaCallProtected(L, 0, 1) != 0
    ) {
      why = "lua error";
      return false;
    }
    return moho::UiShapeLayerFromLua(L, -1, layer, why);
  }

  TEST(
    UiShapeLua,
    ReadsAPlainPanel
  )
  {
    moho::UiShapeLayer layer;
    std::string why;
    EXPECT_TRUE(
      ReadLayer("return { inset = 2, cut = 10, fill = 'ff102030', line = 1.5, glow = 'ffffcc00' }", layer, why)
    ) << why;
    EXPECT_FLOAT_EQ(layer.mInset[0], 2.0f);
    EXPECT_FLOAT_EQ(layer.mCorners[0], 10.0f);
    EXPECT_FLOAT_EQ(layer.mCoreWidth, 1.5f);
  }

  TEST(
    UiShapeLua,
    RefusesNumbersThatAreNotFiniteOrHuge
  )
  {
    // a NaN or huge value would make a quad that covers the screen (or nothing) on every frame
    for (const char* const bad : {
           "return { inset = 0/0 }",
           "return { l = 1/0 }",
           "return { w = 1e9 }",
           "return { cut = { 4, 0/0 } }",
           "return { round = -1/0 }",
           "return { kind = 'line', points = { 0, 0, 0/0, 4 } }",
           "return { kind = 'line', points = { { 0, 0 }, { 1/0, 4 } } }",
           "return { kind = 'circle', points = { 4, 4, 1e30 } }",
           "return { shadow = 0/0 }",
         }) {
      moho::UiShapeLayer layer;
      std::string why;
      EXPECT_FALSE(ReadLayer(bad, layer, why)) << bad;
      EXPECT_FALSE(why.empty()) << bad;
    }
  }

  TEST(
    UiShapeLua,
    KeepsWidthsAndBlursWithinTheirReach
  )
  {
    moho::UiShapeLayer layer;
    std::string why;
    ASSERT_TRUE(
      ReadLayer("return { shadow = 9000, shadowDrop = -9000, halo = 5000, haloBlur = 5000, line = -3 }", layer, why)
    ) << why;
    EXPECT_FLOAT_EQ(layer.mShadowBlur, 256.0f);
    EXPECT_FLOAT_EQ(layer.mShadowDrop, -256.0f);
    EXPECT_FLOAT_EQ(layer.mHaloWidth, 256.0f);
    EXPECT_FLOAT_EQ(layer.mHaloBlur, 256.0f);
    EXPECT_FLOAT_EQ(layer.mCoreWidth, 0.0f);
  }
} // namespace
