// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef> // std::ptrdiff_t
#include <cstdint>
#include <cstring>
#include <iterator> // reverse_iterator
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace scfa::core
{
  namespace detail
  {
    /**
     * Inline-window capacity sentinel, written into the first bytes of a `fastvector_n` inline window while its
     * elements live on the heap.
     */
    template <class T>
    inline void StoreInlineCapacitySentinel(
      T* const inlineOrigin,
      T* const capacityEnd
    ) noexcept
    {
      // GUARDED(sim-parity): equal results, shown by ScfaFastVectorLegacy.InlineOriginKeepsItsCapacityHeader.
#if SCFA_ARCH_X86
      std::memcpy(static_cast<void*>(inlineOrigin), &capacityEnd, sizeof(capacityEnd));
#else
      const std::uint32_t inlineCount = static_cast<std::uint32_t>(capacityEnd - inlineOrigin);
      std::memcpy(static_cast<void*>(inlineOrigin), &inlineCount, sizeof(inlineCount));
#endif
    }

    template <class T>
    [[nodiscard]] inline T* LoadInlineCapacitySentinel(
      T* const inlineOrigin
    ) noexcept
    {
      // GUARDED(sim-parity): equal results, shown by ScfaFastVectorLegacy.InlineOriginKeepsItsCapacityHeader.
#if SCFA_ARCH_X86
      T* capacityEnd = nullptr;
      std::memcpy(&capacityEnd, static_cast<const void*>(inlineOrigin), sizeof(capacityEnd));
      return capacityEnd;
#else
      std::uint32_t inlineCount = 0;
      std::memcpy(&inlineCount, static_cast<const void*>(inlineOrigin), sizeof(inlineCount));
      return inlineOrigin + inlineCount;
#endif
    }

    /**
     * Copy-assigns `[first, last)` backward into the range ending at `resultLast`, returning the lowest destination
     * written. Backward order is what makes an overlapping right-shift safe.
     */
    template <class T>
    T* CopyBackwardAssign(
      const T* last,
      T* resultLast,
      const T* first
    )
    {
      while (last != first) {
        --last;
        --resultLast;
        *resultLast = *last;
      }
      return resultLast;
    }

    /**
     * Element-lifetime primitives shared by `FastVector`, `FastVectorN` and the
     * runtime-view helpers below.
     *
     * The shipped `scfa::fastvector` keeps only `[start_, end_)` as live objects:
     * storage comes from a plain `operator new(count * sizeof(T))`, appended
     * elements are copy-constructed in place (`_Ucopy`), dropped elements are
     * destroyed (`_Destroy_range`) and the block goes back through
     * `operator delete`. That is what lets a non-trivial element -- a
     * `WeakPtr<T>` that splices itself into its target's chain, an
     * `SOffsetInfo` that owns a map -- live in the container with no
     * per-element bookkeeping at the call site: construction links, destruction
     * unlinks, and nothing outside `[start_, end_)` is ever an object.
     *
     * Every allocation and release in this header goes through these two
     * helpers so the block is always paired with the deallocation function it
     * came from; never mix in `new T[]` / `delete[]`, which for a non-trivially
     * destructible `T` hides an element-count cookie in front of the block.
     */
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
    /**
     * `moho::SimBlockLane`'s account of `unsigned int` storage. Null where no
     * sim is linked.
     */
    inline void (*gUIntStorageAllocated)(const void*, std::size_t) = nullptr;
    inline void (*gUIntStorageFreed)(const void*) = nullptr;
#endif

    template <class T>
    [[nodiscard]] inline T* AllocateElements(
      const std::size_t count
    )
    {
      T* const block = static_cast<T*>(::operator new(count * sizeof(T)));
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      if constexpr (std::is_same_v<T, unsigned int>) {
        if (gUIntStorageAllocated != nullptr) {
          gUIntStorageAllocated(block, count * sizeof(T));
        }
      }
#endif
      return block;
    }

    template <class T>
    inline void FreeElements(
      T* const block
    ) noexcept
    {
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      if constexpr (std::is_same_v<T, unsigned int>) {
        if (gUIntStorageFreed != nullptr) {
          gUIntStorageFreed(block);
        }
      }
#endif
      ::operator delete(static_cast<void*>(block));
    }

    /**
     * Destroys `[first, last)` in forward order. Nothing to do for a trivially
     * destructible element, which is the shape every POD lane compiles to.
     */
    template <class T>
    inline void DestroyRange(
      T* first,
      T* const last
    ) noexcept
    {
      if constexpr (!std::is_trivially_destructible_v<T>) {
        for (; first != last; ++first) {
          first->~T();
        }
      }
    }

    /**
     * Copy-constructs `[first, last)` into the raw storage at `dest` and returns the advanced cursor (`_Ucopy`).
     * Advances without writing when `dest` is null.
     */
    template <class T>
    inline T* ConstructRangeForward(
      T* dest,
      const T* first,
      const T* const last
    )
    {
      for (; first != last; ++first) {
        if (dest != nullptr) {
          ::new (static_cast<void*>(dest)) T(*first);
        }
        ++dest;
      }
      return dest;
    }
  } // namespace detail

  /**
   * Three-pointer vector with raw ownership. Size math is done in bytes to avoid
   * compiler quirks and to support T=void (elem size is 1 in that case).
   */
  template <class T>
  class FastVector
  {
  protected:
    /**
     * Element size in bytes; for void treat as 1 to allow math in bytes.
     */
    static constexpr size_t elem_ = std::is_void_v<T> ? 1 : sizeof(T);

    static size_t index_of(
      const T* base,
      const T* p
    ) noexcept
    {
      return static_cast<size_t>(p - base);
    }
    static T* ptr_at(
      T* base,
      const size_t idx
    ) noexcept
    {
      return base + idx;
    }

    /**
     * Overwrite the first `count` already-live slots from `source`. VC8 emits a block move for a POD lane and an
     * element-wise assignment loop for a value type that owns storage.
     */
    void AssignOverExistingPrefix_(const T* const source, const size_t count) noexcept(
      std::is_trivially_copyable_v<T>
    )
    {
      if (count == 0) {
        return;
      }
      if constexpr (std::is_trivially_copyable_v<T>) {
        std::memmove(start_, source, count * elem_);
      } else {
        for (size_t i = 0; i < count; ++i) {
          start_[i] = source[i];
        }
      }
    }

  public:
    using value_type = T;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = T&;
    using const_reference = const T&;
    using pointer = T*;
    using const_pointer = const T*;
    using iterator = T*;
    using const_iterator = const T*;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    T* start_{nullptr};
    T* end_{nullptr};
    T* capacity_{nullptr};

    FastVector() = default;

    /**
     * Destroys the live range and releases the block. `FastVectorN` nulls the
     * three lanes before this runs, since its block may be the inline buffer.
     */
    ~FastVector()
    {
      detail::DestroyRange(start_, end_);
      detail::FreeElements(start_);
    }

    /**
     * Returns number of elements.
     */
    [[nodiscard]]
    size_t Size() const noexcept
    {
      return static_cast<size_t>(end_ - start_);
    }

    /**
     * Returns capacity in elements.
     */
    [[nodiscard]]
    size_t Capacity() const noexcept
    {
      return static_cast<size_t>(capacity_ - start_);
    }

    /**
     * Returns true if size == 0.
     */
    [[nodiscard]]
    bool Empty() const noexcept
    {
      return start_ == end_;
    }

    /**
     * Returns raw data pointer (maybe null if empty and unallocated).
     */
    [[nodiscard]]
    T* Data() noexcept
    {
      return start_;
    }
    [[nodiscard]]
    const T* Data() const noexcept
    {
      return start_;
    }

    /**
     * Random access operators (no bounds checks).
     */
    T& operator[](
      const size_t idx
    ) noexcept
    {
      return *ptr_at(start_, idx);
    }
    const T& operator[](
      const size_t idx
    ) const noexcept
    {
      return *ptr_at(const_cast<T*>(start_), idx);
    }

    /**
     * Front/back (UB if empty; mirrors std::vector behavior without checks).
     */
    T& Front() noexcept
    {
      return *start_;
    }
    const T& Front() const noexcept
    {
      return *start_;
    }
    T& Back() noexcept
    {
      return *(end_ - 1);
    }
    const T& Back() const noexcept
    {
      return *(end_ - 1);
    }

    /**
     * begin iterator
     */
    iterator begin() noexcept
    {
      return start_;
    }
    /**
     * end iterator
     */
    iterator end() noexcept
    {
      return end_;
    }
    /**
     * const begin iterator
     */
    const_iterator begin() const noexcept
    {
      return start_;
    }
    /**
     * const end iterator
     */
    const_iterator end() const noexcept
    {
      return end_;
    }
    /**
     * cbegin iterator
     */
    const_iterator cbegin() const noexcept
    {
      return start_;
    }
    /**
     * cend iterator
     */
    const_iterator cend() const noexcept
    {
      return end_;
    }

    /**
     * reverse iterators
     */
    reverse_iterator rbegin() noexcept
    {
      return reverse_iterator(end_);
    }
    reverse_iterator rend() noexcept
    {
      return reverse_iterator(start_);
    }
    const_reverse_iterator rbegin() const noexcept
    {
      return const_reverse_iterator(end_);
    }
    const_reverse_iterator rend() const noexcept
    {
      return const_reverse_iterator(start_);
    }
    const_reverse_iterator crbegin() const noexcept
    {
      return const_reverse_iterator(end_);
    }
    const_reverse_iterator crend() const noexcept
    {
      return const_reverse_iterator(start_);
    }

    /**
     * STL-compatible aliases used by runtime code.
     */
    [[nodiscard]] size_type size() const noexcept
    {
      return Size();
    }
    [[nodiscard]] bool empty() const noexcept
    {
      return Empty();
    }
    [[nodiscard]] pointer data() noexcept
    {
      return Data();
    }
    [[nodiscard]] const_pointer data() const noexcept
    {
      return Data();
    }
    reference front() noexcept
    {
      return Front();
    }
    const_reference front() const noexcept
    {
      return Front();
    }
    reference back() noexcept
    {
      return Back();
    }
    const_reference back() const noexcept
    {
      return Back();
    }

    /**
     * Reserve at least n elements; does not shrink.
     */
    void Reserve(
      size_t n
    )
    {
      if (Capacity() >= n)
        return;
      const size_t oldSize = Size();
      T* newBuf = detail::AllocateElements<T>(n);
      // Trivially copyable path
      if constexpr (std::is_trivially_copyable_v<T>) {
        if (oldSize)
          std::copy_n(start_, oldSize, newBuf);
      } else {
        for (size_t i = 0; i < oldSize; ++i)
          ::new (static_cast<void*>(newBuf + i)) T(std::move(start_[i]));
        detail::DestroyRange(start_, end_);
      }
      detail::FreeElements(start_);
      start_ = newBuf;
      end_ = newBuf + oldSize;
      capacity_ = newBuf + n;
    }

    /**
     * Append by copy; grows capacity exponentially.
     */
    void PushBack(
      const T& v
    )
    {
      if (end_ == capacity_) {
        const size_t newCap = Capacity() ? Capacity() * 2 : 4;
        Reserve(newCap);
      }
      ::new (static_cast<void*>(end_)) T(v);
      ++end_;
    }

    void reserve(
      const size_t n
    )
    {
      Reserve(n);
    }
    void push_back(
      const value_type& v
    )
    {
      PushBack(v);
    }
    void clear() noexcept
    {
      Clear();
    }

    void resize(
      const size_t n
    )
    {
      const size_t current = Size();
      if (n <= current) {
        T* const newEnd = ptr_at(start_, n);
        detail::DestroyRange(newEnd, end_);
        end_ = newEnd;
        return;
      }

      Reserve(n);
      if constexpr (std::is_trivially_constructible_v<T>) {
        std::memset(ptr_at(start_, current), 0, (n - current) * elem_);
      } else {
        for (size_t i = current; i < n; ++i) {
          ::new (static_cast<void*>(start_ + i)) T();
        }
      }
      end_ = ptr_at(start_, n);
    }

    void resize(
      const size_t n,
      const value_type& value
    )
    {
      const size_t current = Size();
      if (n <= current) {
        T* const newEnd = ptr_at(start_, n);
        detail::DestroyRange(newEnd, end_);
        end_ = newEnd;
        return;
      }

      Reserve(n);
      for (size_t i = current; i < n; ++i) {
        ::new (static_cast<void*>(start_ + i)) T(value);
      }
      end_ = ptr_at(start_, n);
    }

    iterator erase(
      iterator pos
    )
    {
      return erase(pos, pos + 1);
    }

    iterator erase(
      iterator first,
      iterator last
    )
    {
      if (!first || !last || first < start_ || first > end_ || last < first || last > end_) {
        return end_;
      }
      if (first == last) {
        return first;
      }

      iterator write = first;
      iterator read = last;
      while (read != end_) {
        *write++ = std::move(*read++);
      }
      detail::DestroyRange(write, end_);
      end_ = write;
      return first;
    }

    /**
     * Destroys every element; keeps the storage.
     */
    void Clear() noexcept
    {
      detail::DestroyRange(start_, end_);
      end_ = start_;
    }

    /**
     * Resizes the logical element count, growing storage when needed and filling appended slots with `fill`. Only
     * `FastVectorN` had a `Resize` until 2026-08-21.
     */
    void Resize(
      const size_t newSize,
      const T& fill = T{}
    )
    {
      resize(newSize, fill);
    }

    FastVector(const FastVector&) = delete;

    /**
     * Copy assignment. MSVC emits one out-of-line body per element type; the addresses live on
     * `FastVectorInline<T>::AssignFrom`, whose shape this operator's implementation.
     */
    FastVector& operator=(
      const FastVector& other
    )
    {
      if (this == &other) {
        return *this;
      }

      const size_t destinationSize = Size();
      const size_t sourceSize = other.Size();

      // Fits in place: overwrite the live prefix and drop the surplus tail.
      if (destinationSize >= sourceSize) {
        AssignOverExistingPrefix_(other.start_, sourceSize);
        T* const newEnd = ptr_at(start_, sourceSize);
        detail::DestroyRange(newEnd, end_);
        end_ = newEnd;
        return *this;
      }

      // Grow first, then overwrite the overlapping prefix and copy-construct
      // the remainder into the fresh slots.
      Reserve(sourceSize);
      AssignOverExistingPrefix_(other.start_, destinationSize);
      for (size_t i = destinationSize; i < sourceSize; ++i) {
        ::new (static_cast<void*>(start_ + i)) T(other.start_[i]);
      }
      end_ = ptr_at(start_, sourceSize);
      return *this;
    }

    FastVector(
      FastVector&& other
    ) noexcept
      : start_(other.start_)
      , end_(other.end_)
      , capacity_(other.capacity_)
    {
      other.start_ = other.end_ = other.capacity_ = nullptr;
    }
    FastVector& operator=(
      FastVector&& other
    ) noexcept
    {
      if (this != &other) {
        detail::DestroyRange(start_, end_);
        detail::FreeElements(start_);
        start_ = other.start_;
        end_ = other.end_;
        capacity_ = other.capacity_;
        other.start_ = other.end_ = other.capacity_ = nullptr;
      }
      return *this;
    }
  };

  /**
   * The capacity-independent head of an inline-backed fast vector:
   * `{begin, end, capacityEnd, originalVec}`.
   *
   * `originalVec_` is the inline anchor: storage is released only when the
   * active buffer is not that anchor, and the first word of the inline window
   * holds the saved capacity sentinel so a lane that spilled to the heap can
   * find its way back. Every growing operation is overridden here because
   * `FastVector<T>`'s own `Reserve` frees `start_` unconditionally, which
   * would hand the inline window to `operator delete`.
   */
  template <class T>
  class FastVectorInline : public FastVector<T>
  {
  public:
    using value_type = T;
    using size_type = std::size_t;
    using iterator = T*;
    using const_iterator = const T*;

    T* originalVec_{nullptr};

    FastVectorInline() = default;

    /**
     * Destroys the live range, releases the heap block when one is active (the inline buffer is never freed) and nulls
     * the lanes so the base destructor has nothing left to do.
     */
    ~FastVectorInline()
    {
      detail::DestroyRange(this->start_, this->end_);
      if (this->start_ && this->start_ != originalVec_) {
        detail::FreeElements(this->start_);
      }
      // Prevent Base dtor from touching inline storage
      this->start_ = this->end_ = this->capacity_ = nullptr;
    }

    FastVectorInline(const FastVectorInline&) = delete;
    FastVectorInline& operator=(const FastVectorInline&) = delete;

    /**
     * Bind the lanes to a caller-owned inline window of `count` slots. The derived struct owns the storage
     * (`FastVectorN<T, N>::inlineVec_`, or the slot run an engine struct declares after this head).
     */
    void BindInlineStorage(
      T* const storage,
      const size_type count
    ) noexcept
    {
      this->start_ = storage;
      this->end_ = storage;
      this->capacity_ = storage + count;
      originalVec_ = storage;
    }

    /**
     * Returns true while the active buffer is the inline window.
     */
    [[nodiscard]] bool UsesInlineStorage() const noexcept
    {
      return this->start_ == originalVec_;
    }

    /**
     * if heap-backed -> free heap and restore inline pointers from saved header;
     * otherwise only reset end to start.
     */
    void ResetStorageToInline() noexcept
    {
      ResetInline_();
    }

    /**
     * A heap block `ReleaseHeapStorage` handed over: the block and the end of its live elements.
     */
    struct ReleasedBlock
    {
      T* begin = nullptr;
      T* end = nullptr;
    };

    /**
     * Added in our engine implementation: `ResetStorageToInline` for a caller that destroys the elements later. When
     * the elements live on the heap.
     */
    [[nodiscard]] ReleasedBlock ReleaseHeapStorage() noexcept
    {
      if (this->start_ == originalVec_) {
        return {};
      }
      const ReleasedBlock released{this->start_, this->end_};
      this->start_ = originalVec_;
      this->capacity_ = InlineCapacityFromHeader_();
      this->end_ = this->start_;
      return released;
    }

    /**
     * Destroys the elements of a block `ReleaseHeapStorage` handed over and frees it.
     */
    static void FreeReleasedBlock(
      const ReleasedBlock& released
    ) noexcept
    {
      detail::DestroyRange(released.begin, released.end);
      detail::FreeElements(released.begin);
    }

    /**
     * Inserts `[first, last)` at `pos`, growing storage when the run no longer fits and never freeing the inline
     * window. Returns the new end.
     */
    T* InsertRange(
      T* const pos,
      const T* const first,
      const T* const last
    )
    {
      return InsertRangeImpl_(pos, first, last);
    }

    void PushBack(
      const T& v
    )
    {
      (void)InsertRange(this->end_, &v, &v + 1);
    }

    void push_back(
      const T& v
    )
    {
      (void)InsertRange(this->end_, &v, &v + 1);
    }

    void Reserve(
      const size_type n
    )
    {
      (void)EnsureCapacity_(n);
    }

    void reserve(
      const size_type n
    )
    {
      Reserve(n);
    }

    void resize(
      const size_type n
    )
    {
      const T zeroFill{};
      ResizeFill_(zeroFill, n);
    }

    /**
     * Resizes the inline-backed attachment vector, preserving its origin and
     * filling appended records with the supplied entity-id sentinel.
     */
    void resize(
      const size_type n,
      const T& value
    )
    {
      ResizeFill_(value, n);
    }

  protected:
    /**
     * Rebind this container to its inline buffer (like func_Reset_fastvector_n prologue): destroy the live range,
     * release the heap block if one is active and restore the inline window from its saved capacity sentinel.
     */
    void ResetInline_() noexcept
    {
      detail::DestroyRange(this->start_, this->end_);
      if (this->start_ != originalVec_) {
        detail::FreeElements(this->start_);
        this->start_ = originalVec_;
        this->capacity_ = InlineCapacityFromHeader_();
      }
      this->end_ = this->start_;
    }

    /**
     * Save inline capacity in the first pointer-sized slot of inline storage. This mirrors FA/Moho fastvector_n grow
     * helpers that write: if (start == origin) *origin = capacity;
     */
    void SaveInlineCapacity_() noexcept
    {
      if (!originalVec_) {
        return;
      }
      StoreInlineCapacitySentinel_(this->capacity_);
    }

    T* InlineCapacityFromHeader_() const noexcept
    {
      if (!originalVec_) {
        return nullptr;
      }
      return LoadInlineCapacitySentinel_();
    }

    /**
     * The inline window's capacity sentinel, kept in the window's first bytes while the elements live on the heap. x86
     * stores the capacity pointer itself, 4 bytes.
     */
    void StoreInlineCapacitySentinel_(
      T* const capacityEnd
    ) noexcept
    {
      detail::StoreInlineCapacitySentinel(originalVec_, capacityEnd);
    }

    [[nodiscard]] T* LoadInlineCapacitySentinel_() const noexcept
    {
      return detail::LoadInlineCapacitySentinel(originalVec_);
    }

    /**
     * Buy a `newCapacity` block, uninitialized-copy the prefix, the inserted run and the suffix into it, then retire
     * the old storage: when it was the inline window the capacity sentinel is restamped rather than freed.
     */
    std::size_t ReallocateInsert_(
      T* const insertPos,
      const std::size_t newCapacity,
      const T* const sourceBegin,
      const T* const sourceEnd
    )
    {
      static_assert(!std::is_void_v<T>, "ReallocateInsert_ requires a concrete element type");

      T* const oldBegin = this->start_;
      T* const oldEnd = this->end_;
      T* const oldCapacityEnd = this->capacity_;

      T* const newBegin = detail::AllocateElements<T>(newCapacity);
      T* write = newBegin;

      const bool insertInsideOld = oldBegin && insertPos && insertPos >= oldBegin && insertPos <= oldEnd;
      try {
        if (insertInsideOld) {
          write = detail::ConstructRangeForward(write, oldBegin, insertPos);
        }
        write = detail::ConstructRangeForward(write, sourceBegin, sourceEnd);
        if (insertInsideOld) {
          write = detail::ConstructRangeForward(write, insertPos, oldEnd);
        }
      } catch (...) {
        detail::DestroyRange(newBegin, write);
        detail::FreeElements(newBegin);
        throw;
      }

      detail::DestroyRange(oldBegin, oldEnd);
      if (oldBegin == originalVec_) {
        if (originalVec_) {
          StoreInlineCapacitySentinel_(oldCapacityEnd);
        }
      } else {
        detail::FreeElements(oldBegin);
      }

      this->start_ = newBegin;
      this->end_ = write;
      this->capacity_ = newBegin + newCapacity;
      return newCapacity;
    }

    /**
     * Grow so at least `requiredCount` values fit, preserving the live range.
     */
    std::size_t EnsureCapacity_(
      const std::size_t requiredCount
    )
    {
      if (requiredCount > this->Capacity()) {
        (void)ReallocateInsert_(this->start_, requiredCount, this->start_, this->start_);
      }
      return requiredCount;
    }

    void ResizeFill_(
      const T& fill,
      const std::size_t newSize
    )
    {
      const std::size_t currentSize = this->Size();
      if (newSize <= currentSize) {
        T* const newEnd = this->start_ + newSize;
        detail::DestroyRange(newEnd, this->end_);
        this->end_ = newEnd;
        return;
      }

      (void)EnsureCapacity_(newSize);
      while (this->end_ != this->start_ + newSize) {
        ::new (static_cast<void*>(this->end_)) T(fill);
        ++this->end_;
      }
    }

    /**
     * Copy `other`'s payload over this one. Public copy assignment stays deleted because an inline-backed vector must
     * not be assigned through a base reference; the rebind helpers call this explicitly instead.
     */
  public:
    void AssignFrom(
      const FastVectorInline& other
    )
    {
      if (this == &other) {
        return;
      }

      const std::size_t destinationSize = this->Size();
      const std::size_t sourceSize = other.Size();

      if (destinationSize >= sourceSize) {
        this->AssignOverExistingPrefix_(other.start_, sourceSize);
        T* const newEnd = this->start_ + sourceSize;
        detail::DestroyRange(newEnd, this->end_);
        this->end_ = newEnd;
        return;
      }

      if (sourceSize > this->Capacity()) {
        (void)ReallocateInsert_(this->start_, sourceSize, this->start_, this->start_);
      }
      this->AssignOverExistingPrefix_(other.start_, destinationSize);
      (void)InsertRangeImpl_(this->end_, other.start_ + destinationSize, other.end_);
    }

  protected:
    /**
     * Insert `[sourceBegin, sourceEnd)` at `insertPos`. When the run no longer fits, growth goes through
     * `ReallocateInsert_` so the inline window is never freed; otherwise the tail is opened in place.
     */
    T* InsertRangeImpl_(
      T* const insertPos,
      const T* const sourceBegin,
      const T* const sourceEnd
    )
    {
      static_assert(!std::is_void_v<T>, "InsertRangeImpl_ requires a concrete element type");

      const std::ptrdiff_t insertCountSigned = sourceEnd - sourceBegin;
      if (insertCountSigned <= 0) {
        return this->end_;
      }

      const std::size_t insertCount = static_cast<std::size_t>(insertCountSigned);
      const std::size_t currentSize = this->Size();
      const std::size_t currentCapacity = this->Capacity();
      const std::size_t required = currentSize + insertCount;

      if (required > currentCapacity) {
        std::size_t newCapacity = currentCapacity * 2u;
        if (newCapacity < required) {
          newCapacity = required;
        }
        (void)ReallocateInsert_(insertPos, newCapacity, sourceBegin, sourceEnd);
        return this->end_;
      }

      T* const oldFinish = this->end_;
      T* const insertEnd = insertPos + insertCount;

      if (insertEnd > oldFinish) {
        // The insertion stretches past the old finish: append the suffix of the
        // inserted run, then the displaced old tail, then assign the remaining
        // source prefix over the vacated live window.
        const std::ptrdiff_t tailCount = oldFinish - insertPos;
        const T* const sourceTailBegin = sourceBegin + tailCount;
        this->end_ = detail::ConstructRangeForward(oldFinish, sourceTailBegin, sourceEnd);
        this->end_ = detail::ConstructRangeForward(this->end_, insertPos, oldFinish);

        const std::ptrdiff_t prefixCount = sourceTailBegin - sourceBegin;
        if (prefixCount > 0) {
          if constexpr (std::is_trivially_copyable_v<T>) {
            std::memmove(oldFinish - prefixCount, sourceBegin, static_cast<std::size_t>(prefixCount) * sizeof(T));
          } else {
            T* write = oldFinish - prefixCount;
            for (std::ptrdiff_t index = 0; index < prefixCount; ++index) {
              write[index] = sourceBegin[index];
            }
          }
        }
        return this->end_;
      }

      // The insertion fits entirely before the old finish: relocate the trailing
      // `insertCount` values into the appended window, shift the middle block
      // right to open the gap, then assign the source into it.
      T* const tailStart = oldFinish - static_cast<std::ptrdiff_t>(insertCount);
      this->end_ = detail::ConstructRangeForward(oldFinish, tailStart, oldFinish);

      const std::ptrdiff_t moveCount = tailStart - insertPos;
      if (moveCount > 0) {
        if constexpr (std::is_trivially_copyable_v<T>) {
          std::memmove(insertPos + insertCount, insertPos, static_cast<std::size_t>(moveCount) * sizeof(T));
        } else {
          (void)detail::CopyBackwardAssign<T>(insertPos + moveCount, insertPos + insertCount + moveCount, insertPos);
        }
      }

      if constexpr (std::is_trivially_copyable_v<T>) {
        std::memmove(insertPos, sourceBegin, insertCount * sizeof(T));
      } else {
        for (std::size_t index = 0; index < insertCount; ++index) {
          insertPos[index] = sourceBegin[index];
        }
      }
      return this->end_;
    }
  };

  /**
   * Small-buffer optimized vector: `FastVectorInline<T>`'s head plus the
   * inline window it anchors.
   *
   * 8-byte aligned whatever `T` is. Every instantiation whose size the tree
   * asserts is a multiple of 8.
   */
  template <class T, size_t N>
  class FastVectorN : public FastVectorInline<T>
  {
    using Base = FastVectorInline<T>;

    /**
     * Element size in bytes (void is not a valid element, but keep generic math)
     */
    static constexpr size_t ElemSize = std::is_void_v<T> ? 1 : sizeof(T);

    /**
     * Compute index of pointer p relative to base in elements
     */
    static size_t index_of(
      const T* base,
      const T* p
    ) noexcept
    {
      return static_cast<size_t>(p - base);
    }

    /**
     * Get pointer at element index from base
     */
    static T* ptr_at(
      T* base,
      size_t idx
    ) noexcept
    {
      return base + idx;
    }

  public:
    /**
     * The inline window is raw, suitably aligned storage -- not `T[N]`. Only `[start_, end_)` ever holds objects,
     * exactly as in the shipped container: a slot past `end_` is bytes, whether it sits here or on the heap. That is
     * what makes non-trivial elements (`WeakPtr<T>`, `SOffsetInfo`, strings) safe: an abandoned inline slot after a
     * heap grow is not a live object whose destructor would run a second time. A spilled vector stores a native
     * capacity pointer in the abandoned inline window, even when its live inline payload is smaller than one.
     */
    union InlineWindow
    {
      InlineWindow() noexcept {}
      InlineWindow(
        const InlineWindow& other
      ) noexcept
      {
        std::memcpy(static_cast<void*>(mBytes), static_cast<const void*>(other.mBytes), sizeof(mBytes));
      }
      InlineWindow& operator=(
        const InlineWindow& other
      ) noexcept
      {
        std::memcpy(static_cast<void*>(mBytes), static_cast<const void*>(other.mBytes), sizeof(mBytes));
        return *this;
      }
      ~InlineWindow() {}

      T mSlots[N]; // only [start_, end_) holds live objects
      std::byte mBytes[std::max(N * ElemSize, sizeof(T*))];
    };
    alignas(8) InlineWindow inlineVec_;

    [[nodiscard]] T* InlineStorage() noexcept
    {
      return inlineVec_.mSlots;
    }
    [[nodiscard]] const T* InlineStorage() const noexcept
    {
      return inlineVec_.mSlots;
    }

    /**
     * Initializes vector pointer lanes to the inline storage window and records inline-origin metadata. The
     * inline-capacity sentinel is NOT written here.
     */
    FastVectorN()
    {
      this->start_ = InlineStorage();
      this->end_ = InlineStorage();
      this->capacity_ = InlineStorage() + N;
      this->originalVec_ = InlineStorage();
    }

    /**
     * Binds all four pointer lanes to the inline storage window WITHOUT writing the inline-capacity header (distinct
     * from the default ctor), then resizes the logical element count to `count`.
     */
    explicit FastVectorN(
      std::size_t count
    )
    {
      RebindInlineNoFree();
      const T zeroFill{};
      this->ResizeFill_(zeroFill, count);
    }

    /**
     * Copies the elements into this vector's own storage: its inline window, or a heap block only when the source
     * outgrows that. The copy the compiler makes would share the source's inline buffer.
     */
    FastVectorN(
      const FastVectorN& other
    )
      : FastVectorN()
    {
      this->AssignFrom(other);
    }

    /**
     * Copies any vector of the same element type into this one's own storage,
     * the way the copy constructor above does.
     */
    explicit FastVectorN(
      const FastVectorInline<T>& other
    )
      : FastVectorN()
    {
      this->AssignFrom(other);
    }

    /**
     * Copy assignment: self-assignment guard, then reset to inline storage
     * and copy the source range (`ResetFrom`).
     */
    FastVectorN& operator=(
      const FastVectorN& other
    )
    {
      if (this != &other) {
        this->ResetFrom(other);
      }
      return *this;
    }

    /**
     * `FastVector<T>` has no move constructor of its own that is safe to inherit here: it has no vtable, so
     * `Base(FastVector&&)` is a non-virtual member that unconditionally steals `other.start_`.
     */
    FastVectorN(
      FastVectorN&& other
    ) noexcept
      : FastVectorN()
    {
      if (other.start_ != other.originalVec_) {
        this->start_ = other.start_;
        this->end_ = other.end_;
        this->capacity_ = other.capacity_;
        other.RebindInlineNoFree();
      } else {
        this->ResetFrom(other);
        other.ResetInline_();
      }
    }

    /**
     * Same defect as the move constructor above, plus one more: `Base::operator=(FastVector&&)` opens with a bare
     * `delete[] start_` with no check for inline storage.
     */
    FastVectorN& operator=(
      FastVectorN&& other
    ) noexcept
    {
      if (this != &other) {
        if (other.start_ != other.originalVec_) {
          detail::DestroyRange(this->start_, this->end_);
          if (this->start_ != this->originalVec_) {
            detail::FreeElements(this->start_);
          }
          this->start_ = other.start_;
          this->end_ = other.end_;
          this->capacity_ = other.capacity_;
          other.RebindInlineNoFree();
        } else {
          this->ResetFrom(other);
          other.ResetInline_();
        }
      }
      return *this;
    }

    /**
     * Ensure capacity is at least newSize elements.
     */
    void Grow(
      size_t newSize
    )
    {
      if (this->Capacity() >= newSize)
        return;
      GrowToCapacity(newSize);
    }

    /**
     * Reserve is overridden for FastVectorN to avoid Base::Reserve deleting inline storage.
     */
    void Reserve(
      size_t n
    )
    {
      if (this->Capacity() >= n)
        return;
      GrowToCapacity(n);
    }

    /**
     * Lower-case aliases, shadowed deliberately. Nothing in `FastVector` is virtual, so it has no vptr and
     * `FastVectorN::Reserve` above *shadows* rather than overrides.
     */
    void reserve(
      const size_t n
    )
    {
      Reserve(n);
    }

    void resize(
      const size_t n
    )
    {
      Resize(n);
    }

    void resize(
      const size_t n,
      const T& value
    )
    {
      Resize(n, value);
    }

    /**
     * Append by copy; grows capacity exponentially.
     */
    void PushBack(
      const T& v
    )
    {
      push_back(v);
    }

    /**
     * A fastvector's layout is {start_, end_, capacity_}, so the growth test compares `end_` against `capacity_`.
     */
    void push_back(
      const T& value
    )
    {
      if (this->end_ == this->capacity_) {
        InsertAt(this->end_, &value, &value + 1);
        return;
      }

      if (this->end_ != nullptr) {
        ::new (static_cast<void*>(this->end_)) T(value);
      }
      ++this->end_;
    }

    /**
     * Added in our engine implementation: `push_back(T{args...})` without the temporary while there is room. The
     * element is built straight in its slot; the full case goes through `push_back` as before.
     */
    template <class... Args>
    void emplace_back(
      Args&&... args
    )
    {
      if (this->end_ == this->capacity_ || this->end_ == nullptr) {
        push_back(T{std::forward<Args>(args)...});
        return;
      }
      ::new (static_cast<void*>(this->end_)) T{std::forward<Args>(args)...};
      ++this->end_;
    }

    void Resize(
      size_t newSize,
      const T& fill = T{}
    )
    {
      const size_t sz = this->Size();
      if (newSize < sz) {
        T* const newEnd = this->start_ + newSize;
        detail::DestroyRange(newEnd, this->end_);
        this->end_ = newEnd;
        return;
      }
      if (newSize == sz) {
        return;
      }
      if (this->Capacity() < newSize) {
        // Binary char lane grows through GrowInsert(start, size, start, start).
        GrowInsert(this->start_, newSize, this->start_, this->start_);
      }
      T* const targetEnd = this->start_ + newSize;
      while (this->end_ != targetEnd) {
        T* const slot = this->end_;
        this->end_ = slot + 1;
        if (slot) {
          if constexpr (std::is_copy_constructible_v<T>) {
            ::new (static_cast<void*>(slot)) T(fill);
          } else {
            ::new (static_cast<void*>(slot)) T();
          }
        }
      }
    }

    /**
     * Inserts one element range `[insStart, insEnd)` before `pos`, growing storage when required. -
     * Trivially-relocatable T blit the tail with memcpy/memmove (the fast path below).
     */
    void InsertAt(
      T* pos,
      const T* insStart,
      const T* insEnd
    )
    {
      const size_t insertCount = static_cast<size_t>(insEnd - insStart);
      if (!insertCount)
        return;

      if constexpr (!std::is_trivially_copyable_v<T>) {
        // Deep-copy lane: element-wise construct + assign; never memmove a
        // value type that owns storage.
        T* const start = this->start_;
        T* const end = this->end_;
        const size_t requiredSize = static_cast<size_t>(end - start) + insertCount;
        const size_t currentCapacity = static_cast<size_t>(this->capacity_ - start);
        if (requiredSize > currentCapacity) {
          size_t growTo = requiredSize;
          const size_t doubledCapacity = currentCapacity * 2;
          if (growTo < doubledCapacity) {
            growTo = doubledCapacity;
          }
          GrowInsertDeepCopy(pos, growTo, insStart, insEnd);
          return;
        }

        T* const posAfter = pos + insertCount;
        if (posAfter <= end) {
          // Branch A: the inserted range fits within the current live tail.
          // 1. Extend by copy-constructing the trailing `insertCount` slots
          //    past end (binary `_Ucopy(end-insertCount, end, end)`).
          T* const tailStart = end - insertCount;
          this->end_ = UninitializedCopyForward(end, tailStart, end);
          // 2. Assign-shift the middle block [pos, tailStart) up by insertCount
          //    (binary `std::_Copy_backward(pos, tailStart, end)`).
          CopyBackwardAssign(tailStart, end, pos);
          // 3. Assign the inserted values into [pos, pos+insertCount)
          //    (binary `std::_Copy_backward(insStart, insEnd, posAfter)`).
          CopyBackwardAssign(insEnd, posAfter, insStart);
          return;
        }

        // Branch B: the inserted range spills past the current end.
        // 1. Copy-construct the overflow suffix of the insert range past end
        //    (binary `_Ucopy(insStart + (end-pos), insEnd, end)`).
        const size_t prefixCount = static_cast<size_t>(end - pos);
        T* write = UninitializedCopyForward(end, insStart + prefixCount, insEnd);
        this->end_ = write;
        // 2. Copy-construct the displaced old tail [pos, end) after the overflow
        //    (binary `_Ucopy(pos, end, write)`).
        this->end_ = UninitializedCopyForward(write, pos, end);
        // 3. Assign the insert prefix over the vacated original [pos, end)
        //    (binary `std::_Copy_backward(insStart, insStart+prefixCount, end)`).
        CopyBackwardAssign(insStart + prefixCount, end, insStart);
        return;
      } else {
        T* const start = this->start_;
        T* const end = this->end_;
        std::size_t requiredSize = static_cast<std::size_t>(end - start) + insertCount;
        const std::size_t currentCapacity = static_cast<std::size_t>(this->capacity_ - start);
        if (requiredSize > currentCapacity) {
          const std::size_t doubledCapacity = currentCapacity * 2;
          if (requiredSize < doubledCapacity) {
            requiredSize = doubledCapacity;
          }
          GrowInsert(pos, requiredSize, insStart, insEnd);
          return;
        }

        // The inserted range ends at pos + insertCount; it fits when that is not past end.
        if (insertCount <= static_cast<std::size_t>(end - pos)) {
          T* const tailStart = end - insertCount;
          this->end_ = CopyRangeForward(end, tailStart, end);

          const std::ptrdiff_t middleCount = tailStart - pos;
          if (middleCount > 0) {
            std::memmove(end - middleCount, pos, static_cast<std::size_t>(middleCount) * ElemSize);
          }
          if (insertCount > 0) {
            std::memmove(pos, insStart, insertCount * ElemSize);
          }
          return;
        }

        T* write = CopyRangeForward(end, insStart + (end - pos), insEnd);
        this->end_ = CopyRangeForward(write, pos, end);
        const std::ptrdiff_t prefixCount = end - pos;
        if (prefixCount > 0) {
          std::memmove(pos, insStart, static_cast<std::size_t>(prefixCount) * ElemSize);
        }
      }
    }

    void Append(
      T& o
    )
    {
      if (this->end_ == this->capacity_) {
        this->InsertAt(this->end_, &o, &o + 1);
      } else {
        if (this->end_ != nullptr) {
          ::new (static_cast<void*>(this->end_)) T(o);
        }
        ++this->end_;
      }
    }

    /**
     * Replaces this payload with `source` while preserving inline/heap storage
     * rules and minimizing reallocations when capacity is already sufficient.
     */
    FastVectorN<T, N>* AddAll(
      const FastVectorN<T, N>* const source
    )
    {
      if (this == source) {
        return this;
      }

      const std::size_t currentCount = static_cast<std::size_t>(this->end_ - this->start_);
      const std::size_t sourceCount = static_cast<std::size_t>(source->end_ - source->start_);

      if constexpr (std::is_trivially_copyable_v<T>) {
        if (currentCount >= sourceCount) {
          if (sourceCount > 0) {
            std::memmove(this->start_, source->start_, sourceCount * ElemSize);
          }
          this->end_ = this->start_ + sourceCount;
          return this;
        }

        const std::size_t activeCapacity = static_cast<std::size_t>(this->capacity_ - this->start_);
        if (sourceCount > activeCapacity) {
          GrowInsert(this->start_, sourceCount, this->start_, this->start_);
        }

        if (currentCount > 0) {
          std::memmove(this->start_, source->start_, currentCount * ElemSize);
        }

        this->InsertAt(this->end_, source->start_ + currentCount, source->end_);
        return this;
      }

      if (sourceCount > this->Capacity()) {
        GrowToCapacity(sourceCount);
      }

      detail::DestroyRange(this->start_, this->end_);
      this->end_ = this->start_;
      for (const T* it = source->start_; it != source->end_; ++it) {
        push_back(*it);
      }

      return this;
    }

    /**
     * Reset to inline storage and copy from a plain FastVector view
     */
    void ResetFrom(
      const FastVector<T>& src
    )
    {
      this->ResetInline_();
      CopyFromRaw_(src.start_, static_cast<size_t>(src.end_ - src.start_));
    }

    /**
     * Reset to inline storage and copy from another FastVectorN
     */
    void ResetFrom(
      const FastVectorN<T, N>& src
    )
    {
      this->ResetInline_();
      CopyFromRaw_(src.start_, static_cast<size_t>(src.end_ - src.start_));
    }

    /**
     * Rebind this lane to inline storage without touching/freeing prior memory. Binary-style rebind helper: reset to
     * inline storage without touching/freeing previous storage.
     */
    void RebindInlineNoFree() noexcept
    {
      this->originalVec_ = InlineStorage();
      this->start_ = InlineStorage();
      this->end_ = InlineStorage();
      this->capacity_ = InlineStorage() + N;
    }

    /**
     * Initializes this fastvector_n lane to inline storage and copies source elements.
     */
    void InitInlineAndCopyFrom(
      const FastVector<T>& src
    )
    {
      RebindInlineNoFree();
      ResetFrom(src);
    }

    /**
     * Returns true when active storage is the inline buffer.
     */
    [[nodiscard]]
    bool UsingInlineStorage() const noexcept
    {
      return this->start_ == this->originalVec_;
    }

    /**
     * Save inline capacity pointer into inline header word.
     */
    void SaveInlineCapacityHeader() noexcept
    {
      this->SaveInlineCapacity_();
    }

    /**
     * Adopt raw storage pointers without allocating/freeing. Intended for ABI
     * helpers that manage storage externally.
     */
    void AdoptRawBufferNoFree(
      T* begin,
      size_t size,
      size_t capacity
    ) noexcept
    {
      this->start_ = begin;
      this->end_ = begin + size;
      this->capacity_ = begin + capacity;
    }

    /**
     * Set logical size without constructing/destroying elements.
     */
    void SetSizeUnchecked(
      size_t size
    ) noexcept
    {
      this->end_ = this->start_ + size;
    }

  private:
    /**
     * Copies `[copyBegin, copyEnd)` forward into `dest` and returns the
     * advanced destination pointer. If `dest == nullptr`, only advances.
     */
    static T* CopyRangeForward(
      T* dest,
      const T* copyBegin,
      const T* copyEnd
    )
    {
      return std::copy(copyBegin, copyEnd, dest);
    }

    /**
     * slices. This typed reconstruction reaches that second call site through `CopyRangeForward` (assignment into an
     * already-default-constructed `new T[]` slot) rather than through this method directly.
     */
    static T* UninitializedCopyForward(
      T* dest,
      const T* copyBegin,
      const T* copyEnd
    )
    {
      return std::uninitialized_copy(copyBegin, copyEnd, dest);
    }

    /**
     * Copy-ASSIGNS `[first, last)` into the range ending at `resultLast`,
     * walking backward so overlapping shifts toward higher addresses stay
     * correct (binary `std::_Copy_backward`). Destination slots already hold
     * live objects, so this is assignment (not construction). Returns the
     * final (lowest) destination pointer written.
     */
    static T* CopyBackwardAssign(
      const T* last,
      T* resultLast,
      const T* first
    )
    {
      return detail::CopyBackwardAssign<T>(last, resultLast, first);
    }

    /**
     * only (slack slots hold default-constructed values instead of being genuinely unallocated) and is the same
     * accepted trade-off already made for every other deep-copy element type on this method (`fa::string`,.
     */
    void GrowInsertDeepCopy(
      T* pos,
      const std::size_t newCapacity,
      const T* insStart,
      const T* insEnd
    )
    {
      T* const oldStart = this->start_;
      T* const oldEnd = this->end_;

      T* const newBuffer = detail::AllocateElements<T>(newCapacity);
      T* write = newBuffer;
      try {
        write = UninitializedCopyForward(write, oldStart, pos);
        write = UninitializedCopyForward(write, insStart, insEnd);
        write = UninitializedCopyForward(write, pos, oldEnd);
      } catch (...) {
        detail::DestroyRange(newBuffer, write);
        detail::FreeElements(newBuffer);
        throw;
      }

      detail::DestroyRange(oldStart, oldEnd);
      if (oldStart == this->originalVec_) {
        this->SaveInlineCapacity_();
      } else {
        detail::FreeElements(oldStart);
      }

      this->start_ = newBuffer;
      this->end_ = write;
      this->capacity_ = newBuffer + newCapacity;
    }

    /**
     * Allocates `newCapacity` elements and materializes `[start, pos) + [insStart, insEnd) + [pos, end)` in the new
     * storage. A non-trivially-copyable element takes the construct-and-destroy lane (`GrowInsertDeepCopy`).
     */
    void GrowInsert(
      T* pos,
      const std::size_t newCapacity,
      const T* insStart,
      const T* insEnd
    )
    {
      if constexpr (!std::is_trivially_copyable_v<T>) {
        GrowInsertDeepCopy(pos, newCapacity, insStart, insEnd);
        return;
      } else {
        T* const newBuffer = detail::AllocateElements<T>(newCapacity);
        T* write = CopyRangeForward(newBuffer, this->start_, pos);
        write = CopyRangeForward(write, insStart, insEnd);
        write = CopyRangeForward(write, pos, this->end_);

        if (this->start_ == this->originalVec_) {
          this->SaveInlineCapacity_();
        } else {
          detail::FreeElements(this->start_);
        }

        this->start_ = newBuffer;
        this->end_ = write;
        this->capacity_ = newBuffer + newCapacity;
      }
    }

    /**
     * Copies `count` elements from raw memory, into a heap block of that size when there are more than N. The order
     * (copy, then destroy) matters: the source may alias the destination when a vector is rebound to its own inline
     * buffer.
     */
    void CopyFromRaw_(
      const T* src,
      size_t count
    )
    {
      if (count == 0 || src == nullptr) {
        return;
      }

      // Callers reach here straight after `this->ResetInline_()`, so the live range is
      // empty and every slot written below is raw storage to construct into.
      if (count <= N) {
        if constexpr (std::is_trivially_copyable_v<T>) {
          std::copy_n(src, count, this->start_);
        } else {
          (void)detail::ConstructRangeForward(this->start_, src, src + count);
        }
        this->end_ = this->start_ + count;
        return;
      }

      // Need heap buffer of exact count (matches engine's "capacity_ = start_ + count")
      T* p = detail::AllocateElements<T>(count);
      if constexpr (std::is_trivially_copyable_v<T>) {
        std::copy_n(src, count, p);
      } else {
        try {
          (void)detail::ConstructRangeForward(p, src, src + count);
        } catch (...) {
          detail::FreeElements(p);
          throw;
        }
      }

      // Free previous heap buffer only if not using inline storage
      if (this->start_ && this->start_ != this->originalVec_) {
        detail::FreeElements(this->start_);
      } else if (this->start_ == this->originalVec_) {
        this->SaveInlineCapacity_();
      }

      this->start_ = p;
      this->end_ = p + count;
      this->capacity_ = p + count;
    }

    /**
     * Reallocate to exactly newCap elements; preserve contents.
     */
    void GrowToCapacity(
      size_t newCap
    )
    {
      const size_t sz = this->Size();
      T* newBuf = detail::AllocateElements<T>(newCap);

      if constexpr (std::is_trivially_copyable_v<T>) {
        if (sz)
          std::copy_n(this->start_, sz, newBuf);
      } else {
        for (size_t i = 0; i < sz; ++i)
          ::new (static_cast<void*>(newBuf + i)) T(std::move(this->start_[i]));
        detail::DestroyRange(this->start_, this->end_);
      }

      if (this->start_ != this->originalVec_) {
        detail::FreeElements(this->start_);
      } else {
        this->SaveInlineCapacity_();
      }

      this->start_ = newBuf;
      this->end_ = newBuf + sz;
      this->capacity_ = newBuf + newCap;
    }
  };

  namespace legacy
  {
    template <class T>
    [[nodiscard]] inline FastVector<T>&
    CopyFrom(FastVector<T>& dst, const FastVector<T>& src, T* inlineOrigin = nullptr);

    /**
     * Copies `[srcBegin, srcEnd)` into `out` and returns the advanced output pointer.
     */
    template <class T>
    [[nodiscard]] inline T* CopyRangeForward(
      T* out,
      const T* srcBegin,
      const T* srcEnd
    ) noexcept
    {
      return std::copy(srcBegin, srcEnd, out);
    }

    /**
     * Rebinds `fastvector_n` state to its inline buffer and marks that buffer as origin.
     */
    template <class T, std::size_t N>
    [[nodiscard]] inline FastVectorN<T, N>& InitializeInlineStorage(
      FastVectorN<T, N>& vec
    ) noexcept
    {
      vec.originalVec_ = vec.InlineStorage();
      vec.start_ = vec.InlineStorage();
      vec.end_ = vec.InlineStorage();
      vec.capacity_ = vec.InlineStorage() + N;
      return vec;
    }

    /**
     * The cited binary match is byte-identical only because `SExtraUnitDataPair` is a trivially-destructible 8-byte POD
     * -- for a trivial T, `delete[] p` and a raw `operator delete[](p)` call compile to the same instructions.
     */
    template <class T, std::size_t N>
    inline void ResetStorageToInline(
      FastVectorN<T, N>& vec
    ) noexcept
    {
      vec.ResetStorageToInline();
    }

    /**
     * Rebinds destination `fastvector_n` to inline storage without freeing and copies
     * source vector content into it.
     */
    template <class T, std::size_t N>
    [[nodiscard]] inline FastVectorN<T, N>& RebindInlineAndCopy(
      FastVectorN<T, N>& dst,
      const FastVector<T>& src
    )
    {
      InitializeInlineStorage(dst);
      CopyFrom(static_cast<FastVector<T>&>(dst), src, dst.originalVec_);
      return dst;
    }

    /**
     * Returns raw begin pointer for legacy fastvector storage.
     */
    template <class T>
    [[nodiscard]] inline T* BeginPtr(
      FastVector<T>& vec
    ) noexcept
    {
      return vec.start_;
    }

    /**
     * Returns true when begin == end.
     */
    template <class T>
    [[nodiscard]] inline bool IsEmpty(
      const FastVector<T>& vec
    ) noexcept
    {
      return vec.start_ == vec.end_;
    }

    /**
     * Returns element count from pointer distance.
     */
    template <class T>
    [[nodiscard]] inline std::size_t Count(
      const FastVector<T>& vec
    ) noexcept
    {
      return static_cast<std::size_t>(vec.end_ - vec.start_);
    }

    /**
     * Returns total addressable element slots (`capacity - begin`).
     */
    template <class T>
    [[nodiscard]] inline std::size_t CapacityCount(
      const FastVector<T>& vec
    ) noexcept
    {
      return static_cast<std::size_t>(vec.capacity_ - vec.start_);
    }

    /**
     * Returns pointer to indexed element slot from begin pointer.
     */
    template <class T>
    [[nodiscard]] inline T* IndexPtr(
      FastVector<T>& vec,
      const std::size_t index
    ) noexcept
    {
      return vec.start_ + index;
    }

    /**
     * Binds vector pointers to an external buffer window.
     */
    template <class T>
    [[nodiscard]] inline FastVector<T>& BindExternalWindow(
      FastVector<T>& vec,
      const std::size_t capacity,
      T* buffer,
      T*& metadataPtr
    ) noexcept
    {
      vec.start_ = buffer;
      vec.end_ = buffer;
      vec.capacity_ = buffer + capacity;
      metadataPtr = buffer;
      return vec;
    }

    /**
     * Allocates exact-capacity storage, copies prefix/insert/suffix slices, then
     * swaps vector storage preserving inline-origin semantics.
     */
    template <class T>
    [[nodiscard]] inline std::size_t ReallocateForInsert(
      FastVector<T>& vec,
      std::size_t requestedCapacity,
      T* splitPos,
      const T* insertBegin,
      const T* insertEnd,
      T* inlineOrigin = nullptr
    )
    {
      static_assert(
        std::is_trivially_copyable_v<T>, "Legacy fastvector ABI helpers require trivially copyable element types."
      );

      auto* const newStart = detail::AllocateElements<T>(requestedCapacity);
      T* cursor = newStart;
      cursor = CopyRangeForward(cursor, vec.start_, splitPos);
      cursor = CopyRangeForward(cursor, insertBegin, insertEnd);
      cursor = CopyRangeForward(cursor, splitPos, vec.end_);

      if (inlineOrigin && vec.start_ == inlineOrigin) {
        detail::StoreInlineCapacitySentinel(inlineOrigin, vec.capacity_);
      } else if (vec.start_) {
        detail::FreeElements(vec.start_);
      }

      vec.start_ = newStart;
      vec.end_ = cursor;
      vec.capacity_ = newStart + requestedCapacity;
      return requestedCapacity;
    }

    /**
     * Inserts `[sourceBegin, sourceEnd)` before `insertPos`, growing storage when needed.
     */
    template <class T>
    [[nodiscard]] inline T* InsertRange(
      FastVector<T>& vec,
      T* insertPos,
      const T* sourceBegin,
      const T* sourceEnd,
      T* inlineOrigin = nullptr
    )
    {
      static_assert(
        std::is_trivially_copyable_v<T>, "Legacy fastvector ABI helpers require trivially copyable element types."
      );

      const std::size_t insertCount = static_cast<std::size_t>(sourceEnd - sourceBegin);
      if (insertCount == 0u) {
        return vec.end_;
      }

      const std::size_t currentSize = static_cast<std::size_t>(vec.end_ - vec.start_);
      std::size_t requiredSize = currentSize + insertCount;
      const std::size_t currentCapacity = static_cast<std::size_t>(vec.capacity_ - vec.start_);
      if (requiredSize > currentCapacity) {
        const std::size_t doubledCapacity = currentCapacity * 2u;
        if (requiredSize < doubledCapacity) {
          requiredSize = doubledCapacity;
        }
        ReallocateForInsert(vec, requiredSize, insertPos, sourceBegin, sourceEnd, inlineOrigin);
        return vec.end_;
      }

      T* const oldFinish = vec.end_;
      if (insertPos + insertCount > oldFinish) {
        const std::size_t tailCount = static_cast<std::size_t>(oldFinish - insertPos);
        const T* const overflowSource = sourceBegin + tailCount;

        vec.end_ = CopyRangeForward(oldFinish, overflowSource, sourceEnd);
        vec.end_ = CopyRangeForward(vec.end_, insertPos, oldFinish);
        if (tailCount != 0u) {
          std::memmove(insertPos, sourceBegin, tailCount * sizeof(T));
        }
        return vec.end_;
      }

      T* const tailCopyBegin = oldFinish - insertCount;
      vec.end_ = CopyRangeForward(oldFinish, tailCopyBegin, oldFinish);

      const std::size_t middleCount = static_cast<std::size_t>(tailCopyBegin - insertPos);
      if (middleCount != 0u) {
        std::memmove(oldFinish - middleCount, insertPos, middleCount * sizeof(T));
      }
      std::memmove(insertPos, sourceBegin, insertCount * sizeof(T));
      return vec.end_;
    }

    /**
     * Copies source vector data into destination while preserving legacy growth and
     * append-path behavior.
     */
    template <class T>
    [[nodiscard]] inline FastVector<T>& CopyFrom(
      FastVector<T>& dst,
      const FastVector<T>& src,
      T* inlineOrigin
    )
    {
      static_assert(
        std::is_trivially_copyable_v<T>, "Legacy fastvector ABI helpers require trivially copyable element types."
      );

      if (&dst == &src) {
        return dst;
      }

      const std::size_t currentSize = static_cast<std::size_t>(dst.end_ - dst.start_);
      const std::size_t sourceSize = static_cast<std::size_t>(src.end_ - src.start_);
      if (currentSize >= sourceSize) {
        if (sourceSize != 0u) {
          std::memmove(dst.start_, src.start_, sourceSize * sizeof(T));
        }
        dst.end_ = dst.start_ + sourceSize;
        return dst;
      }

      const std::size_t capacity = static_cast<std::size_t>(dst.capacity_ - dst.start_);
      if (sourceSize > capacity) {
        ReallocateForInsert(dst, sourceSize, dst.start_, dst.start_, dst.start_, inlineOrigin);
      }

      if (currentSize != 0u) {
        std::memmove(dst.start_, src.start_, currentSize * sizeof(T));
      }
      InsertRange(dst, dst.end_, src.start_ + currentSize, src.end_, inlineOrigin);
      return dst;
    }

    /**
     * Thin wrapper for legacy vector copy path.
     */
    template <class T>
    [[nodiscard]] inline FastVector<T>& CopyFromWrapper(
      FastVector<T>& dst,
      const FastVector<T>& src,
      T* inlineOrigin = nullptr
    )
    {
      return CopyFrom(dst, src, inlineOrigin);
    }

    /**
     * Ensures vector capacity for `minCapacity` elements via legacy reallocation path.
     */
    template <class T>
    [[nodiscard]] inline std::size_t EnsureCapacity(
      FastVector<T>& vec,
      const std::size_t minCapacity,
      T* inlineOrigin = nullptr
    )
    {
      const std::size_t currentCapacity = static_cast<std::size_t>(vec.capacity_ - vec.start_);
      if (minCapacity > currentCapacity) {
        return ReallocateForInsert(vec, minCapacity, vec.start_, vec.start_, vec.start_, inlineOrigin);
      }
      return minCapacity;
    }

    /**
     * Moves prefix data from `sourceBegin` to `destBegin` and updates finish pointer.
     */
    template <class T>
    [[nodiscard]] inline T* MovePrefixAndSetEnd(
      FastVector<T>& vec,
      T* sourceBegin,
      T* destBegin
    )
    {
      static_assert(
        std::is_trivially_copyable_v<T>, "Legacy fastvector ABI helpers require trivially copyable element types."
      );

      if (destBegin != sourceBegin) {
        const std::size_t count = static_cast<std::size_t>(vec.end_ - sourceBegin);
        T* const newFinish = destBegin + count;
        if (count != 0u) {
          std::memmove(destBegin, sourceBegin, count * sizeof(T));
        }
        vec.end_ = newFinish;
      }
      return destBegin;
    }
  } // namespace legacy
} // namespace scfa::core

namespace scfa
{
  /**
   * Binary symbols use scfa::fastvector / scfa::fastvector_n.
   */
  template <class T>
  using fastvector = core::FastVector<T>;

  template <class T, std::size_t N>
  using fastvector_n = core::FastVectorN<T, N>;

  /**
   * Initializes a `fastvector_n<T,2>` lane to inline storage without
   * mutating inline-capacity sentinel words.
   */
  template <class T>
  [[nodiscard]] inline fastvector_n<T, 2>& FastVectorN2InitInlineNoHeader(
    fastvector_n<T, 2>& storage
  ) noexcept
  {
    storage.start_ = storage.InlineStorage();
    storage.end_ = storage.InlineStorage();
    storage.capacity_ = storage.InlineStorage() + 2;
    storage.originalVec_ = storage.InlineStorage();
    return storage;
  }

  /**
   * Rebinds destination fastvector_n2 to inline storage and copies source
   * runtime content into it.
   */
  template <class T>
  [[nodiscard]] inline fastvector_n<T, 2>* FastVectorN2RebindAndCopy(
    fastvector_n<T, 2>* destination,
    const fastvector_n<T, 2>* source
  )
  {
    if (!destination || !source) {
      return destination;
    }

    (void)FastVectorN2InitInlineNoHeader(*destination);
    destination->AssignFrom(*source);
    return destination;
  }

} // namespace scfa
