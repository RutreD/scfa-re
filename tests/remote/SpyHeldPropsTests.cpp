// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which props the view frames' spy lets a view hold (src/headless/SpyHeldProps.h): a destroyed one only while the view
// has held it since it could see it. The facts are made by hand, without a sim.

#include <cstdint>

#include <gtest/gtest.h>

#include "headless/SpyHeldProps.h"

namespace
{
  using scfa::headless::CSpyHeldProps;
  using scfa::remote::SEntityFacts;
  using EKind = SEntityFacts::EKind;

  constexpr std::uint32_t kTree = 0x2FF00001u;
  constexpr std::uint32_t kWreck = 0x2FF00002u;
  constexpr SEntityFacts kLiving{.kind = EKind::Prop};
  constexpr SEntityFacts kDestroyed{.kind = EKind::Prop, .destroyed = true};
} // namespace

TEST(
  SpyHeldProps,
  APropTheViewHeldStaysAfterItIsDestroyed
)
{
  CSpyHeldProps view;
  EXPECT_TRUE(view.MayHold(kTree, kLiving, true));
  view.EndBeat();
  EXPECT_TRUE(view.MayHold(kTree, kDestroyed, false));
  view.EndBeat();
  for (int beat = 0; beat < 50; ++beat) {
    EXPECT_TRUE(view.MayHoldGone(kTree)) << beat << " beats after it left the sim";
    view.EndBeat();
  }
}

TEST(
  SpyHeldProps,
  APropThatComesWhenItIsDestroyedIsAFinding
)
{
  CSpyHeldProps view;
  EXPECT_TRUE(view.MayHold(kTree, kLiving, true));
  view.EndBeat();
  // It stays one on every later beat: a view doesn't earn a record by having been given it.
  EXPECT_FALSE(view.MayHold(kWreck, kDestroyed, false));
  view.EndBeat();
  EXPECT_FALSE(view.MayHold(kWreck, kDestroyed, false));
  view.EndBeat();
  EXPECT_FALSE(view.MayHoldGone(kWreck));
}

TEST(
  SpyHeldProps,
  APropHiddenWhileItLivesIsAFindingAlsoOnceDestroyed
)
{
  CSpyHeldProps view;
  EXPECT_FALSE(view.MayHold(kWreck, kLiving, false));
  view.EndBeat();
  EXPECT_FALSE(view.MayHold(kWreck, kDestroyed, false));
  view.EndBeat();
  // One the view saw first and that is hidden from it now has to leave the view while it lives.
  EXPECT_TRUE(view.MayHold(kTree, kLiving, true));
  view.EndBeat();
  EXPECT_FALSE(view.MayHold(kTree, kLiving, false));
}

TEST(
  SpyHeldProps,
  APropThatLeftTheViewDoesNotComeBackDestroyed
)
{
  CSpyHeldProps view;
  EXPECT_TRUE(view.MayHold(kTree, kLiving, true));
  view.EndBeat();
  view.EndBeat(); // a beat without it
  EXPECT_FALSE(view.MayHold(kTree, kDestroyed, false));
  EXPECT_FALSE(view.MayHoldGone(kTree));
}

TEST(
  SpyHeldProps,
  NothingElseMayStayOutsideTheView
)
{
  for (const EKind kind : {EKind::Plain, EKind::Unit, EKind::Blip}) {
    CSpyHeldProps view;
    EXPECT_TRUE(view.MayHold(7u, {.kind = kind}, true));
    view.EndBeat();
    EXPECT_FALSE(view.MayHold(7u, {.kind = kind}, false)) << static_cast<int>(kind);
    EXPECT_FALSE(view.MayHold(7u, {.kind = kind, .destroyed = true}, false)) << static_cast<int>(kind);
  }
}
