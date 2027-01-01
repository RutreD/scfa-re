// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The kept list of controls that ask for frames makes the walk's calls in the walk's order (moho/ui/UiFrameList.h).

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ui/UiFrameList.h"

namespace
{
  struct Node
  {
    char name = '?';
    bool asks = false;
    bool invisible = false;
  };

  /**
   * A flat stand-in for the control tree: the walk's order is the order of `order`.
   */
  struct Tree
  {
    std::vector<Node*> order;
    std::uint64_t changes = 1u;
    std::uint64_t* shared = nullptr; // the one counter every root reads, when a test has two roots

    [[nodiscard]] Node* Next(
      Node* const node
    ) const
    {
      for (std::size_t index = 0; index + 1u < order.size(); ++index) {
        if (order[index] == node) {
          return order[index + 1u];
        }
      }
      return nullptr; // the last one, or a control no longer in the tree
    }
    [[nodiscard]] bool Asks(
      const Node* const node
    ) const
    {
      return node->asks;
    }
    [[nodiscard]] bool Invisible(
      const Node* const node
    ) const
    {
      return node->invisible;
    }
    [[nodiscard]] std::uint64_t Changes() const
    {
      return shared != nullptr ? *shared : changes;
    }
  };

  struct Scene
  {
    Node a{'a'}, b{'b', true}, c{'c'}, d{'d', true}, e{'e', true}, f{'f'};
    Tree tree;
    moho::UiFrameList<Node> list;
    std::function<void(Node*)> during; // what a call does besides being recorded

    Scene()
    {
      tree.order = {&a, &b, &c, &d, &e, &f};
    }

    /**
     * One frame's calls through the kept list, and through the plain walk on a copy of the same state.
     */
    std::string Frame(
      moho::UiFrameListCounts* const counts = nullptr,
      const bool verify = false
    )
    {
      std::string called;
      auto call = [&](Node* const node) {
        called += node->name;
        if (during) {
          during(node);
        }
      };
      const moho::UiFrameListCounts made =
        list.Run(tree.order.empty() ? nullptr : tree.order.front(), tree, call, verify);
      if (counts != nullptr) {
        *counts = made;
      }
      return called;
    }

    std::string Walk()
    {
      std::string called;
      auto call = [&](Node* const node) {
        called += node->name;
        if (during) {
          during(node);
        }
      };
      moho::UiFrameListCounts counts;
      moho::UiFrameList<Node>::Walk(tree.order.empty() ? nullptr : tree.order.front(), tree, call, counts);
      return called;
    }
  };
} // namespace

TEST(
  UiFrameList,
  CallsThoseThatAskInTheWalksOrder
)
{
  Scene scene;
  EXPECT_EQ(scene.Walk(), "bde");
  moho::UiFrameListCounts counts;
  EXPECT_EQ(scene.Frame(&counts), "bde");
  EXPECT_EQ(counts.visited, 6u); // the list was made by a walk
  EXPECT_EQ(counts.listed, 3u);
}

TEST(
  UiFrameList,
  AStandingTreeIsNotWalkedAgain
)
{
  Scene scene;
  (void)scene.Frame();
  moho::UiFrameListCounts counts;
  EXPECT_EQ(scene.Frame(&counts), "bde");
  EXPECT_EQ(counts.visited, 0u);
  EXPECT_EQ(counts.listed, 3u);
}

TEST(
  UiFrameList,
  AnInvisibleControlIsLeftOutWhileItStaysListed
)
{
  Scene scene;
  (void)scene.Frame();
  scene.d.invisible = true; // hiding changes no list
  moho::UiFrameListCounts counts;
  EXPECT_EQ(scene.Frame(&counts), "be");
  EXPECT_EQ(counts.visited, 0u);
  scene.d.invisible = false;
  EXPECT_EQ(scene.Frame(), "bde");
}

TEST(
  UiFrameList,
  AControlThatStartsAskingIsCalledFromTheNextFrame
)
{
  Scene scene;
  (void)scene.Frame();
  scene.c.asks = true;
  ++scene.tree.changes;
  moho::UiFrameListCounts counts;
  EXPECT_EQ(scene.Frame(&counts), "bcde");
  EXPECT_EQ(counts.visited, 6u);
}

TEST(
  UiFrameList,
  ACallThatMakesALaterControlAskHasItCalledInTheSameFrame
)
{
  Scene walked;
  walked.during = [&](Node* const node) {
    if (node == &walked.b && !walked.f.asks) {
      walked.f.asks = true;
      ++walked.tree.changes;
    }
  };
  const std::string expected = walked.Walk();
  EXPECT_EQ(expected, "bdef");

  Scene scene;
  (void)scene.Frame();
  scene.during = [&](Node* const node) {
    if (node == &scene.b && !scene.f.asks) {
      scene.f.asks = true;
      ++scene.tree.changes;
    }
  };
  EXPECT_EQ(scene.Frame(), expected);
  scene.during = nullptr;
  EXPECT_EQ(scene.Frame(), "bdef");
}

TEST(
  UiFrameList,
  ACallThatStopsALaterControlAskingLeavesItOutInTheSameFrame
)
{
  Scene scene;
  (void)scene.Frame();
  scene.during = [&](Node* const node) {
    if (node == &scene.b) {
      scene.e.asks = false;
      ++scene.tree.changes;
    }
  };
  EXPECT_EQ(scene.Frame(), "bd");
  scene.during = nullptr;
  EXPECT_EQ(scene.Frame(), "bd");
}

TEST(
  UiFrameList,
  ACallThatDestroysTheNextControlEndsTheFrameWhereTheWalkEnds
)
{
  // the walk took its next control before the call: a destroyed one does not show and has no successor
  auto destroy = [](Scene& scene) {
    scene.during = [&scene](Node* const node) {
      if (node == &scene.b) {
        scene.c.invisible = true;
        scene.tree.order = {&scene.a, &scene.b, &scene.d, &scene.e, &scene.f};
        ++scene.tree.changes;
      }
    };
  };
  Scene walked;
  destroy(walked);
  const std::string expected = walked.Walk();
  EXPECT_EQ(expected, "b");

  Scene scene;
  (void)scene.Frame();
  destroy(scene);
  EXPECT_EQ(scene.Frame(), expected);
  scene.during = nullptr;
  EXPECT_EQ(scene.Frame(), "bde");
}

TEST(
  UiFrameList,
  ACallThatMakesAControlBeforeItselfDoesNotCallItInThatFrame
)
{
  Node made{'m', true};
  Scene scene;
  (void)scene.Frame();
  scene.during = [&](Node* const node) {
    if (node == &scene.d && scene.tree.order.front() != &made) {
      scene.tree.order.insert(scene.tree.order.begin(), &made);
      ++scene.tree.changes;
    }
  };
  EXPECT_EQ(scene.Frame(), "bde");
  scene.during = nullptr;
  EXPECT_EQ(scene.Frame(), "mbde");
}

TEST(
  UiFrameList,
  AControlThatStopsAskingInItsOwnCallIsCalledThatFrameAndNotTheNext
)
{
  auto stop = [](Scene& scene) {
    scene.during = [&scene](Node* const node) {
      if (node == &scene.d && scene.d.asks) {
        scene.d.asks = false;
        ++scene.tree.changes;
      }
    };
  };
  Scene walked;
  stop(walked);
  const std::string expected = walked.Walk();
  EXPECT_EQ(expected, "bde");

  Scene scene;
  (void)scene.Frame();
  stop(scene);
  EXPECT_EQ(scene.Frame(), expected);
  EXPECT_EQ(scene.Frame(), "be");
}

TEST(
  UiFrameList,
  AControlDestroyedInItsOwnCallLeavesTheRestOfTheFrameAsTheWalkHasIt
)
{
  // the walk took the next control before the call, so the frame goes on from it
  auto destroy = [](Scene& scene) {
    scene.during = [&scene](Node* const node) {
      if (node == &scene.d && scene.tree.order.size() == 6u) {
        scene.d.invisible = true;
        scene.tree.order = {&scene.a, &scene.b, &scene.c, &scene.e, &scene.f};
        ++scene.tree.changes;
      }
    };
  };
  Scene walked;
  destroy(walked);
  const std::string expected = walked.Walk();
  EXPECT_EQ(expected, "bde");

  Scene scene;
  (void)scene.Frame();
  destroy(scene);
  EXPECT_EQ(scene.Frame(), expected);
  EXPECT_EQ(scene.Frame(), "be");
}

TEST(
  UiFrameList,
  ACallThatMovesALaterControlForwardLeavesItOutAsTheWalkDoes
)
{
  // e moves to the front under another parent: the walk, already past the front, does not meet it this frame
  auto move = [](Scene& scene) {
    scene.during = [&scene](Node* const node) {
      if (node == &scene.b && scene.tree.order.front() != &scene.e) {
        scene.tree.order = {&scene.e, &scene.a, &scene.b, &scene.c, &scene.d, &scene.f};
        ++scene.tree.changes;
      }
    };
  };
  Scene walked;
  move(walked);
  const std::string expected = walked.Walk();
  EXPECT_EQ(expected, "bd");

  Scene scene;
  (void)scene.Frame();
  move(scene);
  EXPECT_EQ(scene.Frame(), expected);
  EXPECT_EQ(scene.Frame(), "ebd");
}

TEST(
  UiFrameList,
  TwoRootsShareTheChangeCounter
)
{
  std::uint64_t changes = 1u;
  Scene first;
  Scene second;
  first.tree.shared = &changes;
  second.tree.shared = &changes;
  EXPECT_EQ(first.Frame(), "bde");
  EXPECT_EQ(second.Frame(), "bde");

  // a call under the first root moves one of its controls to the second root
  first.during = [&](Node* const node) {
    if (node == &first.b && first.tree.order.size() == 6u) {
      first.tree.order = {&first.a, &first.b, &first.c, &first.e, &first.f};
      second.tree.order.push_back(&first.d);
      ++changes;
    }
  };
  EXPECT_EQ(first.Frame(), "be");
  EXPECT_EQ(second.Frame(), "bded"); // its own b, d, e and the first root's d
  first.during = nullptr;
  EXPECT_EQ(first.Frame(), "be");

  // the second root's controls go while only the first is run: its list is made again before it is used
  second.tree.order = {&second.a, &second.b};
  ++changes;
  EXPECT_EQ(first.Frame(), "be");
  EXPECT_EQ(first.Frame(), "be");
  moho::UiFrameListCounts counts;
  EXPECT_EQ(second.Frame(&counts), "b");
  EXPECT_EQ(counts.visited, 2u);
}

TEST(
  UiFrameList,
  TheCountsKeepTheTreesSizeBetweenWalks
)
{
  Scene scene;
  scene.c.invisible = true;
  moho::UiFrameListCounts counts;
  (void)scene.Frame(&counts);
  EXPECT_EQ(counts.tree, 6u);
  EXPECT_EQ(counts.treeInvisible, 1u);
  (void)scene.Frame(&counts);
  EXPECT_EQ(counts.visited, 0u);
  EXPECT_EQ(counts.tree, 6u);
  EXPECT_EQ(counts.treeInvisible, 1u);
}

TEST(
  UiFrameList,
  TheCheckFindsAListThatNobodyMarkedStale
)
{
  Scene scene;
  (void)scene.Frame();
  scene.c.asks = true; // no change counted: the list is wrong now
  moho::UiFrameListCounts counts;
  EXPECT_EQ(scene.Frame(&counts, false), "bde");
  EXPECT_FALSE(counts.differed);
  EXPECT_EQ(scene.Frame(&counts, true), "bcde");
  EXPECT_TRUE(counts.differed);
  EXPECT_EQ(scene.Frame(&counts, true), "bcde");
  EXPECT_FALSE(counts.differed);
}

TEST(
  UiFrameList,
  ForgetMakesTheListAgain
)
{
  Scene scene;
  (void)scene.Frame();
  scene.list.Forget();
  moho::UiFrameListCounts counts;
  EXPECT_EQ(scene.Frame(&counts), "bde");
  EXPECT_EQ(counts.visited, 6u);
}
