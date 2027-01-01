// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// GetTextureDimensions(filename, border) (src/moho/app/StartupClientHelpers.cpp): the border is its second argument.
// The original looked for it in a third one, so every call with a border was a script error.

#include <gtest/gtest.h>

#include <cstdint>
#include <memory>

#include "LuaTestSupport.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/textures/CD3DBatchTexture.h"

namespace
{
  std::uint32_t gBorder = 0U;

  /**
   * In place of the file's own load, which needs the game's files and a graphics device: 8 by 4 pixels.
   */
  std::shared_ptr<moho::CD3DBatchTexture> LoadStandIn(
    scfa::StrArg,
    const std::uint32_t border
  )
  {
    gBorder = border;
    static constexpr std::uint8_t kBlocks[32] = {};
    return moho::CD3DBatchTexture::FromDXT5(8U, 4U, kBlocks, 32U);
  }

  class ScrTextureDimensions : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      lua_pushcclosure(L(), &moho::cfunc_GetTextureDimensions, 0);
      lua_setglobal(L(), "GetTextureDimensions");
      moho::sBatchTextureFromFile = &LoadStandIn;
    }

    void TearDown() override
    {
      moho::sBatchTextureFromFile = mLoad;
    }

  private:
    decltype(moho::sBatchTextureFromFile) mLoad = moho::sBatchTextureFromFile;
  };

  TEST_F(
    ScrTextureDimensions,
    TheSecondArgumentIsTheBorder
  )
  {
    EXPECT_TRUE(Bool("local w, h = GetTextureDimensions('/a.dds') return w == 8 and h == 4"));
    EXPECT_EQ(gBorder, 1U); // the help text's default
    EXPECT_TRUE(Bool("local w, h = GetTextureDimensions('/a.dds', 3) return w == 8 and h == 4"));
    EXPECT_EQ(gBorder, 3U);
    const std::string error = ErrorOf("GetTextureDimensions('/a.dds', 'wide')");
    EXPECT_TRUE(scfa_lua_tests::Contains(error, "integer")) << error;
    EXPECT_FALSE(ErrorOf("GetTextureDimensions('/a.dds', 3, 0)").empty());
  }
} // namespace
