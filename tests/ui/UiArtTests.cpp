// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The UI's own pictures (moho/ui/UiArt.h): icons from SVG elements, rounded boxes, PNG bytes, the memory table.

#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <zlib.h>

#include "moho/render/UiBackdrop.h"
#include "moho/ui/UiArt.h"

namespace
{
  using namespace moho::uiart;

  std::uint32_t U32(
    const std::vector<std::uint8_t>& bytes,
    const std::size_t at
  )
  {
    return (std::uint32_t(bytes[at]) << 24) | (std::uint32_t(bytes[at + 1]) << 16) |
      (std::uint32_t(bytes[at + 2]) << 8) | std::uint32_t(bytes[at + 3]);
  }

  std::uint8_t Alpha(
    const Image& image,
    const int x,
    const int y
  )
  {
    return image.rgba[(static_cast<std::size_t>(y) * image.width + x) * 4 + 3];
  }

  /**
   * The pixels a PNG of EncodePng holds, read back with zlib: what a decoder would get.
   */
  std::vector<std::uint8_t> PngPixels(
    const std::vector<std::uint8_t>& png,
    int& width,
    int& height
  )
  {
    std::vector<std::uint8_t> packed;
    std::size_t at = 8;
    while (at + 12 <= png.size()) {
      const std::uint32_t length = U32(png, at);
      const std::string type(png.begin() + at + 4, png.begin() + at + 8);
      if (type == "IHDR") {
        width = static_cast<int>(U32(png, at + 8));
        height = static_cast<int>(U32(png, at + 12));
      } else if (type == "IDAT") {
        packed.insert(packed.end(), png.begin() + at + 8, png.begin() + at + 8 + length);
      }
      // Each chunk's CRC covers its type and data.
      const uLong crc = crc32(0L, &png[at + 4], static_cast<uInt>(4 + length));
      EXPECT_EQ(U32(png, at + 8 + length), static_cast<std::uint32_t>(crc)) << type;
      at += 12 + length;
    }
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(width * 4 + 1) * height);
    uLongf rawSize = static_cast<uLongf>(raw.size());
    EXPECT_EQ(uncompress(raw.data(), &rawSize, packed.data(), static_cast<uLong>(packed.size())), Z_OK);
    std::vector<std::uint8_t> pixels;
    for (int y = 0; y < height; ++y) {
      const std::size_t row = static_cast<std::size_t>(y) * (width * 4 + 1);
      EXPECT_EQ(raw[row], 0) << "filter of row " << y;
      pixels.insert(pixels.end(), raw.begin() + row + 1, raw.begin() + row + 1 + width * 4);
    }
    return pixels;
  }
} // namespace

TEST(
  UiArt,
  ReadsColoursAsTheUiWritesThem
)
{
  Rgba color;
  ASSERT_TRUE(ParseColor("80102030", color));
  EXPECT_EQ(color.a, 0x80);
  EXPECT_EQ(color.r, 0x10);
  EXPECT_EQ(color.g, 0x20);
  EXPECT_EQ(color.b, 0x30);
  ASSERT_TRUE(ParseColor("A1B2C3", color));
  EXPECT_EQ(color.a, 0xFF);
  EXPECT_EQ(color.r, 0xA1);
  EXPECT_FALSE(ParseColor("12345", color));
  EXPECT_FALSE(ParseColor("ff1020zz", color));
}

TEST(
  UiArt,
  ADataUrlHoldsThePngOfTheImage
)
{
  Image image;
  image.width = 2;
  image.height = 2;
  image.rgba = {255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 0, 9, 9, 9, 9};
  const std::string url = PngDataUrl(image);
  const std::string prefix = "data:image/png;base64,";
  ASSERT_EQ(url.compare(0, prefix.size(), prefix), 0);
  const std::string digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::vector<std::uint8_t> bytes;
  std::uint32_t bits = 0;
  int count = 0;
  for (std::size_t i = prefix.size(); i < url.size() && url[i] != '='; ++i) {
    const std::size_t value = digits.find(url[i]);
    ASSERT_NE(value, std::string::npos) << url[i];
    bits = (bits << 6) | static_cast<std::uint32_t>(value);
    count += 6;
    if (count >= 8) {
      count -= 8;
      bytes.push_back(static_cast<std::uint8_t>(bits >> count));
    }
  }
  EXPECT_EQ(url.size() % 4, prefix.size() % 4);
  EXPECT_EQ(bytes, EncodePng(image));
}

TEST(
  UiArt,
  AnSvgImageMasksAColourToItsShape
)
{
  // a picture whose left half is opaque: the red rect masked by its alpha keeps only that half
  Image shape;
  shape.width = 8;
  shape.height = 8;
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      shape.rgba.insert(shape.rgba.end(), {40, 90, 200, std::uint8_t(x < 4 ? 255 : 0)});
    }
  }
  SvgLayer layer;
  layer.document =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"8\" height=\"8\"><mask id=\"m\" mask-type=\"alpha\">"
    "<image href=\"" +
    PngDataUrl(shape) +
    "\" width=\"8\" height=\"8\"/></mask><rect width=\"8\" height=\"8\" fill=\"#ff0000\" mask=\"url(#m)\"/></svg>";
  const auto drawn = DrawSvgLayers(8, 8, std::span<const SvgLayer>(&layer, 1));
  ASSERT_TRUE(drawn.has_value()) << drawn.error();
  const std::uint8_t* const left = &drawn->rgba[(4 * 8 + 1) * 4];
  const std::uint8_t* const right = &drawn->rgba[(4 * 8 + 6) * 4];
  EXPECT_EQ(left[3], 255);
  EXPECT_EQ(left[0], 255);
  EXPECT_EQ(left[2], 0);
  EXPECT_EQ(right[3], 0);
}

TEST(
  UiArt,
  APngHoldsThePixelsItWasMadeFrom
)
{
  Image image;
  image.width = 3;
  image.height = 2;
  for (int i = 0; i < 6; ++i) {
    image.rgba.insert(image.rgba.end(), {std::uint8_t(i * 40), std::uint8_t(255 - i), std::uint8_t(7 * i), 200});
  }
  const std::vector<std::uint8_t> png = EncodePng(image);
  ASSERT_GE(png.size(), 8u);
  EXPECT_EQ(
    std::vector<std::uint8_t>(png.begin(), png.begin() + 8),
    (std::vector<std::uint8_t>{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'})
  );
  EXPECT_EQ(png[24], 8); // bit depth
  EXPECT_EQ(png[25], 6); // RGBA
  int width = 0;
  int height = 0;
  EXPECT_EQ(PngPixels(png, width, height), image.rgba);
  EXPECT_EQ(width, 3);
  EXPECT_EQ(height, 2);
}

TEST(
  UiArt,
  StrokesALineAlongItsPathOnly
)
{
  // Lucide's minus: a 16-unit line across the middle of its 24-unit grid; 24 pixels, so one unit is one pixel.
  const auto icon = DrawIcon("<path d=\"M5 12h14\" />", 24, Rgba{255, 255, 255, 255}, 2.0f);
  ASSERT_TRUE(icon) << icon.error();
  EXPECT_EQ(Alpha(*icon, 12, 11), 255); // on the line (rows 11 and 12 straddle y = 12)
  EXPECT_EQ(Alpha(*icon, 12, 12), 255);
  EXPECT_EQ(Alpha(*icon, 12, 6), 0); // well above it
  EXPECT_EQ(Alpha(*icon, 1, 12), 0); // past its round end
  EXPECT_GT(Alpha(*icon, 4, 12), 0); // the round cap reaches one unit past the end
  EXPECT_EQ(icon->rgba[(12 * 24 + 12) * 4], 255);
}

TEST(
  UiArt,
  StrokesACircleAndLeavesItsMiddleEmpty
)
{
  const auto icon = DrawIcon("<circle cx=\"12\" cy=\"12\" r=\"10\" />", 48, Rgba{255, 0, 0, 255}, 2.0f);
  ASSERT_TRUE(icon) << icon.error();
  EXPECT_EQ(Alpha(*icon, 24, 24), 0);   // the middle
  EXPECT_EQ(Alpha(*icon, 24, 4), 255);  // the top of the ring: y = 2 units, 4 pixels at 2 pixels a unit
  EXPECT_EQ(Alpha(*icon, 44, 24), 255); // its right
  EXPECT_EQ(Alpha(*icon, 1, 1), 0);
}

TEST(
  UiArt,
  FillsAShapeWithAFill
)
{
  // A filled triangle written with relative commands and an arc-free path; the play triangle of Lucide's
  // circle-play is drawn the same way.
  const auto icon = DrawIcon("<path d=\"m4 4 16 8-16 8z\" fill=\"currentColor\" />", 24, Rgba{}, 0.5f);
  ASSERT_TRUE(icon) << icon.error();
  EXPECT_EQ(Alpha(*icon, 8, 12), 255); // inside
  EXPECT_EQ(Alpha(*icon, 20, 4), 0);   // outside, above the slope
}

TEST(
  UiArt,
  DrawsArcsAndSmoothCurves
)
{
  // Lucide's circle-play: an arc, relative lines and a closing arc; then a cubic with its smooth continuation.
  const auto play = DrawIcon(
    "<path d=\"M9 9.003a1 1 0 0 1 1.517-.859l4.997 2.997a1 1 0 0 1 0 1.718l-4.997 2.997A1 1 0 0 1 9 14.996z\" />"
    "<circle cx=\"12\" cy=\"12\" r=\"10\" />",
    24,
    Rgba{},
    2.0f
  );
  ASSERT_TRUE(play) << play.error();
  // Covered: at least 200 of 255 (a pixel's centre half a pixel off a line's middle is still mostly inside).
  EXPECT_GE(Alpha(*play, 9, 12), 200); // the triangle's left edge, x = 9
  EXPECT_GE(Alpha(*play, 12, 1), 200); // the circle's top, y = 2
  EXPECT_EQ(Alpha(*play, 12, 5), 0);   // between the circle and the triangle
  // A cubic from (2,12) through its peak (5,9) to (8,12), then its smooth continuation down to (11,15).
  const auto wave = DrawIcon("<path d=\"M2 12c2-4 4-4 6 0s4 4 6 0\" />", 24, Rgba{}, 2.0f);
  ASSERT_TRUE(wave) << wave.error();
  EXPECT_GE(Alpha(*wave, 4, 8), 200);   // the peak
  EXPECT_GE(Alpha(*wave, 10, 14), 200); // the reflected half's trough
  EXPECT_EQ(Alpha(*wave, 5, 15), 0);    // under the peak
  EXPECT_FALSE(DrawIcon("<path d=\"12 12\" />", 24, Rgba{}));
}

TEST(
  UiArt,
  RoundsABoxsCornersAndDrawsItsBorderInside
)
{
  const Rgba fill{10, 20, 30, 255};
  const Rgba border{200, 210, 220, 255};
  const Image box = DrawRoundedRect(40, 20, 8.0f, fill, border, 1.0f);
  EXPECT_EQ(Alpha(box, 0, 0), 0); // outside the rounded corner
  const auto at = [&](const int x, const int y) {
    return &box.rgba[(static_cast<std::size_t>(y) * box.width + x) * 4];
  };
  EXPECT_EQ(at(20, 10)[0], 10); // the middle is the fill
  EXPECT_EQ(at(20, 10)[3], 255);
  EXPECT_EQ(at(20, 0)[0], 200); // the top row is the border
  EXPECT_EQ(at(20, 0)[3], 255);
  const Image corner = DrawCorner(2, 8, fill, border, 1.0f);
  ASSERT_EQ(corner.width, 8);
  EXPECT_EQ(Alpha(corner, 7, 7), 0);   // the bottom right corner's outer tip
  EXPECT_EQ(Alpha(corner, 0, 0), 255); // its inner side is filled
}

TEST(
  UiArt,
  KeepsPicturesUnderTheMemoryPrefix
)
{
  EXPECT_TRUE(IsMemoryPath("/scfa-mem/icon/1.png"));
  EXPECT_TRUE(IsMemoryPath("/SCFA-MEM/icon/1.png"));
  EXPECT_FALSE(IsMemoryPath("/textures/ui/common/x.dds"));
  EXPECT_EQ(FindImage("/scfa-mem/test/none.png"), nullptr);
  RegisterImage("/scfa-mem/test/a.png", {1, 2, 3});
  const auto kept = FindImage("/Scfa-Mem/Test/A.png");
  ASSERT_NE(kept, nullptr);
  EXPECT_EQ(*kept, (std::vector<std::uint8_t>{1, 2, 3}));
}

TEST(
  UiArt,
  DrawsAnSvgDocumentAtThePixelSizeAsked
)
{
  const std::vector<SvgLayer> layers{
    {R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 5"><rect x="0" y="0" width="10" height="5" fill="#336699"/></svg>)"}
  };
  const auto image = DrawSvgLayers(40, 20, layers);
  ASSERT_TRUE(image.has_value()) << image.error();
  ASSERT_EQ(image->width, 40);
  ASSERT_EQ(image->height, 20);
  const std::uint8_t* const middle = &image->rgba[(10 * 40 + 20) * 4];
  EXPECT_EQ(middle[0], 0x33);
  EXPECT_EQ(middle[1], 0x66);
  EXPECT_EQ(middle[2], 0x99);
  EXPECT_EQ(middle[3], 255);
}

TEST(
  UiArt,
  DrawsAPictureOnePixelTallAtItsOwnSize
)
{
  // only the first of six pixels is covered: drawn at another size or shifted, its neighbour would be too
  const std::vector<SvgLayer> layers{
    {R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 6 1"><rect width="1" height="1" fill="#ffffff"/></svg>)"}
  };
  const auto image = DrawSvgLayers(6, 1, layers);
  ASSERT_TRUE(image.has_value()) << image.error();
  ASSERT_EQ(image->rgba.size(), 6U * 4U);
  EXPECT_EQ(Alpha(*image, 0, 0), 255);
  EXPECT_EQ(Alpha(*image, 1, 0), 0);
}

/**
 * In an interface drawn at 150 %, a picture has half as many texels again inside the border of one that textures have.
 */
TEST(
  UiArt,
  DrawsAPictureAtItsSizeOnTheScreen
)
{
  EXPECT_EQ(TexelsOnScreen(10, 1.0f), 10);
  EXPECT_EQ(TexelsOnScreen(10, 1.5f), 14);
  EXPECT_EQ(TexelsOnScreen(2, 1.5f), 2);
  const std::vector<SvgLayer> layers{
    {.document =
       R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8"><rect width="4" height="8" fill="#ffffff"/></svg>)",
     .inset = 1}
  };
  const auto image = DrawSvgLayers(10, 10, layers, 1.5f);
  ASSERT_TRUE(image.has_value()) << image.error();
  ASSERT_EQ(image->width, 14);
  ASSERT_EQ(image->height, 14);
  EXPECT_EQ(Alpha(*image, 0, 7), 0);
  EXPECT_EQ(Alpha(*image, 1, 7), 255);
  EXPECT_EQ(Alpha(*image, 6, 7), 255);
  EXPECT_EQ(Alpha(*image, 7, 7), 0);
}

TEST(
  UiArt,
  BlursAnElementWithTheBlurFilter
)
{
  // a 2 pixel line across the middle; pixels 5 rows away are clear unless the blur spread it there
  const auto line = [](const char* filter) {
    return std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40" viewBox="0 0 40 40">)") +
      R"(<rect x="0" y="19" width="40" height="2" fill="#ffffff" )" + filter + "/></svg>";
  };
  const std::vector<SvgLayer> sharp{{line("")}};
  const std::vector<SvgLayer> soft{{line(R"x(filter="blur(3)")x")}};
  const auto a = DrawSvgLayers(40, 40, sharp);
  const auto b = DrawSvgLayers(40, 40, soft);
  ASSERT_TRUE(a.has_value() && b.has_value());
  EXPECT_EQ(Alpha(*a, 20, 14), 0);
  EXPECT_GT(Alpha(*b, 20, 14), 0);                 // spread 5 rows out
  EXPECT_LT(Alpha(*b, 20, 20), Alpha(*a, 20, 20)); // and thinner in the middle
}

TEST(
  UiArt,
  LaysSvgLayersOverEachOtherWithTheirOpacity
)
{
  const std::string red =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 4 4"><rect width="4" height="4" fill="#ff0000"/></svg>)";
  const std::string blue =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 4 4"><rect width="4" height="4" fill="#0000ff"/></svg>)";
  const std::vector<SvgLayer> layers{{red}, {blue, 0.0f, 0.5f}};
  const auto image = DrawSvgLayers(4, 4, layers);
  ASSERT_TRUE(image.has_value());
  const std::uint8_t* const p = &image->rgba[0];
  EXPECT_NEAR(p[0], 128, 1); // half the red shows through the half blue
  EXPECT_NEAR(p[2], 128, 1);
  EXPECT_EQ(p[3], 255);
  EXPECT_FALSE(DrawSvgLayers(4, 4, std::vector<SvgLayer>{{"not svg"}}).has_value());
}

/**
 * The blurred world behind a glass panel covers the panel's cut shape: whole in the middle, narrowed along the cuts.
 */
TEST(
  UiArt,
  BackdropCoversACutPanelAndNothingOutside
)
{
  moho::UiBackdropArea area;
  area.left = 10.0f;
  area.top = 20.0f;
  area.right = 110.0f;
  area.bottom = 70.0f;
  area.cut[0] = 10.0f; // top left only
  const std::vector<moho::UiBackdropRect> rects = moho::UI_BackdropRects(area, 200, 100, 2);
  ASSERT_FALSE(rects.empty());
  int covered = 0;
  for (const moho::UiBackdropRect& rect : rects) {
    EXPECT_GE(rect.left, 10);
    EXPECT_LE(rect.right, 110);
    EXPECT_GE(rect.top, 20);
    EXPECT_LE(rect.bottom, 70);
    covered += (rect.right - rect.left) * (rect.bottom - rect.top);
    if (rect.top < 30) {
      EXPECT_EQ(rect.left, 10 + 10 - (rect.top - 20) - 1); // the cut at the band's middle
    } else {
      EXPECT_EQ(rect.left, 10);
    }
  }
  EXPECT_NEAR(covered, 100 * 50 - 50, 10); // the panel less the 10 x 10 corner triangle
  EXPECT_EQ(rects.back().top, 30);         // one piece below the cut
  EXPECT_EQ(rects.back().bottom, 70);

  // Clipped to the head, and nothing for an empty or off-screen panel.
  area.left = -50.0f;
  for (const moho::UiBackdropRect& rect : moho::UI_BackdropRects(area, 200, 100, 2)) {
    EXPECT_GE(rect.left, 0);
  }
  area.right = area.left;
  EXPECT_TRUE(moho::UI_BackdropRects(area, 200, 100, 2).empty());
  moho::UiBackdropArea away;
  away.left = 300.0f;
  away.top = 10.0f;
  away.right = 400.0f;
  away.bottom = 50.0f;
  EXPECT_TRUE(moho::UI_BackdropRects(away, 200, 100, 2).empty());

  // An area reaching far past the head (a mod's numbers) walks only the head's rows.
  moho::UiBackdropArea huge;
  huge.left = -1.0e9f;
  huge.top = -1.0e9f;
  huge.right = 1.0e9f;
  huge.bottom = 1.0e9f;
  huge.cut[0] = 1.0e9f;
  const std::vector<moho::UiBackdropRect> clipped = moho::UI_BackdropRects(huge, 200, 100, 2);
  EXPECT_LE(clipped.size(), 51U);
  for (const moho::UiBackdropRect& rect : clipped) {
    EXPECT_GE(rect.top, 0);
    EXPECT_LE(rect.bottom, 100);
  }
  moho::UiBackdropArea broken;
  broken.right = std::numeric_limits<float>::infinity();
  broken.bottom = 10.0f;
  EXPECT_TRUE(moho::UI_BackdropRects(broken, 200, 100, 2).empty());
}

/**
 * The blur behind a panel that opens from a line or slides moves with it.
 */
TEST(
  UiArt,
  BackdropFollowsAPanelsTransition
)
{
  moho::UiBackdropArea area;
  area.left = 10.0f;
  area.top = 20.0f;
  area.right = 110.0f;
  area.bottom = 70.0f;
  area.cut[0] = 8.0f;
  // half as high about its middle (45), and 30 to the left
  const moho::UiBackdropArea moved = moho::UI_MovedBackdropArea(area, 1.0f, 0.5f, -30.0f, 22.5f);
  EXPECT_FLOAT_EQ(moved.left, -20.0f);
  EXPECT_FLOAT_EQ(moved.right, 80.0f);
  EXPECT_FLOAT_EQ(moved.top, 32.5f);
  EXPECT_FLOAT_EQ(moved.bottom, 57.5f);
  EXPECT_FLOAT_EQ(moved.cut[0], 4.0f);
  // The launcher's gentle blur lasts through its panels' transitions; a match's glass never asks for it.
  EXPECT_FALSE(moho::UI_GentleBackdrop({}));
  EXPECT_FALSE(moho::UI_GentleBackdrop({area, moved}));
  area.gentle = true;
  EXPECT_TRUE(moho::UI_GentleBackdrop({moved, moho::UI_MovedBackdropArea(area, 1.0f, 0.5f, -30.0f, 22.5f)}));
}

/**
 * Kept pictures stay within their budget: the least recently used go first, one read keeps a picture.
 */
TEST(
  UiArt,
  KeptPicturesStayWithinTheirBudget
)
{
  SetPictureBudget(1000);
  const auto keep = [](const std::string& path) {
    Image image;
    image.width = 10;
    image.height = 10;
    image.rgba.assign(400, 0x7f);
    RegisterPixels(path, std::move(image));
  };
  keep("/scfa-mem/test/a.png");
  keep("/scfa-mem/test/b.png");
  EXPECT_NE(FindPixels("/scfa-mem/test/a.png"), nullptr); // read: b is now the oldest
  keep("/scfa-mem/test/c.png");
  EXPECT_NE(FindPixels("/scfa-mem/test/a.png"), nullptr);
  EXPECT_EQ(FindPixels("/scfa-mem/test/b.png"), nullptr);
  EXPECT_NE(FindPixels("/scfa-mem/test/c.png"), nullptr);
  SetPictureBudget(std::size_t{384} << 20);
}
