// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * MSVC8-era `stdext::hash_map` / `stdext::hash_set` (from `<hash_map>` /
 * `<hash_set>`). Both are one `_Hash` table (`detail::hash_table` here) that
 * differs only in how a key is read out of an element.
 *
 * The engine instantiates the map for the A* search node table owned by
 * `moho::PathQueue::ImplBase` (see `scfa/core/algorithms/AStarSearch.h`) and the
 * path cluster caches, and the set for the allocation log's symbol-address
 * cache (`MemHookAddr`, moho/app/WinMain.cpp). Its structure follows MSVC8's
 * design rather than the modern `std::unordered_map`:
 *
 *   - Elements live in a single sorted `fa::list`, not in per-bucket chains.
 *     A bucket is a *window* `[mVec[b], mVec[b + 1])` into that one list, so
 *     adjacent buckets share boundary iterators and an empty bucket is simply a
 *     window whose two boundaries are equal.
 *   - The table uses **linear hashing**: `mMaxidx` buckets are live out of a
 *     `mMask + 1` address space, and `_Grow` splits exactly one bucket per call
 *     instead of rehashing the whole table.
 * - `hash_compare` pseudorandomizes every key hash with the Park-Miller
 *   minstd step MSVC8 shipped, reproduced exactly because the bucket
 *   assignment - and therefore iteration order - is observable. An integral
 *   key's hash is `key ^ 0xDEADBEEF` (VC8's `_HASH_SEED`) first; other key
 *   types supply their own.
 */

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iterator>
#include <type_traits>
#include <utility>

#include "legacy/containers/Vector.h"

namespace fa
{
  /**
   * `stdext::hash_compare`'s pseudorandomizing transform. Key types that supply their own `hash_value` end in this step
   * over their hash; integral keys reach it through `hash_compare` after the `_HASH_SEED` XOR.
   */
  [[nodiscard]] inline std::size_t hash_value(
    const std::int32_t key
  ) noexcept
  {
    // `ldiv`'s quotient and remainder are by definition `key / 127773` and `key % 127773` (both
    // truncating, C99 section 7.20.6.2); written out, the compiler turns the constant division into a
    // multiply instead of a library call on every hash.
    const std::int32_t quot = key / 127773;
    const std::int32_t rem = key % 127773;
    std::int32_t scrambled = 16807 * rem - 2836 * quot;
    if (scrambled < 0) {
      scrambled += 2147483647;
    }
    return static_cast<std::size_t>(scrambled);
  }

  /**
   * GUARDED(sim-parity): a walk over a hash map visits the same items in the same order.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/order/containers-and-sorting.md#walk-of-a-hash-map
   * - **Differs:** each C++ library has its own hash and its own number of buckets.
   * - **Right:** the original game's library.
   * - **Use:** fa::hash_map and fa::hash_set
   * - **Never:** std::unordered_map where the simulation walks it.
   * - **Test:** FaHashValue.IsTheParkMillerStep, FaHashValue.CompareHashesIntegersAndPointersWithTheSeed
   */
  inline constexpr std::size_t hash_seed = 0xDEADBEEFu; // the seed of the original game's library

  /**
   * MSVC8 `stdext::hash_compare`: bundles the hash function and the strict
   * weak ordering used to keep each bucket window sorted.
   *
   * Holds `Pred` by value (an empty `std::less` in every engine
   * instantiation), which is what gives the enclosing `hash_map` its 4-byte
   * leading member.
   */
  template <class Key, class Pred = std::less<Key>>
  class hash_compare
  {
    Pred comp;

  public:
    static constexpr std::size_t bucket_size = 4;
    static constexpr std::size_t min_buckets = 8;

    hash_compare() = default;

    explicit hash_compare(
      const Pred& pred
    )
      : comp(pred)
    {}

    /**
     * GUARDED(sim-parity): a key gets the hash of a 32-bit long.
     * - **Place:**
     *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/data/types-and-layout.md#hash-of-a-whole-number
     * - **Differs:** long has 64 bits on Linux, macOS and Android, so a whole number would get another hash there, and
     * a walk another order.
     * - **Right:** the hash of 32 bits.
     * - **Use:** fa::hash_value, which takes a std::int32_t.
     * - **Never:** a hash of a long or of std::size_t.
     * - **Test:** FaHashValue.AWholeNumberHasTheHashOf32Bits
     */
    [[nodiscard]] std::size_t operator()(
      const Key& key
    ) const
    {
      if constexpr (std::is_pointer_v<Key>) {
        // VC8 hashes the low address bits, while std::less<Key>
        // compares the complete pointer. Collisions are valid on x64.
        return hash_value(static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(key) ^ hash_seed));
      } else if constexpr (std::is_integral_v<Key>) {
        return hash_value(static_cast<std::int32_t>(static_cast<std::size_t>(key) ^ hash_seed));
      } else {
        return hash_value(key);
      }
    }

    /**
     * Orders two keys inside a bucket window.
     */
    [[nodiscard]] bool operator()(
      const Key& lhs,
      const Key& rhs
    ) const
    {
      return comp(lhs, rhs);
    }
  };

  namespace detail
  {
    /**
     * `hash_map`'s key is the element's `first`.
     */
    struct hash_map_key
    {
      template <class Pair>
      [[nodiscard]] static const auto& operator()(
        const Pair& value
      ) noexcept
      {
        return value.first;
      }
    };

    /**
     * `hash_set`'s key is the element itself.
     */
    struct hash_set_key
    {
      template <class Key>
      [[nodiscard]] static const Key& operator()(
        const Key& value
      ) noexcept
      {
        return value;
      }
    };

    /**
     * VC8's `_Hash`: the table `hash_map` and `hash_set` both are. `KeyOf`
     * reads the key out of an element.
     */
    template <class Key, class Value, class Traits, class KeyOf>
    class hash_table
    {
    public:
      using key_type = Key;
      using value_type = Value;
      using list_type = list<value_type>;
      using iterator = typename list_type::iterator;
      using const_iterator = typename list_type::const_iterator;
      using size_type = std::size_t;

    private:
      Traits mTraits;
      list_type mList;
      vector<iterator> mVec;
      size_type mMask;
      size_type mMaxidx;

    public:
      /**
       * VC8's `_Hash` constructor: the bucket array is built by the count-value `vector` constructor, not by
       * `_Init()`'s `assign`, which only `clear()` reaches.
       */
      hash_table()
        : mTraits()
        , mList()
        , mVec(Traits::min_buckets + 1, mList.end())
        , mMask(1)
        , mMaxidx(1)
      {}

      /**
       * No copies: the buckets are iterators into the list, so a member-wise copy would walk its source's nodes.
       * Nothing copies a table; a move takes the list's nodes along, and the buckets with them.
       */
      hash_table(const hash_table&) = delete;
      hash_table& operator=(const hash_table&) = delete;
      hash_table(hash_table&&) = default;
      hash_table& operator=(hash_table&&) = default;

      [[nodiscard]] iterator begin()
      {
        return mList.begin();
      }
      [[nodiscard]] iterator end()
      {
        return mList.end();
      }
      [[nodiscard]] const_iterator begin() const
      {
        return mList.begin();
      }
      [[nodiscard]] const_iterator end() const
      {
        return mList.end();
      }
      [[nodiscard]] size_type size() const
      {
        return mList.size();
      }
      [[nodiscard]] bool empty() const
      {
        return mList.empty();
      }

      /**
       * Counts the elements in the key's equal range.
       */
      [[nodiscard]] size_type count(
        const key_type& key
      )
      {
        const auto range = equal_range(key);
        return static_cast<size_type>(std::distance(range.first, range.second));
      }

      /**
       * Drops every element and re-arms the bucket window array so the table is back to its freshly-constructed
       * single-bucket state.
       */
      void clear()
      {
        mList.clear();
        _Init();
        mMask = 1;
        mMaxidx = 1;
      }

      /**
       * Walks the sorted bucket window forward while `node.key < key`, then
       * returns that node when the keys compare equal and `end()` otherwise.
       */
      [[nodiscard]] iterator find(
        const key_type& key
      )
      {
        const size_type bucket = _Buckno(key);
        iterator scan = mVec[bucket];
        const iterator windowEnd = mVec[bucket + 1];

        while (scan != windowEnd) {
          if (!mTraits(_Kfn(*scan), key)) {
            // Ordering stops here; only an exact match is a hit.
            return mTraits(key, _Kfn(*scan)) ? mList.end() : scan;
          }
          ++scan;
        }
        return mList.end();
      }

      /**
       * Grows the table when the load factor is exceeded, locates the sorted insertion point by scanning the bucket
       * window *backwards* from its end boundary, and links the new node there.
       */
      std::pair<iterator, bool> insert(
        const value_type& value
      )
      {
        if (mMaxidx <= mList.size() / 4) {
          _Grow();
        }

        const size_type bucket = _Buckno(_Kfn(value));
        const iterator windowBegin = mVec[bucket];
        iterator where = mVec[bucket + 1];

        if (windowBegin != where) {
          for (;;) {
            --where;
            if (!mTraits(_Kfn(value), _Kfn(*where))) {
              // key(*where) <= key(value)
              if (!mTraits(_Kfn(*where), _Kfn(value))) {
                return std::pair<iterator, bool>(where, false);
              }
              ++where;
              break;
            }
            if (windowBegin == where) {
              break;
            }
          }
        }

        const iterator displaced = where;
        const iterator inserted = mList.insert(where, value);
        _RetargetBucketStarts(bucket, displaced, inserted);
        return std::pair<iterator, bool>(inserted, true);
      }

      /**
       * Returns the half-open window of elements equivalent to `key`. The bucket window is kept sorted.
       */
      [[nodiscard]] std::pair<iterator, iterator> equal_range(
        const key_type& key
      )
      {
        const size_type bucket = _Buckno(key);
        const iterator windowEnd = mVec[bucket + 1];

        for (iterator lower = mVec[bucket]; lower != windowEnd; ++lower) {
          if (mTraits(_Kfn(*lower), key)) {
            continue;
          }

          iterator upper = lower;
          while (upper != windowEnd && !mTraits(key, _Kfn(*upper))) {
            ++upper;
          }

          if (lower == upper) {
            break;
          }
          return std::pair<iterator, iterator>(lower, upper);
        }

        return std::pair<iterator, iterator>(mList.end(), mList.end());
      }

      /**
       * Drops one element and returns its successor. This is a bucket-window operation, not a plain list erase. Because
       * a bucket is the window `[mVec[b], mVec[b + 1])` into the single element list.
       */
      iterator erase(
        iterator where
      )
      {
        iterator next = where;
        ++next;

        _RetargetBucketStarts(_Buckno(_Kfn(*where)), where, next);
        return mList.erase(where);
      }

      /**
       * Erases `[first, last)`. Every other range is erased one element at a time with the successor latched before the
       * node dies - `erase(first++)`.
       */
      iterator erase(
        iterator first,
        iterator last
      )
      {
        if (first == mList.begin() && last == mList.end()) {
          clear();
          return mList.begin();
        }

        while (first != last) {
          erase(first++);
        }
        return first;
      }

      /**
       * Erases every element equivalent to `key` and returns how many were removed. The count is taken by walking the
       * equivalent range before it is erased (which is MSVC8's `_Distance` for a bidirectional range).
       */
      size_type erase(
        const key_type& key
      )
      {
        const std::pair<iterator, iterator> range = equal_range(key);
        const auto removed = static_cast<size_type>(std::distance(range.first, range.second));

        erase(range.first, range.second);
        return removed;
      }

    private:
      [[nodiscard]] static const key_type& _Kfn(
        const value_type& value
      ) noexcept
      {
        return KeyOf{}(value);
      }

      /**
       * Fills the bucket array with the list's end: every bucket empty.
       */
      void _Init()
      {
        mVec.assign(Traits::min_buckets + 1, mList.end());
      }

      /**
       * Maps one key onto a live bucket index. `mMask + 1` is the *address space*, but only `mMaxidx` buckets exist
       * yet; addresses beyond that fold back onto the not-yet-split half of the table.
       */
      [[nodiscard]] size_type _Buckno(
        const key_type& key
      ) const
      {
        const size_type bucket = mTraits(key) & mMask;
        return (mMaxidx <= bucket) ? bucket - (mMask >> 1) - 1 : bucket;
      }

      /**
       * Hands every bucket boundary that still names `displaced` over to `replacement`. Empty buckets share boundaries,
       * so the walk continues downward for as long as the entries keep matching, and stops at index 0.
       */
      void _RetargetBucketStarts(
        size_type bucket,
        iterator displaced,
        iterator replacement
      )
      {
        if (mVec[bucket] != displaced) {
          return;
        }
        for (;;) {
          mVec[bucket] = replacement;
          if (bucket == 0) {
            return;
          }
          --bucket;
          if (mVec[bucket] != displaced) {
            return;
          }
        }
      }

      /**
       * Publishes one additional bucket. The bucket whose address space is being split is rescanned, and every node
       * that no longer hashes to it is spliced to the list tail where the new bucket window is forming.
       */
      void _Grow()
      {
        const size_type windowCount = mVec.size();
        if (windowCount - 1 > mMaxidx) {
          if (mMask < mMaxidx) {
            mMask = 2 * mMask + 1;
          }
        } else {
          mMask = 2 * windowCount - 3;
          mVec.resize(2 * windowCount - 1, mList.end());
        }

        const size_type splitBucket = mMaxidx - (mMask >> 1) - 1;
        iterator scan = mVec[splitBucket];

        while (mVec[splitBucket + 1] != scan) {
          if ((mTraits(_Kfn(*scan)) & mMask) == splitBucket) {
            ++scan;
            continue;
          }

          iterator next = scan;
          ++next;

          if (next != mList.end()) {
            _RetargetBucketStarts(splitBucket, scan, next);
            mList.splice(mList.end(), mList, scan, next);
            mVec[mMaxidx + 1] = mList.end();
            scan = mList.end();
            --scan;
          }

          // The freshly-migrated node becomes the start of every trailing
          // empty bucket window down to the one being split.
          for (size_type index = mMaxidx; index > splitBucket; --index) {
            if (mVec[index] != mList.end()) {
              break;
            }
            mVec[index] = scan;
          }

          if (next == mList.end()) {
            break;
          }
          scan = next;
        }

        ++mMaxidx;
      }
    };
  } // namespace detail

  template <class Key, class T, class Traits = hash_compare<Key>>
  class hash_map : public detail::hash_table<Key, std::pair<const Key, T>, Traits, detail::hash_map_key>
  {
    using base_type = detail::hash_table<Key, std::pair<const Key, T>, Traits, detail::hash_map_key>;

  public:
    using key_type = Key;
    using mapped_type = T;
    using value_type = typename base_type::value_type;
    using iterator = typename base_type::iterator;

    /**
     * Returns the mapped value for `key`, default-constructing and inserting
     * the element first when the key is absent.
     */
    [[nodiscard]] mapped_type& operator[](
      const key_type& key
    )
    {
      const iterator found = this->find(key);
      if (found != this->end()) {
        return found->second;
      }
      return this->insert(value_type(key, mapped_type())).first->second;
    }
  };

  /**
   * `stdext::hash_set`: the same table keyed by the element itself. Its
   * iterator is the list's, mutable, as VC8's was.
   */
  template <class Key, class Traits = hash_compare<Key>>
  class hash_set : public detail::hash_table<Key, Key, Traits, detail::hash_set_key>
  {};
} // namespace fa
