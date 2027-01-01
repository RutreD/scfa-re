// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which graphics card a renderer draws on (src/scfa/gal/backends/common/AdapterPick.h, issue #566).
#include "scfa/gal/backends/common/AdapterPick.h"

#include <gtest/gtest.h>

namespace
{
  using scfa::gal::AdapterCandidate;
  using scfa::gal::PickAdapter;

  /**
   * A laptop as the Vulkan loader often lists it: the integrated GPU first.
   */
  std::vector<AdapterCandidate> Laptop()
  {
    return {
      AdapterCandidate{"AMD Radeon Graphics (RADV REMBRANDT)", false, true},
      AdapterCandidate{"NVIDIA GeForce RTX 5070 Laptop GPU", true, true},
    };
  }
} // namespace

TEST(
  AdapterPick,
  AutomaticTakesTheDiscreteCardEvenWhenTheIntegratedOneIsListedFirst
)
{
  // `/adapter` not given: DeviceContext::mAdapter is 0, which must not count as a choice of card 0.
  const auto pick = PickAdapter(Laptop(), false, 0, "", true);
  EXPECT_EQ(pick.index, 1);
  EXPECT_FALSE(pick.nameMissing);
}

TEST(
  AdapterPick,
  AdapterSwitchChoosesByIndex
)
{
  EXPECT_EQ(PickAdapter(Laptop(), true, 0, "", true).index, 0);
  EXPECT_EQ(PickAdapter(Laptop(), true, 1, "", true).index, 1);
}

TEST(
  AdapterPick,
  AdapterSwitchPastTheListFallsBackToAutomatic
)
{
  EXPECT_EQ(PickAdapter(Laptop(), true, 7, "", true).index, 1);
}

TEST(
  AdapterPick,
  OptionChoosesByName
)
{
  const auto pick = PickAdapter(Laptop(), false, 0, "AMD Radeon Graphics (RADV REMBRANDT)", true);
  EXPECT_EQ(pick.index, 0);
  EXPECT_FALSE(pick.nameMissing);
}

TEST(
  AdapterPick,
  AMissingNameIsReportedAndAutomaticChooses
)
{
  const auto pick = PickAdapter(Laptop(), false, 0, "A card from another PC", true);
  EXPECT_EQ(pick.index, 1);
  EXPECT_TRUE(pick.nameMissing);
}

TEST(
  AdapterPick,
  ACardThatCannotDrawIsSkipped
)
{
  std::vector<AdapterCandidate> cards = Laptop();
  cards[1].usable = false; // the discrete card can't present to the window
  EXPECT_EQ(PickAdapter(cards, false, 0, "", true).index, 0);
  EXPECT_EQ(PickAdapter(cards, true, 1, "", true).index, 0);
  EXPECT_EQ(PickAdapter(cards, false, 0, cards[1].name, true).index, 0);
}

TEST(
  AdapterPick,
  WithoutDiscretePreferenceTheFirstUsableCardIsTaken
)
{
  // Older DXGI factories cannot rank the adapters.
  EXPECT_EQ(PickAdapter(Laptop(), false, 0, "", false).index, 0);
}

TEST(
  AdapterPick,
  AutomaticUsesTheDxgiPreferenceWithoutChangingExplicitChoices
)
{
  const std::vector<AdapterCandidate> cards = {{"Integrated"}, {"Discrete"}};
  EXPECT_EQ(PickAdapter(cards, false, 0, "", false, 1).index, 1);
  EXPECT_EQ(PickAdapter(cards, true, 0, "", false, 1).index, 0);
  EXPECT_EQ(PickAdapter(cards, false, 0, "Integrated", false, 1).index, 0);
  EXPECT_EQ(PickAdapter(cards, true, 1, "Integrated", false, 0).index, 1);
}

TEST(
  AdapterPick,
  MissingChoicesUseTheDxgiPreferenceWhenAvailable
)
{
  std::vector<AdapterCandidate> cards = {{"Integrated"}, {"Discrete"}};
  const auto pick = PickAdapter(cards, false, 0, "Old card", false, 1);
  EXPECT_TRUE(pick.nameMissing);
  EXPECT_EQ(pick.index, 1);
  EXPECT_EQ(PickAdapter(cards, true, 7, "", false, 1).index, 1);
  EXPECT_EQ(PickAdapter(cards, false, 0, "", false, 7).index, 0);
  cards[1].usable = false;
  EXPECT_EQ(PickAdapter(cards, false, 0, "", false, 1).index, 0);
}

TEST(
  AdapterPick,
  NoUsableCardIsMinusOne
)
{
  std::vector<AdapterCandidate> cards = Laptop();
  cards[0].usable = false;
  cards[1].usable = false;
  EXPECT_EQ(PickAdapter(cards, false, 0, "", true).index, -1);
  EXPECT_EQ(PickAdapter({}, false, 0, "", true).index, -1);
}
