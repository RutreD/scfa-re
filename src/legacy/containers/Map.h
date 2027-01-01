// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <tuple>
#include <utility>

#include "legacy/containers/RbTree.h"

#pragma pack(push, 4)

namespace fa
{
  /**
   * Ordered map with unique keys.
   *
   * All red-black mechanics live in `detail::rb_tree` (RbTree.h), which `fa::set` shares; the map's key is
   * `value_type::first`. Iterator stepping is described at `detail::rb_iterator` and `detail::rb_prev`.
   */
  template <
    class Key,
    class T,
    class Less = std::less<Key>,
    class Alloc = default_rb_allocator<std::pair<const Key, T>>>
  class map
  {
    using traits = detail::rb_map_traits<Key, T, Less, Alloc>;
    using tree_type = detail::rb_tree<traits, Alloc>;
    using node_type = typename tree_type::node_type;

  public:
    using key_type = Key;
    using mapped_type = T;
    using value_type = std::pair<const Key, T>;
    using key_compare = Less;
    using allocator_type = Alloc;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = value_type&;
    using const_reference = const value_type&;

    using iterator = detail::rb_iterator<traits, false>;
    using const_iterator = detail::rb_iterator<traits, true>;

    // ---- ctor / dtor ------------------------------------------------------

    map() noexcept {}
    explicit map(
      const key_compare& comp,
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {}

    explicit map(
      const allocator_type& alloc
    )
      : tree_(alloc)
    {}

    map(
      const map& o
    )
      : tree_(o.tree_)
    {}

    map(
      const map& o,
      const allocator_type& alloc
    )
      : tree_(o.tree_, alloc)
    {}
    map& operator=(
      const map& o
    )
    {
      tree_ = o.tree_;
      return *this;
    }
    map(
      map&& o
    ) noexcept
      : tree_(std::move(o.tree_))
    {}
    map(
      map&& o,
      const allocator_type& alloc
    )
      : tree_(std::move(o.tree_), alloc)
    {}
    map& operator=(
      map&& o
    ) noexcept
    {
      tree_ = std::move(o.tree_);
      return *this;
    }

    template <class InputIt>
    map(
      InputIt first,
      InputIt last,
      const key_compare& comp = key_compare(),
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {
      insert(first, last);
    }

    map(
      std::initializer_list<value_type> init,
      const key_compare& comp = key_compare(),
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {
      insert(init.begin(), init.end());
    }

    // ---- observers --------------------------------------------------------

    [[nodiscard]] key_compare key_comp() const
    {
      return tree_.key_comp();
    }

    [[nodiscard]] size_type size() const noexcept
    {
      return tree_.size();
    }
    [[nodiscard]] bool empty() const noexcept
    {
      return tree_.empty();
    }

    // ---- iteration --------------------------------------------------------

    [[nodiscard]] iterator begin() noexcept
    {
      return iterator(tree_.leftmost());
    }
    [[nodiscard]] const_iterator begin() const noexcept
    {
      return const_iterator(tree_.leftmost());
    }
    [[nodiscard]] const_iterator cbegin() const noexcept
    {
      return begin();
    }

    [[nodiscard]] iterator end() noexcept
    {
      return iterator(tree_.header());
    }
    [[nodiscard]] const_iterator end() const noexcept
    {
      return const_iterator(tree_.header());
    }
    [[nodiscard]] const_iterator cend() const noexcept
    {
      return end();
    }

    // ---- lookup -----------------------------------------------------------

    [[nodiscard]] iterator find(
      const key_type& k
    )
    {
      return iterator(tree_.find_node(k));
    }
    [[nodiscard]] const_iterator find(
      const key_type& k
    ) const
    {
      return const_iterator(tree_.find_node(k));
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
    )
    {
      return iterator(tree_.lower_bound_node(k));
    }
    [[nodiscard]] const_iterator lower_bound(
      const key_type& k
    ) const
    {
      return const_iterator(tree_.lower_bound_node(k));
    }

    [[nodiscard]] iterator upper_bound(
      const key_type& k
    )
    {
      return iterator(tree_.upper_bound_node(k));
    }
    [[nodiscard]] const_iterator upper_bound(
      const key_type& k
    ) const
    {
      return const_iterator(tree_.upper_bound_node(k));
    }

    [[nodiscard]] std::pair<iterator, iterator> equal_range(
      const key_type& k
    )
    {
      const auto range = tree_.equal_range_unique(k);
      return {iterator(range.first), iterator(range.second)};
    }
    [[nodiscard]] std::pair<const_iterator, const_iterator> equal_range(
      const key_type& k
    ) const
    {
      const auto range = tree_.equal_range_unique(k);
      return {const_iterator(range.first), const_iterator(range.second)};
    }

    /**
     * Reference to the mapped value; asserts when the key is missing.
     */
    [[nodiscard]] mapped_type& at(
      const key_type& k
    )
    {
      detail::rb_links* const n = tree_.find_node(k);
      assert(n != tree_.header() && "fa::map::at: key not found");
      return static_cast<node_type*>(n)->value.second;
    }
    [[nodiscard]] const mapped_type& at(
      const key_type& k
    ) const
    {
      const detail::rb_links* const n = tree_.find_node(k);
      assert(n != tree_.header() && "fa::map::at: key not found");
      return static_cast<const node_type*>(n)->value.second;
    }

    /**
     * Mapped value pointer, or nullptr when the key is absent.
     */
    [[nodiscard]] mapped_type* try_get(
      const key_type& k
    ) noexcept
    {
      detail::rb_links* const n = tree_.find_node(k);
      return n == tree_.header() ? nullptr : std::addressof(static_cast<node_type*>(n)->value.second);
    }
    [[nodiscard]] const mapped_type* try_get(
      const key_type& k
    ) const noexcept
    {
      const detail::rb_links* const n = tree_.find_node(k);
      return n == tree_.header() ? nullptr : std::addressof(static_cast<const node_type*>(n)->value.second);
    }

    // ---- modifiers --------------------------------------------------------

    /**
     * Destroys every node and restores the empty header links.
     */
    void clear() noexcept
    {
      tree_.clear();
    }

    /**
     * Links a copy of `v` into the tree when its key is absent and reports
     * `true`; otherwise returns a cursor on the colliding node and `false`.
     */
    std::pair<iterator, bool> insert(
      const value_type& v
    )
    {
      const std::pair<node_type*, bool> result = tree_.insert_unique(v);
      return {iterator(result.first), result.second};
    }

    /**
     * Hinted unique insert; a useless hint costs one extra comparison.
     */
    iterator insert(
      const_iterator hint,
      const value_type& v
    )
    {
      return iterator(tree_.insert_hint(hint, v));
    }

    template <class... Args>
    std::pair<iterator, bool> emplace(
      Args&&... args
    )
    {
      const std::pair<node_type*, bool> result = tree_.emplace_unique(std::forward<Args>(args)...);
      return {iterator(result.first), result.second};
    }

    /**
     * Reference to the mapped value of `k`. A missing key is inserted at the gap its lower bound names, with a
     * value-initialised mapped value.
     */
    mapped_type& operator[](
      const key_type& k
    )
    {
      if constexpr (tree_type::one_search) {
        // One search, and the value is built in its node.
        return tree_.find_or_emplace(k, std::piecewise_construct, std::forward_as_tuple(k), std::tuple<>())
          .first->value.second;
      } else {
        iterator where = lower_bound(k);
        if (where == end() || tree_.key_comp()(k, where->first)) {
          where = insert(const_iterator(where), value_type(k, mapped_type()));
        }
        return where->second;
      }
    }

    /**
     * Unlinks the node under `pos`, frees it and returns a cursor on the following element.
     */
    iterator erase(
      const_iterator pos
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
      const_iterator first,
      const_iterator last
    )
    {
      return iterator(tree_.erase_range(first.links(), last.links()));
    }

    void swap(
      map& other
    ) noexcept
    {
      tree_.swap(other.tree_);
    }

  private:
    tree_type tree_;
  };

  /**
   * Ordered map that keeps equal keys, in insertion order; it has no `operator[]` and no `at`.
   * `CAiReconDBImpl::mBlipMap` is one.
   */
  template <
    class Key,
    class T,
    class Less = std::less<Key>,
    class Alloc = default_rb_allocator<std::pair<const Key, T>>>
  class multimap
  {
    using traits = detail::rb_map_traits<Key, T, Less, Alloc>;
    using tree_type = detail::rb_tree<traits, Alloc>;
    using node_type = typename tree_type::node_type;

  public:
    using key_type = Key;
    using mapped_type = T;
    using value_type = std::pair<const Key, T>;
    using key_compare = Less;
    using allocator_type = Alloc;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = value_type&;
    using const_reference = const value_type&;

    using iterator = detail::rb_iterator<traits, false>;
    using const_iterator = detail::rb_iterator<traits, true>;

    multimap() noexcept {}
    explicit multimap(
      const key_compare& comp,
      const allocator_type& alloc = allocator_type()
    )
      : tree_(comp, alloc)
    {}
    explicit multimap(
      const allocator_type& alloc
    )
      : tree_(alloc)
    {}
    multimap(
      const multimap& o
    )
      : tree_(o.tree_)
    {}
    multimap(
      const multimap& o,
      const allocator_type& alloc
    )
      : tree_(o.tree_, alloc)
    {}
    multimap& operator=(
      const multimap& o
    )
    {
      if (this != &o) {
        tree_ = o.tree_;
      }
      return *this;
    }
    multimap(
      multimap&& o
    ) noexcept
      : tree_(std::move(o.tree_))
    {}
    multimap(
      multimap&& o,
      const allocator_type& alloc
    )
      : tree_(std::move(o.tree_), alloc)
    {}
    multimap& operator=(
      multimap&& o
    ) noexcept
    {
      if (this != &o) {
        tree_ = std::move(o.tree_);
      }
      return *this;
    }

    template <class InputIt>
    multimap(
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

    multimap(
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

    [[nodiscard]] size_type size() const noexcept
    {
      return tree_.size();
    }
    [[nodiscard]] bool empty() const noexcept
    {
      return tree_.empty();
    }
    [[nodiscard]] key_compare key_comp() const
    {
      return tree_.key_comp();
    }

    [[nodiscard]] iterator find(
      const key_type& k
    )
    {
      return iterator(tree_.find_node(k));
    }
    [[nodiscard]] const_iterator find(
      const key_type& k
    ) const
    {
      return const_iterator(tree_.find_node(k));
    }
    [[nodiscard]] size_type count(
      const key_type& k
    ) const
    {
      return tree_.count(k);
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
    )
    {
      return iterator(tree_.lower_bound_node(k));
    }
    [[nodiscard]] const_iterator lower_bound(
      const key_type& k
    ) const
    {
      return const_iterator(tree_.lower_bound_node(k));
    }
    [[nodiscard]] iterator upper_bound(
      const key_type& k
    )
    {
      return iterator(tree_.upper_bound_node(k));
    }
    [[nodiscard]] const_iterator upper_bound(
      const key_type& k
    ) const
    {
      return const_iterator(tree_.upper_bound_node(k));
    }
    [[nodiscard]] std::pair<iterator, iterator> equal_range(
      const key_type& k
    )
    {
      const auto range = tree_.equal_range(k);
      return {iterator(range.first), iterator(range.second)};
    }

    /**
     * Always inserts; equal keys keep insertion order. See `rb_tree::insert_equal`.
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
    size_type erase(
      const key_type& k
    )
    {
      return tree_.erase(k);
    }

    void clear() noexcept
    {
      tree_.clear();
    }
    void swap(
      multimap& other
    ) noexcept
    {
      tree_.swap(other.tree_);
    }

  private:
    tree_type tree_;
  };
} // namespace fa

#pragma pack(pop)
