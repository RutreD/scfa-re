// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A bitmap that is hit only where its texture isn't transparent (Bitmap:UseAlphaHitTest, src/moho/ui/CMauiBitmap.cpp):
// the texel asked is the one drawn under the point, whatever the bitmap's size.

#include <cstdint>
#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/ui/UiRuntimeTypes.h"

namespace
{
  /**
   * A texture whose right half is opaque; it keeps the last texel asked for.
   */
  class RightHalfTexture final : public moho::CD3DBatchTexture
  {
  public:
    RightHalfTexture(
      const std::uint32_t width,
      const std::uint32_t height
    )
      : CD3DBatchTexture(width, height, 0)
    {}

    void BuildTextureData(
      void*,
      std::uint32_t
    ) override
    {}

    [[nodiscard]] std::uint8_t GetAlphaAt(
      const std::uint32_t x,
      const std::uint32_t y
    ) const override
    {
      EXPECT_LT(x, mWidth);
      EXPECT_LT(y, mHeight);
      mX = x;
      mY = y;
      return x * 2u >= mWidth ? 255 : 0;
    }

    mutable std::uint32_t mX = 0;
    mutable std::uint32_t mY = 0;
  };

  class ScrMauiBitmap : public scfa_lua_tests::LuaFixture
  {
  protected:
    static constexpr float kLeft = 100.0f;
    static constexpr float kTop = 50.0f;

    void SetUp() override
    {
      // What the control's constructor takes from /lua/lazyvar.lua: the value is in slot 1.
      Run("import = function(path) return { Create = function(value) return { value } end } end");
      LuaPlus::LuaObject table = Run("bitmap = {} return bitmap");
      mBitmap = std::make_unique<moho::CMauiBitmap>(&table, nullptr);
      mBitmap->mUseAlphaHitTest = true;
    }

    /**
     * Gives the bitmap a texture of its own and draws it over `width` x `height` pixels.
     */
    std::shared_ptr<RightHalfTexture> Show(
      const std::uint32_t textureWidth,
      const std::uint32_t textureHeight,
      const int width,
      const int height
    )
    {
      auto texture = std::make_shared<RightHalfTexture>(textureWidth, textureHeight);
      mBitmap->mTextureBatches.clear();
      mBitmap->mTextureBatches.push_back(texture);
      mBitmap->mFrames.clear();
      mBitmap->mFrames.push_back(0);
      Place(width, height);
      return texture;
    }

    void Place(
      const int width,
      const int height
    )
    {
      Run(
        "bitmap.Left[1] = 100 bitmap.Top[1] = 50 bitmap.Right[1] = 100 + " + std::to_string(width) +
        " bitmap.Bottom[1] = 50 + " + std::to_string(height)
      );
    }

    [[nodiscard]] bool Hit(
      const float x,
      const float y
    )
    {
      return mBitmap->HitTest(kLeft + x, kTop + y);
    }

    std::unique_ptr<moho::CMauiBitmap> mBitmap;
  };

  TEST_F(
    ScrMauiBitmap,
    AtItsTexturesSizeEachPixelIsItsTexel
  )
  {
    for (int size = 1; size <= 130; ++size) {
      const auto texture = Show(static_cast<std::uint32_t>(size), static_cast<std::uint32_t>(size), size, size);
      for (int at = 0; at < size; ++at) {
        EXPECT_EQ(Hit(static_cast<float>(at), static_cast<float>(size - 1 - at)), at * 2 >= size);
        EXPECT_EQ(texture->mX, static_cast<std::uint32_t>(at)) << "of " << size;
        EXPECT_EQ(texture->mY, static_cast<std::uint32_t>(size - 1 - at)) << "of " << size;
      }
    }
  }

  TEST_F(
    ScrMauiBitmap,
    LargerOrSmallerThanItsTextureItIsHitWhereItLooksOpaque
  )
  {
    for (const int size : {15, 20, 30, 45, 60, 100}) {
      const auto texture = Show(30, 30, size, size);
      for (int at = 0; at < size; ++at) {
        EXPECT_EQ(Hit(static_cast<float>(at), static_cast<float>(at)), at * 2 >= size) << at << " of " << size;
        EXPECT_EQ(texture->mY, static_cast<std::uint32_t>(at * 30 / size)) << at << " of " << size;
      }
    }
  }

  TEST_F(
    ScrMauiBitmap,
    ThePartSetUvShowsIsThePartAsked
  )
  {
    const auto texture = Show(32, 32, 64, 64);
    mBitmap->mU0 = 0.5f; // the opaque half over the whole bitmap
    EXPECT_TRUE(Hit(0.0f, 0.0f));
    EXPECT_EQ(texture->mX, 16u);
    mBitmap->mU0 = 1.0f; // mirrored
    mBitmap->mU1 = 0.0f;
    EXPECT_TRUE(Hit(0.0f, 0.0f));
    EXPECT_EQ(texture->mX, 31u);
    EXPECT_FALSE(Hit(63.0f, 0.0f));
  }

  TEST_F(
    ScrMauiBitmap,
    EachTileOfATiledBitmapIsTheTexture
  )
  {
    (void)Show(32, 32, 80, 40);
    mBitmap->mIsTiled = true;
    EXPECT_FALSE(Hit(5.0f, 35.0f));
    EXPECT_TRUE(Hit(20.0f, 35.0f));
    EXPECT_FALSE(Hit(40.0f, 35.0f));
    EXPECT_TRUE(Hit(63.0f, 35.0f));
    EXPECT_FALSE(Hit(70.0f, 35.0f));
  }

  TEST_F(
    ScrMauiBitmap,
    WithoutATextureTheWholeBitmapIsHit
  )
  {
    Place(20, 20);
    EXPECT_TRUE(Hit(10.0f, 10.0f));
    EXPECT_FALSE(Hit(30.0f, 10.0f));
  }
} // namespace
