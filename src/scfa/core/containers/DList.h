// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <type_traits>

#include "scfa/core/utils/NonCopyable.h"

namespace scfa
{
  /**
   * Intrusive doubly-linked circular list node (CRTP).
   * Requirements:
   *  - T must publicly inherit DListItem<T, U>
   *  - No virtuals; standard-layout; first base at offset 0
   *  - On x86 the raw layout is: [prev (4)][next (4)]
   *
   * That empty base is not layout-neutral: MSVC will not overlap it with an
   * earlier `noncopyable` subobject, so a `DListItem` that follows another one
   * (`SMsgReceiverLinkage`'s second base) or follows a
   * class holding a `DList` (`CNetTCPConnection`'s own `DListItem`
   * after `CMessageDispatcher`) starts four bytes later.
   */
#pragma pack(push, 4)
  template <class T, class U = void>
  struct DListItem : private scfa::NonCopyable
  {
    using type = T;
    using unk_t = U;
    using item_t = DListItem<type, unk_t>;

    item_t* mPrev;
    item_t* mNext;

    /**
     * Construct as a singleton ring (self-linked).
     */
    DListItem() noexcept
      : mPrev{this}
      , mNext{this}
    {}

    /**
     * Dtor unlinks from the list and resets to singleton. Byte-identical to `moho::TDatListItem`'s destructor; these
     * copies of the shared body belong to `scfa::DListItem` nodes:
     */
    ~DListItem()
    {
      ListUnlink();
    }

    /**
     * Cast this node to the owning T*.
     */
    type* Get() noexcept
    {
      return static_cast<type*>(this);
    }
    const type* Get() const noexcept
    {
      return static_cast<const type*>(this);
    }

    /**
     * Return true if node is a singleton (not linked into any list).
     */
    [[nodiscard]]
    bool ListIsUnlinked() const noexcept
    {
      return mNext == this;
    }

    /**
     * Return true if node participates in any non-singleton cycle.
     */
    [[nodiscard]]
    bool HasNext() const noexcept
    {
      return mPrev != mNext;
    }

    /**
     * Unlink this node from its current list, making it a singleton. Unconditional: neighbours adopt each other, then
     * the node self-links. No copy of this body tests for an already-unlinked node first.
     */
    void ListUnlink() noexcept
    {
      mPrev->mNext = mNext;
      mNext->mPrev = mPrev;
      mNext = this;
      mPrev = this;
    }

    /**
     * Insert this node immediately BEFORE 'that' node. Equivalent to: [... that->mPrev] <-> [this] <-> [that] Store
     * order as `CMessageDispatcher::PushReceiver` inlines it: unlink, own links, the anchor, then the old predecessor.
     */
    void ListLinkBefore(
      item_t* that
    ) noexcept
    {
      ListUnlink();
      mPrev = that->mPrev;
      mNext = that;
      that->mPrev = this;
      mPrev->mNext = this;
    }

    /**
     * Insert this node immediately AFTER 'that' node.
     * Equivalent to: [that] <-> [this] <-> [that->mNext]
     */
    void ListLinkAfter(
      item_t* that
    ) noexcept
    {
      ListUnlink();
      mPrev = that;
      mNext = that->mNext;
      that->mNext = this;
      mNext->mPrev = this;
    }

    /**
     * An anchor that is itself a `T` converts to its node here. A list head is a `DList`, not a `T`, so it takes the
     * `item_t*` overloads directly.
     */
    void ListLinkBefore(
      type* that
    ) noexcept
    {
      ListLinkBefore(static_cast<item_t*>(that));
    }
    void ListLinkAfter(
      type* that
    ) noexcept
    {
      ListLinkAfter(static_cast<item_t*>(that));
    }
  };
#pragma pack(pop)

  /**
   * Intrusive list head (sentinel) for T nodes.
   * T must publicly inherit DListItem<T, U>.
   * Head itself is also a node: empty() iff head->next == head.
   */
  template <class T, class U = void>
  struct DList : DListItem<T, U>
  {
    using type = T;
    using unk_t = U;
    using item_t = DListItem<type, unk_t>;
    using head_t = DList<type, unk_t>;

    /**
     * Iterator over T* in the circular list (stops at head).
     */
    struct iterator
    {
      item_t* pos{nullptr};
      item_t* head{nullptr};

      iterator() = default;
      iterator(
        item_t* p,
        item_t* h
      )
        : pos{p}
        , head{h}
      {}

      iterator& operator++() noexcept
      {
        pos = pos->mNext;
        return *this;
      }
      type* operator*() const noexcept
      {
        return pos->Get();
      }
      type* operator->() const noexcept
      {
        return pos->Get();
      }
      bool operator==(
        const iterator& rhs
      ) const noexcept
      {
        return pos == rhs.pos && head == rhs.head;
      }
      bool operator!=(
        const iterator& rhs
      ) const noexcept
      {
        return !(*this == rhs);
      }
    };

    struct const_iterator
    {
      const item_t* pos{nullptr};
      const item_t* head{nullptr};

      const_iterator() = default;
      const_iterator(
        const item_t* p,
        const item_t* h
      )
        : pos{p}
        , head{h}
      {}

      const_iterator& operator++() noexcept
      {
        pos = pos->mNext;
        return *this;
      }
      const type* operator*() const noexcept
      {
        return pos->Get();
      }
      const type* operator->() const noexcept
      {
        return pos->Get();
      }
      bool operator==(
        const const_iterator& rhs
      ) const noexcept
      {
        return pos == rhs.pos && head == rhs.head;
      }
      bool operator!=(
        const const_iterator& rhs
      ) const noexcept
      {
        return !(*this == rhs);
      }
    };

    /**
     * Begin at the first element after the head.
     */
    iterator begin() noexcept
    {
      return iterator(this->mNext, this);
    }
    /**
     * End is the head itself (sentinel).
     */
    iterator end() noexcept
    {
      return iterator(this, this);
    }

    const_iterator begin() const noexcept
    {
      return const_iterator(this->mNext, this);
    }
    const_iterator end() const noexcept
    {
      return const_iterator(this, this);
    }

    /**
     * True if the list is empty.
     */
    [[nodiscard]]
    bool empty() const noexcept
    {
      return this->mNext == this;
    }

    /**
     * Front element or nullptr if empty.
     */
    type* front() noexcept
    {
      return empty() ? nullptr : this->mNext->Get();
    }
    const type* front() const noexcept
    {
      return empty() ? nullptr : this->mNext->Get();
    }

    /**
     * Back element or nullptr if empty.
     *
     */
    type* back() noexcept
    {
      return empty() ? nullptr : this->mPrev->Get();
    }
    const type* back() const noexcept
    {
      return empty() ? nullptr : this->mPrev->Get();
    }

    /**
     * Push at front: insert after head.
     */
    void push_front(
      type* node
    ) noexcept
    {
      static_cast<item_t*>(node)->ListLinkAfter(this);
    }

    /**
     * Push at back: insert before head.
     */
    void push_back(
      type* node
    ) noexcept
    {
      static_cast<item_t*>(node)->ListLinkBefore(this);
    }

    /**
     * Pop front: unlink the first node and return it (or nullptr if empty).
     */
    type* pop_front() noexcept
    {
      if (empty())
        return nullptr;
      item_t* n = this->mNext;
      n->ListUnlink();
      return n->Get();
    }

    /**
     * Pop back: unlink the last node and return it (or nullptr if empty).
     */
    type* pop_back() noexcept
    {
      if (empty())
        return nullptr;
      item_t* n = this->mPrev;
      n->ListUnlink();
      return n->Get();
    }

    /**
     * Move every node onto `pending`, an empty head, and leave this head empty. Store order as
     * `Broadcaster::BroadcastEvent` inlines it: the two head links.
     */
    void move_nodes_to(
      DList& pending
    ) noexcept
    {
      if (empty()) {
        return;
      }
      pending.mNext = this->mNext;
      pending.mPrev = this->mPrev;
      pending.mPrev->mNext = &pending;
      pending.mNext->mPrev = &pending;
      this->mNext = this;
      this->mPrev = this;
    }

    /**
     * Move every node of `from` to the front of this list, in order, and leave
     * `from` empty. Store order as `PathQueueImplSerializer`'s load inlines it.
     */
    void splice_front(
      DList& from
    ) noexcept
    {
      item_t* const front = this->mNext;
      if (from.empty()) {
        return;
      }
      item_t* const beforeFront = front->mPrev;
      beforeFront->mNext = from.mNext;
      front->mPrev = from.mPrev;
      from.mPrev->mNext = front;
      from.mNext->mPrev = beforeFront;
      from.mNext = &from;
      from.mPrev = &from;
    }

    /**
     * Clear the list (does NOT destroy payload objects).
     */
    void clear() noexcept
    {
      while (!empty()) {
        this->mNext->ListUnlink();
      }
    }

    /**
     * The elements as a range, spelled as `moho::TDatList::owners()` is.
     */
    struct owner_range
    {
      iterator b, e;
      iterator begin() const noexcept
      {
        return b;
      }
      iterator end() const noexcept
      {
        return e;
      }
    };

    owner_range owners() noexcept
    {
      return {begin(), end()};
    }

    /**
     * Walk that survives the loop body unlinking or deleting the element it
     * was handed: the successor is read when the element is dereferenced.
     */
    struct owner_safe_iterator
    {
      item_t* pos{nullptr};
      item_t* next{nullptr};

      owner_safe_iterator& operator++() noexcept
      {
        if (next == nullptr) {
          next = pos->mNext;
        }
        pos = next;
        next = nullptr;
        return *this;
      }
      type* operator*() noexcept
      {
        next = pos->mNext;
        return pos->Get();
      }
      bool operator!=(
        const owner_safe_iterator& rhs
      ) const noexcept
      {
        return pos != rhs.pos;
      }
    };

    struct owner_safe_range
    {
      owner_safe_iterator b, e;
      owner_safe_iterator begin() const noexcept
      {
        return b;
      }
      owner_safe_iterator end() const noexcept
      {
        return e;
      }
    };

    owner_safe_range owners_safe() noexcept
    {
      return {owner_safe_iterator{this->mNext}, owner_safe_iterator{this}};
    }
  };
} // namespace scfa
