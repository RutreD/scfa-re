// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>

#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "moho/render/textures/CD3DRawBatchTexture.h"
#include "moho/render/textures/SBatchTextureData.h"

/**
 * Added in our engine implementation: the 32-bit atlas the interface's uncompressed pictures share (ren_UiRgbaAtlas).
 * No device runs here, so the atlas has no sheet; its CPU pixels are what a draw would upload.
 */
namespace
{
  constexpr int kAtlas = 64;

  std::uint32_t Texel(
    std::uint8_t r,
    std::uint8_t g,
    std::uint8_t b,
    std::uint8_t a
  )
  {
    return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8u) |
      (static_cast<std::uint32_t>(b) << 16u) | (static_cast<std::uint32_t>(a) << 24u);
  }

  /**
   * A w x h picture of straight RGBA texels, `texel(x, y)` each.
   */
  template <typename F>
  std::shared_ptr<moho::CD3DRawBatchTexture> Picture(
    std::uint32_t w,
    std::uint32_t h,
    F texel
  )
  {
    auto data = std::make_shared<moho::SBatchTextureData>();
    data->mWidth = w;
    data->mHeight = h;
    data->mRgba.resize(static_cast<std::size_t>(w) * h * 4u);
    for (std::uint32_t y = 0; y < h; ++y) {
      for (std::uint32_t x = 0; x < w; ++x) {
        const std::uint32_t v = texel(x, y);
        std::memcpy(&data->mRgba[(static_cast<std::size_t>(y) * w + x) * 4u], &v, 4u);
      }
    }
    return std::make_shared<moho::CD3DRawBatchTexture>(data, 0u);
  }

  /**
   * The atlas texel at x, y as it holds it: blue, green, red, alpha.
   */
  std::array<std::uint8_t, 4> AtlasBgra(
    const moho::CD3DTextureBatcher& atlas,
    int x,
    int y
  )
  {
    const std::size_t at = (static_cast<std::size_t>(y) * kAtlas + x) * 4u;
    return {atlas.mPixels[at], atlas.mPixels[at + 1], atlas.mPixels[at + 2], atlas.mPixels[at + 3]};
  }

  std::array<std::uint8_t, 4> Bgra(
    std::uint32_t rgba
  )
  {
    return {
      static_cast<std::uint8_t>(rgba >> 16u),
      static_cast<std::uint8_t>(rgba >> 8u),
      static_cast<std::uint8_t>(rgba),
      static_cast<std::uint8_t>(rgba >> 24u)
    };
  }
} // namespace

TEST(
  UiRgbaAtlas,
  PlacesAPictureInsideAGutterOfItsOwnEdges
)
{
  moho::CD3DTextureBatcher atlas(kAtlas, kAtlas, true);
  const auto texel = [](std::uint32_t x, std::uint32_t y) {
    return Texel(static_cast<std::uint8_t>(10 + x), static_cast<std::uint8_t>(100 + y), 200, 255);
  };
  const auto picture = Picture(3, 2, texel);
  const scfa::Rect2f* uv = atlas.AddTexture(picture);
  ASSERT_NE(uv, nullptr);

  // the UV rectangle covers exactly the picture's 3 x 2 texels
  const int x0 = static_cast<int>(uv->x0 * kAtlas + 0.5f);
  const int y0 = static_cast<int>(uv->z0 * kAtlas + 0.5f);
  EXPECT_FLOAT_EQ((uv->x1 - uv->x0) * kAtlas, 3.0f);
  EXPECT_FLOAT_EQ((uv->z1 - uv->z0) * kAtlas, 2.0f);
  ASSERT_GE(x0, 1);
  ASSERT_GE(y0, 1);

  for (std::uint32_t y = 0; y < 2; ++y) {
    for (std::uint32_t x = 0; x < 3; ++x) {
      EXPECT_EQ(AtlasBgra(atlas, x0 + static_cast<int>(x), y0 + static_cast<int>(y)), Bgra(texel(x, y)));
    }
  }
  // one texel all round repeats the nearest edge, corners included
  EXPECT_EQ(AtlasBgra(atlas, x0 - 1, y0), Bgra(texel(0, 0)));
  EXPECT_EQ(AtlasBgra(atlas, x0 + 3, y0 + 1), Bgra(texel(2, 1)));
  EXPECT_EQ(AtlasBgra(atlas, x0 + 1, y0 - 1), Bgra(texel(1, 0)));
  EXPECT_EQ(AtlasBgra(atlas, x0 + 2, y0 + 2), Bgra(texel(2, 1)));
  EXPECT_EQ(AtlasBgra(atlas, x0 - 1, y0 - 1), Bgra(texel(0, 0)));
  EXPECT_EQ(AtlasBgra(atlas, x0 + 3, y0 + 2), Bgra(texel(2, 1)));
}

TEST(
  UiRgbaAtlas,
  TwoPicturesDoNotTouchAndTheSameOneIsAddedOnce
)
{
  moho::CD3DTextureBatcher atlas(kAtlas, kAtlas, true);
  const auto red = Picture(5, 5, [](std::uint32_t, std::uint32_t) {
    return Texel(255, 0, 0, 255);
  });
  const auto blue = Picture(5, 5, [](std::uint32_t, std::uint32_t) {
    return Texel(0, 0, 255, 255);
  });
  const scfa::Rect2f* a = atlas.AddTexture(red);
  const scfa::Rect2f* b = atlas.AddTexture(blue);
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_EQ(atlas.AddTexture(red), a);

  // the rectangles plus their gutters stay apart
  const bool apartX = a->x1 * kAtlas + 1.0f <= b->x0 * kAtlas - 1.0f || b->x1 * kAtlas + 1.0f <= a->x0 * kAtlas - 1.0f;
  const bool apartY = a->z1 * kAtlas + 1.0f <= b->z0 * kAtlas - 1.0f || b->z1 * kAtlas + 1.0f <= a->z0 * kAtlas - 1.0f;
  EXPECT_TRUE(apartX || apartY);
}

TEST(
  UiRgbaAtlas,
  RefusesCompressedPicturesAndPicturesThatDoNotFit
)
{
  moho::CD3DTextureBatcher atlas(kAtlas, kAtlas, true);
  auto bc3 = std::make_shared<moho::SBatchTextureData>();
  bc3->mWidth = 4;
  bc3->mHeight = 4;
  bc3->mDxt5Blocks.resize(16u);
  EXPECT_EQ(atlas.AddTexture(std::make_shared<moho::CD3DRawBatchTexture>(bc3, 0u)), nullptr);

  const auto huge = Picture(kAtlas, kAtlas, [](std::uint32_t, std::uint32_t) {
    return Texel(1, 2, 3, 4);
  });
  EXPECT_EQ(atlas.AddTexture(huge), nullptr); // the gutter makes it wider than the atlas
}

TEST(
  UiRgbaAtlas,
  DrawsADeferredPictureOnceWhenItsTexelsAreFirstRead
)
{
  int draws = 0;
  auto data = std::make_shared<moho::SBatchTextureData>();
  data->mWidth = 4;
  data->mHeight = 2;
  data->mRgbaSource = std::make_shared<moho::SBatchRgbaSource>();
  data->mRgbaSource->draw = [&draws](fa::vector<std::uint8_t>& rgba) {
    ++draws;
    rgba.resize(4u * 2u * 4u);
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
      const std::uint32_t v = Texel(10, 20, 30, 200);
      std::memcpy(&rgba[i], &v, 4u);
    }
  };
  const auto picture = std::make_shared<moho::CD3DRawBatchTexture>(data, 0u);
  EXPECT_EQ(picture->mWidth, 4u); // its size is known before it is drawn
  EXPECT_EQ(picture->mHeight, 2u);
  EXPECT_TRUE(picture->mUncompressed);
  EXPECT_EQ(draws, 0);

  EXPECT_EQ(picture->GetAlphaAt(1u, 1u), 200u);
  moho::CD3DTextureBatcher atlas(kAtlas, kAtlas, true);
  const scfa::Rect2f* uv = atlas.AddTexture(picture);
  ASSERT_NE(uv, nullptr);
  EXPECT_EQ(draws, 1);
  const int x = static_cast<int>(uv->x0 * kAtlas);
  const int y = static_cast<int>(uv->z0 * kAtlas);
  EXPECT_EQ(AtlasBgra(atlas, x, y), Bgra(Texel(10, 20, 30, 200)));
}

TEST(
  UiRgbaAtlas,
  ADeferredPictureThatFailsToDrawStaysClear
)
{
  auto data = std::make_shared<moho::SBatchTextureData>();
  data->mWidth = 3;
  data->mHeight = 3;
  data->mRgbaSource = std::make_shared<moho::SBatchRgbaSource>();
  data->mRgbaSource->draw = [](fa::vector<std::uint8_t>&) {};
  const auto picture = std::make_shared<moho::CD3DRawBatchTexture>(data, 0u);
  EXPECT_EQ(picture->GetAlphaAt(1u, 1u), 0u);
  moho::CD3DTextureBatcher atlas(kAtlas, kAtlas, true);
  const scfa::Rect2f* uv = atlas.AddTexture(picture);
  ASSERT_NE(uv, nullptr);
  EXPECT_EQ(AtlasBgra(atlas, static_cast<int>(uv->x0 * kAtlas), static_cast<int>(uv->z0 * kAtlas))[3], 0u);
}
