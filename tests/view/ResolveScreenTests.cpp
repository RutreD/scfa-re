// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The plan of the screen (src/scfa/view/ResolveScreen.h): what was chosen, for a display and a graphics card, and the
// sizes that come out. No window and no graphics card.

#include <limits>
#include <string>

#include <gtest/gtest.h>

#include "scfa/view/ResolveScreen.h"

namespace
{
  using scfa::view::Describe;
  using scfa::view::DisplayRecord;
  using scfa::view::Extent;
  using scfa::view::ResolutionBy;
  using scfa::view::ResolveScreen;
  using scfa::view::ScreenAbilities;
  using scfa::view::ScreenChoices;
  using scfa::view::ScreenPlan;
  using scfa::view::WhoShowsResolution;
  using scfa::view::WorldShareBy;

  constexpr Extent k4K{3840, 2160};
  constexpr Extent kFullHd{1920, 1080};

  [[nodiscard]] DisplayRecord At(
    const float scale
  )
  {
    DisplayRecord display;
    display.scale = scale;
    return display;
  }

  constexpr ScreenAbilities kFits{.fitsPicture = true, .largestShare = 2.0f};

  TEST(
    ResolveScreen,
    OneOfThreeBringsAResolutionToTheDisplay
  )
  {
    const ScreenChoices fullHd{.resolution = kFullHd};
    const ScreenChoices asked{.resolution = kFullHd, .switchesDisplay = true};
    EXPECT_EQ(WhoShowsResolution({}, kFits), ResolutionBy::Window);
    EXPECT_EQ(WhoShowsResolution(fullHd, kFits), ResolutionBy::Fit);
    EXPECT_EQ(WhoShowsResolution(asked, kFits), ResolutionBy::Display);
    EXPECT_EQ(WhoShowsResolution(fullHd, {}), ResolutionBy::Display) << "Direct3D 9";
    // macOS, whatever the player asked for.
    const ScreenAbilities keeps{.fitsPicture = true, .switchesDisplay = false};
    EXPECT_EQ(WhoShowsResolution(fullHd, keeps), ResolutionBy::World);
    EXPECT_EQ(WhoShowsResolution(asked, keeps), ResolutionBy::World);
    // Half a size is none.
    EXPECT_EQ(WhoShowsResolution({.resolution = {1920, 0}}, kFits), ResolutionBy::Window);
    EXPECT_EQ(WhoShowsResolution({.resolution = {-1920, 1080}}, kFits), ResolutionBy::Window);
  }

  /**
   * Each choice changes its own size and no other.
   */
  TEST(
    ResolveScreen,
    AChoiceChangesItsOwnSizeAlone
  )
  {
    const ScreenPlan whole = ResolveScreen({}, At(1.5f), kFits, k4K);
    EXPECT_EQ(whole.spaces.Picture(), k4K);
    EXPECT_FALSE(whole.spaces.Fitted());
    EXPECT_FLOAT_EQ(whole.worldShare, 1.0f);
    EXPECT_FLOAT_EQ(whole.interfaceScale, 1.5f);

    const ScreenPlan smaller = ResolveScreen({.resolution = kFullHd}, At(1.5f), kFits, k4K);
    EXPECT_EQ(smaller.spaces.Window(), k4K);
    EXPECT_EQ(smaller.spaces.Picture(), kFullHd);
    EXPECT_EQ(smaller.resolutionBy, ResolutionBy::Fit);
    EXPECT_FLOAT_EQ(smaller.worldShare, 1.0f);
    EXPECT_FLOAT_EQ(smaller.interfaceScale, 1.5f) << "a resolution does not enlarge the interface";

    const ScreenPlan half = ResolveScreen({.worldShare = 0.5f}, At(1.5f), kFits, k4K);
    EXPECT_EQ(half.spaces, whole.spaces);
    EXPECT_FLOAT_EQ(half.worldShare, 0.5f);
    EXPECT_EQ(half.worldShareBy, WorldShareBy::Choice);
    EXPECT_FLOAT_EQ(half.interfaceScale, 1.5f);

    ScreenPlan larger = ResolveScreen({}, At(2.0f), kFits, k4K);
    EXPECT_FLOAT_EQ(larger.interfaceScale, 2.0f);
    larger.interfaceScale = whole.interfaceScale;
    EXPECT_EQ(larger, whole);
  }

  /**
   * 3D resolution is a share of the picture, also where the resolution is that of the 3D picture alone.
   */
  TEST(
    ResolveScreen,
    TheWorldIsAShareOfThePicture
  )
  {
    const ScreenAbilities keeps{.switchesDisplay = false, .largestShare = 2.0f};
    const ScreenPlan alone = ResolveScreen({.resolution = kFullHd}, At(1.0f), keeps, k4K);
    EXPECT_EQ(alone.resolutionBy, ResolutionBy::World);
    EXPECT_EQ(alone.spaces.Picture(), k4K);
    EXPECT_FLOAT_EQ(alone.worldShare, 0.5f);
    EXPECT_FLOAT_EQ(ResolveScreen({.resolution = kFullHd, .worldShare = 0.5f}, {}, keeps, k4K).worldShare, 0.25f);

    // Default: 75 % above Full HD, all of it up to there, and of HDR lighting always.
    const ScreenChoices byDefault{.worldShare = -1.0f};
    const ScreenPlan usual = ResolveScreen(byDefault, {}, kFits, k4K);
    EXPECT_FLOAT_EQ(usual.worldShare, 0.75f);
    EXPECT_EQ(usual.worldShareBy, WorldShareBy::Default);
    EXPECT_FLOAT_EQ(ResolveScreen(byDefault, {}, kFits, kFullHd).worldShare, 1.0f);
    EXPECT_FLOAT_EQ(ResolveScreen({.resolution = kFullHd, .worldShare = -1.0f}, {}, kFits, k4K).worldShare, 1.0f);
    EXPECT_FLOAT_EQ(ResolveScreen(byDefault, {}, {.defaultIsWhole = true}, k4K).worldShare, 1.0f);

    const ScreenPlan automatic = ResolveScreen({.worldShare = 0.0f}, {}, kFits, k4K);
    EXPECT_NEAR(automatic.worldShare, 0.425f, 0.001f);
    EXPECT_EQ(automatic.worldShareBy, WorldShareBy::Automatic);

    // No more than the card takes, and never less than the picture for it: a small one in a large window too.
    const ScreenPlan most = ResolveScreen({.worldShare = 2.0f}, {}, {.largestShare = 1.5f}, k4K);
    EXPECT_FLOAT_EQ(most.worldShare, 1.5f);
    EXPECT_EQ(most.worldShareBy, WorldShareBy::Card);
    const ScreenPlan small = ResolveScreen({.resolution = kFullHd, .worldShare = 2.0f}, {}, kFits, k4K);
    EXPECT_FLOAT_EQ(small.worldShare, 2.0f);
    EXPECT_EQ(small.worldShareBy, WorldShareBy::Choice);
    EXPECT_FLOAT_EQ(ResolveScreen({}, {}, {.largestShare = 0.3f}, k4K).worldShare, 1.0f);
    EXPECT_EQ(ResolveScreen({.adaptive = true}, {}, kFits, k4K).worldShareBy, WorldShareBy::Adaptive);
  }

  /**
   * What a display, a profile or a window that is not there yet can say.
   */
  TEST(
    ResolveScreen,
    NonsenseGivesAPlanThatCanBeDrawn
  )
  {
    for (const Extent window : {Extent{0, 0}, Extent{1, 1}, Extent{-5, 20}, k4K}) {
      for (const Extent resolution : {Extent{0, 0}, Extent{1, 1}, Extent{100'000, 1}, kFullHd}) {
        for (const float share : {-1.0f, 0.0f, 1.0e-9f, 1.0e9f, std::numeric_limits<float>::quiet_NaN()}) {
          for (const bool switches : {false, true}) {
            const ScreenAbilities can{.fitsPicture = true, .switchesDisplay = switches, .largestShare = share};
            const ScreenPlan plan =
              ResolveScreen({.resolution = resolution, .worldShare = share}, At(share), can, window);
            EXPECT_GT(plan.worldShare, 0.0f);
            EXPECT_LE(plan.worldShare, 2.0f);
            EXPECT_GT(plan.interfaceScale, 0.0f);
            EXPECT_EQ(plan.spaces.Fitted(), plan.resolutionBy == ResolutionBy::Fit);
          }
        }
      }
    }
  }

  TEST(
    ResolveScreen,
    TheLineForTheLogNamesEachSizeAndItsReason
  )
  {
    EXPECT_EQ(
      Describe(ResolveScreen({.resolution = {1440, 1080}, .worldShare = -1.0f}, At(1.5f), kFits, k4K)),
      "window 3840x2160; picture 1440x1080 (the resolution chosen) at 480,0 2880x2160; world 100 % (Default); "
      "interface at Auto 150 % (the display's scale)"
    );
    EXPECT_EQ(
      Describe(ResolveScreen({.adaptive = true}, {}, {}, kFullHd)),
      "window 1920x1080; picture 1920x1080 (the window's); world 100 % (at most, Adaptive); interface at Auto 100 % "
      "(the display's scale)"
    );
  }
} // namespace
