// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host test of the native layout of ui.lua (src/moho/ui/UiLayoutSolver): each rule gives what LayoutHelpers and
// ui.lua's Place give (floor(units * scale) offsets, a zero offset taking the parent's edge as it is, centring with
// and without an offset, Maui's defaults for the edge or size no rule sets), nodes placed in a group, and a circle of
// rules refused.

#include <gtest/gtest.h>

#include <vector>

#include "moho/ui/UiLayoutSolver.h"

namespace
{
  using moho::ui::SolveUiLayout;
  using moho::ui::UiLayoutAxis;
  using moho::ui::UiLayoutNode;
  using moho::ui::UiLayoutRect;
  using Near = UiLayoutAxis::Near;
  using Far = UiLayoutAxis::Far;

  constexpr int kX = 0;
  constexpr int kY = 1;

  UiLayoutRect Root(
    const float left,
    const float top,
    const float width,
    const float height
  )
  {
    UiLayoutRect root;
    root.nearEdge[kX] = left;
    root.nearEdge[kY] = top;
    root.size[kX] = width;
    root.size[kY] = height;
    root.farEdge[kX] = left + width;
    root.farEdge[kY] = top + height;
    return root;
  }
} // namespace

// UI.Dialog's example: a 200-unit button 26 units in from the right and 22 from the bottom, and a 120-unit one 12
// units left of it, at scale 1.25 in a 520 x 220 panel at (100, 50).
TEST(
  UiLayoutSolver,
  EdgesAndGapsRoundAsLayoutHelpers
)
{
  std::vector<UiLayoutNode> nodes(2);
  UiLayoutAxis& yesX = nodes[0].axis[kX];
  yesX.farRule = Far::ParentIn;
  yesX.farOffset = 26.0f;
  yesX.sizeGiven = true;
  yesX.size = 200.0f;
  UiLayoutAxis& yesY = nodes[0].axis[kY];
  yesY.farRule = Far::ParentIn;
  yesY.farOffset = 22.0f;
  yesY.inputSize = 30.0f;
  UiLayoutAxis& cancelX = nodes[1].axis[kX];
  cancelX.farRule = Far::NodeNearMinus;
  cancelX.farNode = 0;
  cancelX.farOffset = 12.0f;
  cancelX.sizeGiven = true;
  cancelX.size = 120.0f;
  UiLayoutAxis& cancelY = nodes[1].axis[kY];
  cancelY.farRule = Far::ParentIn;
  cancelY.farOffset = 22.0f;
  cancelY.inputSize = 30.0f;

  std::vector<UiLayoutRect> out;
  ASSERT_TRUE(SolveUiLayout(nodes, Root(100.0f, 50.0f, 520.0f, 220.0f), 1.25f, out));
  // right: floor(620 - 32.5) = 587; width floor(250) = 250; left by Maui's default 587 - 250
  EXPECT_EQ(out[0].farEdge[kX], 587.0f);
  EXPECT_EQ(out[0].size[kX], 250.0f);
  EXPECT_EQ(out[0].nearEdge[kX], 337.0f);
  // bottom: floor(270 - 27.5) = 242; height is the control's own; top = 242 - 30
  EXPECT_EQ(out[0].farEdge[kY], 242.0f);
  EXPECT_EQ(out[0].nearEdge[kY], 212.0f);
  // leftOf: 337 - floor(15) = 322; width floor(150)
  EXPECT_EQ(out[1].farEdge[kX], 322.0f);
  EXPECT_EQ(out[1].nearEdge[kX], 172.0f);
}

TEST(
  UiLayoutSolver,
  ZeroOffsetKeepsTheParentEdgeAndNonzeroFloors
)
{
  std::vector<UiLayoutNode> nodes(2);
  nodes[0].axis[kX].nearRule = Near::ParentIn; // left = 0: the parent's edge, not floored
  nodes[0].axis[kX].inputSize = 10.0f;
  nodes[0].axis[kY].nearRule = Near::ParentIn;
  nodes[0].axis[kY].nearOffset = 3.0f; // floor(20.5 + 3.75) = 24
  nodes[0].axis[kY].inputSize = 10.0f;
  nodes[1].axis[kX].farRule = Far::ParentIn; // right = 0
  nodes[1].axis[kX].inputSize = 5.0f;
  nodes[1].axis[kY].nearRule = Near::ParentFarMinus; // topFromBottom 4: bottom - floor(5)
  nodes[1].axis[kY].nearOffset = 4.0f;
  nodes[1].axis[kY].inputSize = 2.0f;

  std::vector<UiLayoutRect> out;
  ASSERT_TRUE(SolveUiLayout(nodes, Root(10.25f, 20.5f, 100.0f, 50.0f), 1.25f, out));
  EXPECT_EQ(out[0].nearEdge[kX], 10.25f);
  EXPECT_EQ(out[0].farEdge[kX], 20.25f);
  EXPECT_EQ(out[0].nearEdge[kY], 24.0f);
  EXPECT_EQ(out[1].farEdge[kX], 110.25f);
  EXPECT_EQ(out[1].nearEdge[kX], 105.25f);
  EXPECT_EQ(out[1].nearEdge[kY], 65.5f); // 70.5 - 5
  EXPECT_EQ(out[1].farEdge[kY], 67.5f);
}

TEST(
  UiLayoutSolver,
  CentringWithAndWithoutOffsetAndOnANode
)
{
  std::vector<UiLayoutNode> nodes(3);
  // centerX = nil: floor(0 + (101 - 40) * 0.5) = 30
  nodes[0].axis[kX].nearRule = Near::CenterInParent;
  nodes[0].axis[kX].inputSize = 40.0f;
  nodes[0].axis[kY].nearRule = Near::ParentIn;
  nodes[0].axis[kY].inputSize = 7.0f;
  // centerX = 3 at scale 1.5: floor(30.5 + 4.5) = 35
  nodes[1].axis[kX].nearRule = Near::CenterInParent;
  nodes[1].axis[kX].nearOffset = 3.0f;
  nodes[1].axis[kX].nearOffsetGiven = true;
  nodes[1].axis[kX].inputSize = 40.0f;
  nodes[1].axis[kY].nearRule = Near::ParentIn;
  nodes[1].axis[kY].inputSize = 7.0f;
  // centerYOn node 0 (top 0, height 7) with height 2: floor(0 + 2.5) = 2
  nodes[2].axis[kX].nearRule = Near::ParentIn;
  nodes[2].axis[kX].inputSize = 1.0f;
  nodes[2].axis[kY].nearRule = Near::CenterOnNode;
  nodes[2].axis[kY].nearNode = 0;
  nodes[2].axis[kY].inputSize = 2.0f;

  std::vector<UiLayoutRect> out;
  ASSERT_TRUE(SolveUiLayout(nodes, Root(0.0f, 0.0f, 101.0f, 50.0f), 1.5f, out));
  EXPECT_EQ(out[0].nearEdge[kX], 30.0f);
  EXPECT_EQ(out[1].nearEdge[kX], 35.0f);
  EXPECT_EQ(out[2].nearEdge[kY], 2.0f);
}

TEST(
  UiLayoutSolver,
  RelationsToOtherNodesAndBothEdgesSize
)
{
  std::vector<UiLayoutNode> nodes(3);
  // a label at (left 26, top 22), its own size 80 x 16
  nodes[0].axis[kX].nearRule = Near::ParentIn;
  nodes[0].axis[kX].nearOffset = 26.0f;
  nodes[0].axis[kX].inputSize = 80.0f;
  nodes[0].axis[kY].nearRule = Near::ParentIn;
  nodes[0].axis[kY].nearOffset = 22.0f;
  nodes[0].axis[kY].inputSize = 16.0f;
  // rightOf the label with gap 8, alignTop with offset 2, right 26: width from both edges
  nodes[1].axis[kX].nearRule = Near::NodeFar;
  nodes[1].axis[kX].nearNode = 0;
  nodes[1].axis[kX].nearOffset = 8.0f;
  nodes[1].axis[kX].farRule = Far::ParentIn;
  nodes[1].axis[kX].farOffset = 26.0f;
  nodes[1].axis[kY].nearRule = Near::NodeNear;
  nodes[1].axis[kY].nearNode = 0;
  nodes[1].axis[kY].nearOffset = 2.0f;
  nodes[1].axis[kY].inputSize = 20.0f;
  // below the label with gap 10, alignLeft, topAbove-style bottom: bottomAbove node 1 is not used here; alignRight node
  // 1
  nodes[2].axis[kX].nearRule = Near::NodeNear;
  nodes[2].axis[kX].nearNode = 0;
  nodes[2].axis[kX].farRule = Far::NodeFarMinus;
  nodes[2].axis[kX].farNode = 1;
  nodes[2].axis[kX].farOffset = 4.0f;
  nodes[2].axis[kY].nearRule = Near::NodeFar;
  nodes[2].axis[kY].nearNode = 0;
  nodes[2].axis[kY].nearOffset = 10.0f;
  nodes[2].axis[kY].inputSize = 5.0f;

  std::vector<UiLayoutRect> out;
  ASSERT_TRUE(SolveUiLayout(nodes, Root(0.0f, 0.0f, 400.0f, 300.0f), 1.0f, out));
  EXPECT_EQ(out[0].nearEdge[kX], 26.0f);
  EXPECT_EQ(out[0].farEdge[kX], 106.0f);
  EXPECT_EQ(out[1].nearEdge[kX], 114.0f);
  EXPECT_EQ(out[1].farEdge[kX], 374.0f);
  EXPECT_EQ(out[1].size[kX], 260.0f);
  EXPECT_EQ(out[1].nearEdge[kY], 24.0f);
  EXPECT_EQ(out[2].nearEdge[kX], 26.0f);
  EXPECT_EQ(out[2].farEdge[kX], 370.0f);
  EXPECT_EQ(out[2].size[kX], 344.0f);
  EXPECT_EQ(out[2].nearEdge[kY], 48.0f);
}

TEST(
  UiLayoutSolver,
  NodesInAGroupFollowTheGroup
)
{
  std::vector<UiLayoutNode> nodes(2);
  nodes[0].axis[kX].nearRule = Near::ParentIn;
  nodes[0].axis[kX].nearOffset = 10.0f;
  nodes[0].axis[kX].farRule = Far::ParentIn;
  nodes[0].axis[kX].farOffset = 10.0f;
  nodes[0].axis[kY].nearRule = Near::ParentIn;
  nodes[0].axis[kY].nearOffset = 100.0f;
  nodes[0].axis[kY].sizeGiven = true;
  nodes[0].axis[kY].size = 40.0f;
  nodes[1].parent = 0;
  nodes[1].axis[kX].farRule = Far::ParentIn;
  nodes[1].axis[kX].farOffset = 5.0f;
  nodes[1].axis[kX].inputSize = 30.0f;
  nodes[1].axis[kY].nearRule = Near::CenterInParent;
  nodes[1].axis[kY].inputSize = 11.0f;

  std::vector<UiLayoutRect> out;
  ASSERT_TRUE(SolveUiLayout(nodes, Root(0.0f, 0.0f, 300.0f, 300.0f), 1.0f, out));
  EXPECT_EQ(out[0].nearEdge[kX], 10.0f);
  EXPECT_EQ(out[0].farEdge[kX], 290.0f);
  EXPECT_EQ(out[1].farEdge[kX], 285.0f);
  EXPECT_EQ(out[1].nearEdge[kX], 255.0f);
  EXPECT_EQ(out[1].nearEdge[kY], 114.0f); // floor(100 + (40 - 11) * 0.5)
}

TEST(
  UiLayoutSolver,
  CirclesAndUnknownNodesAreRefused
)
{
  std::vector<UiLayoutNode> nodes(2);
  nodes[0].axis[kX].nearRule = Near::NodeFar;
  nodes[0].axis[kX].nearNode = 1;
  nodes[0].axis[kX].inputSize = 1.0f;
  nodes[1].axis[kX].nearRule = Near::NodeFar;
  nodes[1].axis[kX].nearNode = 0;
  nodes[1].axis[kX].inputSize = 1.0f;
  std::vector<UiLayoutRect> out;
  EXPECT_FALSE(SolveUiLayout(nodes, Root(0.0f, 0.0f, 10.0f, 10.0f), 1.0f, out));

  std::vector<UiLayoutNode> unknown(1);
  unknown[0].axis[kX].nearRule = Near::NodeNear;
  unknown[0].axis[kX].nearNode = 5;
  EXPECT_FALSE(SolveUiLayout(unknown, Root(0.0f, 0.0f, 10.0f, 10.0f), 1.0f, out));
}

/**
 * A label given both a left and a right keeps its text's width (Maui's text sets its own), and a node centred on it is
 * centred on that width, not on the space between the edges.
 */
TEST(
  UiLayoutSolver,
  AControlsOwnSizeStaysWithBothEdges
)
{
  std::vector<UiLayoutNode> nodes(2);
  nodes[0].axis[kX].nearRule = Near::ParentIn;
  nodes[0].axis[kX].nearOffset = 10.0f;
  nodes[0].axis[kX].farRule = Far::ParentIn;
  nodes[0].axis[kX].farOffset = 10.0f;
  nodes[0].axis[kX].sizeFromInput = true;
  nodes[0].axis[kX].inputSize = 60.0f;
  nodes[0].axis[kY].nearRule = Near::ParentIn;
  nodes[0].axis[kY].sizeFromInput = true;
  nodes[0].axis[kY].inputSize = 16.0f;
  nodes[1].axis[kX].nearRule = Near::CenterOnNode;
  nodes[1].axis[kX].nearNode = 0;
  nodes[1].axis[kX].sizeFromInput = true;
  nodes[1].axis[kX].inputSize = 21.0f;
  nodes[1].axis[kY].nearRule = Near::CenterOnNode;
  nodes[1].axis[kY].nearNode = 0;
  nodes[1].axis[kY].sizeGiven = true;
  nodes[1].axis[kY].size = 7.0f;

  std::vector<UiLayoutRect> out;
  ASSERT_TRUE(SolveUiLayout(nodes, Root(0.0f, 0.0f, 200.0f, 100.0f), 1.0f, out));
  EXPECT_EQ(out[0].farEdge[kX], 190.0f);
  EXPECT_EQ(out[0].size[kX], 60.0f);
  EXPECT_EQ(out[1].nearEdge[kX], 29.0f); // floor(10 + (60 - 21) * 0.5)
  EXPECT_EQ(out[1].nearEdge[kY], 4.0f);  // floor(0 + (16 - 7) * 0.5)
  EXPECT_EQ(out[1].farEdge[kY], 11.0f);
}
