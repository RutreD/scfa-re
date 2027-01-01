// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of ren_RayRefit (src/scfa/gal/RaySceneRefit.h): when the ray-traced scene of the last frame is fitted to
// pieces that moved, and when it is built anew. Header only.

#include <cstdint>
#include <limits>
#include <vector>

#include <gtest/gtest.h>

#include "scfa/gal/RaySceneRefit.h"

namespace
{
  using scfa::gal::RayPiecesOnlyMoved;
  using scfa::gal::RayPlacedPiece;

  [[nodiscard]] std::vector<RayPlacedPiece> Pieces()
  {
    std::vector<RayPlacedPiece> pieces(3U);
    for (std::size_t index = 0U; index < pieces.size(); ++index) {
      RayPlacedPiece& piece = pieces[index];
      piece = RayPlacedPiece{};
      for (int axis = 0; axis < 3; ++axis) {
        piece.transform[axis][axis] = 1.0f;
        piece.transform[axis][3] = 100.0f * static_cast<float>(index + 1U);
      }
      piece.what[3] = 1U;
      piece.what[8] = static_cast<std::uint8_t>(index + 1U);
    }
    return pieces;
  }

  [[nodiscard]] bool OnlyMoved(
    const std::vector<RayPlacedPiece>& now
  )
  {
    const std::vector<RayPlacedPiece> before = Pieces();
    return RayPiecesOnlyMoved(before.data(), now.data(), before.size());
  }

  /**
   * Puts the switch back when a test ends.
   */
  struct RefitsKept
  {
    int was = scfa::gal::gRayRefits;
    ~RefitsKept()
    {
      scfa::gal::gRayRefits = was;
    }
  };
} // namespace

TEST(
  RaySceneRefit,
  FitsPiecesThatMovedOrTurnedALittle
)
{
  EXPECT_TRUE(OnlyMoved(Pieces()));
  std::vector<RayPlacedPiece> now = Pieces();
  now[1].transform[0][3] += 1.5f;
  now[1].transform[2][3] -= 2.0f;
  now[2].transform[0][0] = 0.0f;
  now[2].transform[0][2] = 1.0f;
  EXPECT_TRUE(OnlyMoved(now));
}

TEST(
  RaySceneRefit,
  BuildsWhenAPieceJumps
)
{
  for (int axis = 0; axis < 3; ++axis) {
    std::vector<RayPlacedPiece> now = Pieces();
    now[2].transform[axis][3] += 2.5f;
    EXPECT_FALSE(OnlyMoved(now)) << axis;
    now = Pieces();
    now[0].transform[axis][3] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(OnlyMoved(now)) << axis;
  }
}

TEST(
  RaySceneRefit,
  BuildsWhenAPieceIsAnotherOne
)
{
  for (std::size_t byte = 0U; byte < sizeof(RayPlacedPiece::what); ++byte) {
    std::vector<RayPlacedPiece> now = Pieces();
    now[1].what[byte] ^= 0x40U;
    EXPECT_FALSE(OnlyMoved(now)) << byte;
  }
}

TEST(
  RaySceneRefit,
  BuildsAnewAfterTheGivenNumberOfFrames
)
{
  const RefitsKept kept;
  scfa::gal::gRayRefits = 2;
  scfa::gal::RaySceneAge age;
  EXPECT_FALSE(age.MayFit()); // nothing built yet
  age.Built();
  EXPECT_TRUE(age.MayFit());
  ++age.fitted;
  EXPECT_TRUE(age.MayFit());
  ++age.fitted;
  EXPECT_FALSE(age.MayFit());
  age.Built();
  EXPECT_TRUE(age.MayFit());
}

TEST(
  RaySceneRefit,
  FitsNothingBuiltWhileTheSwitchWasOff
)
{
  const RefitsKept kept;
  scfa::gal::gRayRefits = 0;
  scfa::gal::RaySceneAge age;
  age.Built();
  EXPECT_FALSE(age.MayFit());
  scfa::gal::gRayRefits = 15;
  EXPECT_FALSE(age.MayFit()); // that scene was made without room for it
  age.Built();
  EXPECT_TRUE(age.MayFit());
  scfa::gal::gRayRefits = 0;
  EXPECT_FALSE(age.MayFit());
}
