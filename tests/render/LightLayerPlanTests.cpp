// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of ren_LightLayer's plan (src/moho/render/LightLayerPlan.h): which of a view's three calls draws the light
// layer for every set of effects, that no light is drawn twice or left out, and what happens when the bounce call the
// others waited for stays out. Header only, so it also runs where the shaders' tests (LightLayerTests.cpp) cannot.

#include <gtest/gtest.h>

#include "moho/render/LightLayerPlan.h"

namespace
{
  using moho::CloudShadowPass;
  using moho::LightLayerOwner;
  using moho::LightLayerOwnerOf;
  using moho::LightLayerPass;

  /**
   * How often a view put each effect's light on the frame, and in how many full-size passes.
   */
  struct Drawn
  {
    int ambient = 0;
    int lamps = 0;
    int bounce = 0;
    int passes = 0;
    int frameCopies = 0;
    int clouds = 0;           // the clouds' shadows, by whichever draw
    int cloudPasses = 0;      // by one of their own
    int lightAfterClouds = 0; // light a cloud's shadow should lie on
  };

  struct Effects
  {
    bool ambient = false;
    bool lamps = false;
    bool lampsLit = false; // a lamp reaches the view
    bool bounce = false;
    bool bounceComes = true; // the view's own conditions for the call, which the layer can't ask
    bool clouds = false;
    bool fuse = true; // ren_LightFuse
    bool hdr = true;  // the frame holds more than 1
  };

  /**
   * One view, with the calls and questions in the order of WRenViewport::RenderWorldView.
   */
  [[nodiscard]] Drawn DrawView(
    LightLayerPass& pass,
    const Effects& on
  )
  {
    Drawn drawn;
    CloudShadowPass shadows;
    const auto light = [&](int& term) {
      ++term;
      drawn.lightAfterClouds += drawn.clouds;
    };
    const auto layerDrawn = [&](const bool lampsInIt, const bool lampsFollow) { // LightLayer::Draw
      if (on.fuse && !lampsFollow && (lampsInIt || on.hdr) && shadows.CanTake()) {
        shadows.Take();
        ++drawn.clouds;
      }
    };
    if (on.ambient) { // LightLayer::TakeAmbient
      pass.Finish();
      const LightLayerOwner owner = LightLayerOwnerOf({true, on.lamps, on.bounce});
      if (owner == LightLayerOwner::None) {
        light(drawn.ambient);
        ++drawn.passes;
      } else {
        pass.HoldAmbient(owner);
      }
    }
    if (on.fuse && (pass.HoldsAmbient() || (on.lamps && on.bounce))) { // LightLayer::WillDraw
      shadows.Write(on.clouds, true);
    }
    bool lampsWait = false;
    if (on.lamps) { // LightLayer::LampsWait
      if (pass.HoldsAmbient()) {
        lampsWait = pass.Owner() == LightLayerOwner::Bounce;
      } else if (on.bounce) {
        pass.HoldLamps();
        lampsWait = true;
      }
    }
    if (on.lamps && !lampsWait) {               // DynamicLights::Render
      drawn.frameCopies += on.lampsLit ? 1 : 0; // ren_LightCopySkip 2
      if (pass.HoldsAmbient()) {
        pass.Finish();
        light(drawn.ambient);
        ++drawn.passes;
        if (on.lampsLit) {
          light(drawn.lamps);
        }
        layerDrawn(on.lampsLit, false);
      } else if (on.lampsLit) {
        light(drawn.lamps);
        ++drawn.passes;
      }
    }
    if (on.bounce && on.bounceComes) {                                        // BounceLight::Render
      const bool copied = pass.BounceNeedsFrameCopy(on.lamps && on.lampsLit); // LightLayer::NeedsFrameCopy
      drawn.frameCopies += copied ? 1 : 0;
      if (pass.Owner() == LightLayerOwner::Bounce && (on.lampsLit || pass.HoldsAmbient())) {
        if (pass.HoldsAmbient()) {
          light(drawn.ambient);
        }
        EXPECT_EQ(copied, on.lamps && on.lampsLit); // lamps are put over a copy only
        if (on.lamps && on.lampsLit) {
          light(drawn.lamps);
        }
        light(drawn.bounce);
        layerDrawn(on.lampsLit, false);
      } else {
        light(drawn.bounce);
      }
      ++drawn.passes;
      pass.Finish();
    }
    const LightLayerOwner owner = pass.Owner(); // LightLayer::EndView
    if (pass.HoldsAmbient()) {
      light(drawn.ambient);
      ++drawn.passes;
      layerDrawn(false, owner == LightLayerOwner::Bounce && on.lamps);
    }
    pass.Finish();
    if (owner == LightLayerOwner::Bounce && on.lamps && on.lampsLit) {
      light(drawn.lamps);
      ++drawn.passes;
    }
    if (!shadows.WrittenAhead()) { // SkySim::RenderCloudShadows
      shadows.Write(on.clouds, false);
    }
    if (shadows.Finish()) {
      ++drawn.clouds;
      ++drawn.cloudPasses;
    }
    EXPECT_FALSE(shadows.CanTake() || shadows.WrittenAhead());
    return drawn;
  }
} // namespace

TEST(
  LightLayerPlan,
  LastCallOfTwoOrMoreDraws
)
{
  EXPECT_EQ(LightLayerOwnerOf({false, false, false}), LightLayerOwner::None);
  EXPECT_EQ(LightLayerOwnerOf({true, false, false}), LightLayerOwner::None);
  EXPECT_EQ(LightLayerOwnerOf({false, true, false}), LightLayerOwner::None);
  EXPECT_EQ(LightLayerOwnerOf({false, false, true}), LightLayerOwner::None);
  EXPECT_EQ(LightLayerOwnerOf({true, true, false}), LightLayerOwner::Lamps);
  EXPECT_EQ(LightLayerOwnerOf({true, false, true}), LightLayerOwner::Bounce);
  EXPECT_EQ(LightLayerOwnerOf({false, true, true}), LightLayerOwner::Bounce);
  EXPECT_EQ(LightLayerOwnerOf({true, true, true}), LightLayerOwner::Bounce);
}

TEST(
  LightLayerPlan,
  EveryLightOnceInEverySetOfEffects
)
{
  for (int set = 0; set < 16; ++set) {
    const bool lamps = (set & 2) != 0;
    if (!lamps && (set & 4) != 0) {
      continue; // lit lamps that are off
    }
    const Effects on{(set & 1) != 0, lamps, (set & 4) != 0, (set & 8) != 0};
    LightLayerPass pass;
    for (int view = 0; view < 3; ++view) {
      const Drawn drawn = DrawView(pass, on);
      EXPECT_EQ(drawn.ambient, on.ambient ? 1 : 0) << set << " view " << view;
      EXPECT_EQ(drawn.lamps, on.lampsLit ? 1 : 0) << set << " view " << view;
      EXPECT_EQ(drawn.bounce, on.bounce ? 1 : 0) << set << " view " << view;
      EXPECT_EQ(pass.Owner(), LightLayerOwner::None) << set << " view " << view;
      EXPECT_LE(drawn.passes, 1) << set << " view " << view;
      EXPECT_LE(drawn.frameCopies, 1) << set << " view " << view;
      if (!on.lampsLit) {
        EXPECT_EQ(drawn.frameCopies, 0) << set << " view " << view; // nothing is put over the frame
      }
    }
  }
}

TEST(
  LightLayerPlan,
  EffectsSwitchedWhileViewsAreDrawn
)
{
  LightLayerPass pass;
  for (int from = 0; from < 16; ++from) {
    for (int to = 0; to < 16; ++to) {
      for (const int set : {from, to}) {
        const bool lamps = (set & 2) != 0;
        const Effects on{(set & 1) != 0, lamps, lamps && (set & 4) != 0, (set & 8) != 0};
        const Drawn drawn = DrawView(pass, on);
        EXPECT_EQ(drawn.ambient, on.ambient ? 1 : 0) << from << " to " << to;
        EXPECT_EQ(drawn.lamps, on.lampsLit ? 1 : 0) << from << " to " << to;
        EXPECT_EQ(drawn.bounce, on.bounce ? 1 : 0) << from << " to " << to;
      }
    }
  }
}

TEST(
  LightLayerPlan,
  LightOfABounceCallThatStaysOutIsDrawnInTheSameView
)
{
  for (int set = 0; set < 8; ++set) {
    const bool lamps = (set & 2) != 0;
    LightLayerPass pass;
    Effects on{(set & 1) != 0, lamps, lamps && (set & 4) != 0, true};
    for (const bool comes : {true, false, false, true, false}) {
      on.bounceComes = comes;
      const Drawn drawn = DrawView(pass, on);
      EXPECT_EQ(drawn.ambient, on.ambient ? 1 : 0) << set;
      EXPECT_EQ(drawn.lamps, on.lampsLit ? 1 : 0) << set;
      EXPECT_EQ(drawn.bounce, comes ? 1 : 0) << set;
      EXPECT_EQ(pass.Owner(), LightLayerOwner::None) << set;
    }
  }
}

/**
 * Whatever set of effects is on, and also when the bounce call stays out: the clouds' shadows once, over all light, and
 * in the light layer's draw whenever that is the last one in a frame that can take them.
 */
TEST(
  LightLayerPlan,
  CloudShadowsOnceAndOverAllLight
)
{
  int taken = 0;
  for (int set = 0; set < 256; ++set) {
    const auto bit = [set](const int which) {
      return (set & (1 << which)) != 0;
    };
    const Effects on{bit(0), bit(1), bit(1) && bit(2), bit(3), bit(4), bit(5), bit(6), bit(7)};
    LightLayerPass pass;
    for (int view = 0; view < 2; ++view) {
      const Drawn drawn = DrawView(pass, on);
      EXPECT_EQ(drawn.clouds, on.clouds ? 1 : 0) << set;
      EXPECT_EQ(drawn.lightAfterClouds, 0) << set;
      if (!on.fuse) {
        EXPECT_EQ(drawn.cloudPasses, drawn.clouds) << set;
      }
      const bool layer = on.bounce ? on.bounceComes && (on.ambient || on.lampsLit) : on.ambient && on.lamps;
      if (on.fuse && layer && (on.hdr || on.lampsLit)) {
        EXPECT_EQ(drawn.cloudPasses, 0) << set;
        taken += drawn.clouds;
      }
    }
  }
  EXPECT_GT(taken, 0);
}
