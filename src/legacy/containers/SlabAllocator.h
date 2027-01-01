// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace fa
{
  /**
   * Added in our engine implementation: whether 64-bit trees take their nodes from per-tree slabs
   * (`local_slab_allocator`).
   */
  [[nodiscard]] bool TreeSlabsEnabled() noexcept;

  /**
   * Per-tree node allocator: nodes come from slabs that this allocator owns (the first holds `FirstSlab` nodes,
   * each next one twice as many, up to `SlabSize`, so a small tree does not hold room for 32 nodes), and a
   * freed node goes to this allocator's free list for the next insert into the same tree. A tree's nodes
   * therefore sit close together in memory, which saves cache misses on large trees.
   *
   * An allocator that never handed out a node owns no memory. A slab's nodes are handed out front to back and
   * are not touched before that. Array allocations (n != 1) always go to the heap.
   *
   * Copies get a fresh, empty pool, and two allocators compare equal only when they are the same object:
   * a node can only be freed by the allocator that handed it out. `rb_tree` moves and swaps the allocator
   * together with its nodes (propagate on move and swap) and never assumes copies are equal.
   */
  template <class T, std::size_t SlabSize = 32>
  class local_slab_allocator
  {
    static_assert(SlabSize > 0 && SlabSize <= 0xFFFFu);
    static constexpr std::size_t FirstSlab = SlabSize < 4u ? SlabSize : 4u;

    struct FreeNode
    {
      FreeNode* next;
    };

    /**
     * The header; `capacity` nodes follow it.
     */
    struct alignas(
      alignof(T) > alignof(void*) ? alignof(T) : alignof(void*)
    ) Slab
    {
      Slab* next;
      std::size_t capacity;
    };

  public:
    using value_type = T;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using pointer = T*;
    using const_pointer = const T*;
    using reference = T&;
    using const_reference = const T&;

    using propagate_on_container_copy_assignment = std::false_type;
    using propagate_on_container_move_assignment = std::true_type;
    using propagate_on_container_swap = std::true_type;
    using is_always_equal = std::false_type;

    template <class U>
    struct rebind
    {
      using other = local_slab_allocator<U, SlabSize>;
    };

    local_slab_allocator() noexcept
      : slabsOn_(TreeSlabsEnabled())
    {}

    local_slab_allocator(
      const local_slab_allocator&
    ) noexcept
      : local_slab_allocator()
    {}

    template <class U>
    local_slab_allocator(
      const local_slab_allocator<U, SlabSize>&
    ) noexcept
      : local_slab_allocator()
    {}

    local_slab_allocator(
      local_slab_allocator&& other
    ) noexcept
    {
      take(other);
    }

    local_slab_allocator& operator=(
      const local_slab_allocator&
    ) noexcept
    {
      return *this;
    }

    local_slab_allocator& operator=(
      local_slab_allocator&& other
    ) noexcept
    {
      if (this != &other) {
        purge();
        take(other);
      }
      return *this;
    }

    ~local_slab_allocator()
    {
      purge();
    }

    [[nodiscard]] pointer allocate(
      const size_type n
    )
    {
      if (n != 1 || !slabsOn_) {
        return static_cast<pointer>(raw_new(n * sizeof(T)));
      }
      // A freed node first, then the next unused node of the newest slab, then a new slab.
      if (freeList_ != nullptr) {
        FreeNode* const node = freeList_;
        freeList_ = node->next;
        ++live_;
        return reinterpret_cast<pointer>(node);
      }
      if (freshLeft_ == 0) {
        const std::size_t capacity =
          slabs_ == nullptr ? FirstSlab : (slabs_->capacity * 2u < SlabSize ? slabs_->capacity * 2u : SlabSize);
        auto* const slab = static_cast<Slab*>(raw_new(sizeof(Slab) + capacity * sizeof(T)));
        slab->next = slabs_;
        slab->capacity = capacity;
        slabs_ = slab;
        fresh_ = reinterpret_cast<T*>(slab + 1);
        freshLeft_ = static_cast<std::uint16_t>(capacity);
      }
      --freshLeft_;
      ++live_;
      return fresh_++;
    }

    void deallocate(
      const pointer p,
      const size_type n
    ) noexcept
    {
      if (p == nullptr) {
        return;
      }
      if (n != 1 || !slabsOn_) {
        raw_delete(p);
        return;
      }
      --live_;
      static_assert(sizeof(T) >= sizeof(FreeNode), "a free node is stored in the node's own memory");
      freeList_ = ::new (static_cast<void*>(p)) FreeNode{freeList_};
    }

    /**
     * Slabs this allocator holds (walks the list; for tests).
     */
    [[nodiscard]] std::size_t total_slabs() const noexcept
    {
      std::size_t count = 0;
      for (const Slab* slab = slabs_; slab != nullptr; slab = slab->next) {
        ++count;
      }
      return count;
    }

    /**
     * Single objects handed out and not yet freed.
     */
    [[nodiscard]] std::size_t active_allocations() const noexcept
    {
      return live_;
    }

    [[nodiscard]] bool slabs_on() const noexcept
    {
      return slabsOn_;
    }

    void purge() noexcept
    {
      while (slabs_ != nullptr) {
        Slab* const next = slabs_->next;
        raw_delete(slabs_);
        slabs_ = next;
      }
      freeList_ = nullptr;
      fresh_ = nullptr;
      freshLeft_ = 0;
      live_ = 0;
    }

    friend void swap(
      local_slab_allocator& lhs,
      local_slab_allocator& rhs
    ) noexcept
    {
      local_slab_allocator tmp(std::move(lhs));
      lhs = std::move(rhs);
      rhs = std::move(tmp);
    }

    template <class U, std::size_t S>
    friend bool operator==(
      const local_slab_allocator& lhs,
      const local_slab_allocator<U, S>& rhs
    ) noexcept
    {
      return static_cast<const void*>(&lhs) == static_cast<const void*>(&rhs);
    }

    template <class U, std::size_t S>
    friend bool operator!=(
      const local_slab_allocator& lhs,
      const local_slab_allocator<U, S>& rhs
    ) noexcept
    {
      return !(lhs == rhs);
    }

  private:
    /**
     * Heap memory aligned for a slab, which is aligned for `T`.
     */
    [[nodiscard]] static void* raw_new(
      const std::size_t bytes
    )
    {
      if constexpr (alignof(Slab) > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
        return ::operator new(bytes, std::align_val_t{alignof(Slab)});
      } else {
        return ::operator new(bytes);
      }
    }

    static void raw_delete(
      void* const p
    ) noexcept
    {
      if constexpr (alignof(Slab) > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
        ::operator delete(p, std::align_val_t{alignof(Slab)});
      } else {
        ::operator delete(p);
      }
    }

    void take(
      local_slab_allocator& other
    ) noexcept
    {
      slabs_ = std::exchange(other.slabs_, nullptr);
      freeList_ = std::exchange(other.freeList_, nullptr);
      fresh_ = std::exchange(other.fresh_, nullptr);
      live_ = std::exchange(other.live_, 0u);
      slabsOn_ = other.slabsOn_;
      freshLeft_ = std::exchange(other.freshLeft_, std::uint16_t{0});
    }

    Slab* slabs_ = nullptr;
    FreeNode* freeList_ = nullptr;
    /**
     * The next node of the newest slab that was never handed out, and how many of them are left.
     */
    T* fresh_ = nullptr;
    std::uint32_t live_ = 0;
    bool slabsOn_ = true;
    std::uint16_t freshLeft_ = 0;
  };

  // GUARDED(sim-parity): equal results, shown by FaMap.RandomOpsMatchStdMap.
#if SCFA_ARCH_64BIT
  /**
   * 64-bit trees use per-tree slabs (switch: `TreeSlabsEnabled`).
   */
  template <class T>
  using default_rb_allocator = local_slab_allocator<T, 32>;
#else
  template <class T>
  using default_rb_allocator = std::allocator<T>;
#endif

} // namespace fa
