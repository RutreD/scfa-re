// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of SkyRows (ren_SkySimRows): the rows of a view it leaves to the black fill and without clouds, against
// the direction of every pixel. The sky's shader itself runs in FrameChainShaderTests.cpp.

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include <gtest/gtest.h>

#include "moho/render/SkyRows.h"

namespace
{
  constexpr int kWidth = 97;

  using Inverse = std::array<float, 16>;

  /**
   * The eye-relative inverse view-projection of a camera looking down by `pitch`, turned round its axis by `roll`.
   */
  [[nodiscard]] Inverse MakeInverse(
    const float pitch,
    const float roll,
    const float fieldOfView,
    const float aspect
  )
  {
    constexpr float kHeading = 0.7f;
    constexpr float kNear = 1.0f;
    constexpr float kFar = 3000.0f;
    const float forward[3] = {
      std::cos(pitch) * std::sin(kHeading), -std::sin(pitch), std::cos(pitch) * std::cos(kHeading)
    };
    const float level[3] = {std::cos(kHeading), 0.0f, -std::sin(kHeading)};
    const float above[3] = {
      forward[1] * level[2] - forward[2] * level[1],
      forward[2] * level[0] - forward[0] * level[2],
      forward[0] * level[1] - forward[1] * level[0],
    };
    const float tall = std::tan(fieldOfView * 0.5f);
    const float depthScale = kFar / (kFar - kNear);
    const float depthShift = -kNear * depthScale;
    Inverse m{};
    for (int k = 0; k < 3; ++k) {
      const float right = std::cos(roll) * level[k] + std::sin(roll) * above[k];
      const float up = std::cos(roll) * above[k] - std::sin(roll) * level[k];
      m[static_cast<std::size_t>(k)] = right * tall * aspect;
      m[static_cast<std::size_t>(4 + k)] = up * tall;
      m[static_cast<std::size_t>(12 + k)] = forward[k];
    }
    m[11] = 1.0f / depthShift;
    m[15] = -depthScale / depthShift;
    return m;
  }

  /**
   * The share of its length by which the direction through a pixel's centre points up, as the sky's shader has it.
   */
  [[nodiscard]] float RiseOf(
    const Inverse& m,
    const int x,
    const int y,
    const int height
  )
  {
    const float ndcX = (static_cast<float>(x) + 0.5f) / kWidth * 2.0f - 1.0f;
    const float ndcY = 1.0f - (static_cast<float>(y) + 0.5f) / static_cast<float>(height) * 2.0f;
    float p[4]{};
    for (std::size_t c = 0; c < 4; ++c) {
      p[c] = ndcX * m[c] + ndcY * m[4 + c] + 0.5f * m[8 + c] + m[12 + c];
    }
    const float a = p[0] / p[3];
    const float b = p[1] / p[3];
    const float c = p[2] / p[3];
    return b / std::sqrt(a * a + b * b + c * c);
  }

  /**
   * The first row from which on every pixel points down by more than `drop`.
   */
  [[nodiscard]] int FirstRowUnder(
    const Inverse& m,
    const int height,
    const float drop
  )
  {
    for (int y = height - 1; y >= 0; --y) {
      for (int x = 0; x < kWidth; ++x) {
        if (RiseOf(m, x, y, height) >= -drop) {
          return y + 1;
        }
      }
    }
    return 0;
  }

  template <class Check>
  void ForCameras(
    Check&& check
  )
  {
    for (const int height : {60, 151, 540}) {
      for (int degrees = -20; degrees <= 90; degrees += 2) {
        for (const float roll : {0.0f, 0.2f, -0.9f}) {
          for (const float fieldOfView : {0.35f, 1.1f, 2.0f}) {
            const float pitch = static_cast<float>(degrees) * 3.14159265f / 180.0f;
            const Inverse m = MakeInverse(pitch, roll, fieldOfView, 1.78f);
            SCOPED_TRACE(
              testing::Message() << "height " << height << " pitch " << degrees << " roll " << roll << " field of view "
                                 << fieldOfView
            );
            check(m, height, roll);
          }
        }
      }
    }
  }
} // namespace

// Every pixel under the sky's rows points down far enough to be black, and in a level view at most two rows are drawn
// for nothing.
TEST(
  SkyRowsTests,
  TheRowsUnderTheSkyAreAllDark
)
{
  ForCameras([](const Inverse& m, const int height, const float roll) {
    const moho::SkyRows rows = moho::SkyRows::Of(m.data(), height);
    const int exact = FirstRowUnder(m, height, moho::kSkyDark);
    ASSERT_GE(rows.sky, exact);
    // Half of these wide pixels lies outside their centres: in a rolled view, which the game's cameras have none of,
    // that is several rows.
    if (roll == 0.0f) {
      ASSERT_LE(rows.sky, exact + 2);
    }
  });
}

/**
 * A pixel under the clouds' rows blends samples that all point down, and a pixel in them reads no sample past the
 * march.
 */
TEST(
  SkyRowsTests,
  TheCloudsReadOnlySamplesThatWereMarched
)
{
  ForCameras([](const Inverse& m, const int height, const float) {
    const moho::SkyRows rows = moho::SkyRows::Of(m.data(), height);
    const int rising = FirstRowUnder(m, height, 0.0f);
    const int samples = (height + 1) / 2;
    ASSERT_LE(rows.clouds, height);
    ASSERT_LE(rows.cloudSamples, samples);
    if (rows.clouds == 0) {
      ASSERT_EQ(rising, 0);
      return;
    }
    for (int y = 0; y < height; ++y) {
      const int first = std::clamp(y / 2 - 1, 0, samples - 1);
      const int last = std::clamp(y / 2 + 2, 0, samples - 1);
      if (y < rows.clouds) {
        ASSERT_LT(last, rows.cloudSamples) << "row " << y;
      } else {
        ASSERT_GE(first * 2, rising) << "row " << y;
      }
    }
  });
}

/**
 * Looking straight down there is neither sky nor cloud; looking up there is sky in every row.
 */
TEST(
  SkyRowsTests,
  StraightDownAndUp
)
{
  const moho::SkyRows down = moho::SkyRows::Of(MakeInverse(1.5707f, 0.0f, 0.8f, 1.78f).data(), 540);
  EXPECT_EQ(down.sky, 0);
  EXPECT_EQ(down.clouds, 0);
  EXPECT_EQ(down.cloudSamples, 0);
  const moho::SkyRows up = moho::SkyRows::Of(MakeInverse(-1.2f, 0.0f, 0.8f, 1.78f).data(), 540);
  EXPECT_EQ(up.sky, 540);
  EXPECT_EQ(up.clouds, 540);
  EXPECT_EQ(up.cloudSamples, 270);
}

/**
 * A matrix that is not a view's (not a number) leaves the whole view to the sky.
 */
TEST(
  SkyRowsTests,
  ABrokenMatrixCutsNothing
)
{
  Inverse m{};
  EXPECT_EQ(moho::SkyRows::Of(m.data(), 100).sky, 100);
  m.fill(std::numeric_limits<float>::quiet_NaN());
  EXPECT_EQ(moho::SkyRows::Of(m.data(), 100).sky, 100);
  EXPECT_EQ(moho::SkyRows::Of(m.data(), 100).clouds, 100);
}
