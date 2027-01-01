// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The interface's kept blocks (moho/ui/UiKeptBlocks.h): whatever changes, a pass draws what visiting every control
// would, and unchanged controls are not visited.

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ui/UiKeptBlocks.h"

namespace
{
  using namespace moho;

  struct Control
  {
    int look = 0;
    bool keepable = true;
    bool breaksDraw = false; // what follows it is in another draw
    bool draws = true;
    bool visited = true; // false: passed over, as under an empty clip
    std::uint32_t changed = 0u;
    std::uint32_t block = 0u;

    void Change(
      const int to
    )
    {
      look = to;
      changed = gUiKeptFrame;
      if (block != 0u) {
        UI_KeptBlockStale(block);
        block = 0u;
      }
    }
  };

  struct Content final : UiKeptContent
  {
    std::vector<int> looks;
    int draw = 0;
  };

  class Screen final : public UiKeptClient
  {
  public:
    explicit Screen(
      const std::size_t count
    )
      : controls(count)
    {
      for (std::size_t i = 0; i < count; ++i) {
        controls[i].look = static_cast<int>(i);
      }
      key.generation = 1u;
    }

    std::unique_ptr<UiKeptContent> Make() override
    {
      return std::make_unique<Content>();
    }
    bool Append(
      UiKeptContent& content
    ) override
    {
      Content& into = static_cast<Content&>(content);
      if (!into.looks.empty() && into.draw != mDraw) {
        return false;
      }
      into.draw = mDraw;
      into.looks.push_back(mLast);
      return true;
    }
    bool Usable(
      const UiKeptContent&
    ) override
    {
      return !refuse;
    }
    void Draw(
      const UiKeptContent& content
    ) override
    {
      const std::vector<int>& looks = static_cast<const Content&>(content).looks;
      drawn.insert(drawn.end(), looks.begin(), looks.end());
    }
    bool Matches(
      const UiKeptContent& content,
      std::size_t& at
    ) override
    {
      const std::vector<int>& looks = static_cast<const Content&>(content).looks;
      return !mDrew || (at < looks.size() && looks[at++] == mLast);
    }
    bool Complete(
      const UiKeptContent& content,
      const std::size_t at
    ) override
    {
      return at == static_cast<const Content&>(content).looks.size();
    }

    /**
     * One pass; returns how many controls were visited.
     */
    std::size_t Pass(
      const bool verify = false
    )
    {
      ++gUiKeptFrame;
      drawn.clear();
      mDraw = 0;
      key.epoch = UI_KeptEpoch();
      plan.Begin(key, gUiKeptFrame, verify);
      std::size_t visits = 0u;
      for (std::size_t i = 0;; ++i) {
        for (std::size_t past = plan.Next(i, *this); past != i; past = plan.Next(i, *this)) {
          i = past;
        }
        if (i >= controls.size()) {
          break;
        }
        Control& control = controls[i];
        if (!control.visited) {
          continue;
        }
        ++visits;
        mDrew = control.draws;
        if (mDrew) {
          drawn.push_back(control.look);
        }
        mLast = control.look;
        if (onVisit) {
          onVisit(i);
        }
        plan.Visited(i, control.block, control.changed, control.keepable && plan.Records(i), *this);
        mDraw += control.breaksDraw ? 1 : 0;
      }
      plan.End(*this);
      return visits;
    }

    [[nodiscard]] bool Right() const
    {
      if (drawn.size() != controls.size()) {
        return false;
      }
      for (std::size_t i = 0; i < controls.size(); ++i) {
        if (drawn[i] != controls[i].look) {
          return false;
        }
      }
      return true;
    }

    std::vector<Control> controls;
    std::vector<int> drawn;
    UiKeptPlan plan;
    UiKeptKey key;
    bool refuse = false;
    void (*onVisit)(std::size_t) = nullptr;

  private:
    int mLast = 0;
    bool mDrew = true;
    int mDraw = 0;
  };

  void Settle(
    Screen& screen
  )
  {
    for (std::uint32_t i = 0; i < UiKeptPlan::kSettledFrames + UiKeptPlan::kRebuildFrames; ++i) {
      (void)screen.Pass();
    }
  }
} // namespace

TEST(
  UiKeptBlocks,
  AnUnchangedScreenIsOneBlock
)
{
  Screen screen(100u);
  Settle(screen);
  EXPECT_EQ(screen.Pass(), 0u);
  EXPECT_TRUE(screen.Right());
  EXPECT_EQ(screen.plan.BlockCount(), 1u);
}

TEST(
  UiKeptBlocks,
  AChangeRebuildsItsBlockAroundIt
)
{
  Screen screen(100u);
  Settle(screen);
  (void)screen.Pass();
  screen.controls[50].Change(1000);
  EXPECT_EQ(screen.Pass(), 100u);
  EXPECT_TRUE(screen.Right());
  EXPECT_EQ(screen.Pass(), 1u); // only the changed one, between two blocks
  EXPECT_TRUE(screen.Right());
  EXPECT_EQ(screen.plan.BlockCount(), 2u);
  Settle(screen);
  EXPECT_EQ(screen.Pass(), 0u); // kept again once it settled
  EXPECT_TRUE(screen.Right());
}

TEST(
  UiKeptBlocks,
  AControlChangingEachFrameCostsOnlyItself
)
{
  Screen screen(200u);
  std::size_t visits = 0u;
  for (int frame = 0; frame < 2000; ++frame) {
    screen.controls[120].Change(5000 + frame);
    visits += screen.Pass();
    ASSERT_TRUE(screen.Right()) << frame;
  }
  // besides the first frames, one visit a frame and a whole pass each kRebuildFrames
  EXPECT_LT(visits, 2000u + (200u * (2000u / UiKeptPlan::kRebuildFrames + 4u)));
}

TEST(
  UiKeptBlocks,
  WhatCantBeKeptIsVisited
)
{
  Screen screen(60u);
  screen.controls[20].keepable = false;
  screen.controls[23].keepable = false; // two between them: too few for a block
  Settle(screen);
  std::size_t visits = 60u;
  for (std::uint32_t i = 0; i < UiKeptPlan::kRebuildFrames; ++i) {
    visits = std::min(visits, screen.Pass());
    ASSERT_TRUE(screen.Right());
  }
  EXPECT_EQ(visits, 4u);
}

TEST(
  UiKeptBlocks,
  ABlockStaysInOneDraw
)
{
  Screen screen(40u);
  screen.controls[19].breaksDraw = true;
  Settle(screen);
  EXPECT_EQ(screen.Pass(), 0u);
  EXPECT_TRUE(screen.Right());
  EXPECT_EQ(screen.plan.BlockCount(), 2u);
}

TEST(
  UiKeptBlocks,
  ANewKeyOrARefusalVisitsAll
)
{
  Screen screen(50u);
  Settle(screen);
  screen.key.generation = 2u;
  std::swap(screen.controls[3], screen.controls[40]);
  EXPECT_EQ(screen.Pass(), 50u);
  EXPECT_TRUE(screen.Right());
  Settle(screen);
  EXPECT_EQ(screen.Pass(), 0u);
  screen.refuse = true;
  EXPECT_EQ(screen.Pass(), 50u);
  EXPECT_TRUE(screen.Right());
  screen.refuse = false;
  Settle(screen);
  UI_KeptBlocksStale();
  EXPECT_EQ(screen.Pass(), 50u);
  EXPECT_TRUE(screen.Right());
}

TEST(
  UiKeptBlocks,
  AnEpochThatMovesInThePassStopsTheReplay
)
{
  Screen screen(50u);
  screen.controls[10].keepable = false;
  Settle(screen);
  while (screen.Pass() != 1u) {}
  // drawing control 10 starts an atlas over: the block after it may not be drawn from its old places
  screen.onVisit = [](const std::size_t index) {
    if (index == 10u) {
      UI_KeptBlocksStale();
    }
  };
  EXPECT_EQ(screen.Pass(), 40u);
  EXPECT_TRUE(screen.Right());
}

TEST(
  UiKeptBlocks,
  VerifyFindsAChangeNobodyReported
)
{
  Screen screen(50u);
  Settle(screen);
  EXPECT_EQ(screen.Pass(true), 50u);
  EXPECT_EQ(screen.plan.Mismatches(), 0u);
  screen.controls[7].look = 777; // no Change: what the check is for
  EXPECT_EQ(screen.Pass(true), 50u);
  EXPECT_EQ(screen.plan.Mismatches(), 1u);
  (void)screen.Pass();
  EXPECT_TRUE(screen.Right());
}

TEST(
  UiKeptBlocks,
  VerifyFindsWhatIsLeftAtTheEndOfABlock
)
{
  for (const bool visited : {true, false}) {
    for (const std::size_t gone : {std::size_t{19u}, std::size_t{49u}}) { // the end of a block, of the list
      Screen screen(50u);
      screen.controls[19].breaksDraw = true;
      Settle(screen);
      EXPECT_EQ(screen.Pass(true), 50u);
      EXPECT_EQ(screen.plan.Mismatches(), 0u);
      EXPECT_EQ(screen.plan.Compared(), 50u);
      screen.controls[gone].draws = false; // it draws nothing any more, or isn't visited (an empty clip)
      screen.controls[gone].visited = visited;
      (void)screen.Pass(true);
      EXPECT_EQ(screen.plan.Mismatches(), 1u) << gone << visited;
    }
  }
}

/**
 * A control a transition has faded to nothing is passed over by the draw pass. Visited as one that can't be kept, it
 * ends the block before it and is drawn when it returns; passed over without a visit, a block reaches over it.
 */
TEST(
  UiKeptBlocks,
  AControlPassedOverReturnsOnlyIfItWasVisitedMeanwhile
)
{
  for (const bool visitedMeanwhile : {true, false}) {
    Screen screen(30u);
    Control& faded = screen.controls[10];
    faded.draws = false;
    faded.keepable = false;
    faded.visited = visitedMeanwhile;
    Settle(screen);
    faded.draws = true; // it fades back in: still under its transition, so not keepable, and it reported no change
    faded.visited = true;
    (void)screen.Pass();
    EXPECT_EQ(screen.Right(), visitedMeanwhile);
    if (visitedMeanwhile) {
      EXPECT_EQ(screen.Pass(true), 30u);
      EXPECT_EQ(screen.plan.Mismatches(), 0u);
    }
  }
}

TEST(
  UiKeptBlocks,
  RandomChangesDrawAsVisitingEveryControl
)
{
  std::mt19937 random(20261223u);
  Screen first(150u);
  Screen second(80u); // another pass sharing the block ids
  for (Screen* const screen : {&first, &second}) {
    for (Control& control : screen->controls) {
      control.keepable = random() % 20u != 0u;
      control.breaksDraw = random() % 30u == 0u;
    }
  }
  std::size_t visits = 0u;
  constexpr int kFrames = 20000;
  for (int frame = 0; frame < kFrames; ++frame) {
    for (Screen* const screen : {&first, &second}) {
      if (random() % 10u == 0u) {
        screen->controls[random() % screen->controls.size()].Change(static_cast<int>(random() % 100000u));
      }
      if (random() % 700u == 0u) {
        ++screen->key.generation;
        std::swap(
          screen->controls[random() % screen->controls.size()], screen->controls[random() % screen->controls.size()]
        );
      }
      if (random() % 900u == 0u) {
        UI_KeptBlocksStale();
      }
      screen->refuse = random() % 300u == 0u;
      const std::size_t now = screen->Pass(random() % 50u == 0u);
      visits += screen == &first ? now : 0u;
      ASSERT_TRUE(screen->Right()) << frame;
      ASSERT_EQ(screen->plan.Mismatches(), 0u) << frame;
    }
  }
  EXPECT_LT(visits, static_cast<std::size_t>(kFrames) * 150u / 2u);
}
