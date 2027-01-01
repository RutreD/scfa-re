// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "moho/ui/UiVecLuaPictures.h"
#include "moho/ui/UiVecPack.h"
#include "moho/ui/UiVecRaster.h"
#include "moho/ui/UiVecSvg.h"

/**
 * Added in our engine implementation: the compiler of the interface's SVG pictures.
 */
namespace
{
  std::string Svg(
    const std::string& body,
    const std::string& viewBox = "0 0 24 24"
  )
  {
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"" + viewBox + "\">" + body + "</svg>";
  }

  moho::UiVecCompiled Compile(
    const std::string& text
  )
  {
    auto compiled = moho::UiVecCompileSvg(text, "test");
    EXPECT_TRUE(compiled.has_value()) << (compiled ? std::string() : compiled.error());
    return compiled ? std::move(*compiled) : moho::UiVecCompiled{};
  }

  bool IsMarker(
    const moho::UiVecQuadD& q
  )
  {
    return q.p[0] == q.p[1] && q.p[1] == q.p[2];
  }

  /**
   * the picture as a one-picture pack, as the GPU would read it
   */
  moho::UiVecPack PackOf(
    moho::UiVecCompiled picture
  )
  {
    std::vector<std::pair<std::string, moho::UiVecCompiled>> pictures;
    pictures.emplace_back("p", std::move(picture));
    auto bytes = moho::UiVecBuildPack(pictures);
    EXPECT_TRUE(bytes.has_value());
    moho::UiVecPack pack;
    std::string why;
    EXPECT_TRUE(pack.Load(bytes ? std::move(*bytes) : std::vector<std::uint8_t>{}, why)) << why;
    return pack;
  }
} // namespace

TEST(
  UiVecSvg,
  FillsARectWithItsFourSidesAndSolidPaint
)
{
  const moho::UiVecCompiled c = Compile(Svg("<rect x=\"2\" y=\"3\" width=\"10\" height=\"8\" fill=\"#ff0000\"/>"));
  ASSERT_EQ(c.layers.size(), 1u);
  EXPECT_EQ(c.layers[0].kind, moho::UiVecLayerKind::FillNonZero);
  EXPECT_EQ(c.layers[0].quads.size(), 4u);
  EXPECT_DOUBLE_EQ(c.layers[0].bounds[0], 2.0);
  EXPECT_DOUBLE_EQ(c.layers[0].bounds[3], 11.0);
  ASSERT_EQ(c.paints.size(), 1u);
  EXPECT_EQ(c.paints[0].color0, 0xffff0000u);
  EXPECT_DOUBLE_EQ(c.viewBox[2], 24.0);
}

TEST(
  UiVecSvg,
  AppliesGroupTransformsAndScalesStrokeWidth
)
{
  const moho::UiVecCompiled c = Compile(Svg(
    "<g transform=\"translate(10 2) scale(2)\"><path d=\"M0 0L1 0\" stroke=\"#fff\" stroke-width=\"1\" "
    "stroke-linecap=\"round\" fill=\"none\"/></g>"
  ));
  ASSERT_EQ(c.layers.size(), 1u);
  EXPECT_EQ(c.layers[0].kind, moho::UiVecLayerKind::Stroke);
  EXPECT_DOUBLE_EQ(c.layers[0].halfWidth, 1.0);
  ASSERT_EQ(c.layers[0].quads.size(), 1u);
  EXPECT_DOUBLE_EQ(c.layers[0].quads[0].p[0].x, 10.0);
  EXPECT_DOUBLE_EQ(c.layers[0].quads[0].p[2].x, 12.0);
}

TEST(
  UiVecSvg,
  OpenStrokeEndsFollowLinecapWithMarkers
)
{
  const moho::UiVecCompiled butt = Compile(Svg("<path d=\"M2 10H20V18\" stroke=\"#fff\" fill=\"none\"/>"));
  ASSERT_EQ(butt.layers.size(), 1u);
  EXPECT_EQ(butt.layers[0].kind, moho::UiVecLayerKind::StrokeButt);
  ASSERT_EQ(butt.layers[0].quads.size(), 4u);
  EXPECT_TRUE(IsMarker(butt.layers[0].quads.front()));
  EXPECT_TRUE(IsMarker(butt.layers[0].quads.back()));

  const moho::UiVecCompiled shut =
    Compile(Svg("<rect x=\"2\" y=\"2\" width=\"10\" height=\"10\" fill=\"none\" stroke=\"#fff\"/>"));
  EXPECT_EQ(shut.layers[0].quads.size(), 4u);
  const moho::UiVecCompiled square =
    Compile(Svg("<path d=\"M2 10H20\" stroke=\"#fff\" stroke-linecap=\"square\" fill=\"none\"/>"));
  EXPECT_EQ(square.layers[0].kind, moho::UiVecLayerKind::StrokeSquare);
}

TEST(
  UiVecSvg,
  StrokeEndsDrawFlatRoundOrSquare
)
{
  // a 4-unit-wide line from x 4 to 20 at y 12; 2 units before its start
  const auto before = [](const char* cap) {
    const moho::UiVecPack pack = PackOf(Compile(Svg(
      std::string("<path d=\"M4 12H20\" stroke=\"#fff\" stroke-width=\"4\" stroke-linecap=\"") + cap +
      "\" fill=\"none\"/>"
    )));
    const moho::UiVecPicture& picture = pack.Pictures()[0];
    const moho::UiVecLayer& layer = pack.Layers()[picture.mFirstLayer];
    return std::make_pair(
      moho::UiVecLayerDistance(pack, picture, layer, 3.0f, 12.0f),
      moho::UiVecLayerDistance(pack, picture, layer, 12.0f, 12.0f)
    );
  };
  const auto [butt, buttMiddle] = before("butt");
  const auto [round, roundMiddle] = before("round");
  const auto [square, squareMiddle] = before("square");
  EXPECT_NEAR(butt, 1.0f, 0.02f);    // flat at x 4: 1 unit outside
  EXPECT_NEAR(round, -1.0f, 0.02f);  // the round end reaches x 2
  EXPECT_NEAR(square, -1.0f, 0.02f); // the square end reaches x 2 too
  EXPECT_NEAR(buttMiddle, -2.0f, 0.02f);
  EXPECT_NEAR(roundMiddle, -2.0f, 0.02f);
  EXPECT_NEAR(squareMiddle, -2.0f, 0.02f);
}

TEST(
  UiVecSvg,
  GradientsKeepStopsAndOpacityGroupsAndBlur
)
{
  const moho::UiVecCompiled c = Compile(Svg(
    "<defs><linearGradient id=\"g\" x2=\"0\" y2=\"1\"><stop offset=\"0\" stop-color=\"#ff0000\"/>"
    "<stop offset=\"40%\" stop-color=\"#00ff00\" stop-opacity=\".5\"/><stop offset=\"1\" stop-color=\"#0000ff\"/>"
    "</linearGradient></defs><g opacity=\".5\" style=\"filter: blur(2)\"><rect width=\"10\" height=\"20\" "
    "fill=\"url(#g)\"/><circle cx=\"5\" cy=\"5\" r=\"2\" fill=\"#fff\" opacity=\".5\"/></g>"
  ));
  ASSERT_EQ(c.layers.size(), 2u);
  const moho::UiVecCompiledPaint& paint = c.paints[c.layers[0].paint];
  EXPECT_EQ(paint.kind, moho::UiVecPaintKind::Linear);
  ASSERT_EQ(paint.stops.size(), 3u);
  EXPECT_DOUBLE_EQ(paint.stops[1].first, 0.4);
  EXPECT_EQ(paint.stops[1].second, 0x8000ff00u);
  // the box's own height: the gradient runs top to bottom
  EXPECT_DOUBLE_EQ(paint.ends[3] - paint.ends[1], 20.0 + 2 * 6.0);
  EXPECT_EQ(c.layers[0].group, 1u);
  EXPECT_DOUBLE_EQ(c.layers[0].groupOpacity, 0.5);
  EXPECT_DOUBLE_EQ(c.layers[0].blur, 2.0);
  // the circle's own opacity stays its paint's; the group's applies once
  EXPECT_DOUBLE_EQ(c.paints[c.layers[1].paint].opacity, 0.5);
}

TEST(
  UiVecSvg,
  FullWidthPatternRectsBecomeStripes
)
{
  const std::string scan = "<defs><pattern id=\"scan\" width=\"4\" height=\"3\" patternUnits=\"userSpaceOnUse\">"
                           "<rect width=\"4\" height=\"1\" fill=\"#fff\" opacity=\".5\"/></pattern></defs>";
  const moho::UiVecCompiled c = Compile(
    Svg(scan + "<g transform=\"translate(0 5) scale(2)\"><rect width=\"10\" height=\"10\" fill=\"url(#scan)\"/></g>")
  );
  ASSERT_EQ(c.layers.size(), 1u);
  const moho::UiVecCompiledPaint& paint = c.paints[c.layers[0].paint];
  EXPECT_EQ(paint.kind, moho::UiVecPaintKind::Stripes);
  EXPECT_EQ(paint.color0, 0x80ffffffu);
  EXPECT_DOUBLE_EQ(paint.ends[0], 6.0); // period
  EXPECT_DOUBLE_EQ(paint.ends[1], 2.0); // stripe height
  EXPECT_DOUBLE_EQ(paint.ends[2], 5.0); // first stripe's top
  EXPECT_FALSE(
    moho::UiVecCompileSvg(
      Svg(
        "<defs><pattern id=\"d\" width=\"4\" height=\"4\" patternUnits=\"userSpaceOnUse\"><circle "
        "r=\"1\"/></pattern></defs><rect width=\"4\" height=\"4\" fill=\"url(#d)\"/>"
      ),
      "t"
    )
      .has_value()
  );
}

TEST(
  UiVecSvg,
  ClipPathsAddAnOutlineLayerAndMarkWhatTheyClip
)
{
  const moho::UiVecCompiled c = Compile(Svg(
    "<clipPath id=\"c\"><path d=\"M2 2H12V12H2Z\" clip-rule=\"evenodd\"/></clipPath><g opacity=\".5\"><g "
    "clip-path=\"url(#c)\"><rect width=\"20\" height=\"20\" fill=\"#f00\" filter=\"blur(1)\"/></g></g>"
    "<rect width=\"4\" height=\"4\" fill=\"#0f0\"/>"
  ));
  ASSERT_EQ(c.layers.size(), 3u);
  EXPECT_EQ(c.layers[0].kind, moho::UiVecLayerKind::ClipEvenOdd);
  EXPECT_EQ(c.layers[0].group, (1u << 16) | 1u);
  EXPECT_EQ(c.layers[1].group, (1u << 16) | 1u);
  EXPECT_EQ(c.layers[2].group, 0u);
  // the blurred rect's bounds cut to the clip's
  EXPECT_DOUBLE_EQ(c.layers[1].bounds[0], 2.0);
  EXPECT_DOUBLE_EQ(c.layers[1].bounds[2], 12.0);
  const moho::UiVecPack pack = PackOf(c);
  const moho::UiVecPicture& picture = pack.Pictures()[0];
  const moho::UiVecLayer& clip = pack.Layers()[picture.mFirstLayer];
  EXPECT_LT(moho::UiVecLayerDistance(pack, picture, clip, 7.0f, 7.0f), 0.0f); // inside the clip outline
  EXPECT_GT(moho::UiVecLayerDistance(pack, picture, clip, 15.0f, 7.0f), 0.0f);
  EXPECT_FALSE(
    moho::UiVecCompileSvg(
      Svg(
        "<clipPath id=\"a\"><rect width=\"9\" height=\"9\"/></clipPath><clipPath id=\"b\"><rect "
        "width=\"5\" height=\"5\"/></clipPath><g clip-path=\"url(#a)\"><g clip-path=\"url(#b)\"><rect "
        "width=\"4\" height=\"4\"/></g></g>"
      ),
      "t"
    )
      .has_value()
  );
}

TEST(
  UiVecSvg,
  AnUnusedGradientWithTooManyStopsIsLeftAlone
)
{
  std::string stops;
  for (int i = 0; i < 9; ++i) {
    stops += "<stop offset=\"" + std::to_string(i / 8.0) + "\" stop-color=\"#fff\"/>";
  }
  const std::string defs = "<defs><linearGradient id=\"g8\">" + stops + "</linearGradient></defs>";
  EXPECT_EQ(Compile(Svg(defs + "<rect width=\"4\" height=\"4\" fill=\"#f00\"/>")).layers.size(), 1u);
  EXPECT_FALSE(
    moho::UiVecCompileSvg(Svg(defs + "<rect width=\"4\" height=\"4\" fill=\"url(#g8)\"/>"), "t").has_value()
  );
}

TEST(
  UiVecSvg,
  DashesCutTheLine
)
{
  const moho::UiVecCompiled c = Compile(
    Svg("<path d=\"M0 10H20\" stroke=\"#fff\" stroke-dasharray=\"4 2\" stroke-linecap=\"round\" fill=\"none\"/>")
  );
  // 0-4, 6-10, 12-16, 18-20
  ASSERT_EQ(c.layers[0].quads.size(), 4u);
  EXPECT_NEAR(c.layers[0].quads[1].p[0].x, 6.0, 1e-3);
}

TEST(
  UiVecSvg,
  ArcsAndRelativeCommandsAndCompactFlags
)
{
  const moho::UiVecCompiled c = Compile(Svg("<path d=\"m2 12a10 10 0 0120 0z\" fill=\"#fff\"/>"));
  ASSERT_EQ(c.layers.size(), 1u);
  // the half circle from 2,12 over the top to 22,12, then the closing line
  // control points sit a little outside the curve
  EXPECT_LT(c.layers[0].bounds[1], 2.05);
  EXPECT_GT(c.layers[0].bounds[1], 1.0);
  EXPECT_NEAR(c.layers[0].bounds[2], 22.0, 1e-9);
}

TEST(
  UiVecSvg,
  RefusesWhatItCannotDraw
)
{
  EXPECT_FALSE(moho::UiVecCompileSvg(Svg("<text>x</text>"), "t").has_value());
  EXPECT_FALSE(moho::UiVecCompileSvg(Svg("<path d=\"M0 0L5 5\" filter=\"url(#f)\"/>"), "t").has_value());
  EXPECT_FALSE(moho::UiVecCompileSvg(Svg("<rect width=\"4\" height=\"4\" fill=\"url(#scan)\"/>"), "t").has_value());
  EXPECT_FALSE(moho::UiVecCompileSvg(Svg("<rect width=\"4\" height=\"4\" fill=\"hsl(0,0%,0%)\"/>"), "t").has_value());
  EXPECT_FALSE(moho::UiVecCompileSvg(Svg("<path d=\"5 5L1 1\"/>"), "t").has_value());
  EXPECT_FALSE(moho::UiVecCompileSvg("<svg><path d=\"M0 0\"></svg>", "t").has_value());
  EXPECT_FALSE(moho::UiVecCompileSvg("<g/>", "t").has_value());
}

TEST(
  UiVecSvg,
  CompilesOntoATargetInItsUnits
)
{
  const double target[4] = {1.0, 2.0, 48.0, 48.0};
  const auto c = moho::UiVecCompileSvg(
    Svg("<rect x=\"6\" y=\"6\" width=\"12\" height=\"12\" fill=\"#fff\"/>"), "t", moho::kUiVecTolerance, target
  );
  ASSERT_TRUE(c.has_value());
  EXPECT_DOUBLE_EQ(c->viewBox[0], 1.0);
  EXPECT_DOUBLE_EQ(c->layers[0].bounds[0], 13.0); // 1 + 6 * 2
  EXPECT_DOUBLE_EQ(c->layers[0].bounds[3], 38.0); // 2 + 18 * 2
  // keeping its aspect (SVG's default, meet): scaled evenly and centred, or placed by its alignment
  const double wide[4] = {0.0, 0.0, 96.0, 24.0};
  const auto mid =
    moho::UiVecCompileSvg(Svg("<rect width=\"4\" height=\"4\" fill=\"#fff\"/>"), "t", moho::kUiVecTolerance, wide);
  ASSERT_TRUE(mid.has_value());
  EXPECT_DOUBLE_EQ(mid->layers[0].bounds[0], 36.0); // (96 - 24) / 2
  EXPECT_DOUBLE_EQ(mid->layers[0].bounds[2], 40.0);
  const auto right = moho::UiVecCompileSvg(
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" preserveAspectRatio=\"xMaxYMin meet\">"
    "<rect width=\"4\" height=\"4\" fill=\"#fff\"/></svg>",
    "t",
    moho::kUiVecTolerance,
    wide
  );
  ASSERT_TRUE(right.has_value());
  EXPECT_DOUBLE_EQ(right->layers[0].bounds[0], 72.0);
  EXPECT_FALSE(
    moho::UiVecCompileSvg(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\" preserveAspectRatio=\"xMidYMid slice\">"
      "<rect width=\"4\" height=\"4\"/></svg>",
      "t",
      moho::kUiVecTolerance,
      wide
    )
      .has_value()
  ); // slicing would draw outside the target
}

TEST(
  UiVecSvg,
  AGradientOfEightStopsTakesASecondPaintRecord
)
{
  std::string stops;
  for (int i = 0; i < 8; ++i) {
    char colour[8];
    std::snprintf(colour, sizeof(colour), "#%02x0000", i * 32);
    stops += "<stop offset=\"" + std::to_string(i / 7.0) + "\" stop-color=\"" + colour + "\"/>";
  }
  const moho::UiVecPack pack = PackOf(Compile(Svg(
    "<defs><linearGradient id=\"g\">" + stops +
    "</linearGradient></defs><rect width=\"24\" height=\"24\" "
    "fill=\"url(#g)\"/><rect width=\"2\" height=\"2\" fill=\"#0f0\"/>"
  )));
  ASSERT_EQ(pack.Paints().size(), 3u);
  const moho::UiVecPaint& first = pack.Paints()[pack.Layers()[0].mPaint];
  EXPECT_EQ(first.mStopCount, 8u);
  const moho::UiVecPaint& more = pack.Paints()[pack.Layers()[0].mPaint + 1u];
  EXPECT_EQ(more.mKind, static_cast<std::uint32_t>(moho::UiVecPaintKind::Stops));
  EXPECT_EQ(more.mColor3, 0xffe00000u);
  EXPECT_EQ(more.mOffsets >> 24, 255u);
  // the second layer's paint is the one after both records
  EXPECT_EQ(pack.Paints()[pack.Layers()[1].mPaint].mColor0, 0xff00ff00u);
  // the colour along the gradient passes stop 5 (offset 5/7) at its colour
  const moho::UiVecColor at5 = moho::UiVecShadePixel(pack, pack.Pictures()[0], 24.0f * 5.0f / 7.0f, 12.0f, 1.0f);
  EXPECT_NEAR(at5.r * 255.0f, 160.0f, 3.0f);
}

TEST(
  UiVecSvg,
  LuaPicturesKeepTheirSerialAndIndex
)
{
  moho::UI_ClearLuaVecPictures();
  const std::uint32_t a = moho::UI_AddLuaVecPicture("a", Compile(Svg("<rect width=\"4\" height=\"4\"/>")));
  const std::uint32_t b = moho::UI_AddLuaVecPicture("b", Compile(Svg("<circle cx=\"9\" cy=\"9\" r=\"3\"/>")));
  ASSERT_NE(a, 0u);
  ASSERT_NE(b, 0u);
  EXPECT_NE(a, b);
  EXPECT_EQ(moho::UI_AddLuaVecPicture("a", Compile(Svg("<rect width=\"4\" height=\"4\"/>"))), a); // kept as it is
  EXPECT_EQ(moho::UI_FindLuaVecPicture("b"), b);
  const std::uint32_t generation = moho::UI_LuaVecGeneration();
  const std::shared_ptr<const moho::UiVecPack> pack = moho::UI_LuaVecPack();
  ASSERT_NE(pack, nullptr);
  ASSERT_EQ(pack->Pictures().size(), 2u);
  const int ia = moho::UI_LuaVecIndex(a);
  const int ib = moho::UI_LuaVecIndex(b);
  ASSERT_GE(ia, 0);
  ASSERT_GE(ib, 0);
  // kept in the order they came: a new one goes at the end, the others keep their index
  EXPECT_EQ(ia, 0);
  EXPECT_EQ(ib, 1);
  (void)moho::UI_AddLuaVecPicture("0 sorts first by name", Compile(Svg("<rect width=\"3\" height=\"3\"/>")));
  ASSERT_NE(moho::UI_LuaVecPack(), nullptr);
  EXPECT_EQ(moho::UI_LuaVecIndex(a), 0);
  EXPECT_EQ(moho::UI_LuaVecIndex(b), 1);
  EXPECT_NE(moho::UI_LuaVecGeneration(), generation);
  // the limit drops the one drawn longest ago
  for (std::size_t i = 0; i + 3 < moho::kUiVecLuaLimit; ++i) {
    (void)moho::UI_AddLuaVecPicture("x" + std::to_string(i), Compile(Svg("<rect width=\"2\" height=\"2\"/>")));
  }
  (void)moho::UI_LuaVecIndex(a);
  (void)moho::UI_AddLuaVecPicture("last", Compile(Svg("<rect width=\"2\" height=\"2\"/>")));
  // the one never drawn since it came goes: a and b were looked up after it
  EXPECT_EQ(moho::UI_FindLuaVecPicture("a"), a);
  EXPECT_EQ(moho::UI_FindLuaVecPicture("b"), b);
  EXPECT_EQ(moho::UI_FindLuaVecPicture("0 sorts first by name"), 0u);
  // a point far outside the view box doesn't fit the 16-bit grid: refused
  EXPECT_EQ(moho::UI_AddLuaVecPicture("far", Compile(Svg("<rect x=\"200\" width=\"4\" height=\"4\"/>"))), 0u);
  moho::UI_ClearLuaVecPictures();
  EXPECT_EQ(moho::UI_LuaVecPack(), nullptr);
}

namespace
{
  /**
   * `svg` compiled onto a `width` x `height` texture inside its 1-pixel border, as the interface's pictures are
   */
  moho::UiVecPack TexturePack(
    const std::string& svg,
    const int width,
    const int height
  )
  {
    const double target[4] = {1.0, 1.0, width - 2.0, height - 2.0};
    auto compiled = moho::UiVecCompileSvg(svg, "t", moho::kUiVecTolerance, target);
    EXPECT_TRUE(compiled.has_value()) << (compiled ? std::string() : compiled.error());
    return PackOf(compiled ? std::move(*compiled) : moho::UiVecCompiled{});
  }
} // namespace

TEST(
  UiVecRaster,
  DrawsAFillWithItsEdgeHalfCovered
)
{
  // 2 to 7.5 across a 10-pixel picture: pixels 2-6 inside, 7 half, 8 outside
  const moho::UiVecPack pack =
    TexturePack(Svg("<rect x=\"1\" y=\"1\" width=\"5.5\" height=\"6\" fill=\"#ff0000\"/>", "0 0 8 8"), 10, 10);
  std::vector<std::uint8_t> rgba(10u * 10u * 4u);
  moho::UiVecRasterize(pack, pack.Pictures()[0], 10, 10, 0.0f, 0.0f, 1.0f, rgba);
  const auto alpha = [&](int x, int y) {
    return static_cast<int>(rgba[(static_cast<std::size_t>(y) * 10 + x) * 4 + 3]);
  };
  EXPECT_EQ(alpha(4, 4), 255);
  EXPECT_EQ(rgba[(4u * 10u + 4u) * 4u], 255); // red
  EXPECT_EQ(rgba[(4u * 10u + 4u) * 4u + 1u], 0);
  EXPECT_NEAR(alpha(7, 4), 128, 2);
  EXPECT_EQ(alpha(8, 4), 0);
  EXPECT_EQ(alpha(0, 0), 0);
}

TEST(
  UiVecRaster,
  MatchesThePerPixelShadeOnEveryKindOfLayer
)
{
  const std::string defs =
    "<defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\">"
    "<stop offset=\"0\" stop-color=\"#f00\"/><stop offset=\"0.5\" stop-color=\"#0f0\"/>"
    "<stop offset=\"1\" stop-color=\"#00f\" stop-opacity=\"0.5\"/></linearGradient>"
    "<pattern id=\"s\" width=\"40\" height=\"3\" patternUnits=\"userSpaceOnUse\">"
    "<rect x=\"0\" y=\"0\" width=\"40\" height=\"1\" fill=\"#fff\"/></pattern>"
    "<clipPath id=\"c\"><circle cx=\"20\" cy=\"15\" r=\"9\"/></clipPath>"
    "<linearGradient id=\"k8\" x2=\"0\" y2=\"1\"><stop offset=\"0\" stop-color=\"#08090a\"/>"
    "<stop offset=\"0.14\" stop-color=\"#1d2022\"/><stop offset=\"0.3\" stop-color=\"#5d656a\"/>"
    "<stop offset=\"0.38\" stop-color=\"#7f898e\"/><stop offset=\"0.5\" stop-color=\"#3b4145\"/>"
    "<stop offset=\"0.78\" stop-color=\"#15181a\"/><stop offset=\"0.94\" stop-color=\"#26292c\"/>"
    "<stop offset=\"1\" stop-color=\"#050606\"/></linearGradient>"
    "</defs>";
  const std::vector<std::string> bodies = {
    "<path d=\"M3 3Q20 -4 37 3T37 27Q20 34 3 27Z\" fill=\"url(#g)\"/>",
    "<path d=\"M4 4H36V26H4ZM10 8H30V22H10Z\" fill=\"#fff\" fill-rule=\"evenodd\"/>",
    "<path d=\"M5 25L15 5L25 25\" stroke=\"#0ff\" stroke-width=\"3\" fill=\"none\" stroke-linecap=\"round\"/>",
    "<path d=\"M5 25L15 5L25 25\" stroke=\"#0ff\" stroke-width=\"3\" fill=\"none\"/>"
    "<path d=\"M28 6H36V12\" stroke=\"#ff0\" stroke-width=\"4\" fill=\"none\" stroke-linecap=\"square\"/>",
    "<g opacity=\"0.5\"><rect x=\"4\" y=\"4\" width=\"20\" height=\"20\" fill=\"#f00\"/>"
    "<rect x=\"14\" y=\"8\" width=\"20\" height=\"18\" fill=\"#00f\"/></g>",
    "<rect x=\"8\" y=\"6\" width=\"24\" height=\"18\" fill=\"#fff\" filter=\"blur(1.5)\"/>"
    "<path d=\"M4 26H36\" stroke=\"#f0f\" stroke-width=\"2\" filter=\"blur(1.5)\"/>",
    "<rect x=\"0\" y=\"0\" width=\"40\" height=\"30\" fill=\"#0f0\" clip-path=\"url(#c)\"/>",
    "<rect x=\"2\" y=\"2\" width=\"36\" height=\"26\" fill=\"url(#s)\"/>",
    "<rect x=\"2\" y=\"2\" width=\"36\" height=\"26\" fill=\"url(#k8)\"/>",
  };
  constexpr int kW = 54; // 1.3 texture pixels per unit both ways, inside the border
  constexpr int kH = 41;
  for (std::size_t n = 0; n < bodies.size(); ++n) {
    const moho::UiVecPack pack = TexturePack(Svg(defs + bodies[n], "0 0 40 30"), kW, kH);
    ASSERT_EQ(pack.Pictures().size(), 1u);
    const moho::UiVecPicture& picture = pack.Pictures()[0];
    std::vector<std::uint8_t> rgba(kW * kH * 4u);
    moho::UiVecRasterize(pack, picture, kW, kH, 0.0f, 0.0f, 1.0f, rgba);
    int worst = 0;
    int drawn = 0;
    for (int y = 0; y < kH; ++y) {
      for (int x = 0; x < kW; ++x) {
        const moho::UiVecColor c = moho::UiVecShadePixel(pack, picture, x + 0.5f, y + 0.5f, 1.0f);
        const float want[4] = {c.r, c.g, c.b, c.a};
        const std::uint8_t* got = &rgba[(static_cast<std::size_t>(y) * kW + x) * 4u];
        drawn += got[3] != 0 ? 1 : 0;
        for (int k = 0; k < 4; ++k) {
          if (k < 3 && got[3] == 0) {
            continue; // a clear pixel's colour is anything
          }
          const int expected = static_cast<int>(std::clamp(want[k], 0.0f, 1.0f) * 255.0f + 0.5f);
          worst = std::max(worst, std::abs(expected - static_cast<int>(got[k])));
        }
      }
    }
    EXPECT_LE(worst, 1) << "picture " << n;
    EXPECT_GT(drawn, 40) << "picture " << n;
  }
}
