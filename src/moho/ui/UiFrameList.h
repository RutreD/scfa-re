// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ui_FrameList): a root's controls that asked for a per-frame call, kept in the
// order the frame walk visits them, so a frame goes through those few instead of every control. The list stands while
// no control is made, destroyed or moved to another parent and none starts or stops asking; a call that does one of
// these hands the rest of that frame to the walk itself, which the next frame makes the list from again.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace moho
{
  /**
   * `ui_FrameList`: 1 (the default) goes through the kept list, 0 walks every control each frame.
   */
  extern bool ui_FrameList;

  /**
   * `ui_FrameListVerify`: 1 walks every control as well and logs a kept list that differs (slower).
   */
  extern bool ui_FrameListVerify;

  /**
   * The control tree changed, or a control starts or stops asking for frames: kept lists are stale.
   */
  void UI_FrameListStale() noexcept;

  /**
   * How often UI_FrameListStale was called.
   */
  [[nodiscard]] std::uint64_t UI_FrameListChanges() noexcept;

  /**
   * What one frame's calls went through.
   */
  struct UiFrameListCounts
  {
    std::uint32_t visited = 0;   // controls a walk looked at
    std::uint32_t invisible = 0; // of those, the ones that do not show
    std::uint32_t listed = 0;    // controls taken from the kept list
    std::uint32_t tree = 0;      // controls under the root, as of the walk that made the list (or this frame's walk)
    std::uint32_t treeInvisible = 0; // of those, the ones that did not show then
    bool differed = false;           // ui_FrameListVerify: the kept list was not what a walk finds
  };

  /**
   * The kept list of one root. `Tree` gives Next(node) (the walk's successor, nullptr after the last), Asks(node),
   * Invisible(node) and Changes() (UI_FrameListChanges); `call(node)` makes the per-frame call.
   */
  template <class Node>
  class UiFrameList
  {
  public:
    /**
     * The walk the list stands for: every control from `first`, calling those that ask and show.
     */
    template <class Tree, class Call>
    static void Walk(
      Node* first,
      Tree& tree,
      Call& call,
      UiFrameListCounts& counts
    )
    {
      Node* next = first;
      while (next != nullptr) {
        Node* const node = next;
        next = tree.Next(node); // before the call, which may destroy the control
        ++counts.visited;
        if (tree.Invisible(node)) {
          ++counts.invisible;
        } else if (tree.Asks(node)) {
          call(node);
        }
      }
      counts.tree = counts.visited;
      counts.treeInvisible = counts.invisible;
    }

    /**
     * One frame's calls under the root whose first control is `first`, in the walk's order.
     */
    template <class Tree, class Call>
    UiFrameListCounts Run(
      Node* const first,
      Tree& tree,
      Call&& call,
      const bool verify
    )
    {
      UiFrameListCounts counts;
      const std::uint64_t at = tree.Changes();
      if (!mMade || mAt != at) {
        Make(first, tree, mList, counts);
        mMade = true;
        mAt = at;
        mTree = counts.visited;
        mTreeInvisible = counts.invisible;
      } else if (verify) {
        mCheck.clear();
        UiFrameListCounts unused;
        Make(first, tree, mCheck, unused);
        if (mCheck != mList) {
          counts.differed = true;
          mList.swap(mCheck);
        }
      }
      for (std::size_t index = 0; index < mList.size(); ++index) {
        Node* const node = mList[index];
        if (tree.Invisible(node)) {
          continue;
        }
        Node* const next = tree.Next(node);
        ++counts.listed;
        call(node);
        if (tree.Changes() != at) {
          // the call changed the tree or who asks: the rest of this frame goes as the walk does
          Walk(next, tree, call, counts);
          break;
        }
      }
      counts.tree = mTree;
      counts.treeInvisible = mTreeInvisible;
      return counts;
    }

    /**
     * The list is made again by the next Run.
     */
    void Forget() noexcept
    {
      mMade = false;
      mList.clear();
    }

  private:
    template <class Tree>
    static void Make(
      Node* const first,
      Tree& tree,
      std::vector<Node*>& list,
      UiFrameListCounts& counts
    )
    {
      list.clear();
      for (Node* node = first; node != nullptr; node = tree.Next(node)) {
        ++counts.visited;
        if (tree.Invisible(node)) {
          ++counts.invisible;
        }
        if (tree.Asks(node)) {
          list.push_back(node);
        }
      }
    }

    std::vector<Node*> mList;
    std::vector<Node*> mCheck;
    std::uint64_t mAt = 0u;
    std::uint32_t mTree = 0u;
    std::uint32_t mTreeInvisible = 0u;
    bool mMade = false;
  };
} // namespace moho
