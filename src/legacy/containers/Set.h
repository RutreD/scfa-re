// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>

#include "legacy/containers/RbTree.h"

#ifndef MSVC8_SET_NOEXCEPT
#define MSVC8_SET_NOEXCEPT noexcept
#endif

#pragma pack(push, 4)

namespace fa
{
  /**
   * Ordered set of unique keys.
   *
   * All red-black mechanics live in `detail::rb_tree` (RbTree.h), which `fa::map` shares; the value is the key.
   */
  template <class Key, class Less = std::less<Key>, class Alloc = default_rb_allocator<Key>>
  class set
  {
    using traits = detail::rb_set_traits<Key, Less, Alloc>;
    using tree_type = detail::rb_tree<traits, Alloc>;

  public:
    // -------- public aliases --------
    using key_type = Key;
    using value_type = Key;
    using allocator_type = Alloc;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using key_compare = Less;
    using value_compare = Less;
    using reference = const value_type&;
    using const_reference = const value_type&;

    /**
     * Set elements are immutable, so both cursors are the const iterator.
     */
    using const_iterator = detail::rb_iterator<traits, true>;
    using iterator = const_iterator;

    // -------- ctor/dtor --------
    set() MSVC8_SET_NOEXCEPT {}
    explicit set(
      const key_compare& comp,
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {}
    explicit set(
      const allocator_type& alloc
    )
      : tree_(alloc)
    {}

    /**
     * An empty set, then `insert(first, last)`.
     */
    template <class InputIt>
    set(
      InputIt first,
      InputIt last,
      const key_compare& comp = key_compare(),
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {
      insert(first, last);
    }

    set(
      std::initializer_list<value_type> init,
      const key_compare& comp = key_compare(),
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {
      insert(init.begin(), init.end());
    }

    set(
      const set& o
    )
      : tree_(o.tree_)
    {}
    set(
      const set& o,
      const allocator_type& alloc
    )
      : tree_(o.tree_, alloc)
    {}
    set& operator=(
      const set& o
    )
    {
      tree_ = o.tree_;
      return *this;
    }
    set(
      set&& o
    ) MSVC8_SET_NOEXCEPT :
      tree_(
        std::move(o.tree_)
      )
    {}
    set(
      set&& o,
      const allocator_type& alloc
    )
      : tree_(std::move(o.tree_), alloc)
    {}
    set& operator=(
      set&& o
    ) MSVC8_SET_NOEXCEPT
    {
      tree_ = std::move(o.tree_);
      return *this;
    }

    // -------- iterators --------
    [[nodiscard]] iterator begin() const MSVC8_SET_NOEXCEPT
    {
      return iterator(tree_.leftmost());
    }
    [[nodiscard]] iterator end() const MSVC8_SET_NOEXCEPT
    {
      return iterator(tree_.header());
    }
    [[nodiscard]] iterator cbegin() const MSVC8_SET_NOEXCEPT
    {
      return begin();
    }
    [[nodiscard]] iterator cend() const MSVC8_SET_NOEXCEPT
    {
      return end();
    }

    // -------- capacity --------
    [[nodiscard]] bool empty() const MSVC8_SET_NOEXCEPT
    {
      return tree_.empty();
    }
    [[nodiscard]] size_type size() const MSVC8_SET_NOEXCEPT
    {
      return tree_.size();
    }

    [[nodiscard]] key_compare key_comp() const
    {
      return tree_.key_comp();
    }
    [[nodiscard]] value_compare value_comp() const
    {
      return tree_.key_comp();
    }

    // -------- lookup --------

    /**
     * Cursor on `k`, or `end()` when the key is absent.
     */
    [[nodiscard]] iterator find(
      const key_type& k
    ) const
    {
      return iterator(tree_.find_node(k));
    }

    [[nodiscard]] size_type count(
      const key_type& k
    ) const
    {
      return tree_.count_unique(k);
    }

    /**
     * C++20 membership test: the same node walk as `find(k) != end()`.
     */
    [[nodiscard]] bool contains(
      const key_type& k
    ) const
    {
      return tree_.find_node(k) != tree_.header();
    }

    [[nodiscard]] iterator lower_bound(
      const key_type& k
    ) const
    {
      return iterator(tree_.lower_bound_node(k));
    }
    [[nodiscard]] iterator upper_bound(
      const key_type& k
    ) const
    {
      return iterator(tree_.upper_bound_node(k));
    }

    [[nodiscard]] std::pair<iterator, iterator> equal_range(
      const key_type& k
    ) const
    {
      const auto range = tree_.equal_range_unique(k);
      return {iterator(range.first), iterator(range.second)};
    }

    // -------- modifiers --------
    void clear() MSVC8_SET_NOEXCEPT
    {
      tree_.clear();
    }

    std::pair<iterator, bool> insert(
      const value_type& v
    )
    {
      const std::pair<typename tree_type::node_type*, bool> result = tree_.insert_unique(v);
      return {iterator(result.first), result.second};
    }

    std::pair<iterator, bool> insert(
      value_type&& v
    )
    {
      return emplace(std::move(v));
    }

    /**
     * Inserts each element of `[first, last)`; `*first` may convert to `value_type`.
     */
    template <class InputIt>
    void insert(
      InputIt first,
      const InputIt last
    )
    {
      for (; first != last; ++first) {
        const value_type& value = *first;
        insert(value);
      }
    }

    template <class... Args>
    std::pair<iterator, bool> emplace(
      Args&&... args
    )
    {
      const std::pair<typename tree_type::node_type*, bool> result = tree_.emplace_unique(std::forward<Args>(args)...);
      return {iterator(result.first), result.second};
    }

    /**
     * Unlinks the node under `pos`, frees it and returns a cursor on the following element.
     */
    iterator erase(
      iterator pos
    )
    {
      return iterator(tree_.erase_node(pos.links()));
    }

    size_type erase(
      const key_type& k
    )
    {
      return tree_.erase_unique(k);
    }

    /**
     * Erases `[first, last)` and returns a cursor on the first survivor.
     */
    iterator erase(
      iterator first,
      iterator last
    )
    {
      return iterator(tree_.erase_range(first.links(), last.links()));
    }

    void swap(
      set& other
    ) MSVC8_SET_NOEXCEPT
    {
      tree_.swap(other.tree_);
    }

  private:
    tree_type tree_;
  };

  /**
   * Ordered set that keeps equal keys, in insertion order.
   *
   * Unlike `set`, `iterator` hands out `value_type&`: engine code writes the part of an element that is not its key
   * through it. `moho::SpatialMap<T>` (moho/mesh/SpatialDb.h) stores a moved entry's box and leaf that way. Changing
   * the key through it is undefined.
   */
  template <class Key, class Less = std::less<Key>, class Alloc = default_rb_allocator<Key>>
  class multiset
  {
    using traits = detail::rb_set_traits<Key, Less, Alloc>;
    using tree_type = detail::rb_tree<traits, Alloc>;

  public:
    using key_type = Key;
    using value_type = Key;
    using allocator_type = Alloc;
    using size_type = std::uint32_t;
    using difference_type = std::ptrdiff_t;
    using key_compare = Less;
    using value_compare = Less;
    using reference = value_type&;
    using const_reference = const value_type&;

    using iterator = detail::rb_iterator<traits, false>;
    using const_iterator = detail::rb_iterator<traits, true>;

    multiset() {}
    explicit multiset(
      const key_compare& comp,
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {}
    explicit multiset(
      const allocator_type& alloc
    )
      : tree_(alloc)
    {}
    template <class InputIt>
    multiset(
      InputIt first,
      InputIt last,
      const key_compare& comp = key_compare(),
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {
      for (; first != last; ++first) {
        insert(*first);
      }
    }

    multiset(
      std::initializer_list<value_type> init,
      const key_compare& comp = key_compare(),
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {
      for (const auto& item : init) {
        insert(item);
      }
    }

    multiset(
      const multiset& o
    )
      : tree_(o.tree_)
    {}
    multiset(
      const multiset& o,
      const allocator_type& alloc
    )
      : tree_(o.tree_, alloc)
    {}
    multiset& operator=(
      const multiset& o
    )
    {
      tree_ = o.tree_;
      return *this;
    }
    multiset(
      multiset&& o
    ) MSVC8_SET_NOEXCEPT :
      tree_(
        std::move(o.tree_)
      )
    {}
    multiset(
      multiset&& o,
      const allocator_type& alloc
    )
      : tree_(std::move(o.tree_), alloc)
    {}
    multiset& operator=(
      multiset&& o
    ) MSVC8_SET_NOEXCEPT
    {
      tree_ = std::move(o.tree_);
      return *this;
    }

    [[nodiscard]] iterator begin() noexcept
    {
      return iterator(tree_.leftmost());
    }
    [[nodiscard]] const_iterator begin() const noexcept
    {
      return const_iterator(tree_.leftmost());
    }

    [[nodiscard]] iterator end() noexcept
    {
      return iterator(tree_.header());
    }
    [[nodiscard]] const_iterator end() const noexcept
    {
      return const_iterator(tree_.header());
    }

    [[nodiscard]] bool empty() const MSVC8_SET_NOEXCEPT
    {
      return tree_.empty();
    }
    [[nodiscard]] size_type size() const MSVC8_SET_NOEXCEPT
    {
      return tree_.size();
    }
    [[nodiscard]] key_compare key_comp() const
    {
      return tree_.key_comp();
    }

    /**
     * Always inserts; equal keys keep insertion order (`rb_tree::insert_equal`).
     */
    iterator insert(
      const value_type& v
    )
    {
      return iterator(tree_.insert_equal(v));
    }

    /**
     * Hinted insert: an equal key may go on either side of the hint (`rb_tree::insert_hint_equal`).
     */
    iterator insert(
      const_iterator hint,
      const value_type& v
    )
    {
      return iterator(tree_.insert_hint_equal(hint, v));
    }

    iterator erase(
      const_iterator pos
    )
    {
      return iterator(tree_.erase_node(pos.links()));
    }
    iterator erase(
      const_iterator first,
      const_iterator last
    )
    {
      return iterator(tree_.erase_range(first.links(), last.links()));
    }

    void clear() MSVC8_SET_NOEXCEPT
    {
      tree_.clear();
    }
    void swap(
      multiset& other
    ) MSVC8_SET_NOEXCEPT
    {
      tree_.swap(other.tree_);
    }

  private:
    tree_type tree_;
  };
} // namespace fa

#pragma pack(pop)
