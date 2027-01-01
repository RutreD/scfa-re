// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The display's modes as the options list them (platform/DisplayModes.h), with displays that are only numbers here.

#include <limits>
#include <vector>

#include <gtest/gtest.h>

#include "platform/DisplayModes.h"
#include "platform/PictureSizes.h"
#include "platform/RefreshRate.h"

namespace
{
  using platform::window::DisplayMode;
  using platform::window::ShownRate;
  using platform::window::WholeHz;
  using platform::window::WithModeInUse;

  const std::vector<DisplayMode> kListed = {{3840, 2160, 60}, {2560, 1440, 60}, {1920, 1080, 165}};

  bool Has(
    const std::vector<DisplayMode>& modes,
    const DisplayMode& wanted
  )
  {
    for (const DisplayMode& mode : modes) {
      if (
        mode.width == wanted.width && mode.height == wanted.height && mode.refreshHz == wanted.refreshHz &&
        mode.pixelsPerUnit == wanted.pixelsPerUnit
      ) {
        return true;
      }
    }
    return false;
  }

  TEST(
    DisplayModes,
    TheModeInUseIsListedWhenTheSystemDoesNotNameIt
  )
  {
    for (const DisplayMode& own :
         {DisplayMode{3840, 2160, 165}, DisplayMode{3200, 1800, 60}, DisplayMode{1720, 720, 100}}) {
      const std::vector<DisplayMode> modes = WithModeInUse(kListed, own);
      EXPECT_EQ(modes.size(), kListed.size() + 1u);
      EXPECT_TRUE(Has(modes, own)) << own.width << "x" << own.height << " at " << own.refreshHz;
    }
    EXPECT_TRUE(Has(WithModeInUse({}, {3840, 2160, 120}), {3840, 2160, 120})); // a system that lists none
  }

  TEST(
    DisplayModes,
    AModeTheSystemNamesIsListedOnce
  )
  {
    EXPECT_EQ(WithModeInUse(kListed, {2560, 1440, 60}).size(), kListed.size());
    EXPECT_EQ(WithModeInUse(kListed, {}).size(), kListed.size()); // no display known
  }

  TEST(
    DisplayModes,
    ARateTheSystemDoesNotTellAddsNoSecondEntry
  )
  {
    EXPECT_EQ(WithModeInUse(kListed, {1920, 1080, 0}).size(), kListed.size());
    EXPECT_TRUE(Has(WithModeInUse(kListed, {1512, 982, 0}), {1512, 982, 0}));
  }

  /**
   * A profile's 1920,1080,0 from a display that told no rate, on a display that lists 1920x1080 at 165 Hz.
   */
  TEST(
    DisplayModes,
    TheProfilesModeIsListedUnderItsOwnKey
  )
  {
    using platform::window::WithHeldMode;
    EXPECT_TRUE(Has(WithHeldMode(kListed, {1920, 1080, 0}), {1920, 1080, 0}));
    EXPECT_TRUE(Has(WithHeldMode(kListed, {3840, 2160, 165}), {3840, 2160, 165}));
    EXPECT_EQ(WithHeldMode(kListed, {2560, 1440, 60}).size(), kListed.size());
    EXPECT_EQ(WithHeldMode(kListed, {}).size(), kListed.size()); // borderless or windowed
  }

  TEST(
    DisplayModes,
    ASharpModeIsAnotherThanThePlainOneOfItsSize
  )
  {
    EXPECT_TRUE(Has(WithModeInUse(kListed, {1920, 1080, 165, 2.0f}), {1920, 1080, 165, 2.0f}));
  }

  /**
   * The list on macOS has sizes in pixels: a scaled mode of the player's own arrives there as the picture it is.
   */
  TEST(
    DisplayModes,
    AScaledModeOfThePlayersOwnGivesItsPictureSize
  )
  {
    const std::vector<DisplayMode> sizes =
      platform::window::PictureSizes(WithModeInUse(kListed, {3008, 1692, 165, 2.0f}), {});
    ASSERT_FALSE(sizes.empty());
    EXPECT_EQ(sizes.front().width, 6016);
    EXPECT_EQ(sizes.front().height, 3384);
  }

  TEST(
    DisplayModes,
    TheListsAreMadeAnewForAChangeAndForAStateThatMissedIt
  )
  {
    const int menu = 0;
    const int match = 0;
    platform::window::DisplayListsDue due;
    EXPECT_FALSE(due.Take(0u, 1, &menu)); // the lists of the start
    EXPECT_FALSE(due.Take(0u, 1, &match));
    EXPECT_FALSE(due.Take(0u, 1, &menu)); // no change yet: nobody has missed one

    EXPECT_FALSE(due.Take(0u, 1, &match));
    EXPECT_TRUE(due.Take(1u, 1, &match)); // a monitor is plugged in during the match
    EXPECT_FALSE(due.Take(1u, 1, &match));
    EXPECT_TRUE(due.Take(1u, 1, &menu)); // the menu comes back and has not seen it
    EXPECT_FALSE(due.Take(1u, 1, &menu));

    platform::window::DisplayListsDue early;
    EXPECT_TRUE(early.Take(2u, 1, &menu)); // changes between the start's lists and the first frame
  }

  /**
   * With Display on Automatic the list is that of the display the window is on, and no display event tells of a move.
   */
  TEST(
    DisplayModes,
    TheListsAreMadeAnewWhenTheWindowMovesToAnotherDisplay
  )
  {
    const int menu = 0;
    const int match = 0;
    platform::window::DisplayListsDue due;
    EXPECT_FALSE(due.Take(0u, 1, &menu));
    EXPECT_TRUE(due.Take(0u, 2, &menu));
    EXPECT_FALSE(due.Take(0u, 2, &menu));
    EXPECT_FALSE(due.Take(0u, 0, &menu)); // a display chosen by name, or an unknown one, is no move
    EXPECT_FALSE(due.Take(0u, 2, &menu));

    platform::window::DisplayListsDue inMatch;
    EXPECT_FALSE(inMatch.Take(0u, 1, &menu));
    EXPECT_FALSE(inMatch.Take(0u, 1, &match));
    EXPECT_TRUE(inMatch.Take(0u, 2, &match)); // the window moves during the match
    EXPECT_TRUE(inMatch.Take(0u, 2, &menu));  // the menu comes back and has not seen it
    EXPECT_FALSE(inMatch.Take(0u, 2, &menu));
  }

  /**
   * On macOS a tool such as BetterDisplay runs a display at 120 or 164.99 Hz while its mode goes on saying 60 (issue
   * #1190). The rate of the mode counted then.
   */
  TEST(
    RefreshRate,
    TheScreenIsBelievedAndNotItsMode
  )
  {
    EXPECT_DOUBLE_EQ(ShownRate(1.0 / 120.0, 60.0), 120.0);
    EXPECT_DOUBLE_EQ(ShownRate(1.0 / 164.99, 60.0), 164.99);
    EXPECT_DOUBLE_EQ(ShownRate(1.0 / 60.0, 120.0), 60.0);
  }

  TEST(
    RefreshRate,
    TheModeStandsInWhereTheScreenSaysNothing
  )
  {
    EXPECT_DOUBLE_EQ(ShownRate(0.0, 59.94), 59.94);
    EXPECT_DOUBLE_EQ(ShownRate(0.0, 0.0), 0.0);
    EXPECT_DOUBLE_EQ(ShownRate(std::numeric_limits<double>::infinity(), 60.0), 60.0);
  }

  TEST(
    RefreshRate,
    ADeviceTakesAWholeNumber
  )
  {
    EXPECT_EQ(WholeHz(59.94), 60U);
    EXPECT_EQ(WholeHz(164.99), 165U);
    EXPECT_EQ(WholeHz(0.0), 0U);
  }
} // namespace
