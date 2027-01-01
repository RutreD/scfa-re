// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of the trimmed particles (src/moho/particles/ParticleTrim.h), without a graphics card: that a texture's
// polygon holds whatever a lookup can find of it, and which techniques of an effect may use one.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "ParticleMergeSource.h"
#include "ParticleTrimTexture.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/particles/ParticleMerge.h"
#include "moho/particles/ParticleTrim.h"
#include "moho/render/EffectCoverPatch.h"

namespace
{
  using namespace moho::particletrim;
  using namespace particle_trim;

  using Points = std::vector<std::pair<double, double>>;

  [[nodiscard]] Points CornersOf(
    const Hull& hull
  )
  {
    Points points;
    for (const float corner : hull.corners) {
      const std::pair<double, double> point = UnpackCorner(corner);
      if (points.empty() || point != points.back()) {
        points.push_back(point);
      }
    }
    return points;
  }

  [[nodiscard]] bool Holds(
    const Points& corners,
    const double x,
    const double y
  )
  {
    for (std::size_t index = 0U; index < corners.size(); ++index) {
      const auto& [ax, ay] = corners[index];
      const auto& [bx, by] = corners[(index + 1U) % corners.size()];
      if ((bx - ax) * (y - ay) - (by - ay) * (x - ax) < 0.0) {
        return false;
      }
    }
    return corners.size() > 2U;
  }

  /**
   * The hull is convex, turns one way, lies in the square and has the area it says.
   */
  void CheckPolygon(
    const Hull& hull
  )
  {
    const Points corners = CornersOf(hull);
    ASSERT_GE(corners.size(), 3U);
    double twice = 0.0;
    for (std::size_t index = 0U; index < corners.size(); ++index) {
      const auto& [ax, ay] = corners[index];
      const auto& [bx, by] = corners[(index + 1U) % corners.size()];
      const auto& [cx, cy] = corners[(index + 2U) % corners.size()];
      EXPECT_GT((bx - ax) * (cy - by) - (by - ay) * (cx - bx), 0.0);
      EXPECT_TRUE(ax >= 0.0 && ax <= 1.0 && ay >= 0.0 && ay <= 1.0);
      twice += ax * by - bx * ay;
    }
    EXPECT_NEAR(0.5 * twice, hull.area, 1.0e-6);
  }

  /**
   * What a linear lookup gives: the alpha and the largest colour. `wrapped`: across; down it stops at the edge.
   */
  [[nodiscard]] std::pair<double, double> Lookup(
    const Rgba8Image& level,
    const double u,
    const double v
  )
  {
    const double x = u * level.width - 0.5;
    const double y = v * level.height - 0.5;
    std::pair<double, double> found{0.0, 0.0};
    for (int part = 0; part < 4; ++part) {
      const double column = std::floor(x) + part % 2;
      const double row = std::floor(y) + part / 2;
      const double weight = (1.0 - std::fabs(x - column)) * (1.0 - std::fabs(y - row));
      const auto wide = static_cast<int>(level.width);
      const int atX = ((static_cast<int>(column) % wide) + wide) % wide;
      const int atY = std::clamp(static_cast<int>(row), 0, static_cast<int>(level.height) - 1);
      const std::uint8_t* const texel = &level.rgba[(static_cast<std::size_t>(atY) * level.width + atX) * 4U];
      found.first += weight * texel[3];
      found.second += weight * std::max({texel[0], texel[1], texel[2]});
    }
    return found;
  }

  [[nodiscard]] double WhatShows(
    const std::pair<double, double>& texel,
    const Shown shown
  )
  {
    switch (shown) {
    case Shown::Alpha:
      return texel.first;
    case Shown::Colour:
      return texel.second;
    case Shown::Both:
      return texel.first * texel.second;
    default:
      return texel.first + texel.second;
    }
  }

  /**
   * Looks the texture up all over the square, in every frame and level a hull stands for: outside there is nothing.
   */
  void CheckNothingIsLost(
    const std::vector<Rgba8Image>& levels,
    const Shape& shape,
    const Shown shown,
    const Frames frames
  )
  {
    constexpr int kAcross = 97;
    for (std::size_t which = 0U; which < shape.hulls.size(); ++which) {
      if (!shape.hulls[which].Trims() || shape.hulls[which].area == 0.0F) {
        continue;
      }
      SCOPED_TRACE("hull " + std::to_string(which));
      CheckPolygon(shape.hulls[which]);
      const Points corners = CornersOf(shape.hulls[which]);
      std::size_t lost = 0U;
      for (int place = 0; place < kAcross * kAcross; ++place) {
        const double x = (place % kAcross) / static_cast<double>(kAcross - 1);
        const double y = (place / kAcross) / static_cast<double>(kAcross - 1);
        if (Holds(corners, x, y)) {
          continue;
        }
        for (int cell = 0; cell < frames.across * frames.down; ++cell) {
          const double u = (x + cell % frames.across) / frames.across;
          const double v = (y + cell / frames.across) / frames.down;
          for (std::size_t level = 0U; level <= kHullLevels[which] && level < levels.size(); ++level) {
            lost += WhatShows(Lookup(levels[level], u, v), shown) > 0.0 ? 1U : 0U;
          }
        }
      }
      EXPECT_EQ(lost, 0U);
    }
  }

  [[nodiscard]] Shape ShapeOf(
    const std::vector<Rgba8Image>& levels,
    const Shown shown,
    const Frames frames = {}
  )
  {
    return FindShape(DdsOf(levels), shown, frames);
  }

  /**
   * The effect as the engine builds it, with everything it adds or with the polygons only.
   */
  [[nodiscard]] std::map<std::string, Technique> TechniquesOf(
    std::string source,
    const bool everything,
    const bool expected = true
  )
  {
    if (everything) {
      EXPECT_TRUE(moho::PatchParticleEffect(source).patched);
      EXPECT_TRUE(moho::AddParticleVertices(source) > 0);
      EXPECT_TRUE(moho::effectcover::PatchParticleCover(source).patched);
    }
    const std::string before = source;
    std::vector<Technique> found;
    EXPECT_EQ(AddParticleTrim(source, 1U, found), expected);
    EXPECT_EQ(source == before, !expected);
    std::map<std::string, Technique> byName;
    for (const Technique& technique : found) {
      EXPECT_TRUE(byName.emplace(technique.name, technique).second);
    }
    return byName;
  }

  void Change(
    std::string& source,
    const std::string& from,
    const std::string& to
  )
  {
    const std::size_t at = source.find(from);
    ASSERT_NE(at, std::string::npos) << from;
    source.replace(at, from.size(), to);
  }

  /**
   * What each blend shows, whatever else is added to the effect.
   */
  void CheckBlends(
    const std::string& original
  )
  {
    for (const bool everything : {false, true}) {
      SCOPED_TRACE(everything);
      const std::map<std::string, Technique> found = TechniquesOf(original, everything);
      const std::map<std::string, Shown> blends{
        {"_ALPHABLEND", Shown::Alpha},
        {"_MODULATEINVERSE", Shown::Colour},
        {"_MODULATE2XINVERSE", Shown::Colour},
        {"_ADD", Shown::Both},
        {"_PREMODALPHA", Shown::Either},
      };
      std::size_t expected = 0U;
      for (const std::string tag : {"TRamp", "TRampAnimate", "TRampFlat", "TRampAlign", "TRampAnimateAlignToBone"}) {
        for (const auto& [blend, shown] : blends) {
          std::vector<std::string> names{tag + blend};
          if (everything && (blend == "_ADD" || blend == "_MODULATE2XINVERSE")) {
            names.push_back(names[0] + "_HDR");
          }
          for (const std::string& name : names) {
            SCOPED_TRACE(name);
            ASSERT_TRUE(found.contains(name));
            EXPECT_EQ(found.at(name).shown, shown);
            EXPECT_EQ(found.at(name).animated, tag.contains("Animate"));
            ++expected;
          }
        }
      }
      EXPECT_GE(found.size(), expected);
      for (const auto& [name, technique] : found) {
        EXPECT_FALSE(name.contains("_LR") || name.contains("_XV") || name.contains("REFRACT")) << name;
        EXPECT_TRUE(name.starts_with("TRamp")) << name;
      }
    }
  }
} // namespace

TEST(
  ParticleTrim,
  EveryTexelThatShowsIsInside
)
{
  std::mt19937 random(5U);
  const auto below = [&random](const std::uint32_t limit) {
    return static_cast<std::uint32_t>(random() % limit);
  };
  std::size_t trimmed = 0U;
  for (int round = 0; round < 160; ++round) {
    SCOPED_TRACE("texture " + std::to_string(round));
    const std::uint32_t width = 1U << (3U + below(5U));
    const std::uint32_t height = 1U << (3U + below(5U));
    Rgba8Image image = Image(width, height);
    // Spots in some part of it, with an alpha or a colour that may be missing.
    const std::uint32_t left = below(width);
    const std::uint32_t top = below(height);
    for (std::uint32_t spot = 0U; spot < 1U + below(30U); ++spot) {
      const int colour = below(3U) == 0U ? 0 : 1 + static_cast<int>(below(255U));
      const int alpha = below(3U) == 0U ? 0 : 1 + static_cast<int>(below(255U));
      Set(
        image, (left + below(width / 3U + 1U)) % width, (top + below(height / 3U + 1U)) % height, {0, colour, 0, alpha}
      );
    }
    const std::vector<Rgba8Image> levels = Levels(std::move(image));
    const Frames frames{static_cast<std::uint16_t>(1U + below(4U)), static_cast<std::uint16_t>(1U + below(4U))};
    for (const Shown shown : {Shown::Alpha, Shown::Colour, Shown::Both, Shown::Either}) {
      SCOPED_TRACE("shows " + std::to_string(static_cast<int>(shown)));
      const Shape shape = ShapeOf(levels, shown, frames);
      EXPECT_LE(shape.hulls[0].area, shape.hulls[1].area);
      CheckNothingIsLost(levels, shape, shown, frames);
      trimmed += shape.Trims() ? 1U : 0U;
    }
  }
  EXPECT_GT(trimmed, 300U) << "of 640";
}

TEST(
  ParticleTrim,
  ATexelInTheCornerPullsTheHullThere
)
{
  Rgba8Image image = Image(64U, 64U);
  Set(image, 32U, 32U, {255, 255, 255, 255});
  const Shape middle = ShapeOf(Levels(image), Shown::Alpha);
  ASSERT_TRUE(middle.Trims());
  EXPECT_LT(middle.hulls[0].area, 0.01F);
  EXPECT_FALSE(Holds(CornersOf(middle.hulls[0]), 63.5 / 64.0, 63.5 / 64.0));

  // One texel off the corner, as one in it shows in the other three as well where the lookup wraps.
  Set(image, 62U, 62U, {0, 0, 0, 1});
  const std::vector<Rgba8Image> levels = Levels(image);
  const Shape corner = ShapeOf(levels, Shown::Alpha);
  ASSERT_TRUE(corner.hulls[0].Trims());
  EXPECT_TRUE(Holds(CornersOf(corner.hulls[0]), 63.4 / 64.0, 63.4 / 64.0)) << "the faintest of texels counts";
  CheckNothingIsLost(levels, corner, Shown::Alpha, {});
  EXPECT_TRUE(Holds(CornersOf(ShapeOf(levels, Shown::Both).hulls[0]), 0.5, 0.5));
  EXPECT_FALSE(Holds(CornersOf(ShapeOf(levels, Shown::Both).hulls[0]), 1.0, 1.0)) << "it has no colour to add";

  Set(image, 63U, 63U, {0, 0, 0, 1});
  EXPECT_FALSE(ShapeOf(Levels(image), Shown::Alpha).Trims()) << "it shows in all four corners";
}

TEST(
  ParticleTrim,
  AnEmptyTextureDrawsNothingAndAFullOneTheSquare
)
{
  Rgba8Image image = Image(32U, 32U);
  const Shape empty = ShapeOf(Levels(image), Shown::Either);
  EXPECT_TRUE(empty.Trims());
  EXPECT_EQ(empty.hulls[0].area, 0.0F);
  EXPECT_EQ(CornersOf(empty.hulls[0]).size(), 1U);

  std::fill(image.rgba.begin(), image.rgba.end(), std::uint8_t{255U});
  EXPECT_FALSE(ShapeOf(Levels(image), Shown::Both).Trims());

  float floats[4U * kVectors];
  const Shape square;
  WriteShape(&square, floats);
  EXPECT_GT(floats[16], 1.0e8F) << "no size is enough for a polygon that isn't there";
  EXPECT_GT(floats[17], 1.0e8F);
  WriteShape(nullptr, floats);
  EXPECT_GT(floats[16], 1.0e8F);
  WriteShape(&empty, floats);
  EXPECT_EQ(floats[16], 1.25F * 32.0F);
  EXPECT_EQ(floats[17], 1.25F * 8.0F);
}

TEST(
  ParticleTrim,
  WhatIsNotKnownKeepsTheSquare
)
{
  Rgba8Image image = Image(64U, 64U);
  Set(image, 30U, 30U, {255, 255, 255, 255});
  const std::vector<Rgba8Image> levels = Levels(image);
  EXPECT_TRUE(ShapeOf(levels, Shown::Alpha).Trims());
  EXPECT_FALSE(ShapeOf(levels, Shown::Unknown).Trims());
  EXPECT_FALSE(ShapeOf(levels, Shown::Alpha, {0U, 1U}).Trims());
  EXPECT_FALSE(ShapeOf(levels, Shown::Alpha, {1U, kMostFrames + 1U}).Trims());
  std::vector<std::uint8_t> file = DdsOf(levels);
  file.resize(200U);
  EXPECT_FALSE(FindShape(file, Shown::Alpha, {}).Trims()) << "a file that is cut off";
  EXPECT_FALSE(FindShape({}, Shown::Alpha, {}).Trims());
}

TEST(
  ParticleTrim,
  TheFramesOfAStripShareOneHull
)
{
  // Four frames beside each other, a dot that wanders from the left to the right.
  Rgba8Image image = Image(256U, 64U);
  for (std::uint32_t frame = 0U; frame < 4U; ++frame) {
    for (std::uint32_t part = 0U; part < 16U; ++part) {
      Set(image, 64U * frame + 8U + 12U * frame + part % 4U, 30U + part / 4U, {255, 255, 255, 255});
    }
  }
  const std::vector<Rgba8Image> levels = Levels(image);
  const Shape shape = ShapeOf(levels, Shown::Alpha, {4U, 1U});
  ASSERT_TRUE(shape.Trims());
  EXPECT_TRUE(Holds(CornersOf(shape.hulls[0]), 10.0 / 64.0, 0.5));
  EXPECT_TRUE(Holds(CornersOf(shape.hulls[0]), 46.0 / 64.0, 0.5));
  EXPECT_LT(shape.hulls[0].area, 0.15F);
  CheckNothingIsLost(levels, shape, Shown::Alpha, {4U, 1U});

  // The lookup wraps across: what shows at the right edge counts at the left one as well.
  image = Image(64U, 64U);
  Set(image, 63U, 20U, {255, 255, 255, 255});
  EXPECT_TRUE(Holds(CornersOf(ShapeOf(Levels(image), Shown::Alpha).hulls[0]), 0.0, 20.5 / 64.0));
}

TEST(
  ParticleTrim,
  LevelsTheCardLacksWidenTheHull
)
{
  Rgba8Image image = Image(128U, 128U);
  Set(image, 64U, 64U, {255, 255, 255, 255});
  const std::vector<std::uint8_t> file = DdsOf(Levels(image));
  const Shape all = FindShape(file, Shown::Alpha, {});
  const Shape without = FindShape(file, Shown::Alpha, {}, 3U);
  ASSERT_TRUE(without.Trims());
  EXPECT_GT(without.hulls[0].area, all.hulls[1].area);

  // A file with its largest level only: the others are made up, no smaller than any loader's.
  const Shape alone = FindShape(DdsOf({image}), Shown::Alpha, {});
  EXPECT_EQ(alone.hulls[0].area, all.hulls[0].area);
  EXPECT_GE(alone.hulls[1].area, all.hulls[1].area);
}

TEST(
  ParticleTrim,
  AFaintTexelOfACompressedBlockCounts
)
{
  // One DXT5 block with the alpha ends 1 and 0: the first texel lies a step from the 1, below what 255 steps can say,
  // and the others are the 0.
  std::vector<std::uint8_t> file(128U + 16U, 0U);
  const auto put = [&file](const std::size_t at, const std::uint32_t value) {
    for (std::size_t byte = 0U; byte < 4U; ++byte) {
      file[at + byte] = static_cast<std::uint8_t>(value >> (8U * byte));
    }
  };
  put(0U, 0x20534444U);
  put(4U, 124U);
  put(12U, 4U);
  put(16U, 4U);
  put(28U, 1U);
  put(80U, 4U);
  put(84U, 0x35545844U);
  file[128U] = 1U;                                   // the ends
  constexpr std::uint64_t kPlaces = 0x24924924924AU; // three bits a texel, 2 and then 1
  for (std::size_t byte = 0U; byte < 6U; ++byte) {
    file[130U + byte] = static_cast<std::uint8_t>(kPlaces >> (8U * byte));
  }
  Rgba8Image image;
  ASSERT_TRUE(moho::lights::DecodeDds(file.data(), file.size(), 4U, image));
  EXPECT_EQ(image.rgba[3], 0U);
  ASSERT_TRUE(moho::lights::DecodeDds(file.data(), file.size(), 4U, image, moho::lights::Rounding::Up));
  EXPECT_EQ(image.rgba[3], 1U);
  EXPECT_EQ(image.rgba[7], 0U);
}

TEST(
  ParticleTrim,
  WhatEachBlendShows
)
{
  CheckBlends(particle_merge::Source());
}

TEST(
  ParticleTrim,
  WhatEachBlendOfTheGameShows
)
{
  const std::string original = stock_effects::Read("particle.fx");
  if (original.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  CheckBlends(original);
}

TEST(
  ParticleTrim,
  AnEffectOfAModKeepsTheSquare
)
{
  const std::string source = particle_merge::Source();
  // The texture moves over the particle, in one of the shaders.
  std::string scrolls = source;
  Change(scrolls, "Out.mTex0 = (Corner.xy + 1) * 0.5;", "Out.mTex0 = (Corner.xy + 1) * 0.5 + time;");
  EXPECT_TRUE(TechniquesOf(scrolls, false, false).empty());
  scrolls = source;
  Change(scrolls, "Out.mTex0.x += framesize * frame;", "Out.mTex0.x += framesize * frame; Out.mTex0.x += time;");
  EXPECT_TRUE(TechniquesOf(scrolls, false, false).empty());
  // The particle isn't turned as the game does it.
  std::string turns = source;
  Change(turns, "Corner.x * rotcos - Corner.y * rotsin", "Corner.x * rotcos + Corner.y * rotsin");
  EXPECT_TRUE(TechniquesOf(turns, false, false).empty());
  // The pixel shader adds something of its own: no technique with it.
  std::string shines = source;
  Change(
    shines,
    "tex2D(ParticleSampler1,inData.mTex1);\n\treturn o;",
    "tex2D(ParticleSampler1,inData.mTex1) + 0.1;\n\treturn o;"
  );
  EXPECT_TRUE(TechniquesOf(shines, false, false).empty());
  // A blend state that nobody knows: this one only.
  std::string blends = source;
  Change(blends, "AlphaBlend_SrcAlpha_One )", "AlphaBlend_One_One_Write_RGB )");
  const std::map<std::string, Technique> others = TechniquesOf(blends, false);
  EXPECT_FALSE(others.contains("TRamp_ADD"));
  EXPECT_TRUE(others.contains("TRampAnimate_ADD"));
}

TEST(
  ParticleTrim,
  TheMergedTechniquesStayTheSame
)
{
  for (const bool trims : {false, true}) {
    std::string source = particle_merge::Source();
    std::vector<Technique> trimmed;
    if (trims) {
      ASSERT_TRUE(AddParticleTrim(source, moho::particlemerge::kMaxRuns, trimmed));
      EXPECT_FALSE(AddParticleTrim(source, moho::particlemerge::kMaxRuns, trimmed)) << "it is there already";
    }
    moho::particlemerge::Techniques merged;
    ASSERT_TRUE(moho::particlemerge::AddMergedParticleTechniques(source, merged));
    EXPECT_EQ(merged.variants.size(), 25U);
    EXPECT_EQ(source.contains("scfaTrimRun = run;"), trims);
    EXPECT_FALSE(merged.coarse);
  }
}

/**
 * ren_ParticleCoarse
 */
namespace
{
  /**
   * A picture that rises and falls across `period` texels, from alpha 0 to `peak`.
   */
  [[nodiscard]] Rgba8Image Waves(
    const std::uint32_t side,
    const double period,
    const int peak
  )
  {
    Rgba8Image image = Image(side, side);
    for (std::uint32_t y = 0U; y < side; ++y) {
      for (std::uint32_t x = 0U; x < side; ++x) {
        const double wave = 0.5 - 0.5 * std::cos((x + 0.5) * 6.283185307179586 / period);
        const int value = static_cast<int>(std::lround(peak * wave));
        Set(image, x, y, {255, 255, 255, value});
      }
    }
    return image;
  }

  /**
   * The two sizes in one of the last floats of a shape.
   */
  [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> SizesIn(
    const float packed
  )
  {
    const auto both = static_cast<std::uint32_t>(std::fabs(packed));
    return {both & 4095U, both >> 12U};
  }
} // namespace

TEST(
  ParticleTrim,
  SofterPicturesAreShadedInBlocksFromSmallerSizesOn
)
{
  constexpr float kSteps255 = 6.0F;
  std::uint32_t last = 0U;
  for (const double period : {128.0, 32.0, 8.0}) { // glows, then smoke, then sparks
    const Softness softness = FindSoftness(Waves(128U, period, 255), Shown::Alpha);
    ASSERT_GE(softness.levels, 5U);
    const std::uint32_t least = LeastSoftPixels(softness, 128.0F, kSteps255);
    EXPECT_GT(least, last) << period;
    last = least;
  }
  // Between two texels of a block such a wave climbs 0.27 of its height, and their mean is half of that from both.
  const Softness sharp = FindSoftness(Waves(128U, 8.0, 255), Shown::Alpha);
  EXPECT_GT(sharp.steps[0], 32.0F);
  EXPECT_LT(sharp.steps[0], 37.0F);
  EXPECT_EQ(
    LeastSoftPixels(sharp, 128.0F, kSteps255), static_cast<std::uint32_t>(std::ceil(128.0F * sharp.steps[0] / 6))
  );

  // The same picture at a tenth of the strength changes by a tenth, and one colour all over by nothing.
  const Softness faint = FindSoftness(Waves(128U, 8.0, 25), Shown::Alpha);
  EXPECT_LT(faint.steps[0], 0.15F * sharp.steps[0]);
  Rgba8Image plain = Image(32U, 32U);
  std::fill(plain.rgba.begin(), plain.rgba.end(), std::uint8_t{200});
  EXPECT_EQ(LeastSoftPixels(FindSoftness(plain, Shown::Either), 32.0F, kSteps255), 16U);
}

TEST(
  ParticleTrim,
  OnlyWhatTheBlendTakesCountsForSoftness
)
{
  // Noise in the colour under an even alpha, and under none.
  std::mt19937 random(5U);
  Rgba8Image image = Image(64U, 64U);
  for (std::uint32_t texel = 0U; texel < 64U * 64U; ++texel) {
    const int value = static_cast<int>(random() % 256U);
    Set(image, texel % 64U, texel / 64U, {value, value, value, 128});
  }
  const float all = FindSoftness(image, Shown::Colour).steps[0];
  EXPECT_GT(all, 60.0F);
  EXPECT_NEAR(FindSoftness(image, Shown::Both).steps[0], all * 128.0F / 255.0F, 1.0F);
  for (std::size_t texel = 0U; texel < 64U * 64U; ++texel) {
    image.rgba[4U * texel + 3U] = 0U;
  }
  EXPECT_EQ(FindSoftness(image, Shown::Both).steps[0], 0.0F) << "the blend shows none of it";
  EXPECT_GT(FindSoftness(image, Shown::Either).steps[0], 60.0F) << "this one adds the colour as it is";
  EXPECT_EQ(FindSoftness(image, Shown::Unknown), Softness{});
}

TEST(
  ParticleTrim,
  AnUnmeasuredPictureKeepsEveryPixel
)
{
  EXPECT_EQ(LeastSoftPixels(Softness{}, 64.0F, 1000.0F), kNeverSoft);
  EXPECT_EQ(LeastSoftPixels(FindSoftness(Image(2U, 64U), Shown::Alpha), 64.0F, 6.0F), kNeverSoft) << "too small";
  const Softness softness = FindSoftness(Waves(64U, 4.0, 255), Shown::Alpha);
  EXPECT_EQ(LeastSoftPixels(softness, 64.0F, 0.0F), kNeverSoft);
  EXPECT_EQ(LeastSoftPixels(softness, 64.0F, 0.01F), kNeverSoft) << "no screen is that large";
  EXPECT_EQ(LeastSoftPixels(softness, 64.0F, 1000.0F), 16U);
}

TEST(
  ParticleTrim,
  AShapeSaysFromWhichSizesOnItIsShadedInBlocks
)
{
  const std::vector<std::uint8_t> file = DdsOf(Levels(Waves(64U, 16.0, 255)));
  constexpr std::size_t kFloats = std::size_t{4U} * kVectors;
  for (const Shown shown : {Shown::Alpha, Shown::Both, Shown::Either, Shown::Colour}) {
    SCOPED_TRACE(static_cast<int>(shown));
    const Shape shape = FindShape(file, shown, {});
    EXPECT_EQ(shape.shown, shown);
    std::array<float, kFloats> off{};
    std::array<float, kFloats> on{};
    WriteShape(&shape, off.data());
    WriteShape(&shape, on.data(), 6.0F);
    EXPECT_EQ(off[kFloats - 2U], 0.0F);
    EXPECT_EQ(off[kFloats - 1U], 0.0F);
    EXPECT_TRUE(std::equal(off.begin(), off.end() - 2, on.begin())) << "the polygons stay as they are";
    EXPECT_EQ(on[kFloats - 2U] < 0.0F, shown == Shown::Alpha || shown == Shown::Both);
    EXPECT_EQ(on[kFloats - 1U] < 0.0F, shown == Shown::Both);
    const auto [full, half] = SizesIn(on[kFloats - 2U]);
    const auto [quarter, eighth] = SizesIn(on[kFloats - 1U]);
    EXPECT_EQ(full, LeastSoftPixels(shape.softness, 64.0F, 6.0F));
    EXPECT_EQ(half, LeastSoftPixels(shape.softness, 64.0F, 12.0F));
    EXPECT_EQ(quarter, LeastSoftPixels(shape.softness, 64.0F, 24.0F));
    EXPECT_EQ(eighth, LeastSoftPixels(shape.softness, 64.0F, 48.0F));
    EXPECT_TRUE(full >= half && half >= quarter && quarter >= eighth && eighth >= 16U);
  }
  std::array<float, kFloats> none{};
  WriteShape(nullptr, none.data(), 6.0F);
  EXPECT_EQ(none[kFloats - 2U], 0.0F) << "a texture that isn't known yet";
  const Shape unread = FindShape({}, Shown::Both, {});
  WriteShape(&unread, none.data(), 6.0F);
  EXPECT_EQ(SizesIn(none[kFloats - 1U]).second, kNeverSoft);
}

TEST(
  ParticleTrim,
  OnlyTheMergedShaderGivesRatesAndOnlyWhenAsked
)
{
  for (const bool trims : {false, true}) {
    std::string source = particle_merge::Source();
    std::vector<Technique> trimmed;
    if (trims) {
      ASSERT_TRUE(AddParticleTrim(source, moho::particlemerge::kMaxRuns, trimmed));
    }
    std::string plain = source;
    moho::particlemerge::Techniques merged;
    ASSERT_TRUE(moho::particlemerge::AddMergedParticleTechniques(plain, merged));
    EXPECT_FALSE(plain.contains("SV_ShadingRate"));
    ASSERT_TRUE(moho::particlemerge::AddMergedParticleTechniques(source, merged, true));
    EXPECT_EQ(merged.coarse, trims) << "the sizes are in the table of the polygons";
    EXPECT_EQ(source == plain, !trims);
    EXPECT_EQ(source.contains("out uint outRate : SV_ShadingRate"), trims);
    EXPECT_FALSE(source.contains('@'));
  }
}
