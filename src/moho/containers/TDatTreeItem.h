// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>

namespace moho
{
  /**
   * Intrusive tree base: each item sits in its parent's circular child list and
   * heads its own. `T` is the most-derived type; the base follows its vptr, so
   * the offsets below are the derived object's.
   */
  template <class T>
  struct TDatTreeItem
  {
    /**
     * One link of a circular list: an item's place among its siblings, or a list head.
     */
    struct Link
    {
      Link* mPrev;
      Link* mNext;
    };

    /**
     * An item's own link, with its parent and the item itself.
     */
    struct Node : Link
    {
      T* mParent;
      T* mOwner;
    };

    /**
     * The item a sibling link belongs to (every link but a list head is a `Node`).
     */
    [[nodiscard]] static T* OwnerOf(
      Link* const link
    ) noexcept
    {
      return static_cast<Node*>(link)->mOwner;
    }

    Node mSiblings; // prev, next, parent, owner
    Link mChildren; // head of the child list
    T* mChildOwner;
  };
} // namespace moho
