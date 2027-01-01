// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <cassert>
#include <utility>

namespace fa
{
  /**
   * MSVC8-compatible deque: the map of block pointers, the map size (number of map slots), the begin
   * offset (in elements, modulo capacity) and the current size in elements.
   *
   * Nodes are fixed-size blocks; the map is a circular array of pointers to nodes.
   * Iterators are synthesized from (_Myoff, _Mysize).
   */
  template <class T, class Alloc = std::allocator<T>>
  class deque
  {
  public:
    using value_type = T;
    using allocator_type = Alloc;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = T&;
    using const_reference = const T&;

    /**
     * Elements-per-node follows the classic Dinkumware/MSVC8 `_DEQUESIZ`
     * stepped policy
     * sizeof(T)==0x30, block index is the raw node index with no intra-node
     * math at all, i.e. block size 1). This is NOT a flat "512-byte chunk"
     * division -- that formula gives block size 128 for a 4-byte element and 10
     * for a 0x30-byte element.
     */
    static constexpr size_type kBlockSize = sizeof(T) <= 1 ? 16
      : sizeof(T) <= 2                                     ? 8
      : sizeof(T) <= 4                                     ? 4
      : sizeof(T) <= 8                                     ? 2
                                                           : 1;

    /**
     * Growth-map fallback slot count used by `grow_map()` when doubling
     * from an empty or near-empty map (`max(mapsize / 2, kMinGrowSlots)`).
     * Not a pre-allocation size -- the default-constructed deque holds
     * no map at all (see the ctor below).
     */
    static constexpr size_type kMinGrowSlots = 8;

    /**
     * Map-slot ceiling before `grow_map()` throws `length_error`. Dinkumware
     * derives this from the allocator's `max_size()` in elements
     * (`SIZE_MAX / sizeof(T)`) further divided down to whole nodes.
     */
    static constexpr size_type kMaxSlots = (static_cast<size_type>(-1) / sizeof(T)) / kBlockSize;

    /**
     * Random-access iterator synthesized from container + logical offset.
     */
    struct iterator
    {
      deque* cont{};
      size_type off{}; // offset from begin(), in elements

      iterator() = default;
      iterator(
        deque* c,
        size_type o
      )
        : cont(c)
        , off(o)
      {}

      reference operator*() const
      {
        return *cont->ptr_at(off);
      }
      T* operator->() const
      {
        return cont->ptr_at(off);
      }

      iterator& operator++()
      {
        ++off;
        return *this;
      }
      iterator operator++(
        int
      )
      {
        iterator t = *this;
        ++(*this);
        return t;
      }
      iterator& operator--()
      {
        --off;
        return *this;
      }
      iterator operator--(
        int
      )
      {
        iterator t = *this;
        --(*this);
        return t;
      }

      iterator& operator+=(
        difference_type n
      )
      {
        off = static_cast<size_type>(off + n);
        return *this;
      }
      iterator& operator-=(
        difference_type n
      )
      {
        off = static_cast<size_type>(off - n);
        return *this;
      }

      friend iterator operator+(
        iterator it,
        difference_type n
      )
      {
        it += n;
        return it;
      }
      friend iterator operator+(
        difference_type n,
        iterator it
      )
      {
        it += n;
        return it;
      }
      friend iterator operator-(
        iterator it,
        difference_type n
      )
      {
        it -= n;
        return it;
      }
      friend difference_type operator-(
        const iterator& a,
        const iterator& b
      )
      {
        assert(a.cont == b.cont);
        return static_cast<difference_type>(a.off) - static_cast<difference_type>(b.off);
      }

      friend bool operator==(
        const iterator& a,
        const iterator& b
      )
      {
        return a.cont == b.cont && a.off == b.off;
      }
      friend bool operator!=(
        const iterator& a,
        const iterator& b
      )
      {
        return !(a == b);
      }
      friend bool operator<(
        const iterator& a,
        const iterator& b
      )
      {
        assert(a.cont == b.cont);
        return a.off < b.off;
      }
      friend bool operator<=(
        const iterator& a,
        const iterator& b
      )
      {
        assert(a.cont == b.cont);
        return a.off <= b.off;
      }
      friend bool operator>(
        const iterator& a,
        const iterator& b
      )
      {
        assert(a.cont == b.cont);
        return a.off > b.off;
      }
      friend bool operator>=(
        const iterator& a,
        const iterator& b
      )
      {
        assert(a.cont == b.cont);
        return a.off >= b.off;
      }
    };

    /**
     * Confirms the real default-construction state for a deque member: the ctor writes
     * `_Map = 0; _Mapsize = 0; _Myoff = 0; _Mysize = 0;` directly with no call into any node/map-allocating helper.
     */
    deque()
      : _Map(nullptr)
      , _Mapsize(0)
      , _Myoff(0)
      , _Mysize(0)
    {}

    ~deque()
    {
      clear();
    }

    deque(const deque&) = delete;
    deque& operator=(const deque&) = delete;

    // ---- Capacity / state ----
    size_type size() const noexcept
    {
      return _Mysize;
    }
    bool empty() const noexcept
    {
      return _Mysize == 0;
    }
    size_type capacity() const noexcept
    {
      return _Mapsize * kBlockSize;
    }

    // ---- Element access ----
    reference operator[](
      size_type n
    )
    {
      return *ptr_at(n);
    }
    const_reference operator[](
      size_type n
    ) const
    {
      return *ptr_at(n);
    }

    reference front()
    {
      assert(!empty());
      return *ptr_at(0);
    }
    const_reference front() const
    {
      assert(!empty());
      return *ptr_at(0);
    }

    reference back()
    {
      assert(!empty());
      return *ptr_at(_Mysize - 1);
    }
    const_reference back() const
    {
      assert(!empty());
      return *ptr_at(_Mysize - 1);
    }

    // ---- Iterators ----
    iterator begin()
    {
      return iterator{this, 0};
    }
    iterator end()
    {
      return iterator{this, _Mysize};
    }

    // ---- Modifiers (minimal set) ----
    void clear()
    {
      // VC8's `clear` is `_Tidy`: `pop_back` until empty (last element first),
      // then every node from the top of the map down, then the map itself.
      while (_Mysize != 0) {
        ptr_at(_Mysize - 1)->~T();
        if (--_Mysize == 0)
          _Myoff = 0;
      }
      release_all();
    }

    /**
     * Grows the map when the write slot wraps onto a full one (`_Growmap`), allocates the slot's block when there is
     * none yet, then builds the value in it.
     */
    void push_back(
      const T& v
    )
    {
      // VC8:
      // `if ((_Myoff + _Mysize) % _DEQUESIZ == 0 && _Mapsize <= (_Mysize + _DEQUESIZ) / _DEQUESIZ) _Growmap(1);`.
      if ((_Myoff + _Mysize) % kBlockSize == 0 && _Mapsize <= (_Mysize + kBlockSize) / kBlockSize)
        grow_map();
      ensure_node_for_write(_Mysize); // element at logical index = size()
      T* p = ptr_at(_Mysize);
      ::new (static_cast<void*>(p)) T(v);
      ++_Mysize;
    }

    /**
     * Exception safety: compute the would-be front slot without mutating `_Myoff`/`_Mysize` until construction has
     * actually succeeded.
     */
    void push_front(
      const T& v
    )
    {
      if (_Myoff % kBlockSize == 0 && _Mapsize <= (_Mysize + kBlockSize) / kBlockSize)
        grow_map();
      const size_type newOff = (_Myoff == 0) ? capacity() - 1 : _Myoff - 1;
      const size_type nodeIdx = node_index_from_global(newOff, _Mapsize);
      if (_Map[nodeIdx] == nullptr)
        _Map[nodeIdx] = allocate_node();
      T* const p = _Map[nodeIdx] + in_node_index_from_global(newOff);
      ::new (static_cast<void*>(p)) T(v);
      _Myoff = newOff;
      ++_Mysize;
    }

    /**
     * Destroys the back element and decrements size, additionally resetting the
     * begin offset back to 0 when the deque becomes empty.
     */
    void pop_back()
    {
      assert(!empty());
      T* p = ptr_at(_Mysize - 1);
      p->~T();
      --_Mysize;
      if (_Mysize == 0)
        _Myoff = 0;
    }

    /**
     * Destroys the front element, advances the begin offset (wrapping at `capacity()`), decrements size, and resets the
     * begin offset back to 0 when the deque becomes empty.
     */
    void pop_front()
    {
      assert(!empty());
      T* p = ptr_at(0);
      p->~T();
      ++_Myoff;
      if (_Myoff >= capacity())
        _Myoff = 0;
      --_Mysize;
      if (_Mysize == 0)
        _Myoff = 0;
    }

    /**
     * Swaps the map/mapsize/offset/size storage lanes with another deque of the same type.
     */
    void swap(
      deque& other
    ) noexcept
    {
      std::swap(_Map, other._Map);
      std::swap(_Mapsize, other._Mapsize);
      std::swap(_Myoff, other._Myoff);
      std::swap(_Mysize, other._Mysize);
    }

    /**
     * Destroys every element, then frees the blocks and the map.
     */
    void clear_and_release()
    {
      clear();
      release_all();
    }

  private:
    // ---- Members ----
    T** _Map;
    size_type _Mapsize;
    size_type _Myoff;
    size_type _Mysize;

    // ---- Helpers ----
    static size_type node_index_from_global(
      size_type global,
      size_type mapsize
    ) noexcept
    {
      const size_type node = (global / kBlockSize) % mapsize;
      return node;
    }

    static size_type in_node_index_from_global(
      size_type global
    ) noexcept
    {
      return global % kBlockSize;
    }

    /**
     * Returns a pointer to element for logical index n (0.._Mysize), assumes node exists for read.
     */
    T* ptr_at(
      size_type logical_index
    ) const
    {
      const size_type global = _Myoff + logical_index;
      const size_type node_idx = node_index_from_global(global, _Mapsize);
      const size_type within = in_node_index_from_global(global);
      T* base = _Map[node_idx];
      assert(base != nullptr && "node must exist for ptr_at()");
      return base + within;
    }

    /**
     * Ensures node for write at logical index exists (allocates node storage if needed).
     */
    void ensure_node_for_write(
      size_type logical_index
    )
    {
      const size_type global = _Myoff + logical_index;
      const size_type node_idx = node_index_from_global(global, _Mapsize);
      if (_Map[node_idx] == nullptr)
        _Map[node_idx] = allocate_node();
    }

    T* allocate_node()
    {
      // Raw uninitialized storage for kBlockSize elements
      return static_cast<T*>(::operator new(sizeof(T) * kBlockSize));
    }

    void deallocate_node(
      T* p
    )
    {
      ::operator delete(static_cast<void*>(p));
    }

    void release_all()
    {
      if (_Map) {
        for (size_type i = _Mapsize; i != 0; --i) {
          if (_Map[i - 1]) {
            deallocate_node(_Map[i - 1]);
            _Map[i - 1] = nullptr;
          }
        }
        ::operator delete(static_cast<void*>(_Map));
        _Map = nullptr;
        _Mapsize = 0;
      }
      _Myoff = _Mysize = 0;
    }

    /**
     * Classic Dinkumware `_Growmap`: grows the node map by `max(mapsize / 2, kMinGrowSlots)` slots (falling back to 1
     * slot when that would overflow the `kMaxSlots`-slot ceiling, which itself throws `length_error` once actually.
     */
    void grow_map()
    {
      if (_Mapsize == kMaxSlots)
        throw std::length_error("deque<T> over max");

      size_type growth = 1;
      const size_type half = _Mapsize >> 1;
      if (half >= kMinGrowSlots)
        growth = half;
      else
        growth = kMinGrowSlots;
      if (_Mapsize > kMaxSlots - growth)
        growth = 1;

      const size_type oldMapSize = _Mapsize;
      const size_type beginNode = _Myoff / kBlockSize;
      T** const oldMap = _Map;

      const size_type newMapSize = oldMapSize + growth;
      T** const newMap = static_cast<T**>(::operator new(sizeof(T*) * newMapSize));
      std::memset(newMap, 0, sizeof(T*) * newMapSize);

      if (oldMap != nullptr && oldMapSize != 0) {
        const size_type tailCount = beginNode < oldMapSize ? oldMapSize - beginNode : 0;
        if (tailCount != 0)
          std::memmove(newMap + beginNode, oldMap + beginNode, tailCount * sizeof(T*));

        if (beginNode > growth) {
          const size_type prefixCount = growth;
          if (prefixCount != 0)
            std::memmove(newMap + oldMapSize, oldMap, prefixCount * sizeof(T*));

          const size_type middleCount = beginNode - growth;
          if (middleCount != 0)
            std::memmove(newMap, oldMap + growth, middleCount * sizeof(T*));
        } else {
          const size_type copiedCount = beginNode;
          if (copiedCount != 0)
            std::memmove(newMap + oldMapSize, oldMap, copiedCount * sizeof(T*));

          if (growth > copiedCount)
            std::memset(newMap + oldMapSize + copiedCount, 0, (growth - copiedCount) * sizeof(T*));
        }
      }

      if (oldMap != nullptr)
        ::operator delete(static_cast<void*>(oldMap));
      _Map = newMap;
      _Mapsize = newMapSize;
    }
  };
} // namespace fa
