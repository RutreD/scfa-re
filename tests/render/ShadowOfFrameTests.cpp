// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Issue #1435: the shadow map's targets keep the last picture that was drawn into them. Whoever reads the map asks
// `Shadow::OfThisFrame`, which must say no as soon as a frame draws none, or the ground stays in the shade of things
// that have left the world.

#include <gtest/gtest.h>

#include <algorithm>
#include <span>

#include "moho/render/Shadow.h"
#include "moho/render/camera/GeomCamera3.h"
#include "scfa/gal/effects/ShadowCascades.h"

namespace moho
{
  extern bool ren_Shadows;
}

namespace
{
  class ShadowOfFrame : public testing::Test
  {
  protected:
    /**
     * As after a frame that drew its shadows, finer tiles included.
     */
    void SetUp() override
    {
      shadow.mShadowFidelity = 3;
      shadow.mShadowCameraValid = true;
      shadow.mHoldsFrame = true;
      scfa::gal::effects::gShadowCascades.vectors[0][0] = 1.0f;
    }

    void TearDown() override
    {
      moho::ren_Shadows = shadowsOn;
      scfa::gal::effects::gShadowCascades = {};
    }

    void ExpectNothingToRead()
    {
      EXPECT_EQ(shadow.OfThisFrame(), nullptr);
      EXPECT_FALSE(shadow.mShadowCameraValid) << "the light field still takes the last light camera";
      const auto& vectors = scfa::gal::effects::gShadowCascades.vectors;
      EXPECT_TRUE(
        std::ranges::all_of(std::span(&vectors[0][0], sizeof(vectors) / sizeof(float)), [](const float x) {
        return x == 0.0f;
      })
      ) << "the effects still look into the last frame's tiles";
    }

    moho::Shadow shadow;
    const moho::GeomCamera3 camera{};
    const bool shadowsOn = moho::ren_Shadows;
  };
} // namespace

TEST_F(
  ShadowOfFrame,
  TheMapOfADrawnFrameMayBeRead
)
{
  EXPECT_EQ(shadow.OfThisFrame(), &shadow);
}

TEST_F(
  ShadowOfFrame,
  WithShadowsOffNobodyReadsTheLastMap
)
{
  moho::ren_Shadows = false;
  shadow.RenderFrameShadows(nullptr, camera, 100.0f);
  ExpectNothingToRead();
  EXPECT_EQ(shadow.mShadowFidelity, 3) << "the targets stay for when shadows are switched on again";
}

TEST_F(
  ShadowOfFrame,
  AViewWithoutGroundReadsNoLastMap
)
{
  shadow.ForgetMap();
  ExpectNothingToRead();
}

TEST_F(
  ShadowOfFrame,
  ReleasedTargetsAreNotRead
)
{
  (void)shadow.ReleaseRenderResources();
  EXPECT_EQ(shadow.OfThisFrame(), nullptr);
}
