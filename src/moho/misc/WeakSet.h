// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>

#include "legacy/containers/Set.h"
#include "moho/misc/WeakPtr.h"

namespace moho
{
  /**
   * `moho::WeakSet<T>`: a set of objects held by weak reference, which forgets
   * an object once it dies.
   *
   * It is an `fa::set` of `Entry {T*, WeakPtr<T>}` ordered by the object's
   * address. The engine instantiates it for `UserEntity` (the session's
   * selection, extra-select, orphan and visibility sets, the drag and bracket
   * sets) and for `UserUnit` (`UserArmy`'s idle registries, `CFormation`'s
   * participants).
   *
   * An entry whose object has died keeps its node, with the `WeakPtr` null,
   * until a walk steps onto it: `begin()` and `++` erase every dead entry they
   * pass (`SkipDead`), so a walk only ever sees live objects, and `Size()` walks
   * rather than reading the tree's count. Only `Find` leaves dead entries where
   * they are.
   *
   * `Add`, `Find` and `Remove` all build a whole `Entry` for the key, the
   * `WeakPtr` included.
   */
  template <class T>
  class WeakSet
  {
  public:
    /**
     * One element: the object's address, which orders the set, and a weak reference to it.
     */
    struct Entry
    {
      /**
       * Implicit on purpose: VC8's `set(first, last)` range constructor converts each `T*` its source iterator yields
       * through this, which is the stack `Entry` builds per element.
       */
      Entry(
        T* const object
      ) noexcept
        : mObject(object)
        , mRef(object)
      {}

      [[nodiscard]] bool operator<(
        const Entry& other
      ) const noexcept
      {
        return mObject < other.mObject;
      }

      T* mObject;
      WeakPtr<T> mRef;
    };

    using set_type = fa::set<Entry>;
    using tree_iterator = typename set_type::iterator;
    using size_type = std::size_t;

    /**
     * The `{set, node}` cursor every walk keeps on the stack. `*` is the object,
     * `++` is the tree successor followed by `SkipDead` on the owning set.
     */
    class iterator
    {
    public:
      using iterator_category = std::forward_iterator_tag;
      using value_type = T*;
      using difference_type = std::ptrdiff_t;
      using pointer = T* const*;
      using reference = T*;

      iterator() = default;

      iterator(
        const WeakSet* const set,
        const tree_iterator it
      ) noexcept
        : mSet(set)
        , mIt(it)
      {}

      [[nodiscard]] T* operator*() const noexcept
      {
        return mIt->mRef.GetObjectPtr();
      }

      /**
       * The tree successor, then `SkipDead` on the cursor's own set.
       */
      iterator& operator++()
      {
        ++mIt;
        mIt = mSet->SkipDead(mIt);
        return *this;
      }

      iterator operator++(
        int
      )
      {
        iterator previous = *this;
        ++*this;
        return previous;
      }

      [[nodiscard]] bool operator==(
        const iterator& other
      ) const noexcept
      {
        return mIt == other.mIt;
      }

      [[nodiscard]] tree_iterator base() const noexcept
      {
        return mIt;
      }

    private:
      const WeakSet* mSet = nullptr;
      tree_iterator mIt{};
    };

    WeakSet() = default;

    WeakSet(
      const WeakSet& other
    )
      : mSet(other.begin(), other.end())
    {}

    /**
     * Member-wise, as VC8 generated it: the tree is copied dead entries and all.
     */
    WeakSet& operator=(const WeakSet& other) = default;

    ~WeakSet() = default;

    /**
     * Inserts `object` unless it is already there; returns the entry's cursor
     * and whether it was new.
     */
    std::pair<iterator, bool> Add(
      T* const object
    )
    {
      const Entry entry(object);
      const std::pair<tree_iterator, bool> result = mSet.insert(entry);
      return {iterator(this, result.first), result.second};
    }

    template <class InputIt>
    void Add(
      const InputIt first,
      const InputIt last
    )
    {
      mSet.insert(first, last);
    }

    /**
     * Erases the entry under `it` and returns the next live one: the set's `erase(it)`, then `SkipDead`. Inlined at
     * each use, as in the dragger's selectability prune.
     */
    iterator Erase(
      const iterator it
    )
    {
      return iterator(this, SkipDead(mSet.erase(it.base())));
    }

    /**
     * The entry for `object` through the set's `find`, or `end()`. A dead entry
     * is returned as it is.
     */
    [[nodiscard]] iterator Find(
      T* const object
    ) const
    {
      const Entry entry(object);
      return iterator(this, mSet.find(entry));
    }

    /**
     * Erases the entry for `object`; returns how many went (0 or 1).
     */
    size_type Remove(
      T* const object
    )
    {
      const Entry entry(object);
      return mSet.erase(entry);
    }

    /**
     * Drops every entry: the set's `erase(begin(), end())` whole-tree path.
     */
    void Clear()
    {
      mSet.clear();
    }

    /**
     * The first live entry, erasing the dead ones before it.
     */
    [[nodiscard]] iterator begin() const
    {
      return iterator(this, SkipDead(mSet.begin()));
    }

    [[nodiscard]] iterator end() const noexcept
    {
      return iterator(this, mSet.end());
    }

    /**
     * True when no live entry is left; the dead ones in front are erased on the
     * way.
     */
    [[nodiscard]] bool Empty() const
    {
      return SkipDead(mSet.begin()) == mSet.end();
    }

    /**
     * Counts the live entries by walking them, which erases every dead one; the
     * tree's own count still includes the dead.
     */
    [[nodiscard]] size_type Size() const
    {
      size_type count = 0;
      for (iterator it = begin(); it != end(); ++it) {
        ++count;
      }
      return count;
    }

  private:
    /**
     * From `it`; returns where it stopped. The death test is
     * `slot != 0 && slot - 8 != 0`, the decode of the `WeakPtr`.
     */
    tree_iterator SkipDead(
      tree_iterator it
    ) const
    {
      while (it != mSet.end() && it->mRef.GetObjectPtr() == nullptr) {
        it = mSet.erase(it);
      }
      return it;
    }

    /**
     * Pruning dead entries is the only write a const walk makes; it is
     * invisible through the interface, so the tree is `mutable`.
     */
    mutable set_type mSet;
  };
} // namespace moho
