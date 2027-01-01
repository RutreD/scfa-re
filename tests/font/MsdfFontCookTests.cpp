// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the MSDF font cook (issue #306).
//
//   scfa_msdf_cook_tests [font file] [--dump <folder>]
//
// Without a font file it uses system Arial, or the bundled Exo 2 if Arial is absent. --dump writes each atlas's
// RGBA bytes and a glyph list, for looking at the result outside the engine.

#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "moho/render/font/InterfaceLineBox.h"
#include "moho/render/font/LetterPlaces.h"
#include "moho/render/font/MsdfFontCheck.h"
#include "moho/render/font/MsdfGlyphGeometry.h"
#include "platform/PlatformDefines.h"

namespace
{
  std::vector<char> ReadFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  const moho::SMsdfGlyph* FindGlyph(
    const moho::SMsdfFontAtlas& atlas,
    const std::uint32_t codepoint
  )
  {
    const auto it = std::lower_bound(
      atlas.mGlyphs.begin(), atlas.mGlyphs.end(), codepoint, [](const moho::SMsdfGlyph& glyph, const std::uint32_t c) {
      return glyph.mCodepoint < c;
    }
    );
    return it != atlas.mGlyphs.end() && it->mCodepoint == codepoint ? &*it : nullptr;
  }

  struct GlyphCoverage
  {
    int mFirstRow;
    std::vector<float> mPeaks;
    double mSum = 0.0;
  };

  GlyphCoverage RasterizeGlyph(
    const moho::SMsdfFontAtlas& atlas,
    const moho::SMsdfGlyph& glyph,
    const float em,
    const moho::SMsdfGlyphRows& rows,
    const float penX,
    const float baseline
  )
  {
    const auto firstPixel = [](const float edge) {
      return static_cast<int>(std::ceil(edge - 0.5f));
    };
    const int left = firstPixel(penX + glyph.mPlaneLeft * em);
    const int right = firstPixel(penX + glyph.mPlaneRight * em);
    const int top = firstPixel(rows.mEdges[0].ScreenY(baseline, 1.0f));
    const int bottom = firstPixel(rows.mEdges[rows.mCount - 1].ScreenY(baseline, 1.0f));
    const float range = atlas.mDistanceRange * em / atlas.mEmPixels;
    const auto texel = [&](const int x, const int y, const std::size_t channel) {
      const auto column = static_cast<std::size_t>(std::clamp(x, 0, atlas.mWidth - 1));
      const auto row = static_cast<std::size_t>(std::clamp(y, 0, atlas.mHeight - 1));
      return static_cast<float>(atlas.mPixels[(row * static_cast<std::size_t>(atlas.mWidth) + column) * 4u + channel]);
    };

    GlyphCoverage coverage{top, std::vector<float>(static_cast<std::size_t>(bottom - top))};
    for (std::size_t band = 1; band < rows.mCount; ++band) {
      const auto& upper = rows.mEdges[band - 1];
      const auto& lower = rows.mEdges[band];
      const float bandTop = upper.ScreenY(baseline, 1.0f);
      const float bandBottom = lower.ScreenY(baseline, 1.0f);
      for (int y = firstPixel(bandTop); y < firstPixel(bandBottom); ++y) {
        const float t = (static_cast<float>(y) + 0.5f - bandTop) / (bandBottom - bandTop);
        const float v = std::lerp(upper.mAtlasY, lower.mAtlasY, t) - 0.5f;
        const int iy = static_cast<int>(std::floor(v));
        for (int x = left; x < right; ++x) {
          const float u =
            glyph.mAtlasLeft - 0.5f + ((static_cast<float>(x) + 0.5f - penX) / em - glyph.mPlaneLeft) * atlas.mEmPixels;
          const int ix = static_cast<int>(std::floor(u));
          float rgb[3];
          for (std::size_t c = 0; c < 3u; ++c) {
            const float upperSample = std::lerp(texel(ix, iy, c), texel(ix + 1, iy, c), u - static_cast<float>(ix));
            const float lowerSample =
              std::lerp(texel(ix, iy + 1, c), texel(ix + 1, iy + 1, c), u - static_cast<float>(ix));
            rgb[c] = std::lerp(upperSample, lowerSample, v - static_cast<float>(iy));
          }
          const float median = std::max(std::min(rgb[0], rgb[1]), std::min(std::max(rgb[0], rgb[1]), rgb[2]));
          const float alpha = std::clamp(range * (median / 255.0f - 0.5f) + 0.5f, 0.0f, 1.0f);
          // The peak measures the apex of an o, where even a strong row naturally has few covered pixels.
          auto& peak = coverage.mPeaks[static_cast<std::size_t>(y - top)];
          peak = std::max(peak, alpha);
          coverage.mSum += alpha;
        }
      }
    }
    return coverage;
  }

  /**
   * The median of the three distance channels, in 0..255: above 127 is inside the glyph.
   */
  int MedianAt(
    const moho::SMsdfFontAtlas& atlas,
    const float x,
    const float y
  )
  {
    const auto column = static_cast<std::size_t>(x);
    const auto row = static_cast<std::size_t>(y);
    const std::uint8_t* const texel =
      atlas.mPixels.data() + (row * static_cast<std::size_t>(atlas.mWidth) + column) * 4u;
    const int r = texel[0];
    const int g = texel[1];
    const int b = texel[2];
    return (std::max)((std::min)(r, g), (std::min)((std::max)(r, g), b));
  }

  void CheckGlyphShapes(
    const moho::SMsdfFontAtlas& atlas
  )
  {
    const moho::SMsdfGlyph* const letterI = FindGlyph(atlas, 'I');
    EXPECT_TRUE(letterI != nullptr) << "the atlas has I";
    if (letterI != nullptr) {
      // The middle of an I is ink; the corners of its box are past the outline.
      const float middleX = 0.5f * (letterI->mAtlasLeft + letterI->mAtlasRight);
      const float middleY = 0.5f * (letterI->mAtlasTop + letterI->mAtlasBottom);
      EXPECT_TRUE(MedianAt(atlas, middleX, middleY) > 127) << "the middle of I is inside";
      EXPECT_TRUE(MedianAt(atlas, letterI->mAtlasLeft, letterI->mAtlasTop) < 127)
        << "the top-left of I's box is outside";
      EXPECT_TRUE(MedianAt(atlas, letterI->mAtlasRight, letterI->mAtlasBottom) < 127)
        << "the bottom-right of I's box is outside";
    }
    const moho::SMsdfGlyph* const space = FindGlyph(atlas, ' ');
    EXPECT_TRUE(space != nullptr && space->mAdvance > 0.0f && space->mAtlasRight == 0.0f)
      << "a space advances and has no box";
    const moho::SMsdfGlyph* const letterO = FindGlyph(atlas, 'O');
    EXPECT_TRUE(letterO != nullptr) << "the atlas has O";
    if (letterO != nullptr) {
      // The hole of an O is outside, so the winding is right.
      const float middleX = 0.5f * (letterO->mAtlasLeft + letterO->mAtlasRight);
      const float middleY = 0.5f * (letterO->mAtlasTop + letterO->mAtlasBottom);
      EXPECT_TRUE(MedianAt(atlas, middleX, middleY) < 127) << "the hole of O is outside";
    }
    // A blend of two boxes' texels can have a median near the outline, so empty texels keep them apart.
    for (const moho::SMsdfGlyph& glyph : atlas.mGlyphs) {
      if (glyph.mAtlasRight <= glyph.mAtlasLeft) {
        continue;
      }
      const int left = static_cast<int>(glyph.mAtlasLeft);
      const int top = static_cast<int>(glyph.mAtlasTop);
      const int bottom = static_cast<int>(glyph.mAtlasBottom);
      for (int row = top; left > 0 && row <= bottom; ++row) {
        const std::uint8_t* const texel = atlas.mPixels.data() +
          (static_cast<std::size_t>(row) * static_cast<std::size_t>(atlas.mWidth) +
           static_cast<std::size_t>(left - 1)) *
            4u;
        EXPECT_TRUE(texel[0] == 0u && texel[1] == 0u && texel[2] == 0u) << "the texels left of a box are empty";
      }
    }
    for (const moho::SMsdfGlyph& glyph : atlas.mGlyphs) {
      EXPECT_TRUE(
        glyph.mAtlasLeft >= 0.0f && glyph.mAtlasRight <= static_cast<float>(atlas.mWidth) && glyph.mAtlasTop >= 0.0f &&
        glyph.mAtlasBottom <= static_cast<float>(atlas.mHeight)
      ) << "every glyph is inside the atlas";
    }
  }

  void CheckCache(
    const moho::SMsdfFontAtlas& atlas,
    const moho::SMsdfCookOptions& options
  )
  {
    const std::vector<std::uint8_t> saved = moho::MSDF_SaveAtlas(atlas);
    ASSERT_FALSE(saved.empty()) << "an atlas saves";

    moho::SMsdfFontAtlas loaded;
    ASSERT_TRUE(moho::MSDF_LoadCookedAtlas(saved.data(), saved.size(), options, loaded));
    EXPECT_EQ(loaded.mPixels, atlas.mPixels) << "pixels survive the cache";
    EXPECT_EQ(loaded.mGlyphs.size(), atlas.mGlyphs.size()) << "glyphs survive the cache";
    EXPECT_EQ(loaded.mMissing, atlas.mMissing) << "the missing count survives the cache";

    moho::SMsdfFontAtlas refused;
    EXPECT_FALSE(moho::MSDF_LoadAtlas(nullptr, 0u, refused)) << "nothing is refused";
    EXPECT_FALSE(moho::MSDF_LoadAtlas(saved.data(), saved.size() / 2u, refused)) << "a cut-short file is refused";
    std::vector<std::uint8_t> damaged = saved;
    damaged[0] ^= 0xFFu;
    EXPECT_FALSE(moho::MSDF_LoadAtlas(damaged.data(), damaged.size(), refused)) << "a wrong magic is refused";
    for (const auto offset : {saved.size() / 4u, saved.size() / 2u, saved.size() * 3u / 4u, saved.size() - 1u}) {
      damaged = saved;
      damaged[offset] ^= 1u;
      EXPECT_FALSE(moho::MSDF_LoadAtlas(damaged.data(), damaged.size(), refused)) << "bit flipped at byte " << offset;
    }
    std::println("cache: {} bytes packed from {}", saved.size(), atlas.mPixels.size());
  }

  void CheckBadFiles(
    const std::vector<char>& font
  )
  {
    moho::SMsdfCookOptions options;
    options.mCodepoints = moho::MSDF_DefaultCodepoints();
    moho::SMsdfFontAtlas atlas;

    const char notAFont[] = "MZ this is a program, not a font";
    EXPECT_FALSE(moho::MSDF_CookFont(notAFont, sizeof(notAFont), options, atlas))
      << "a file that isn't a font is refused";
    EXPECT_TRUE(moho::MSDF_ReadFontNames(notAFont, sizeof(notAFont)).empty())
      << "a file that isn't a font has no names";
    EXPECT_FALSE(moho::MSDF_CookFont(nullptr, 0u, options, atlas)) << "no bytes are refused";

    // Cut short at several points: refused or cooked, but never a crash.
    for (const std::size_t divisor : {2u, 3u, 7u, 50u, 1000u}) {
      (void)moho::MSDF_CookFont(font.data(), font.size() / divisor, options, atlas);
    }
    std::println("cut-short files: no crash");

    moho::SMsdfCookOptions small = options;
    small.mMaxAtlasHeight = 256;
    EXPECT_FALSE(moho::MSDF_CookFont(font.data(), font.size(), small, atlas)) << "glyphs that don't fit are refused";
  }

  void Dump(
    const moho::SMsdfFontAtlas& atlas,
    const std::string& folder
  )
  {
    std::ofstream pixels(folder + "/atlas.rgba", std::ios::binary);
    pixels.write(
      reinterpret_cast<const char*>(atlas.mPixels.data()), static_cast<std::streamsize>(atlas.mPixels.size())
    );
    std::ofstream list(folder + "/atlas.txt");
    list << atlas.mWidth << ' ' << atlas.mHeight << ' ' << atlas.mEmPixels << ' ' << atlas.mDistanceRange << '\n';
    for (const moho::SMsdfGlyph& g : atlas.mGlyphs) {
      list << g.mCodepoint << ' ' << g.mAdvance << ' ' << g.mPlaneLeft << ' ' << g.mPlaneBottom << ' ' << g.mPlaneRight
           << ' ' << g.mPlaneTop << ' ' << g.mAtlasLeft << ' ' << g.mAtlasBottom << ' ' << g.mAtlasRight << ' '
           << g.mAtlasTop << '\n';
    }
  }
} // namespace

namespace
{
#if SCFA_PLATFORM_MACOS // macOS keeps its fonts in /System/Library/Fonts
  constexpr auto kSystemArial = "/System/Library/Fonts/Supplemental/Arial.ttf";
#elif SCFA_PLATFORM_WINDOWS
  constexpr auto kSystemArial = "C:/Windows/Fonts/arial.ttf";
#else
  constexpr auto kSystemArial = "";
#endif
  std::string gFontPath;
  std::string gDumpFolder;
} // namespace

TEST(
  MsdfFontCook,
  HeightMap
)
{
  const moho::SMsdfHeightMetrics metrics{0.5185546875f, 0.7158203125f, 0.01171875f, 0.0126953125f};
  const float roundX = metrics.mXHeight + metrics.mXOvershoot;
  const float lowCap = metrics.mCapHeight - metrics.mCapOvershoot;
  const float roundCap = metrics.mCapHeight + metrics.mCapOvershoot;
  constexpr float inset = 1.0f / 16.0f;
  for (int size = 7; size <= 41; ++size) {
    SCOPED_TRACE(size);
    const float em = static_cast<float>(size);
    const moho::MsdfHeightMap map(metrics, size, std::numeric_limits<float>::infinity());
    EXPECT_FLOAT_EQ(map.Height(0.0f), 0.0f);
    EXPECT_FLOAT_EQ(map.Height(-0.25f), -0.25f * em);
    EXPECT_NEAR(map.Height(1.25f) - map.Height(roundCap), (1.25f - roundCap) * em, 0.0001f);

    if (size < 8 || size > 40) {
      EXPECT_FLOAT_EQ(map.Height(roundX), roundX * em);
      EXPECT_FLOAT_EQ(map.Height(roundCap), roundCap * em);
      continue;
    }
    float previous = map.Height(-0.125f);
    for (int i = -127; i <= 1024; ++i) {
      const float height = map.Height(static_cast<float>(i) / 1024.0f);
      EXPECT_GT(height, previous);
      previous = height;
    }

    const float xRow = std::round(map.Height(roundX));
    const float capRow = std::round(map.Height(roundCap));
    EXPECT_FLOAT_EQ(map.Height(roundX), xRow - inset);
    EXPECT_FLOAT_EQ(map.Height(roundCap), capRow - inset);
    EXPECT_GE(map.Height(metrics.mXHeight), xRow - 0.5f);
    EXPECT_GT(map.Height(metrics.mCapHeight), capRow - 0.5f);
    EXPECT_NEAR(map.Height(metrics.mXHeight / 2.0f), map.Height(metrics.mXHeight) / 2.0f, 0.0001f);
    EXPECT_NEAR(map.Height((roundX + lowCap) / 2.0f), (map.Height(roundX) + map.Height(lowCap)) / 2.0f, 0.0001f);

    const float xSpan = metrics.mXHeight * em;
    const float middleSpan = (lowCap - roundX) * em;
    const auto excess = [&](const float rx, const float rc) {
      const float flat = rx - inset - std::min(metrics.mXOvershoot * em, 0.125f);
      const float middle = rc - rx - std::min(2.0f * metrics.mCapOvershoot * em, 0.125f);
      return std::max({0.0f, std::fabs(flat / xSpan - 1.0f) - 0.10f, std::fabs(middle / middleSpan - 1.0f) - 0.10f});
    };
    for (const float rx : {std::floor(roundX * em), std::ceil(roundX * em)}) {
      for (const float rc : {std::floor(roundCap * em), std::ceil(roundCap * em)}) {
        if (rc > rx) {
          EXPECT_LE(excess(xRow, capRow), excess(rx, rc) + 0.00001f);
        }
      }
    }
  }

  const auto expectIdentity = [](const moho::SMsdfHeightMetrics& damaged) {
    const moho::MsdfHeightMap map(damaged, 12, 16.0f);
    EXPECT_FLOAT_EQ(map.Height(0.5f), 6.0f);
    EXPECT_FLOAT_EQ(map.Height(0.75f), 9.0f);
    EXPECT_FLOAT_EQ(map.Height(-0.25f), -3.0f);
  };
  for (const float number :
       {std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(),
        std::numeric_limits<float>::max(),
        -1.0f}) {
    expectIdentity({number, metrics.mCapHeight, 0.0f, 0.0f});
    expectIdentity({metrics.mXHeight, number, 0.0f, 0.0f});
    expectIdentity({metrics.mXHeight, metrics.mCapHeight, number, 0.0f});
    expectIdentity({metrics.mXHeight, metrics.mCapHeight, 0.0f, number});
  }
  expectIdentity({0.0f, metrics.mCapHeight, 0.0f, 0.0f});
  expectIdentity({metrics.mXHeight, 0.0f, 0.0f, 0.0f});
  expectIdentity({0.75f, 0.5f, 0.0f, 0.0f});
}

TEST(
  MsdfFontCook,
  GlyphBands
)
{
  const moho::SMsdfHeightMetrics metrics{0.5f, 0.75f, 0.015625f, 0.015625f};
  const moho::MsdfHeightMap map(metrics, 23, std::numeric_limits<float>::infinity());
  moho::SMsdfGlyph glyph;
  glyph.mPlaneTop = 1.0f;
  glyph.mPlaneBottom = -0.25f;
  glyph.mAtlasTop = 2.5f;
  glyph.mAtlasBottom = 82.5f;
  glyph.mHeightBands = 0x50u;

  const auto rows = map.GlyphRows(glyph);
  constexpr std::array sources{1.0f, 0.765625f, 0.734375f, 0.515625f, 0.5f, 0.0f, -0.25f};
  ASSERT_EQ(rows.mCount, sources.size());
  for (std::size_t i = 0; i < rows.mCount; ++i) {
    const auto& edge = rows.mEdges[i];
    EXPECT_FLOAT_EQ(edge.mHeight, map.Height(sources[i]));
    EXPECT_FLOAT_EQ(edge.mAtlasY, 2.5f + (1.0f - sources[i]) * 64.0f);
    for (const float scale : {0.75f, 1.0f, 1.3f}) {
      EXPECT_NEAR(edge.ScreenY(8.3125f, scale) - edge.ScreenY(8.0f, scale), 0.3125f, 0.00001f);
      EXPECT_NEAR(8.0f - edge.ScreenY(8.0f, scale), scale * (8.0f - edge.ScreenY(8.0f, 1.0f)), 0.00001f);
    }
  }

  // The plane overlaps anchors in its padding. Its ink occupies only the band above the baseline.
  glyph.mHeightBands = 0x11u;
  EXPECT_EQ(map.GlyphRows(glyph).mCount, 2u);
  glyph.mHeightBands = 0x50u;

  // At this size the face's original contours already land exactly on the fitted coordinates.
  const moho::MsdfHeightMap identity({0.23828125f, 0.4921875f, 0.0078125f, 0.00390625f}, 16, 16.0f);
  EXPECT_EQ(identity.GlyphRows(glyph).mCount, 2u);

  const moho::MsdfHeightMap noOvershoot({0.5f, 0.75f, 0.0f, 0.0f}, 23, 23.0f);
  const auto collapsed = noOvershoot.GlyphRows(glyph);
  ASSERT_GT(collapsed.mCount, 2u);
  for (std::size_t i = 1; i < collapsed.mCount; ++i) {
    EXPECT_GT(collapsed.mEdges[i - 1].mHeight, collapsed.mEdges[i].mHeight);
    EXPECT_LT(collapsed.mEdges[i - 1].mAtlasY, collapsed.mEdges[i].mAtlasY);
  }
}

TEST(
  MsdfFontCook,
  AccentInsideTheLineBoxRemainsInside
)
{
  constexpr float em = 16.0f;
  constexpr float cap = 1427.0f / 2048.0f;
  constexpr float accentBottom = 15.547f / em;
  constexpr float accentTop = 15.984f / em;
  const moho::SMsdfHeightMetrics metrics{845.0f / 2048.0f, cap, 0.0f, 0.0f};
  const moho::MsdfHeightMap fit(metrics, 16, std::numeric_limits<float>::infinity());
  ASSERT_GT(fit.Height(accentBottom), em); // the original fit erases the whole accent
  const moho::MsdfHeightMap bounded(metrics, 16, em);
  EXPECT_LE(bounded.Height(accentTop), em);
  EXPECT_FLOAT_EQ(bounded.Height(cap), fit.Height(cap));
  EXPECT_GT(bounded.Height(accentBottom), bounded.Height(cap));
  EXPECT_GE(bounded.Height(accentTop) - bounded.Height(accentBottom), 0.5f * em * (accentTop - accentBottom));
  EXPECT_FLOAT_EQ(bounded.Height(-0.25f), -4.0f);
  EXPECT_FLOAT_EQ(bounded.Height(1.0f), em);
  for (const float headroom : {0.125f, 0.5f, 1.0f, 2.0f}) {
    const float ceiling = cap * em + headroom;
    const moho::MsdfHeightMap tight(metrics, 16, ceiling);
    EXPECT_NEAR(tight.Height(ceiling / em), ceiling, 0.00001f);
    EXPECT_LE(tight.Height(cap), ceiling - headroom * 0.5f);
    EXPECT_GT(tight.Height(cap + headroom / em * 0.5f), tight.Height(cap));
  }

  // In a very short line box the x band can lift ink even when the cap moves down.
  const moho::SMsdfHeightMetrics shortBoxMetrics{0.49f, 0.70f, 0.0f, 0.0f};
  const moho::MsdfHeightMap shortBoxFit(shortBoxMetrics, 16, std::numeric_limits<float>::infinity());
  constexpr float shortBox = 0.49f * em;
  ASSERT_LT(shortBoxFit.Height(0.70f), 0.70f * em);
  ASSERT_GT(shortBoxFit.Height(0.49f), shortBox);
  EXPECT_LE(moho::MsdfHeightMap(shortBoxMetrics, 16, shortBox).Height(0.49f), shortBox);

  const moho::SMsdfGlyph glyph{U'É', 0.75f, -0.125f, 0.0f, 0.875f, 1.125f, 4.0f, 76.0f, 68.0f, 4.0f, 0x51u};
  const moho::SMsdfGlyphPlacement place{em, em, 1.0f, 8.0f, 8.0f, 1.0f / 128.0f, 1.0f / 128.0f};
  const scfa::Rect2f clip{0.0f, 0.0f, 32.0f, 32.0f};
  const auto geometry = moho::MsdfGlyphRunGeometry(bounded, place, &clip).Make(glyph, 8.0f);
  ASSERT_GT(geometry.mCount, 1u);
  const auto& aboveCap = geometry.mStrips[0];
  const auto v = [&](const float h) {
    return (glyph.mAtlasTop + place.mPageY +
            (glyph.mPlaneTop - h) * (glyph.mAtlasBottom - glyph.mAtlasTop) / (glyph.mPlaneTop - glyph.mPlaneBottom)) *
      place.mInversePageHeight;
  };
  EXPECT_FLOAT_EQ(aboveCap.mTop, clip.z0);
  EXPECT_LT(aboveCap.mV0, v(accentTop));
  EXPECT_LT(v(accentBottom), aboveCap.mV1);
}

TEST(
  MsdfFontCook,
  ClipOnlyCutsGlyphStripsDuringScroll
)
{
  const moho::MsdfHeightMap map({0.414f, 0.696f, 0.012f, 0.012f}, 16, 16.0f);
  const moho::SMsdfGlyph ink{U'É', 0.75f, -0.25f, -0.25f, 0.75f, 1.0f, 2.0f, 44.0f, 34.0f, 4.0f, 0x50u};
  moho::SMsdfGlyphPlacement place{16.0f, 16.0f, 1.0f, 0.0f, 0.0f, 1.0f / 64.0f, 1.0f / 64.0f};
  const auto start = moho::MsdfGlyphRunGeometry(map, place, nullptr).Make(ink, 16.0f);
  ASSERT_GT(start.mCount, 1u);

  const std::array clips{
    scfa::Rect2f{0.0f, 0.0f, 32.0f, 32.0f},
    scfa::Rect2f{0.0f, 4.5f, 32.0f, 32.0f},
    scfa::Rect2f{0.0f, -4.0f, 32.0f, 4.7f},
    scfa::Rect2f{0.0f, 4.5f, 32.0f, 17.0f},
  };
  for (int step = 0; step <= 8; ++step) {
    SCOPED_TRACE(step);
    const float offset = 0.25f * static_cast<float>(step);
    place.mBaseline = 16.0f - offset;
    const auto uncut = moho::MsdfGlyphRunGeometry(map, place, nullptr).Make(ink, 16.0f);
    ASSERT_EQ(uncut.mCount, start.mCount);
    for (std::size_t i = 0; i < uncut.mCount; ++i) {
      EXPECT_FLOAT_EQ(uncut.mStrips[i].mTop, start.mStrips[i].mTop - offset);
      EXPECT_FLOAT_EQ(uncut.mStrips[i].mBottom, start.mStrips[i].mBottom - offset);
    }
    for (const scfa::Rect2f& clip : clips) {
      SCOPED_TRACE(testing::Message() << clip.z0 << " to " << clip.z1);
      const auto cut = moho::MsdfGlyphRunGeometry(map, place, &clip).Make(ink, 16.0f);
      std::size_t visible = 0;
      for (std::size_t i = 0; i < uncut.mCount; ++i) {
        const auto& strip = uncut.mStrips[i];
        const float top = std::max(strip.mTop, clip.z0);
        const float bottom = std::min(strip.mBottom, clip.z1);
        if (top >= bottom) {
          continue;
        }
        ASSERT_LT(visible, cut.mCount);
        const auto& result = cut.mStrips[visible++];
        const float height = strip.mBottom - strip.mTop;
        EXPECT_FLOAT_EQ(result.mTop, top);
        EXPECT_FLOAT_EQ(result.mBottom, bottom);
        EXPECT_NEAR(result.mV0, std::lerp(strip.mV0, strip.mV1, (top - strip.mTop) / height), 0.00001f);
        EXPECT_NEAR(result.mV1, std::lerp(strip.mV0, strip.mV1, (bottom - strip.mTop) / height), 0.00001f);
      }
      EXPECT_EQ(cut.mCount, visible);
    }
  }
}

TEST(
  MsdfFontCook,
  HeightMapPrefersSmallestDisplacement
)
{
  // Both (6, 10) and (7, 11) fit within 10%. The closer (7, 11) stretches the broad bands more.
  constexpr moho::SMsdfHeightMetrics metrics{51.0f / 128.0f, 86.0f / 128.0f, 0.0f, 0.0f};
  const moho::MsdfHeightMap map(metrics, 16, 16.0f);
  EXPECT_FLOAT_EQ(map.Height(metrics.mXHeight), 7.0f - 1.0f / 16.0f);
  EXPECT_FLOAT_EQ(map.Height(metrics.mCapHeight), 11.0f - 1.0f / 16.0f);
}

TEST(
  MsdfFontCook,
  HeightMapFadesSlopesAndTargets
)
{
  constexpr moho::SMsdfHeightMetrics metrics{0.484375f, 0.7265625f, 0.0f, 0.0f};
  constexpr float em = 16.0f;
  constexpr float cap = em * metrics.mCapHeight;
  constexpr float room = 0.125f;
  const moho::MsdfHeightMap full(metrics, 16, 16.0f);
  const moho::MsdfHeightMap faded(metrics, 16, cap + room);
  const float lift = full.Height(metrics.mCapHeight) - cap;
  ASSERT_GT(lift, room);
  EXPECT_FLOAT_EQ(faded.Height(metrics.mCapHeight), cap + room * 0.5f);
  for (const float height : {metrics.mXHeight / 2.0f, (metrics.mXHeight + metrics.mCapHeight) / 2.0f}) {
    EXPECT_NEAR(faded.Height(height), std::lerp(height * em, full.Height(height), 0.5f * room / lift), 0.0001f);
  }
}

TEST(
  MsdfFontCook,
  HeightMapWithoutHeadroom
)
{
  constexpr moho::SMsdfHeightMetrics metrics{0.484375f, 0.7265625f, 0.0f, 0.0f};
  constexpr float cap = 16.0f * metrics.mCapHeight;
  const moho::MsdfHeightMap full(metrics, 16, 16.0f);
  ASSERT_GT(full.Height(metrics.mCapHeight), cap);
  const moho::SMsdfGlyph glyph{U'H', 0.75f, 0.0f, -0.125f, 0.75f, 0.875f, 2.0f, 44.0f, 34.0f, 4.0f, 0x50u};
  for (const float ascent : {cap, cap - 0.125f}) {
    SCOPED_TRACE(ascent);
    const moho::MsdfHeightMap noRoom(metrics, 16, ascent);
    EXPECT_FLOAT_EQ(noRoom.Height(metrics.mCapHeight), cap);
    const auto rows = noRoom.GlyphRows(glyph);
    ASSERT_EQ(rows.mCount, 2u);
    EXPECT_FLOAT_EQ(rows.mEdges[0].mHeight, 16.0f * glyph.mPlaneTop);
    EXPECT_FLOAT_EQ(rows.mEdges[1].mHeight, 16.0f * glyph.mPlaneBottom);
  }
}

TEST(
  MsdfFontCook,
  GlyphStripsHavePositiveHeight
)
{
  const moho::SMsdfGlyph ink{U'É', 0.75f, -0.25f, -0.25f, 0.75f, 1.0f, 2.0f, 44.0f, 34.0f, 4.0f, 0x50u};
  const scfa::Rect2f clip{-64.0f, -64.0f, 64.0f, 64.0f};
  int zeroHeightRows = 0;
  int zeroHeightStrips = 0;
  for (int size = 8; size <= 40; ++size) {
    const auto em = static_cast<float>(size);
    const moho::MsdfHeightMap map({0.414f, 0.696f, 0.0f, 0.0f}, size, em);
    const auto rows = map.GlyphRows(ink);
    for (std::size_t i = 1; i < rows.mCount; ++i) {
      zeroHeightRows += rows.mEdges[i - 1].mHeight <= rows.mEdges[i].mHeight ? 1 : 0;
    }
    for (const float scale : {1.0f, 1.0e-9f}) {
      const moho::SMsdfGlyphPlacement place{em, em * scale, scale, 0.0f, 0.0f, 1.0f / 64.0f, 1.0f / 64.0f};
      const auto uncut = moho::MsdfGlyphRunGeometry(map, place, nullptr).Make(ink, 16.0f);
      const auto cut = moho::MsdfGlyphRunGeometry(map, place, &clip).Make(ink, 16.0f);
      for (std::size_t i = 0; i < uncut.mCount; ++i) {
        zeroHeightStrips += uncut.mStrips[i].mTop >= uncut.mStrips[i].mBottom ? 1 : 0;
      }
      for (std::size_t i = 0; i < cut.mCount; ++i) {
        zeroHeightStrips += cut.mStrips[i].mTop >= cut.mStrips[i].mBottom ? 1 : 0;
      }
    }
  }
  EXPECT_EQ(zeroHeightRows, 0);
  EXPECT_EQ(zeroHeightStrips, 0);
}

TEST(
  MsdfFontCook,
  SharedDrawGeometry
)
{
  const moho::SMsdfGlyph ink{U'É', 0.75f, -0.25f, -0.25f, 0.75f, 1.0f, 2.0f, 44.0f, 34.0f, 4.0f, 0x50u};
  const moho::MsdfHeightMap identity({}, 16, 24.0f);
  const moho::MsdfHeightMap primary({0.45f, 0.65f, 0.0f, 0.0f}, 16, 24.0f);
  const moho::MsdfHeightMap fallback({0.5f, 0.75f, 0.015625f, 0.015625f}, 16, 24.0f);
  const moho::SMsdfGlyphPlacement place{40.25f, 24.0f, 1.5f, 16.0f, 8.0f, 1.0f / 128.0f, 1.0f / 64.0f};
  const auto one = moho::MsdfGlyphRunGeometry(identity, place, nullptr).Make(ink, 32.0f);
  ASSERT_EQ(one.mCount, 1u);
  EXPECT_EQ(one.GlyphCount(), 1u);
  EXPECT_FLOAT_EQ(one.mLeft, 26.0f);
  EXPECT_FLOAT_EQ(one.mRight, 50.0f);
  EXPECT_FLOAT_EQ(one.mStrips[0].mTop, 16.25f);
  EXPECT_FLOAT_EQ(one.mStrips[0].mBottom, 46.25f);
  const auto fitted = moho::MsdfGlyphRunGeometry(fallback, place, nullptr).Make(ink, 32.0f);
  ASSERT_EQ(fitted.mCount, 6u);
  EXPECT_EQ(fitted.GlyphCount(), 1u);
  EXPECT_NE(
    fitted.mStrips[0].mTop, moho::MsdfGlyphRunGeometry(primary, place, nullptr).Make(ink, 32.0f).mStrips[0].mTop
  );
  for (std::size_t i = 1; i < fitted.mCount; ++i) {
    EXPECT_FLOAT_EQ(fitted.mStrips[i - 1u].mBottom, fitted.mStrips[i].mTop);
    EXPECT_FLOAT_EQ(fitted.mStrips[i - 1u].mV1, fitted.mStrips[i].mV0);
  }

  const scfa::Rect2f clip{32.0f, 19.25f, 44.0f, 37.25f};
  const auto clippedIdentity = moho::MsdfGlyphRunGeometry(identity, place, &clip).Make(ink, 32.0f);
  ASSERT_EQ(clippedIdentity.mCount, 1u);
  EXPECT_FLOAT_EQ(clippedIdentity.mLeft, clip.x0);
  EXPECT_FLOAT_EQ(clippedIdentity.mRight, clip.x1);
  EXPECT_FLOAT_EQ(clippedIdentity.mU0, 26.0f / 128.0f);
  EXPECT_FLOAT_EQ(clippedIdentity.mU1, 42.0f / 128.0f);
  EXPECT_FLOAT_EQ(clippedIdentity.mStrips[0].mTop, clip.z0);
  EXPECT_FLOAT_EQ(clippedIdentity.mStrips[0].mBottom, clip.z1);
  EXPECT_FLOAT_EQ(clippedIdentity.mStrips[0].mV0, 16.0f / 64.0f);
  EXPECT_FLOAT_EQ(clippedIdentity.mStrips[0].mV1, 40.0f / 64.0f);
  const auto clipped = moho::MsdfGlyphRunGeometry(fallback, place, &clip).Make(ink, 32.0f);
  ASSERT_GT(clipped.mCount, 1u);
  EXPECT_LT(clipped.mCount, fitted.mCount);
  EXPECT_FLOAT_EQ(clipped.mStrips[0].mTop, clip.z0);
  EXPECT_FLOAT_EQ(clipped.mStrips[clipped.mCount - 1].mBottom, clip.z1);
  EXPECT_FLOAT_EQ(clipped.mU0, clippedIdentity.mU0);
  EXPECT_FLOAT_EQ(clipped.mU1, clippedIdentity.mU1);

  const scfa::Rect2f outside{100.0f, 100.0f, 200.0f, 200.0f};
  const auto culled = moho::MsdfGlyphRunGeometry(fallback, place, &outside).Make(ink, 32.0f);
  EXPECT_EQ(culled.GlyphCount(), 1u);
  EXPECT_EQ(culled.mCount, 0u);
  const auto space = moho::MsdfGlyphRunGeometry(fallback, place, nullptr).Make({}, 32.0f);
  EXPECT_EQ(space.GlyphCount(), 0u);
  EXPECT_EQ(space.mCount, 0u);
}

namespace
{
  constexpr std::u32string_view kFlatLetters = U"xzvwyu";
  constexpr std::u32string_view kXHeightSample = U"xzvwyuoe";
  constexpr std::u32string_view kCapHeightSample = U"HETOSbdhk0123456789";

  moho::SLineBox Exo2LineBox(
    const int size
  )
  {
    // Arial's OS/2 Windows metrics, rounded as GdiOverFreeType rounds its TEXTMETRIC values.
    const auto em = static_cast<float>(size);
    return moho::InterfaceLineBox(
      {std::round(em * 1854.0f / 2048.0f), std::round(em * 434.0f / 2048.0f)},
      em * 1467.0f / 2048.0f,
      em * 690.0f / 1000.0f
    );
  }

  void CheckUpperRows(
    const moho::SMsdfFontAtlas& atlas,
    const moho::MsdfHeightMap& map,
    const int size,
    const float minFlatRatio = 0.0f
  )
  {
    const auto& metrics = atlas.mHeightMetrics;
    const auto em = static_cast<float>(size);
    for (const auto letters : {kXHeightSample, kCapHeightSample}) {
      const float roundTop =
        letters == kXHeightSample ? metrics.mXHeight + metrics.mXOvershoot : metrics.mCapHeight + metrics.mCapOvershoot;
      const int expected = static_cast<int>(std::floor(-map.Height(roundTop)));
      for (const char32_t codepoint : letters) {
        SCOPED_TRACE(static_cast<char>(codepoint));
        const auto* const glyph = FindGlyph(atlas, codepoint);
        ASSERT_NE(glyph, nullptr);
        const auto rows = map.GlyphRows(*glyph);
        const bool checkFlat = minFlatRatio > 0.0f && kFlatLetters.contains(codepoint);
        float flatRatioSum = 0.0f;
        for (int phase = 0; phase < 16; ++phase) {
          SCOPED_TRACE(phase);
          const auto coverage = RasterizeGlyph(atlas, *glyph, em, rows, static_cast<float>(phase) / 16.0f, 0.0f);
          const auto first = std::ranges::find_if(coverage.mPeaks, [](const float peak) {
            return peak > 1.0f / 32.0f;
          });
          ASSERT_GE(coverage.mPeaks.end() - first, 2);
          EXPECT_EQ(coverage.mFirstRow + (first - coverage.mPeaks.begin()), expected);
          EXPECT_GE(*first, 0.5f * first[1]);
          if (checkFlat) {
            ASSERT_GT(first[1], 0.0f);
            flatRatioSum += *first / first[1];
          }
        }
        if (checkFlat) {
          EXPECT_GE(flatRatioSum / 16.0f, minFlatRatio);
        }
      }
    }
  }
} // namespace

TEST(
  MsdfFontCook,
  Exo2UpperEdgeCoverage
)
{
  auto options = moho::MSDF_MakeCookOptions(1);
  options.mCodepoints.assign(kXHeightSample.begin(), kXHeightSample.end());
  options.mCodepoints.insert(options.mCodepoints.end(), kCapHeightSample.begin(), kCapHeightSample.end());
  moho::SMsdfFontAtlas atlas;
  for (const auto* file : {"Exo2-Bold.ttf", "Exo2-SemiBoldItalic.ttf", "Exo2-SemiBold.ttf"}) {
    SCOPED_TRACE(file);
    const auto path = std::filesystem::path(SCFA_MSDF_TEST_FONT).parent_path() / file;
    const auto font = ReadFile(path.string());
    ASSERT_FALSE(font.empty()) << path;
    const auto cooked = moho::MSDF_CookFont(font.data(), font.size(), options, atlas);
    ASSERT_TRUE(cooked) << cooked.error();
    ASSERT_GT(atlas.mHeightMetrics.mXHeight, 0.0f);
    ASSERT_GT(atlas.mHeightMetrics.mCapHeight, atlas.mHeightMetrics.mXHeight);
    // The weakest flat letter across the three faces averages at least 0.78 at these sizes.
    constexpr std::array measuredSizes{12, 16, 24, 30, 40};
    for (int size = 8; size <= 40; ++size) {
      SCOPED_TRACE(size);
      const moho::MsdfHeightMap map(atlas.mHeightMetrics, size, Exo2LineBox(size).mAscent);
      CheckUpperRows(atlas, map, size, std::ranges::contains(measuredSizes, size) ? 0.75f : 0.0f);
    }
  }

  // A fractional translation keeps its phase, including when that exposes a faint first row.
  const auto* const glyph = FindGlyph(atlas, U'H');
  ASSERT_NE(glyph, nullptr);
  const moho::MsdfHeightMap map(atlas.mHeightMetrics, 16, Exo2LineBox(16).mAscent);
  const auto rows = map.GlyphRows(*glyph);
  for (const float phase : {0.25f, 0.5f, 0.75f}) {
    for (std::size_t i = 0; i < rows.mCount; ++i) {
      const auto& edge = rows.mEdges[i];
      EXPECT_FLOAT_EQ(edge.ScreenY(phase, 1.0f) - edge.ScreenY(0.0f, 1.0f), phase);
    }
  }
  const auto topRowRatio = [&](const float phase) {
    const auto coverage = RasterizeGlyph(atlas, *glyph, 16.0f, rows, 0.0f, phase);
    const auto first = std::ranges::find_if(coverage.mPeaks, [](const float peak) {
      return peak > 1.0f / 32.0f;
    });
    if (coverage.mPeaks.end() - first < 2 || first[1] <= 0.0f) {
      ADD_FAILURE() << "two covered rows required at phase " << phase;
      return 1.0f;
    }
    return *first / first[1];
  };
  EXPECT_GE(topRowRatio(0.0f), 0.5f);
  float weakest = 1.0f;
  float weakestPhase = 0.0f;
  for (int step = 1; step < 64; ++step) {
    const float phase = static_cast<float>(step) / 64.0f;
    if (const float ratio = topRowRatio(phase); ratio < weakest) {
      weakest = ratio;
      weakestPhase = phase;
    }
  }
  EXPECT_LT(weakest, 0.5f);
  RecordProperty("weakest_fractional_phase", std::to_string(weakestPhase));
  RecordProperty("weakest_fractional_row_ratio", std::to_string(weakest));
}

TEST(
  MsdfFontCook,
  UpperEdgeCoverage
)
{
  const std::vector<char> font = ReadFile(gFontPath);
  ASSERT_FALSE(font.empty()) << "can't read " << gFontPath;

  auto options = moho::MSDF_MakeCookOptions(1);
  options.mCodepoints.assign(kXHeightSample.begin(), kXHeightSample.end());
  options.mCodepoints.insert(options.mCodepoints.end(), kCapHeightSample.begin(), kCapHeightSample.end());
  options.mCodepoints.insert(options.mCodepoints.end(), {U'É', U'j'});
  moho::SMsdfFontAtlas fresh;
  const auto cooked = moho::MSDF_CookFont(font.data(), font.size(), options, fresh);
  ASSERT_TRUE(cooked) << cooked.error();
  const auto saved = moho::MSDF_SaveAtlas(fresh);
  moho::SMsdfFontAtlas atlas;
  ASSERT_TRUE(moho::MSDF_LoadAtlas(saved.data(), saved.size(), atlas));
  const auto& metrics = atlas.mHeightMetrics;
  EXPECT_EQ(metrics.mXHeight, fresh.mHeightMetrics.mXHeight);
  EXPECT_EQ(metrics.mCapHeight, fresh.mHeightMetrics.mCapHeight);
  EXPECT_EQ(metrics.mXOvershoot, fresh.mHeightMetrics.mXOvershoot);
  EXPECT_EQ(metrics.mCapOvershoot, fresh.mHeightMetrics.mCapOvershoot);
  ASSERT_GT(metrics.mXHeight, 0.0f);
  ASSERT_GT(metrics.mCapHeight, metrics.mXHeight);

  const auto* const e = FindGlyph(atlas, U'E');
  const auto* const acute = FindGlyph(atlas, U'É');
  const auto* const d = FindGlyph(atlas, U'd');
  const auto* const j = FindGlyph(atlas, U'j');
  ASSERT_NE(e, nullptr);
  ASSERT_NE(acute, nullptr);
  ASSERT_NE(d, nullptr);
  ASSERT_NE(j, nullptr);

  const auto heightInQuad = [](const moho::SMsdfGlyph& glyph, const moho::SMsdfGlyphRows& rows, const float emHeight) {
    const float t = (glyph.mPlaneTop - emHeight) / (glyph.mPlaneTop - glyph.mPlaneBottom);
    const float v = std::lerp(glyph.mAtlasTop, glyph.mAtlasBottom, t);
    for (std::size_t i = 1; i < rows.mCount; ++i) {
      const auto& a = rows.mEdges[i - 1];
      const auto& b = rows.mEdges[i];
      if (v <= b.mAtlasY) {
        return std::lerp(a.mHeight, b.mHeight, (v - a.mAtlasY) / (b.mAtlasY - a.mAtlasY));
      }
    }
    return rows.mEdges[rows.mCount - 1].mHeight;
  };

  for (int size = 8; size <= 40; ++size) {
    SCOPED_TRACE(size);
    const float em = static_cast<float>(size);
    const float ascent = gFontPath == SCFA_MSDF_TEST_FONT ? Exo2LineBox(size).mAscent : std::ceil(atlas.mAscent * em);
    const moho::MsdfHeightMap map(metrics, size, ascent);
    EXPECT_NEAR(
      heightInQuad(*e, map.GlyphRows(*e), metrics.mCapHeight),
      heightInQuad(*acute, map.GlyphRows(*acute), metrics.mCapHeight),
      0.0001f
    );
    EXPECT_NEAR(heightInQuad(*d, map.GlyphRows(*d), metrics.mXHeight), map.Height(metrics.mXHeight), 0.0001f);

    CheckUpperRows(atlas, map, size);

    const auto split = map.GlyphRows(*j);
    ASSERT_GT(split.mCount, 2u);
    const auto unsplit = moho::MsdfHeightMap({}, size, 0.0f).GlyphRows(*j);
    auto identity = split;
    // Recover the source breakpoints from the map heights. UVs come from the emitted bands.
    identity.mEdges[0].mHeight = unsplit.mEdges[0].mHeight;
    identity.mEdges[identity.mCount - 1].mHeight = unsplit.mEdges[1].mHeight;
    for (std::size_t i = 1; i + 1 < identity.mCount; ++i) {
      const auto anchors = {
        0.0f,
        metrics.mXHeight,
        metrics.mXHeight + metrics.mXOvershoot,
        metrics.mCapHeight - metrics.mCapOvershoot,
        metrics.mCapHeight + metrics.mCapOvershoot
      };
      const auto source = std::ranges::find_if(anchors, [&](const float anchor) {
        return map.Height(anchor) == split.mEdges[i].mHeight;
      });
      ASSERT_NE(source, anchors.end());
      identity.mEdges[i].mHeight = *source * em;
    }
    for (const float baseline : {0.0f, 0.5f, 0.75f}) {
      const auto single = RasterizeGlyph(atlas, *j, em, unsplit, 0.375f, baseline);
      const auto pieces = RasterizeGlyph(atlas, *j, em, identity, 0.375f, baseline);
      EXPECT_GT(single.mSum, 0.0);
      EXPECT_NEAR(pieces.mSum, single.mSum, 0.0005);
      ASSERT_EQ(pieces.mPeaks.size(), single.mPeaks.size());
      for (std::size_t row = 0; row < single.mPeaks.size(); ++row) {
        EXPECT_NEAR(pieces.mPeaks[row], single.mPeaks[row], 0.0001f);
      }
    }
  }

  options.mCodepoints = {U'd'};
  moho::SMsdfFontAtlas subset;
  const auto subsetCooked = moho::MSDF_CookFont(font.data(), font.size(), options, subset);
  ASSERT_TRUE(subsetCooked) << subsetCooked.error();
  ASSERT_EQ(subset.mGlyphs.size(), 1u);
  EXPECT_EQ(subset.mGlyphs.front().mHeightBands, d->mHeightBands);
  EXPECT_EQ(subset.mHeightMetrics.mXHeight, metrics.mXHeight);
  EXPECT_EQ(subset.mHeightMetrics.mCapHeight, metrics.mCapHeight);
  EXPECT_EQ(subset.mHeightMetrics.mXOvershoot, metrics.mXOvershoot);
  EXPECT_EQ(subset.mHeightMetrics.mCapOvershoot, metrics.mCapOvershoot);

  fresh.mGlyphs.front().mHeightBands = 0xffu;
  const auto damaged = moho::MSDF_SaveAtlas(fresh);
  moho::SMsdfFontAtlas refused;
  EXPECT_FALSE(moho::MSDF_LoadAtlas(damaged.data(), damaged.size(), refused));
}

TEST(
  MsdfFontCook,
  RefusesDamagedGlyphGeometry
)
{
  moho::SMsdfFontAtlas atlas;
  atlas.mWidth = 16;
  atlas.mHeight = 16;
  atlas.mEmPixels = 48.0f;
  atlas.mDistanceRange = 12.0f;
  atlas.mHeightMetrics = {0.5f, 0.75f, 0.0f, 0.0f};
  atlas.mPixels.resize(16u * 16u * 4u);
  const moho::SMsdfGlyph glyph{U'x', 0.5f, 0.0f, 0.125f, 0.5f, 0.25f, 0.5f, 8.5f, 9.5f, 2.5f, 0x11u};
  atlas.mGlyphs = {moho::SMsdfGlyph{U' ', 0.25f}, glyph};
  const auto loads = [&] {
    const auto packed = moho::MSDF_SaveAtlas(atlas);
    moho::SMsdfFontAtlas loaded;
    return moho::MSDF_LoadAtlas(packed.data(), packed.size(), loaded);
  };
  ASSERT_TRUE(loads());
  const auto damage = [&](const char* name, const auto& plant) {
    SCOPED_TRACE(name);
    atlas.mGlyphs.back() = glyph;
    plant(atlas.mGlyphs.back());
    EXPECT_FALSE(loads());
  };
  damage("crossed anchor outside plane", [](auto& g) {
    g.mHeightBands = 0x21u;
  });
  damage("zero-height plane across the baseline band", [](auto& g) {
    g.mPlaneBottom = g.mPlaneTop = 0.0f;
    g.mHeightBands = 0x10u;
  });
  damage("zero-width plane", [](auto& g) {
    g.mPlaneRight = g.mPlaneLeft;
  });
  damage("reversed plane", [](auto& g) {
    g.mPlaneRight = g.mPlaneLeft - 1.0f;
  });
  damage("zero-width texture span", [](auto& g) {
    g.mAtlasRight = g.mAtlasLeft;
  });
  damage("zero-height texture span", [](auto& g) {
    g.mAtlasBottom = g.mAtlasTop;
  });
  damage("invalid band number", [](auto& g) {
    g.mHeightBands = 0xffu;
  });
  damage("single band above the plane", [](auto& g) {
    g.mHeightBands = 0x55u;
  });
  damage("empty band where the x anchors coincide", [](auto& g) {
    g.mPlaneTop = 0.6f;
    g.mHeightBands = 0x22u;
  });
  damage("plane top cannot be projected", [](auto& g) {
    g.mPlaneTop = std::numeric_limits<float>::max();
  });
  damage("below-baseline band wholly above the baseline", [](auto& g) {
    g.mHeightBands = 0u;
  });

  atlas.mGlyphs.back() = glyph;
  atlas.mGlyphs.back().mHeightBands = 0u;
  atlas.mGlyphs.back().mPlaneBottom = -0.125f;
  EXPECT_TRUE(loads()) << "padding can carry a below-baseline glyph's plane above the baseline";
  atlas.mHeightMetrics = {};
  EXPECT_TRUE(loads());
  atlas.mHeightMetrics = {0.0f, 0.75f, 0.0f, 0.0f};
  EXPECT_FALSE(loads()) << "partly missing face heights";
  for (const float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
    atlas.mHeightMetrics = {bad, 0.75f, 0.0f, 0.0f};
    EXPECT_FALSE(loads()) << "nonfinite face height " << bad << " with zero bands";
  }
  atlas.mGlyphs.clear();
  EXPECT_FALSE(loads()) << "invalid face heights even without glyphs";
}

TEST(
  MsdfFontCook,
  RefusesStoredAtlasWithWrongOptions
)
{
  const std::vector<char> font = ReadFile(SCFA_MSDF_TEST_FONT);
  ASSERT_FALSE(font.empty());
  auto options = moho::MSDF_MakeCookOptions(1);
  options.mCodepoints = {U'H'};
  moho::SMsdfFontAtlas atlas;
  const auto cooked = moho::MSDF_CookFont(font.data(), font.size(), options, atlas);
  ASSERT_TRUE(cooked) << cooked.error();
  const auto loads = [&] {
    const auto packed = moho::MSDF_SaveAtlas(atlas);
    EXPECT_FALSE(packed.empty());
    moho::SMsdfFontAtlas loaded;
    return moho::MSDF_LoadCookedAtlas(packed.data(), packed.size(), options, loaded);
  };
  ASSERT_TRUE(loads());
  atlas.mDistanceRange = std::numeric_limits<float>::max();
  EXPECT_FALSE(loads()) << "the stored range must match the options";
  atlas.mDistanceRange = static_cast<float>(options.mDistanceRange);
  ++options.mAtlasWidth;
  EXPECT_FALSE(loads()) << "the stored width must match the options";
  --options.mAtlasWidth;
  options.mMaxAtlasHeight = atlas.mHeight - 1;
  EXPECT_FALSE(loads()) << "the stored height must fit the options";
}

TEST(
  MsdfFontCook,
  CookRefusesPlaneOutsideItsRange
)
{
  const auto font = ReadFile(SCFA_MSDF_TEST_FONT);
  ASSERT_FALSE(font.empty()) << SCFA_MSDF_TEST_FONT;
  auto options = moho::MSDF_MakeCookOptions(1);
  options.mCodepoints = {U'H'};
  options.mEmPixels = 0.00001; // a small tile whose distance padding spans hundreds of thousands of em
  moho::MsdfCookPlan plan;
  EXPECT_FALSE(plan.Prepare(font.data(), font.size(), options));
}

TEST(
  Existing_MsdfFontCook,
  CookAndValidate
)
{
  const std::vector<char> font = ReadFile(gFontPath);
  ASSERT_FALSE(font.empty()) << "can't read " << gFontPath;

  for (const std::string& name : moho::MSDF_ReadFontNames(font.data(), font.size())) {
    std::println("name: {}", name);
  }

  moho::SMsdfCookOptions options;
  options.mCodepoints = moho::MSDF_DefaultCodepoints();

  moho::SMsdfFontAtlas oneThread;
  auto start = std::chrono::steady_clock::now();
  auto cooked = moho::MSDF_CookFont(font.data(), font.size(), options, oneThread);
  EXPECT_TRUE(cooked) << cooked.error().c_str();
  const auto oneMs =
    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

  options.mThreads = 4;
  moho::SMsdfFontAtlas fourThreads;
  start = std::chrono::steady_clock::now();
  cooked = moho::MSDF_CookFont(font.data(), font.size(), options, fourThreads);
  EXPECT_TRUE(cooked) << cooked.error().c_str();
  const auto fourMs =
    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

  std::println(
    "{}: {} glyphs, {} missing, atlas {}x{}, {} ms on 1 thread, {} ms on 4",
    gFontPath,
    oneThread.mGlyphs.size(),
    oneThread.mMissing,
    oneThread.mWidth,
    oneThread.mHeight,
    static_cast<long long>(oneMs),
    static_cast<long long>(fourMs)
  );

  EXPECT_EQ(oneThread.mPixels, fourThreads.mPixels) << "the thread count doesn't change the pixels";
  CheckGlyphShapes(oneThread);
  CheckCache(oneThread, options);
  CheckBadFiles(font);
  if (!gDumpFolder.empty()) {
    Dump(oneThread, gDumpFolder);
  }
}

/**
 * The interface's faces take Arial's box at their size, their capitals on Arial's rows (Exo 2: capitals 690 of
 * 1000 units; Arial's box as the system gives it at 10, 12 and 18 pixels, capitals 1467 of 2048).
 */
TEST(
  InterfaceLineBox,
  CapitalsLandOnArialsRows
)
{
  const struct
  {
    float em;
    moho::SLineBox arial;
  } sizes[] = {{10.0f, {10.0f, 3.0f}}, {12.0f, {12.0f, 3.0f}}, {18.0f, {17.0f, 4.0f}}};
  for (const auto& size : sizes) {
    const float arialCap = size.em * 1467.0f / 2048.0f;
    const float exoCap = size.em * 0.69f;
    const moho::SLineBox box = moho::InterfaceLineBox(size.arial, arialCap, exoCap);
    EXPECT_EQ(box.mDescent, size.arial.mDescent) << size.em;
    // the capitals' top is where Arial's is, to the nearest pixel
    EXPECT_LE(std::fabs((box.mAscent - exoCap) - (size.arial.mAscent - arialCap)), 0.5f) << size.em;
  }
  // a face with Arial's capitals takes Arial's box as it is; taller capitals sit lower in it by the difference
  EXPECT_EQ(moho::InterfaceLineBox({17.0f, 4.0f}, 12.9f, 12.9f).mAscent, 17.0f);
  EXPECT_EQ(moho::InterfaceLineBox({17.0f, 4.0f}, 12.9f, 14.9f).mAscent, 19.0f);
}

/**
 * "ab ccc" measured by a font whose letters are 6 and 7 pixels wide and drawn by one where they are 9 and 11: words
 * stand where the first has them, and the letters of each are equally far apart.
 */
TEST(
  LetterPlaces,
  AWordKeepsItsPlaceAndItsLettersTheirProportions
)
{
  moho::LetterPlaces places;
  for (int round = 0; round < 2; ++round) {
    places.Clear();
    places.Add(U'a', 6.0f, 9.0f);
    places.Add(U'b', 6.0f, 11.0f);
    places.Add(U' ', 3.0f, 5.0f);
    places.Add(U'c', 7.0f, 9.0f);
    places.Add(U'c', 6.0f, 9.0f);
    places.Add(U'c', 8.0f, 9.0f);
    places.EndWord();
    const std::vector<moho::LetterPlaces::Letter>& letters = places.Letters();
    ASSERT_EQ(letters.size(), 6u);
    const float expected[] = {0.0f, 12.0f * 9.0f / 20.0f, 12.0f, 15.0f, 22.0f, 29.0f};
    for (std::size_t i = 0; i < letters.size(); ++i) {
      EXPECT_FLOAT_EQ(letters[i].place, expected[i]) << i;
    }
    EXPECT_EQ(letters[2].glyph, U' ');
    EXPECT_FLOAT_EQ(places.Advance(), 36.0f);
    // the caret stands where the letter after it is drawn, and a click finds the letter that is drawn there
    for (std::size_t i = 0; i < letters.size(); ++i) {
      EXPECT_EQ(places.PlaceAfter(i), letters[i].place) << i;
      EXPECT_EQ(places.CountUntil(places.PlaceAfter(i + 1) - 0.01f), i);
      EXPECT_EQ(places.CountUntil(places.PlaceAfter(i + 1)), i + 1);
    }
    EXPECT_FLOAT_EQ(places.PlaceAfter(6), 36.0f);
    EXPECT_FLOAT_EQ(places.PlaceAfter(99), 36.0f);
    EXPECT_EQ(places.CountUntil(-1.0f), 0u);
    EXPECT_EQ(places.CountUntil(99.0f), 6u);
  }
  // letters without a width in the drawing font stay at the word's start, and no text has no width
  places.Clear();
  places.Add(U'a', 6.0f, 0.0f);
  places.EndWord();
  EXPECT_EQ(places.Letters().front().place, 0.0f);
  EXPECT_EQ(places.Advance(), 6.0f);
  places.Clear();
  places.EndWord();
  EXPECT_TRUE(places.Letters().empty());
  EXPECT_EQ(places.Advance(), 0.0f);
  EXPECT_EQ(places.PlaceAfter(0), 0.0f);
  EXPECT_EQ(places.CountUntil(1.0f), 0u);
}

int main(
  int argc,
  char** argv
)
{
  ::testing::InitGoogleTest(&argc, argv);
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
      gDumpFolder = argv[++i];
    } else {
      gFontPath = argv[i];
    }
  }
  if (gFontPath.empty()) {
    gFontPath = std::filesystem::is_regular_file(kSystemArial) ? kSystemArial : SCFA_MSDF_TEST_FONT;
  }
  return RUN_ALL_TESTS();
}
