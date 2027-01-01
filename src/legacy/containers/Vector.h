// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <concepts>
#include <iterator>
#include <memory>
#include <new>
#include <type_traits>
#include <stdexcept>
#include <vector>

#include "scfa/core/memory/MemoryRefusal.h"

namespace fa
{
  namespace detail
  {
    /**
     * A position in the 32-bit words of a vector<bool>: a word and a bit in it, 0 to 31.
     */
    struct vector_bool_word_cursor
    {
      std::uint32_t* word;
      std::uint32_t bit;
    };

    /**
     * Advances vector<bool>-style cursor by a signed bit delta.
     */
    [[nodiscard]] inline vector_bool_word_cursor* AdvanceCursorBits(
      vector_bool_word_cursor* const cursor,
      const int bitDelta
    ) noexcept
    {
      if (bitDelta != 0) {
        if (bitDelta >= 0 || cursor->bit >= static_cast<std::uint32_t>(-bitDelta)) {
          const std::uint32_t advancedBits = static_cast<std::uint32_t>(static_cast<int>(cursor->bit) + bitDelta);
          cursor->word += advancedBits >> 5;
          cursor->bit = advancedBits & 0x1Fu;
        } else {
          const int advancedBits = static_cast<int>(cursor->bit) + bitDelta;
          cursor->word += -1 - ((-1 - advancedBits) >> 5);
          cursor->bit = static_cast<std::uint32_t>(advancedBits) & 0x1Fu;
        }
      }

      return cursor;
    }

    /**
     * Runtime dword view: one leading 32-bit metadata word, then begin, end and capacity end.
     */
    struct vector_bool_storage
    {
      std::uint32_t prefix;
      std::uint32_t* begin;
      std::uint32_t* end;
      std::uint32_t* capacityEnd;
    };

    /**
     * Inserts `count` copies of `fillValue` at `insertAt` in one legacy dword
     * vector, preserving VC8 growth/shift behavior.
     */
    template <class ThrowTooLongFn, class AllocateWordsFn>
    [[nodiscard]] inline std::uint32_t* InsertFillWords(
      vector_bool_storage* const view,
      std::uint32_t* insertAt,
      const std::size_t count,
      const std::uint32_t fillValue,
      ThrowTooLongFn throwTooLong,
      AllocateWordsFn allocateWords
    )
    {
      if (count == 0u) {
        return insertAt;
      }

      const std::size_t currentSize = static_cast<std::size_t>(view->end - view->begin);
      const std::size_t currentCapacity = static_cast<std::size_t>(view->capacityEnd - view->begin);
      const std::size_t insertIndex = static_cast<std::size_t>(insertAt - view->begin);

      if (count > (0x3FFFFFFFu - currentSize)) {
        throwTooLong();
      }

      if (currentCapacity >= currentSize + count) {
        const std::size_t tailCount = static_cast<std::size_t>(view->end - insertAt);
        if (tailCount != 0u) {
          std::memmove(insertAt + count, insertAt, tailCount * sizeof(std::uint32_t));
        }
        view->end += count;
        std::fill_n(insertAt, count, fillValue);
        return insertAt;
      }

      std::size_t newCapacity = currentCapacity + (currentCapacity >> 1);
      if (newCapacity < (currentSize + count)) {
        newCapacity = currentSize + count;
      }
      if (newCapacity > 0x3FFFFFFFu) {
        newCapacity = currentSize + count;
      }

      std::uint32_t* const newBegin = (newCapacity != 0u)
        ? static_cast<std::uint32_t*>(allocateWords(static_cast<unsigned int>(newCapacity)))
        : static_cast<std::uint32_t*>(::operator new(0));
      std::uint32_t* const newInsert = newBegin + insertIndex;

      if (insertIndex != 0u) {
        std::memmove(newBegin, view->begin, insertIndex * sizeof(std::uint32_t));
      }
      std::fill_n(newInsert, count, fillValue);
      if (currentSize != insertIndex) {
        std::memmove(newInsert + count, insertAt, (currentSize - insertIndex) * sizeof(std::uint32_t));
      }

      if (view->begin != nullptr) {
        ::operator delete(view->begin);
      }

      view->begin = newBegin;
      view->end = newBegin + (currentSize + count);
      view->capacityEnd = newBegin + newCapacity;
      return newInsert;
    }

    /**
     * Ensures logical word count by delegating grow/erase operations while
     * preserving legacy pointer update ordering.
     */
    template <class GrowWordsFn, class EraseWordRangeFn>
    [[nodiscard]] inline std::size_t ResizeWordStorage(
      vector_bool_storage* const view,
      const std::size_t desiredWordCount,
      const std::uint32_t fillWord,
      GrowWordsFn growWords,
      EraseWordRangeFn eraseWordRange
    )
    {
      const std::size_t currentWordCount =
        (view->begin != nullptr) ? static_cast<std::size_t>(view->end - view->begin) : 0u;

      if (desiredWordCount > currentWordCount) {
        growWords(view, view->end, desiredWordCount - currentWordCount, fillWord);
      } else if (view->begin != nullptr && desiredWordCount < currentWordCount) {
        eraseWordRange(view, view->begin + desiredWordCount, view->end);
      }
      return desiredWordCount;
    }
  } // namespace detail

  namespace detail
  {
    /**
     * VC8's `_Allocate(count, (T*)0)` from `<xmemory>`: refuses a count whose byte size would wrap 32 bits with
     * `bad_alloc`, otherwise one raw `operator new`.
     */
    template <class T>
    [[nodiscard]] inline T* allocate_checked(
      const std::size_t count
    )
    {
      if (count != 0 && (static_cast<std::size_t>(0xFFFFFFFFu) / count) < sizeof(T)) {
        scfa::MemoryRefused::ThrowForMany(count, sizeof(T));
      }
      return static_cast<T*>(::operator new(count * sizeof(T)));
    }
  } // namespace detail

  /**
   * Vector with the VC8 growth rules. Stores three pointers: begin, end and capacity-end.
   * Provides a minimal modern API: reserve/resize/push_back/emplace_back/clear,
   * copy/move, and conversions to/from std::vector<T>.
   */
  template <class T>
  class vector
  {
  public:
    /**
     * `iterator`/`const_iterator` are public (unlike the fields below) so
     * that generic code written against this container -- e.g.
     * `boost::range_iterator<fa::vector<T>>` resolving
     * `boost::algorithm::split`'s `SequenceSequenceT` for
     * `BuildLobbyIgnoreNameList` (`CMatchLobby.cpp`) -- can name them, the same
     * way every real STL/Dinkumware container exposes its iterator
     * typedefs publicly. Purely a visibility fix: both aliases already
     * existed with this exact meaning, just unreachable from outside the
     * class.
     */
    using iterator = T*;
    using const_iterator = const T*;

  private:
    T* first_;
    T* last_;
    T* end_;

  public:
    /**
     * Default constructor: empty
     */
    vector() noexcept
      : first_(nullptr)
      , last_(nullptr)
      , end_(nullptr)
    {}

    /**
     * real `vector(size_type _Count)` constructor does not value-construct each slot independently.
     */
    explicit vector(
      std::size_t count
    )
      : vector(count, T())
    {}

    /**
     * Construct with count copies of value
     */
    vector(
      std::size_t count,
      const T& value
    )
      : vector()
    {
      // VC8: `if (_Buy(count)) { try { _Mylast = _Ufill(_Myfirst, count,
      // value); } catch (...) { _Tidy(); throw; } }`.
      if (buy(count)) {
        try {
          uninit_fill_n(first_, count, value);
          last_ = first_ + count;
        } catch (...) {
          tidy();
          throw;
        }
      }
    }

    /**
     * `fa::vector<moho::CMatchLobby's fa::string>::vector(InputIt, InputIt)`
     * for `boost::algorithm::split`'s `SequenceSequenceT Tmp(itBegin, itEnd);`
     * step in `func_GetIgnoreNames` (`CMatchLobby.cpp`,
     * `BuildLobbyIgnoreNameList`). This member models that same generic
     * (always-single-pass) shape rather than trying to distinguish iterator
     * categories, since nothing in this codebase's own container types provides
     * a smaller-than- forward-but-labelled-forward iterator otherwise.
     *
     * Construct from an iterator range, inserting one element per step.
     *
     * Guarded against `InputIt` deducing to an integral type so that
     * `vector(count, value)`-shaped calls keep resolving to the
     * count/value constructor above instead of this one (the classic
     * `vector(InputIt,InputIt)` vs. `vector(size_type,const T&)`
     * overload-resolution pitfall).
     */
    template <class InputIt>
      requires(!std::is_integral_v<InputIt>)
    vector(
      InputIt first,
      InputIt last
    )
      : vector()
    {
      for (; first != last; ++first) {
        push_back(*first);
      }
    }

    /**
     * Construct from std::vector (copy)
     */
    explicit vector(
      const std::vector<T>& src
    )
      : vector()
    {
      if (!src.empty()) {
        reserve(src.size());
        uninit_copy_n(src.data(), src.size(), first_);
        last_ = first_ + src.size();
      }
    }

    /**
     * Copy constructor: a block for exactly the source's elements, and copies of them.
     */
    vector(
      const vector& other
    )
      : vector()
    {
      // VC8: `if (_Buy(other.size())) { try { _Mylast = _Ucopy(...); }
      // catch (...) { _Tidy(); throw; } }`.
      const std::size_t n = other.size();
      if (buy(n)) {
        try {
          uninit_copy_n(other.first_, n, first_);
          last_ = first_ + n;
        } catch (...) {
          tidy();
          throw;
        }
      }
    }

    /**
     * Move constructor (steals pointers)
     */
    vector(
      vector&& other
    ) noexcept
      : first_(other.first_)
      , last_(other.last_)
      , end_(other.end_)
    {
      other.first_ = other.last_ = other.end_ = nullptr;
    }

    /**
     * Destroys the elements and frees the block.
     */
    ~vector()
    {
      destroy_all();
      deallocate_all();
    }

    /**
     * The VC8 assign shape this member's `assign()` helper implements: a self-assignment check, then a
     * source-longer-than-capacity branch calling `copy_or_move_assign` over the retained prefix.
     */
    vector& operator=(
      const vector& rhs
    )
    {
      if (this == &rhs)
        return *this;
      // VC8's four arms: empty source clears; a source that fits the
      // live range assigns over it and destroys the excess; one that
      // fits the capacity assigns the live prefix and copy-constructs
      // the rest; anything larger tears the old block down and buys a
      // fresh one of exactly the source's size.
      const std::size_t n = rhs.size();
      if (n == 0) {
        clear();
      } else if (n <= size()) {
        copy_or_move_assign(first_, rhs.first_, n);
        destroy_range(first_ + n, last_);
        last_ = first_ + n;
      } else if (n <= capacity()) {
        const std::size_t cur = size();
        copy_or_move_assign(first_, rhs.first_, cur);
        uninit_copy_n(rhs.first_ + cur, n - cur, first_ + cur);
        last_ = first_ + n;
      } else {
        tidy();
        if (buy(n)) {
          uninit_copy_n(rhs.first_, n, first_);
          last_ = first_ + n;
        }
      }
      return *this;
    }

    /**
     * Move assignment (steals pointers)
     */
    vector& operator=(
      vector&& rhs
    ) noexcept
    {
      if (this == &rhs)
        return *this;
      destroy_all();
      deallocate_all();
      first_ = rhs.first_;
      last_ = rhs.last_;
      end_ = rhs.end_;
      rhs.first_ = rhs.last_ = rhs.end_ = nullptr;
      return *this;
    }

    /**
     * Returns the first element pointer (`first_`).
     */
    T* begin() const noexcept
    {
      return first_;
    }

    /**
     * Returns the one-past-end pointer (`last_`).
     */
    T* end() const noexcept
    {
      return last_;
    }
    [[nodiscard]] bool empty() const noexcept
    {
      return first_ == last_;
    }
    /**
     * Returns element count from retained `[first_, last_)` range.
     */
    [[nodiscard]] std::size_t size() const noexcept
    {
      return static_cast<std::size_t>(last_ - first_);
    }
    /**
     * Returns reserved element capacity from retained `[first_, end_)` range.
     */
    [[nodiscard]] std::size_t capacity() const noexcept
    {
      return static_cast<std::size_t>(end_ - first_);
    }
    T& operator[](
      std::size_t i
    ) const noexcept
    {
      return first_[i];
    }
    /**
     * Returns raw pointer to element slot at `index` in the active range.
     */
    T* ptr_at(
      std::size_t index
    ) const noexcept
    {
      return first_ + index;
    }
    T* data() const noexcept
    {
      return first_;
    }

    /**
     * Front element (no check)
     */
    T& front() const noexcept
    {
      return *first_;
    }

    /**
     * Back element (no check)
     */
    T& back() const noexcept
    {
      return *(last_ - 1);
    }

    /**
     * Reserves room for at least `newCap` elements without changing the size. As in VC8, a request above `max_size()`
     * throws `std::length_error` before the allocator sees it.
     */
    void reserve(
      const std::size_t newCap
    )
    {
      if (newCap <= capacity()) {
        return;
      }
      if (newCap > max_size()) {
        throw_too_long();
      }
      reallocate_to(newCap);
    }

    /**
     * Resizes logical element count to `newSize` by erasing tail elements when shrinking or value-initializing appended
     * slots when growing.
     */
    void resize(
      std::size_t newSize
    )
    {
      // VC8 defines this as `resize(_Newsize, _Ty())`: one default value, built whether or not the vector grows,
      // and every new element a copy of it.
      const T value = T();
      const std::size_t cur = size();
      if (cur < newSize) {
        check_room_for(newSize - cur);
        (void)insert_fill(cur, newSize - cur, value);
      } else if (newSize < cur) {
        erase(first_ + newSize, last_);
      }
    }

    void resize(
      std::size_t newSize,
      const T& value
    )
    {
      const std::size_t cur = size();
      if (cur < newSize) {
        insert(last_, newSize - cur, value);
      } else if (newSize < cur) {
        erase(first_ + newSize, last_);
      }
    }

    /**
     * Clear all elements; keep capacity
     *
     * Collapses logical range to empty by rebasing `last_` to `first_`.
     */
    void clear() noexcept
    {
      destroy_all();
      last_ = first_;
    }

    /**
     * Full teardown while leaving the vector reusable: destroys the live element range, releases the storage block, and
     * clears the `{first_, last_, end_}` triplet.
     */
    void tidy() noexcept
    {
      destroy_all();
      deallocate_all();
    }

    /**
     * Exchange contents with another vector. Swaps the three data-range pointers `{first_, last_, end_}` with `other`.
     */
    void swap(
      vector& other
    ) noexcept
    {
      T* const otherFirst = other.first_;
      T* const otherLast = other.last_;
      T* const otherEnd = other.end_;
      other.first_ = first_;
      other.last_ = last_;
      other.end_ = end_;
      first_ = otherFirst;
      last_ = otherLast;
      end_ = otherEnd;
    }

    /**
     * Drops the storage pointers WITHOUT destroying elements or freeing the block -- the container stops owning what it
     * points at. This is not a `_Tidy()` and must not become one.
     */
    void release_storage_without_free() noexcept
    {
      first_ = nullptr;
      last_ = nullptr;
      end_ = nullptr;
    }

    void push_back(
      const T& value
    )
    {
      (void)emplace_back(value);
    }

    /**
     * Added in our engine implementation: makes room behind the last element, within the capacity, and returns the new
     * element's index.
     */
    std::size_t append_unconstructed() noexcept
    {
      return static_cast<std::size_t>(last_++ - first_);
    }

    /**
     * The same for `count` elements; returns the first one's index.
     */
    std::size_t append_unconstructed(
      const std::size_t count
    ) noexcept
    {
      const std::size_t first = size();
      last_ += count;
      return first;
    }

    /**
     * Push by rvalue
     */
    void push_back(
      T&& value
    )
    {
      (void)emplace_back(std::move(value));
    }

    /**
     * Added in our engine implementation: builds the new element in place. The arguments may refer to an element of
     * this vector.
     */
    template <class... Args>
    T& emplace_back(
      Args&&... args
    )
    {
      if (last_ != end_) {
        ::new (static_cast<void*>(last_)) T(std::forward<Args>(args)...);
        return *(last_++);
      }
      if constexpr (std::is_trivially_copyable_v<T> && std::is_copy_constructible_v<T> && sizeof(T) <= 64u) {
        // Built here and copied, so that what the caller passed need not live in memory for the call below.
        const T value = T(std::forward<Args>(args)...);
        return emplace_back_grow(value);
      } else {
        return emplace_back_grow(std::forward<Args>(args)...);
      }
    }

    /**
     * Pop last. VC8's `pop_back`: `if (!empty()) { _Destroy(_Mylast - 1, _Mylast); --_Mylast; }`.
     * `CEntityDbBoundedPropQueueRuntime::PopAt` shows it inlined: the size test, `destroy_range` over the last node.
     */
    void pop_back() noexcept
    {
      if (!empty()) {
        destroy_range(last_ - 1, last_);
        --last_;
      }
    }

    /**
     * Drops the last element without running its destructor.
     *
     * Running `~T()` there would walk a chain the node is no longer part of.
     */
    void pop_back_no_destroy() noexcept
    {
      --last_;
    }

    /**
     * Takes the slot behind the last element into the vector without running a constructor, the mirror of
     * `pop_back_no_destroy`. The caller has reserved the capacity.
     */
    void push_back_no_construct() noexcept
    {
      assert(last_ != end_);
      ++last_;
    }

    /**
     * Assign from raw pointer + count (deep copy)
     */
    void assign(
      const T* src,
      std::size_t n
    )
    {
      if (n <= size()) {
        // Overwrite existing, destroy rest
        copy_or_move_assign(first_, src, n);
        destroy_n(first_ + n, size() - n);
        last_ = first_ + n;
      } else {
        // Grow if needed, overwrite existing, uninitialized-copy tail
        if (n > capacity())
          reallocate_to(n);
        const std::size_t cur = size();
        copy_or_move_assign(first_, src, cur);
        uninit_copy_n(src + cur, n - cur, first_ + cur);
        last_ = first_ + n;
      }
    }

    /**
     * Builds `localValue` from the by-ref value param exactly like this member's own `const T localValue(value)`, then
     * unconditionally calls `insert(first_, count, localValue)`.
     */
    void assign(
      std::size_t count,
      const T& value
    )
    {
      const T localValue(value);
      clear();
      if (count != 0) {
        check_room_for(count);
        (void)insert_fill(0, count, localValue);
      }
    }

    /**
     * Assign from std::vector (deep copy)
     */
    void assign(
      const std::vector<T>& src
    )
    {
      assign(src.data(), src.size());
    }

    /**
     * Convert to std::vector<T> (copy)
     */
    [[nodiscard]]
    std::vector<T> to_std() const
    {
      std::vector<T> out;
      out.reserve(size());
      out.insert(out.end(), first_, last_);
      return out;
    }

    /**
     * Erase one element at position `pos`. Shifts the tail left by 1, destroys the last duplicated slot, and returns
     * iterator to the position of erased element.
     */
    iterator erase(
      iterator pos
    )
    {
      assert(pos >= first_ && pos < last_);
      iterator next = pos + 1;
      const std::size_t tail = static_cast<std::size_t>(last_ - next);
      if (tail) {
        if constexpr (std::is_trivially_copyable_v<T>) {
          std::memmove(pos, next, tail * sizeof(T));
        } else {
          for (std::size_t i = 0; i < tail; ++i)
            pos[i] = std::move(next[i]);
        }
      }
      --last_;
      if constexpr (!std::is_trivially_destructible_v<T>) {
        last_->~T();
      }
      return pos;
    }

    iterator erase(
      iterator first,
      iterator last
    )
    {
      assert(first_ <= first && first <= last && last <= last_);
      const std::size_t count = static_cast<std::size_t>(last - first);
      if (count == 0)
        return first;

      const std::size_t tail = static_cast<std::size_t>(last_ - last);
      if (tail) {
        if constexpr (std::is_trivially_copyable_v<T>) {
          std::memmove(first, last, tail * sizeof(T));
        } else {
          for (std::size_t i = 0; i < tail; ++i)
            first[i] = std::move(last[i]);
        }
      }
      if constexpr (!std::is_trivially_destructible_v<T>) {
        destroy_range(last_ - count, last_);
      }
      last_ -= count;
      return first;
    }

    /**
     * Inserts a copy of `value` in front of `pos`, as MSVC8's `vector::_Insert_n` does. With room left, everything from
     * `pos` on shifts right and the gap is filled. Without, the head, the new element and the tail go into a new block
     * of 1.5 times the capacity (`recommended_capacity`).
     */
    iterator insert(
      const_iterator pos,
      const T& value
    )
    {
      return insert(pos, 1uz, value);
    }

    iterator insert(
      const_iterator pos,
      std::size_t count,
      const T& value
    )
    {
      assert(pos >= first_ && pos <= last_);
      const std::size_t offset = static_cast<std::size_t>(pos - first_);
      if (count == 0) {
        return first_ + offset;
      }
      check_room_for(count);

      // VC8 copies `_Val` into a local before touching storage, so an
      // element aliased into this very vector survives reallocation and
      // the tail shift.
      const T localValue(value);
      return insert_fill(offset, count, localValue);
    }

    /**
     * VC8's forward-iterator `_Insert(where, first, last)`. Without room it grows the way `_Insert_n` does and builds
     * prefix | range | suffix in the new block.
     */
    template <std::contiguous_iterator It>
      requires std::same_as<std::iter_value_t<It>, T>
    iterator insert(
      const_iterator pos,
      It first,
      It last
    )
    {
      assert(pos >= first_ && pos <= last_);
      const std::size_t offset = static_cast<std::size_t>(pos - first_);
      const std::size_t count = static_cast<std::size_t>(last - first);
      if (count == 0) {
        return first_ + offset;
      }

      const std::size_t cur = size();
      if (max_size() - cur < count) {
        throw_too_long();
      }

      const T* const src = std::to_address(first);
      if (capacity() < cur + count) {
        const std::size_t newCap = recommended_capacity(cur + count);
        T* const newBuf = allocate_slots_checked(newCap);
        try {
          uninit_copy_n(first_, offset, newBuf);
          try {
            uninit_copy_n(src, count, newBuf + offset);
            try {
              uninit_copy_n(first_ + offset, cur - offset, newBuf + offset + count);
            } catch (...) {
              destroy_n(newBuf + offset, count);
              throw;
            }
          } catch (...) {
            destroy_n(newBuf, offset);
            throw;
          }
        } catch (...) {
          ::operator delete(static_cast<void*>(newBuf));
          throw;
        }
        destroy_range(first_, last_);
        deallocate_all();
        first_ = newBuf;
        last_ = newBuf + cur + count;
        end_ = newBuf + newCap;
        return first_ + offset;
      }

      T* const insertAt = first_ + offset;
      T* const oldLast = last_;
      const std::size_t tail = static_cast<std::size_t>(oldLast - insertAt);
      if (tail < count) {
        uninit_copy_n(insertAt, tail, insertAt + count);
        try {
          uninit_copy_n(src + tail, count - tail, oldLast);
        } catch (...) {
          destroy_n(insertAt + count, tail);
          throw;
        }
        last_ = oldLast + count;
        copy_or_move_assign(insertAt, src, tail);
      } else {
        uninit_copy_n(oldLast - count, count, oldLast);
        last_ = oldLast + count;
        copy_backward_assign(insertAt, oldLast - count, oldLast);
        copy_or_move_assign(insertAt, src, count);
      }
      return first_ + offset;
    }

  private:
    /**
     * `_Destroy_range` (`WeakPtr<Entity>` unlink per element).
     */
    static void destroy_range(
      T* first,
      T* last
    ) noexcept
    {
      if constexpr (!std::is_trivially_destructible_v<T>) {
        for (; first != last; ++first)
          first->~T();
      } else {
        (void)first;
        (void)last;
      }
    }

    /**
     * Destroy N elements starting at p
     */
    static void destroy_n(
      T* p,
      std::size_t n
    ) noexcept
    {
      destroy_range(p, p + n);
    }

    /**
     * Builds copies of the `n` elements at `src` in the raw slots at `dst`.
     */
    static void uninit_copy_n(
      const T* src,
      const std::size_t n,
      T* dst
    )
    {
      if constexpr (std::is_trivially_copyable_v<T>) {
        std::copy_n(src, n, dst);
      } else {
        std::size_t i = 0;
        try {
          for (; i < n; ++i)
            ::new (static_cast<void*>(dst + i)) T(src[i]);
        } catch (...) {
          destroy_n(dst, i);
          throw;
        }
      }
    }

    /**
     * Builds `n` copies of `value` in the raw slots at `dst`; destroys those already built when a copy throws.
     */
    static void uninit_fill_n(
      T* dst,
      const std::size_t n,
      const T& value
    )
    {
      std::size_t i = 0;
      try {
        for (; i < n; ++i)
          ::new (static_cast<void*>(dst + i)) T(value);
      } catch (...) {
        destroy_n(dst, i);
        throw;
      }
    }

    /**
     * EH cleanup loop that destroys the already-constructed prefix and rethrows. `terrain.pn` (the `sp_counted_base*`
     * control block) copied and, when non-null.
     */
    static void uninit_move_n(
      T* src,
      const std::size_t n,
      T* dst
    )
    {
      if constexpr (std::is_trivially_copyable_v<T>) {
        std::copy_n(src, n, dst);
      } else if constexpr (std::is_nothrow_move_constructible_v<T>) {
        for (std::size_t i = 0; i < n; ++i) {
          ::new (static_cast<void*>(dst + i)) T(std::move(src[i]));
        }
      } else {
        std::size_t i = 0;
        try {
          for (; i < n; ++i) {
            ::new (static_cast<void*>(dst + i)) T(src[i]);
          }
        } catch (...) {
          destroy_n(dst, i);
          throw;
        }
      }
    }

    static void copy_or_move_assign(
      T* dst,
      const T* src,
      const std::size_t n
    )
    {
      if constexpr (std::is_trivially_copy_assignable_v<T>) {
        // VC8 `_Copy_opt` over scalar pointers is one `memmove`.
        std::memmove(dst, src, n * sizeof(T));
      } else {
        for (std::size_t i = 0; i < n; ++i)
          dst[i] = src[i];
      }
    }

    /**
     * VC8's `_Copy_backward_opt` (`std::copy_backward(first, last, destLast)`): the in-place right shift `_Insert_n`
     * performs when the hole is smaller than the live tail.
     */
    static void copy_backward_assign(
      const T* first,
      const T* last,
      T* destLast
    )
    {
      if constexpr (std::is_trivially_copy_assignable_v<T>) {
        const std::size_t n = static_cast<std::size_t>(last - first);
        std::memmove(destLast - n, first, n * sizeof(T));
      } else {
        while (last != first) {
          --last;
          --destLast;
          *destLast = *last;
        }
      }
    }

    /**
     * `copy_backward_assign` for elements that are overwritten afterwards: they are moved from.
     */
    static void move_backward_assign(
      T* first,
      T* last,
      T* destLast
    )
    {
      if constexpr (std::is_trivially_copy_assignable_v<T>) {
        const std::size_t n = static_cast<std::size_t>(last - first);
        std::memmove(destLast - n, first, n * sizeof(T));
      } else {
        while (last != first) {
          --last;
          --destLast;
          *destLast = std::move(*last);
        }
      }
    }

    /**
     * The VC8 `vector<T>::_Grow_to(_Count)` body. MSVC8 grows by **1.5x** (`capacity() + capacity() / 2`), not by
     * doubling, clamping to 0 on max_size overflow and flooring to the requested count.
     */
    [[nodiscard]] std::size_t recommended_capacity(
      const std::size_t need
    ) const noexcept
    {
      return grown_capacity(capacity(), need);
    }

    /**
     * `recommended_capacity` for a block of `cur` elements.
     */
    [[nodiscard]] static std::size_t grown_capacity(
      const std::size_t cur,
      const std::size_t need
    ) noexcept
    {
      std::size_t grown = (max_size() - cur / 2u < cur) ? 0u : cur + cur / 2u;
      if (grown < need) {
        grown = need;
      }
      return grown;
    }

    /**
     * Destroy all elements
     */
    void destroy_all() noexcept
    {
      if (first_)
        destroy_range(first_, last_);
      last_ = first_;
    }

    /**
     * Deallocate buffer if owned/allowed
     *
     * Frees retained heap storage and clears all pointers.
     */
    void deallocate_all() noexcept
    {
      if (first_) {
        ::operator delete(static_cast<void*>(first_));
        first_ = last_ = end_ = nullptr;
      }
    }

    [[nodiscard]] static T* allocate_slots_checked(
      const std::size_t count
    )
    {
      return detail::allocate_checked<T>(count);
    }

  public:
    /**
     * The VC8 `vector<T>::max_size()` body: `0xFFFFFFFF / sizeof(T)` for the 32-bit target. The addresses above are the
     * `sizeof(T) == 4` specialisation, which MSVC constant-folds to the `0x3FFFFFFF` immediate.
     */
    [[nodiscard]] static constexpr std::size_t max_size() noexcept
    {
      return static_cast<std::size_t>(0xFFFFFFFFu) / sizeof(T);
    }

    [[noreturn]] static void throw_too_long()
    {
      throw std::length_error("vector<T> overlong");
    }

  private:
    /**
     * Throws when `count` more elements would pass `max_size()`.
     */
    void check_room_for(
      const std::size_t count
    ) const
    {
      if (max_size() - size() < count) {
        throw_too_long();
      }
    }

    /**
     * The body of `insert(pos, count, value)` for `count` above zero and a `value` that is no element of this
     * vector. The tail moves; only the new elements are copies.
     */
    iterator insert_fill(
      const std::size_t offset,
      const std::size_t count,
      const T& value
    )
    {
      const std::size_t cur = size();
      if (cur + count <= capacity()) {
        T* const insertAt = first_ + offset;
        T* const oldLast = last_;
        const std::size_t tail = static_cast<std::size_t>(oldLast - insertAt);
        // Shift the tail right by `count` slots.
        if (tail >= count) {
          // Move the trailing `count` elements into uninitialized
          // slots past the live range.
          uninit_move_n(oldLast - count, count, oldLast);
          // Shift the remaining tail elements in-place to the right
          // (VC8: `copy_backward(_Where, _Oldend - _Count, _Oldend)`).
          move_backward_assign(insertAt, oldLast - count, oldLast);
          // Overwrite the gap with copies of `value`.
          for (std::size_t i = 0; i < count; ++i) {
            insertAt[i] = value;
          }
        } else {
          // Tail smaller than gap: move-construct the whole tail
          // into its new slot, fill the trailing-gap section with
          // value, and copy-assign the head-gap section.
          uninit_move_n(insertAt, tail, insertAt + count);
          uninit_fill_n(insertAt + tail, count - tail, value);
          for (std::size_t i = 0; i < tail; ++i) {
            insertAt[i] = value;
          }
        }
        last_ = oldLast + count;
        return first_ + offset;
      }

      // Reallocation path: build a fresh buffer with head | fill | tail.
      const std::size_t newCap = recommended_capacity(cur + count);
      T* const newBuf = allocate_slots_checked(newCap);
      try {
        uninit_move_n(first_, offset, newBuf);
        try {
          uninit_fill_n(newBuf + offset, count, value);
          try {
            uninit_move_n(first_ + offset, cur - offset, newBuf + offset + count);
          } catch (...) {
            destroy_n(newBuf + offset, count);
            throw;
          }
        } catch (...) {
          destroy_n(newBuf, offset);
          throw;
        }
      } catch (...) {
        ::operator delete(static_cast<void*>(newBuf));
        throw;
      }
      destroy_range(first_, last_);
      deallocate_all();
      first_ = newBuf;
      last_ = newBuf + cur + count;
      end_ = newBuf + newCap;
      return first_ + offset;
    }

    /**
     * Builds copies of the `n` elements at `src` in the raw block `dst`: moved when the move cannot throw, copied
     * otherwise. Leaves the sources alive; frees nothing when a copy throws.
     */
    static void relocate_n(
      T* const src,
      const std::size_t n,
      T* const dst
    )
    {
      if constexpr (std::is_trivially_copyable_v<T>) {
        std::copy_n(src, n, dst);
      } else if constexpr (
        std::is_move_constructible_v<T> && (std::is_nothrow_move_constructible_v<T> || !std::is_copy_constructible_v<T>)
      ) {
        std::size_t i = 0;
        try {
          for (; i < n; ++i) {
            ::new (static_cast<void*>(dst + i)) T(std::move(src[i]));
          }
        } catch (...) {
          destroy_n(dst, i);
          throw;
        }
      } else {
        std::size_t i = 0;
        try {
          for (; i < n; ++i) {
            ::new (static_cast<void*>(dst + i)) T(src[i]);
          }
        } catch (...) {
          destroy_n(dst, i);
          throw;
        }
      }
    }

    /**
     * Destroys the elements, frees the block and takes `newBuf` with `newSize` elements and room for `newCap`.
     */
    void adopt_block(
      T* const newBuf,
      const std::size_t newSize,
      const std::size_t newCap
    ) noexcept
    {
      destroy_all(); // destroys moved-from values too
      if (first_) {
        ::operator delete(static_cast<void*>(first_));
      }
      first_ = newBuf;
      last_ = newBuf + newSize;
      end_ = newBuf + newCap;
    }

    /**
     * Reallocate to exactly new_cap, preserving elements
     */
    void reallocate_to(
      std::size_t newCap
    )
    {
      assert(newCap >= size());
      T* const newBuf = allocate_slots_checked(newCap);
      const std::size_t n = size();
      try {
        relocate_n(first_, n, newBuf);
      } catch (...) {
        ::operator delete(static_cast<void*>(newBuf));
        throw;
      }
      adopt_block(newBuf, n, newCap);
    }

    /**
     * The three pointers of a block.
     */
    struct block_pointers
    {
      T* first;
      T* last;
      T* end;
    };

    /**
     * Moves the elements of a full block into a larger one behind which it puts one more, built from `args`, and frees
     * the old block. The new element is built before anything moves, so `args` may refer to an old one.
     */
    template <class... Args>
    [[nodiscard, gnu::noinline]] static block_pointers grown_by_one(
      T* const first,
      T* const last,
      T* const end,
      Args&&... args
    )
    {
      const std::size_t n = static_cast<std::size_t>(last - first);
      if (max_size() - n < 1u) {
        throw_too_long();
      }
      const std::size_t newCap = grown_capacity(static_cast<std::size_t>(end - first), n + 1u);
      if constexpr (std::is_trivially_copyable_v<T>) {
        T* const newBuf = allocate_slots_checked(newCap);
        try {
          ::new (static_cast<void*>(newBuf + n)) T(std::forward<Args>(args)...);
        } catch (...) {
          ::operator delete(static_cast<void*>(newBuf));
          throw;
        }
        relocate_n(first, n, newBuf);
        if (first) {
          ::operator delete(static_cast<void*>(first));
        }
        return {newBuf, newBuf + n + 1u, newBuf + newCap};
      } else {
        // An element whose copy links it somewhere (a weak pointer, a Lua object) must get its place in that chain
        // after the carried elements got theirs, as it always did: so it is built aside and goes in last.
        T held(std::forward<Args>(args)...);
        T* const newBuf = allocate_slots_checked(newCap);
        try {
          relocate_n(first, n, newBuf);
          try {
            ::new (static_cast<void*>(newBuf + n)) T(std::move(held));
          } catch (...) {
            destroy_n(newBuf, n);
            throw;
          }
        } catch (...) {
          ::operator delete(static_cast<void*>(newBuf));
          throw;
        }
        if (first) {
          destroy_range(first, last); // destroys moved-from values too
          ::operator delete(static_cast<void*>(first));
        }
        return {newBuf, newBuf + n + 1u, newBuf + newCap};
      }
    }

    /**
     * `emplace_back` into a full vector. Only the pointers go to the call, so the vector can stay in registers.
     */
    template <class... Args>
    T& emplace_back_grow(
      Args&&... args
    )
    {
      const block_pointers grown = grown_by_one(first_, last_, end_, std::forward<Args>(args)...);
      first_ = grown.first;
      last_ = grown.last;
      end_ = grown.end;
      return grown.last[-1];
    }

    /**
     * VC8's `_Buy(count)`: null the three storage pointers, refuse a zero count without allocating, throw
     * `length_error` past `max_size()`, otherwise allocate exactly `count` slots and arm `first_ = last_`.
     */
    bool buy(
      const std::size_t count
    )
    {
      first_ = nullptr;
      last_ = nullptr;
      end_ = nullptr;
      if (count == 0) {
        return false;
      }
      if (count > max_size()) {
        throw_too_long();
      }
      first_ = allocate_slots_checked(count);
      last_ = first_;
      end_ = first_ + count;
      return true;
    }
  };

  template <class T, class Alloc = std::allocator<T>>
  class list
  {
  public:
    using value_type = T;
    using allocator_type = Alloc;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using pointer = T*;
    using const_pointer = const T*;
    using reference = T&;
    using const_reference = const T&;

  private:
    struct _Node;
    struct _Node_base
    {
      _Node_base* _Next;
      _Node_base* _Prev;
    };

    struct _Node : _Node_base
    {
      value_type _Value;

      _Node()
        : _Node_base()
        , _Value()
      {
        this->_Next = this;
        this->_Prev = this;
      }

      explicit _Node(
        const value_type& v
      )
        : _Node_base()
        , _Value(v)
      {
        this->_Next = this;
        this->_Prev = this;
      }
    };

    using _Node_alloc_type = typename std::allocator_traits<Alloc>::template rebind_alloc<_Node>;
    using _Nodeptr = _Node_base*;

    _Nodeptr _Myhead;
    size_type _Mysize;

  public:
    class iterator
    {
      friend class list;
      _Nodeptr _Ptr;

      explicit iterator(
        _Nodeptr p
      )
        : _Ptr(p)
      {}

    public:
      using iterator_category = std::bidirectional_iterator_tag;
      using value_type = value_type;
      using difference_type = difference_type;
      using pointer = pointer;
      using reference = reference;

      iterator()
        : _Ptr(0)
      {}

      reference operator*() const
      {
        return static_cast<_Node*>(_Ptr)->_Value;
      }

      pointer operator->() const
      {
        return &static_cast<_Node*>(_Ptr)->_Value;
      }

      iterator& operator++()
      {
        _Ptr = _Ptr->_Next;
        return *this;
      }

      iterator operator++(
        int
      )
      {
        iterator tmp(*this);
        ++(*this);
        return tmp;
      }

      iterator& operator--()
      {
        _Ptr = _Ptr->_Prev;
        return *this;
      }

      iterator operator--(
        int
      )
      {
        iterator tmp(*this);
        --(*this);
        return tmp;
      }

      bool operator==(
        const iterator& other
      ) const
      {
        return _Ptr == other._Ptr;
      }

      bool operator!=(
        const iterator& other
      ) const
      {
        return _Ptr != other._Ptr;
      }
    };

    class const_iterator
    {
      friend class list;
      _Nodeptr _Ptr;

      explicit const_iterator(
        _Nodeptr p
      )
        : _Ptr(p)
      {}

    public:
      using iterator_category = std::bidirectional_iterator_tag;
      using value_type = value_type;
      using difference_type = difference_type;
      using pointer = const_pointer;
      using reference = const_reference;

      const_iterator()
        : _Ptr(0)
      {}

      const_iterator(
        const iterator& it
      )
        : _Ptr(it._Ptr)
      {}

      reference operator*() const
      {
        return static_cast<_Node*>(_Ptr)->_Value;
      }

      pointer operator->() const
      {
        return &static_cast<_Node*>(_Ptr)->_Value;
      }

      const_iterator& operator++()
      {
        _Ptr = _Ptr->_Next;
        return *this;
      }

      const_iterator operator++(
        int
      )
      {
        const_iterator tmp(*this);
        ++(*this);
        return tmp;
      }

      const_iterator& operator--()
      {
        _Ptr = _Ptr->_Prev;
        return *this;
      }

      const_iterator operator--(
        int
      )
      {
        const_iterator tmp(*this);
        --(*this);
        return tmp;
      }

      bool operator==(
        const const_iterator& other
      ) const
      {
        return _Ptr == other._Ptr;
      }

      bool operator!=(
        const const_iterator& other
      ) const
      {
        return _Ptr != other._Ptr;
      }
    };

    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    list()
      : _Myhead(0)
      , _Mysize(0)
    {
      _Init();
    }

    explicit list(
      const allocator_type&
    )
      : _Myhead(0)
      , _Mysize(0)
    {
      _Init();
    }

    /**
     * Copies the nodes. The compiler's own copy would give two lists the same head node: the first destructor frees the
     * nodes and the second walks freed memory. `ARMOR_GetArmorDefinations` returns a list by value from three return
     * statements, where no copy is elided.
     */
    list(
      const list& other
    )
      : _Myhead(0)
      , _Mysize(0)
    {
      _Init();
      for (const_iterator it = other.begin(); it != other.end(); ++it) {
        push_back(*it);
      }
    }

    list& operator=(
      const list& other
    )
    {
      if (this != &other) {
        clear();
        for (const_iterator it = other.begin(); it != other.end(); ++it) {
          push_back(*it);
        }
      }
      return *this;
    }

    /**
     * Moving hands over the whole node chain and leaves the source as a
     * fresh empty list, so its destructor stays valid.
     */
    list(
      list&& other
    ) noexcept
      : _Myhead(other._Myhead)
      , _Mysize(other._Mysize)
    {
      other._Myhead = 0;
      other._Mysize = 0;
      other._Init();
    }

    list& operator=(
      list&& other
    ) noexcept
    {
      if (this != &other) {
        _Tidy();
        _Free_head();
        _Myhead = other._Myhead;
        _Mysize = other._Mysize;
        other._Myhead = 0;
        other._Mysize = 0;
        other._Init();
      }
      return *this;
    }

    ~list()
    {
      _Tidy();
      _Free_head();
    }

    bool empty() const
    {
      return _Mysize == 0;
    }

    size_type size() const
    {
      return _Mysize;
    }

    /**
     * The VC8 `list<T>::max_size()` body: `0xFFFFFFFF / sizeof(value_type)` for the 32-bit target, folded to a
     * compile-time constant the same way `vector<T>::max_size()` is (above).
     */
    [[nodiscard]] static constexpr size_type max_size() noexcept
    {
      return static_cast<size_type>(0xFFFFFFFFu) / sizeof(value_type);
    }

    iterator begin()
    {
      return iterator(_Myhead->_Next);
    }

    const_iterator begin() const
    {
      return const_iterator(_Myhead->_Next);
    }

    iterator end()
    {
      return iterator(_Myhead);
    }

    const_iterator end() const
    {
      return const_iterator(_Myhead);
    }

    reverse_iterator rbegin()
    {
      return reverse_iterator(end());
    }

    const_reverse_iterator rbegin() const
    {
      return const_reverse_iterator(end());
    }

    reverse_iterator rend()
    {
      return reverse_iterator(begin());
    }

    const_reverse_iterator rend() const
    {
      return const_reverse_iterator(begin());
    }

    reference front()
    {
      return *begin();
    }

    const_reference front() const
    {
      return *begin();
    }

    reference back()
    {
      iterator it = end();
      --it;
      return *it;
    }

    const_reference back() const
    {
      const_iterator it = end();
      --it;
      return *it;
    }

    void clear()
    {
      _Tidy();
    }

    void push_back(
      const value_type& v
    )
    {
      insert(end(), v);
    }

    void push_front(
      const value_type& v
    )
    {
      insert(begin(), v);
    }

    template <class... Args>
    reference emplace_back(
      Args&&... args
    )
    {
      insert(end(), value_type(std::forward<Args>(args)...));
      return back();
    }

    /**
     * `_Swap_all` -- the three head words change places and nothing else moves, which is why the deserializers that
     * build a fresh list and hand it over cost no element copies.
     */
    void swap(
      list& other
    ) noexcept
    {
      std::swap(_Myhead, other._Myhead);
      std::swap(_Mysize, other._Mysize);
    }

    void pop_front()
    {
      erase(begin());
    }

    void pop_back()
    {
      erase(--end());
    }

    /**
     * Links a new node with a copy of `v` in front of `pos`.
     */
    iterator insert(
      const_iterator pos,
      const value_type& v
    )
    {
      _Nodeptr where = pos._Ptr;
      _Nodeptr prev = where->_Prev;
      _Nodeptr node = _Buynode(where, prev, v);

      _Incsize(1);

      prev->_Next = node;
      where->_Prev = node;

      return iterator(node);
    }

    template <class InputIt>
    iterator insert(
      const_iterator pos,
      InputIt first,
      InputIt last
    )
    {
      if (first == last) {
        return iterator(pos._Ptr);
      }

      const _Nodeptr where = pos._Ptr;
      const iterator firstInserted = insert(pos, *first);
      ++first;

      try {
        for (; first != last; ++first) {
          insert(pos, *first);
        }
      } catch (...) {
        for (_Nodeptr n = firstInserted._Ptr; n != where;) {
          const _Nodeptr next = n->_Next;
          erase(const_iterator(n));
          n = next;
        }
        throw;
      }

      return firstInserted;
    }

    iterator erase(
      const_iterator pos
    )
    {
      _Nodeptr node = pos._Ptr;
      _Nodeptr next = node->_Next;

      if (node != _Myhead) {
        _Nodeptr prev = node->_Prev;

        prev->_Next = next;
        next->_Prev = prev;

        _Node_alloc_type al;
        _Node* ptr = static_cast<_Node*>(node);
        ptr->~_Node();
        al.deallocate(ptr, 1);

        --_Mysize;
      }

      return iterator(next);
    }

    /**
     * The MSVC8 range erase.
     */
    iterator erase(
      const_iterator first,
      const_iterator last
    )
    {
      if (first == begin() && last == end()) {
        clear();
        return end();
      }

      while (first != last) {
        first = erase(first);
      }
      return iterator(last._Ptr);
    }

    /**
     * Transfers the node range `[first, last)` out of `other` and relinks it immediately before `where`, without
     * allocating or destroying nodes. This is the MSVC8 `std::list::splice` primitive.
     */
    void splice(
      const_iterator where,
      list& other,
      const_iterator first,
      const_iterator last
    )
    {
      _Nodeptr whereNode = where._Ptr;
      _Nodeptr firstNode = first._Ptr;
      _Nodeptr lastNode = last._Ptr;

      // An empty range, and a range of this list that already stands in front of `where`.
      if (firstNode == lastNode || whereNode == firstNode || whereNode == lastNode) {
        return;
      }

      if (&other != this) {
        const size_type moved = static_cast<size_type>(std::distance(first, last));
        other._Mysize -= moved;
        _Mysize += moved;
      }

      firstNode->_Prev->_Next = lastNode;
      lastNode->_Prev->_Next = whereNode;
      whereNode->_Prev->_Next = firstNode;

      _Nodeptr const previousTail = whereNode->_Prev;
      whereNode->_Prev = lastNode->_Prev;
      lastNode->_Prev = firstNode->_Prev;
      firstNode->_Prev = previousTail;
    }

  private:
    /**
     * A new node with a copy of `v` between `prev` and `next`, which do not point to it yet.
     */
    _Nodeptr _Buynode(
      _Nodeptr next,
      _Nodeptr prev,
      const value_type& v
    )
    {
      _Node_alloc_type al;
      _Node* node = al.allocate(1);
      try {
        new (node) _Node(v);
      } catch (...) {
        // VC8's _Buynode unwind frees the raw allocation when the value copy
        // throws.
        al.deallocate(node, 1);
        throw;
      }
      node->_Next = next;
      node->_Prev = prev;
      return node;
    }

    /**
     * Adds `count` to the size; throws `std::length_error` past `max_size()`.
     */
    void _Incsize(
      size_type count
    )
    {
      if (max_size() - _Mysize < count) {
        throw std::length_error("list<T> overlong");
      }
      _Mysize += count;
    }

    void _Init()
    {
      _Buy_head();
    }

    void _Buy_head()
    {
      _Node_alloc_type al;
      _Node* head = al.allocate(1);
      new (head) _Node(); // sentinel
      _Myhead = head;
      _Mysize = 0;
    }

    void _Free_head()
    {
      if (!_Myhead)
        return;

      _Node_alloc_type al;
      _Node* head = static_cast<_Node*>(_Myhead);
      head->~_Node();
      al.deallocate(head, 1);
      _Myhead = 0;
    }

    void _Tidy()
    {
      if (!_Myhead)
        return;

      _Node_alloc_type al;
      _Nodeptr head = _Myhead;
      _Nodeptr cur = head->_Next;

      while (cur != head) {
        _Nodeptr next = cur->_Next;
        _Node* node = static_cast<_Node*>(cur);
        node->~_Node();
        al.deallocate(node, 1);
        cur = next;
      }

      head->_Next = head;
      head->_Prev = head;
      _Mysize = 0;
    }
  };

} // namespace fa
