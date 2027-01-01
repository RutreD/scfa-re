// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace scfa::core
{
  /**
   * Added in our engine implementation: a map kept as one sorted, contiguous array of (key, value) pairs. Iteration
   * order is key order, as in `fa::map`, but walking it reads consecutive memory instead of following a tree node
   * per element, and a lookup is a binary search over that array. For small maps that are walked often (a threat-map
   * cell's blips). Inserting or erasing moves the elements after it, so pointers and iterators to elements stay
   * valid only until the next insert or erase.
   */
  template <class Key, class T>
  class SortedVectorMap
  {
  public:
    using key_type = Key;
    using mapped_type = T;
    using value_type = std::pair<Key, T>;
    using storage_type = std::vector<value_type>;
    using iterator = typename storage_type::iterator;
    using const_iterator = typename storage_type::const_iterator;
    using size_type = std::size_t;

    [[nodiscard]] iterator begin() noexcept
    {
      return mItems.begin();
    }
    [[nodiscard]] const_iterator begin() const noexcept
    {
      return mItems.begin();
    }
    [[nodiscard]] iterator end() noexcept
    {
      return mItems.end();
    }
    [[nodiscard]] const_iterator end() const noexcept
    {
      return mItems.end();
    }
    [[nodiscard]] size_type size() const noexcept
    {
      return mItems.size();
    }
    [[nodiscard]] bool empty() const noexcept
    {
      return mItems.empty();
    }
    void clear() noexcept
    {
      mItems.clear();
    }
    void reserve(
      const size_type count
    )
    {
      mItems.reserve(count);
    }

    /**
     * First element whose key is not less than `key`.
     */
    [[nodiscard]] iterator lower_bound(
      const Key& key
    )
    {
      return std::lower_bound(mItems.begin(), mItems.end(), key, [](const value_type& item, const Key& k) {
        return item.first < k;
      });
    }
    [[nodiscard]] const_iterator lower_bound(
      const Key& key
    ) const
    {
      return std::lower_bound(mItems.begin(), mItems.end(), key, [](const value_type& item, const Key& k) {
        return item.first < k;
      });
    }
    [[nodiscard]] iterator find(
      const Key& key
    )
    {
      const iterator it = lower_bound(key);
      return (it != mItems.end() && !(key < it->first)) ? it : mItems.end();
    }
    [[nodiscard]] const_iterator find(
      const Key& key
    ) const
    {
      const const_iterator it = lower_bound(key);
      return (it != mItems.end() && !(key < it->first)) ? it : mItems.end();
    }

    /**
     * The value of `key`, value-initialized and inserted in key order when absent (as `std::map::operator[]`).
     */
    T& operator[](
      const Key& key
    )
    {
      iterator it = lower_bound(key);
      if (it == mItems.end() || key < it->first) {
        it = mItems.insert(it, value_type(key, T{}));
      }
      return it->second;
    }

    /**
     * Removes the element at `it`; returns the element after it.
     */
    iterator erase(
      const iterator it
    )
    {
      return mItems.erase(it);
    }

    /**
     * Appends an element whose key is greater than every key held (a load in key order).
     */
    void push_back_sorted(
      const Key& key,
      const T& value
    )
    {
      mItems.emplace_back(key, value);
    }

  private:
    storage_type mItems;
  };
} // namespace scfa::core
