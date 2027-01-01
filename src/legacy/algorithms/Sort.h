// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * MSVC8's `std::sort` (introsort), because the order of elements that compare equal is part of the game: the AI's build
 * placement, for one, walks the sorted result, and today's `std::sort` orders equal elements otherwise.
 *
 * The driver recurses into the smaller partition and loops on the larger one, which keeps the stack depth logarithmic.
 */

#include <cstddef>
#include <iterator>
#include <utility>

namespace fa
{
  namespace detail
  {
    /**
     * Below this many elements the sort switches to insertion sort.
     */
    inline constexpr std::ptrdiff_t kInsertionSortMax = 32;

    /**
     * Above this element count (checked against `(last - 1) - first`, i.e. at
     * most 41 elements takes the plain-median3 path), `_Median` upgrades from a
     * single `median3` call to the 9-point "ninther" sampled by
     * `select_ninther` below.
     */
    inline constexpr std::ptrdiff_t kNintherCountLimit = 40;

    template <class T>
    void iter_swap_value(
      T& lhs,
      T& rhs
    )
    {
      T temp = lhs;
      lhs = rhs;
      rhs = temp;
    }

    /**
     * Orders `*a`, `*b`, `*c` so that the median ends up in `*b`. The third compare-and-swap is unconditional, as in
     * VC8's `_Med3`: the predicate is called exactly three times.
     */
    template <class T, class Compare>
    void median3(
      T* const a,
      T* const b,
      T* const c,
      Compare comp
    )
    {
      if (comp(*b, *a)) {
        iter_swap_value(*a, *b);
      }
      if (comp(*c, *b)) {
        iter_swap_value(*b, *c);
      }
      if (comp(*b, *a)) {
        iter_swap_value(*a, *b);
      }
    }

    template <class T, class Compare>
    void select_ninther(
      T* const first,
      T* const middle,
      T* const last,
      Compare comp
    )
    {
      const std::ptrdiff_t step = (last - first) / 8;
      T* const lastIncl = last - 1;
      T* const nearStart = first + step;
      T* const nearEnd = lastIncl - step;

      median3(first, nearStart, first + 2 * step, comp);
      median3(middle - step, middle, middle + step, comp);
      median3(lastIncl - 2 * step, nearEnd, lastIncl, comp);
      median3(nearStart, middle, nearEnd, comp);
    }

    /**
     * VC8's `_Rotate` for random-access iterators, the body behind `std::rotate`: the gcd-cycle ("juggling") rotation
     * that moves each element once through a chain of `count / gcd(count, shift)` subcycles.
     */
    template <class T>
    void rotate_cycles(
      T* const first,
      T* const middle,
      T* const last
    )
    {
      const std::ptrdiff_t shift = middle - first;
      std::ptrdiff_t count = last - first;
      for (std::ptrdiff_t factor = shift; factor != 0;) {
        // gcd of the shift and the length is the subcycle count.
        const std::ptrdiff_t next = count % factor;
        count = factor;
        factor = next;
      }
      if (count < last - first) {
        for (; 0 < count; --count) {
          // Rotate one subcycle, starting at `first + count`.
          T* const hole = first + count;
          T* next = hole;
          T value = *hole;
          T* next1 = (next + shift == last) ? first : next + shift;
          while (next1 != hole) {
            *next = *next1;
            next = next1;
            next1 = (shift < last - next1) ? next1 + shift : first + (shift - (last - next1));
          }
          *next = value;
        }
      }
    }

    /**
     * `std::rotate(first, middle, last)`: nothing to do when either side is empty.
     */
    template <class T>
    void rotate(
      T* const first,
      T* const middle,
      T* const last
    )
    {
      if (first != middle && middle != last) {
        rotate_cycles(first, middle, last);
      }
    }

    /**
     * VC8's `_Insertion_sort`: walks forward from the second element and rotates each one back over the run of
     * predecessors that compare greater. An element that compares less than `*first` goes straight to the front; for
     * any other, the scan back stops at the first predecessor that does not compare greater.
     */
    template <class T, class Compare>
    void insertion_sort(
      T* const first,
      T* const last,
      Compare comp
    )
    {
      if (first == last) {
        return;
      }

      for (T* next = first; ++next != last;) {
        T* next1 = next;
        if (comp(*next, *first)) {
          // New earliest element: rotate it to the front.
          rotate(first, next, ++next1);
        } else {
          // Look for the insertion point after `first`.
          for (T* first1 = next1; comp(*next, *--first1); next1 = first1) {}
          rotate(next1, next, next + 1);
        }
      }
    }

    /**
     * Sifts the value at `hole` down over `count` elements, then settles it upward: the two-phase form, which does one
     * comparison per level on the way down instead of two.
     */
    template <class T, class Compare>
    void adjust_heap(
      T* const first,
      std::ptrdiff_t hole,
      const std::ptrdiff_t count,
      T value,
      Compare comp
    )
    {
      const std::ptrdiff_t top = hole;
      std::ptrdiff_t child = 2 * hole + 2;

      for (; child < count; child = 2 * child + 2) {
        if (comp(first[child], first[child - 1])) {
          --child;
        }
        first[hole] = first[child];
        hole = child;
      }

      if (child == count) {
        first[hole] = first[count - 1];
        hole = count - 1;
      }

      // Settle upward from the hole back toward `top`.
      for (std::ptrdiff_t parent = (hole - 1) / 2; top < hole && comp(first[parent], value); parent = (hole - 1) / 2) {
        first[hole] = first[parent];
        hole = parent;
      }
      first[hole] = value;
    }

    template <class T, class Compare>
    void make_heap(
      T* const first,
      T* const last,
      Compare comp
    )
    {
      const std::ptrdiff_t count = last - first;
      if (count < 2) {
        return;
      }
      for (std::ptrdiff_t hole = count / 2; hole > 0;) {
        --hole;
        adjust_heap(first, hole, count, first[hole], comp);
      }
    }

    /**
     * Repeatedly swaps the root to the back and re-sifts over the shrinking
     * prefix.
     */
    template <class T, class Compare>
    void sort_heap(
      T* const first,
      T* last,
      Compare comp
    )
    {
      for (std::ptrdiff_t count = last - first; count > 1; --count) {
        T value = first[count - 1];
        first[count - 1] = first[0];
        adjust_heap(first, 0, count - 1, value, comp);
      }
    }

    /**
     * Partitions around the median of first/middle/last and returns the half-open run of elements that compare equal to
     * the pivot, so the driver can skip that whole block instead of re-sorting it.
     */
    template <class T, class Compare>
    std::pair<T*, T*> unguarded_partition(
      T* const first,
      T* const last,
      Compare comp
    )
    {
      T* const middle = first + (last - first) / 2;
      if (last - 1 - first > kNintherCountLimit) {
        select_ninther(first, middle, last, comp);
      } else {
        median3(first, middle, last - 1, comp);
      }

      T pivot = *middle;
      T* pivotFirst = middle;
      T* pivotLast = pivotFirst + 1;

      // Widen the equal-run outward from the pivot before scanning.
      while (first < pivotFirst && !comp(*(pivotFirst - 1), pivot) && !comp(pivot, *(pivotFirst - 1))) {
        --pivotFirst;
      }
      while (pivotLast < last && !comp(*pivotLast, pivot) && !comp(pivot, *pivotLast)) {
        ++pivotLast;
      }

      T* greaterFirst = pivotLast;
      T* greaterLast = pivotFirst;

      for (;;) {
        for (; greaterFirst < last; ++greaterFirst) {
          if (comp(pivot, *greaterFirst)) {
            continue;
          }
          if (comp(*greaterFirst, pivot)) {
            break;
          }
          if (pivotLast++ != greaterFirst) {
            iter_swap_value(*(pivotLast - 1), *greaterFirst);
          }
        }

        for (; first < greaterLast; --greaterLast) {
          if (comp(*(greaterLast - 1), pivot)) {
            continue;
          }
          if (comp(pivot, *(greaterLast - 1))) {
            break;
          }
          if (--pivotFirst != greaterLast - 1) {
            iter_swap_value(*pivotFirst, *(greaterLast - 1));
          }
        }

        if (greaterLast == first && greaterFirst == last) {
          return std::pair<T*, T*>(pivotFirst, pivotLast);
        }

        if (greaterLast == first) {
          if (pivotLast != greaterFirst) {
            iter_swap_value(*pivotFirst, *pivotLast);
          }
          ++pivotLast;
          iter_swap_value(*pivotFirst, *greaterFirst);
          ++pivotFirst;
          ++greaterFirst;
        } else if (greaterFirst == last) {
          --greaterLast;
          --pivotFirst;
          if (greaterLast != pivotFirst) {
            iter_swap_value(*greaterLast, *pivotFirst);
          }
          --pivotLast;
          iter_swap_value(*pivotFirst, *pivotLast);
        } else {
          --greaterLast;
          iter_swap_value(*greaterFirst, *greaterLast);
          ++greaterFirst;
        }
      }
    }

    /**
     * The introsort driver. Partitions while the range is large and the recursion budget holds, recursing into the
     * smaller side and looping on the larger.
     */
    template <class T, class Compare>
    void sort_impl(
      T* first,
      T* last,
      std::ptrdiff_t ideal,
      Compare comp
    )
    {
      while (kInsertionSortMax < last - first && ideal > 0) {
        const std::pair<T*, T*> middle = unguarded_partition(first, last, comp);

        ideal = (ideal / 2) + (ideal / 2 / 2);

        if (middle.first - first < last - middle.second) {
          sort_impl(first, middle.first, ideal, comp);
          first = middle.second;
        } else {
          sort_impl(middle.second, last, ideal, comp);
          last = middle.first;
        }
      }

      if (kInsertionSortMax < last - first) {
        make_heap(first, last, comp);
        sort_heap(first, last, comp);
      } else if (last - first > 1) {
        insertion_sort(first, last, comp);
      }
    }
  } // namespace detail

  /**
   * MSVC8's `std::sort(first, last, comp)`. The recursion budget starts at `last - first`.
   *
   * GUARDED(sim-parity): items that compare equal come out in one order.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/order/containers-and-sorting.md#equal-items
   * - **Differs:** each C++ library sorts them in its own.
   * - **Right:** the order of the original game's library.
   * - **Use:** fa::sort
   * - **Never:** std::sort in the simulation, unless no two items can be equal.
   * - **Test:** FaSort.KeyedSortIsAPermutationInKeyOrder; which equal item comes first only recorded games show
   */
  template <class T, class Compare>
  void sort(
    T* const first,
    T* const last,
    Compare comp
  )
  {
    detail::sort_impl(first, last, last - first, comp);
  }
} // namespace fa
