// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"
#include "scfa/core/memory/MemoryRefusal.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <vector>

/**
 * Where a Lua state's memory lives on 64-bit builds.
 *
 * `LuaPlus::ValuePointer` keeps it 8 bytes on x64: every Lua object comes from this one range below 4
 * GB, so its pointer fits 32 bits and reads back with a zero extend. `nblocks` keeps counting x86
 * sizes (LuaMemAccounting.h), so the layout doesn't change how often Lua collects.
 */
#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
namespace lua
{
  /**
   * A Lua object's pointer as the 32 bits a value holds, and back; null is 0 both ways.
   *
   * Windows and Linux reserve the range below 4 GB, so the bits are the address. macOS never maps
   * the low 4 GB (the __PAGEZERO segment), so its range lies anywhere and the bits are the offset
   * into it plus 16 MB - the address the other builds' range normally starts at - so a pointer's
   * bits, and with them the hash a pointer key takes in a table, are the same as theirs.
   */
#if SCFA_PLATFORM_MACOS // __PAGEZERO covers the low 4 GB
  /**
   * The range's base less 16 MB, set once before any Lua object exists (ArenaReserve).
   */
  inline std::uintptr_t gArenaBias = 0;
#else
  inline constexpr std::uintptr_t gArenaBias = 0;
#endif

  /**
   * GUARDED(sim-parity): an object of a script has the same 32 bits on each system.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/order/containers-and-sorting.md#pointers-as-keys-of-a-script
   * - **Differs:** macOS maps nothing below 4 GB, so an address there is another number, and a table with objects as
   *   keys would have another order.
   * - **Right:** the bits of the other systems.
   * - **Use:** lua::PointerBits, lua::PointerFromBits
   * - **Never:** a cast of the pointer.
   * - **Test:** LuaGc.APointerIsTheSame32BitsBothWays
   */
  [[nodiscard]] inline std::uint32_t PointerBits(
    const void* const pointer
  ) noexcept
  {
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return static_cast<std::uint32_t>(address != 0 ? address - gArenaBias : 0);
  }

  [[nodiscard]] inline void* PointerFromBits(
    const std::uint32_t bits
  ) noexcept
  {
    return reinterpret_cast<void*>(bits != 0 ? gArenaBias + bits : 0);
  }

  /**
   * Reserves the range, once. Allocating does it too; SCFA_HIGHMEM has to do it before it takes the rest.
   */
  void ArenaReserve() noexcept;

  /**
   * A block of at least `bytes`, 8-byte aligned, from the range. Null when the range is full.
   */
  [[nodiscard]] void* ArenaAllocate(std::size_t bytes) noexcept;

  /**
   * The block resized, keeping its bytes; `block` may be null. Null when the range is full.
   */
  [[nodiscard]] void* ArenaReallocate(void* block, std::size_t oldBytes, std::size_t bytes) noexcept;

  /**
   * Frees a block of the range; `block` may be null.
   */
  void ArenaFree(void* block) noexcept;

  /**
   * Called whenever the range takes more memory, with all it has then: on the allocating thread, under a lock of the
   * range, so it can't allocate from it.
   */
  extern std::atomic<void (*)(std::size_t committedBytes) noexcept> gArenaGrown;

  /**
   * Added in our engine implementation: how close the range is to its end, for the interface's collector. 0 until three
   * quarters of it are taken, then one more with each further thirty-second (64 MB of 2 GB); it never goes down.
   */
  extern std::atomic<std::uint32_t> gArenaPressure;
  /**
   * The requests refused because the range was full.
   */
  extern std::atomic<std::uint32_t> gArenaRefusals;
  /**
   * `gArenaPressure` once all of the range was taken: from then on only freed blocks are handed out.
   */
  inline constexpr std::uint32_t kArenaAllTaken = 8;

  [[nodiscard]] constexpr std::uint32_t ArenaPressureAt(
    const std::size_t committedBytes,
    const std::size_t reservedBytes
  ) noexcept
  {
    const std::size_t parts = reservedBytes != 0u ? committedBytes / (reservedBytes / 32u) : 0u;
    return parts > 24u ? static_cast<std::uint32_t>(parts - 24u) : 0u;
  }

  /**
   * Memory for the lists one thread fills. It stays the lists' until ArenaFreeGathered returns.
   */
  struct ArenaFreeMemory
  {
    static constexpr std::size_t kLeast = 256; // what `more` has to bring at least, aligned to 8

    std::byte* next = nullptr;
    std::byte* end = nullptr;
    bool (*more)(ArenaFreeMemory& memory) noexcept = nullptr; // sets `next` and `end`; false: there is none
  };

  /**
   * Blocks one thread gathers for ArenaFreeGathered, while other threads fill lists of their own.
   */
  class ArenaFreeList
  {
  public:
    /**
     * Takes a block nobody reads any more: its first bytes are overwritten at once. `block` may be null. Without memory
     * for its address it stays taken.
     */
    void Add(void* block, ArenaFreeMemory& memory) noexcept;

  private:
    friend void ArenaFreeGathered(ArenaFreeList* lists, std::size_t count) noexcept;

    struct Chunk
    {
      Chunk* next;
      std::array<std::uint32_t, 62> blocks;
    };
    static_assert(sizeof(Chunk) == ArenaFreeMemory::kLeast);

    /**
     * Offsets in the range, in the order they came.
     */
    struct Blocks
    {
      Chunk* first = nullptr;
      Chunk* last = nullptr;
      std::uint32_t count = 0;
      std::uint32_t newest = 0;
    };

    std::array<Blocks, 67> mSmall;
    Blocks mLarge;
  };

  /**
   * Frees what the lists hold and empties them. The free lists end up as after an ArenaFree of each block by the
   * calling thread, list after list, so the next allocations get the same addresses.
   */
  void ArenaFreeGathered(ArenaFreeList* lists, std::size_t count) noexcept;

  /**
   * A light userdata's pointer as a 32-bit value: a cell in the range holding the pointer. Light userdata can name
   * anything, an image's address or a module handle, so it does not fit 32 bits.
   */
  [[nodiscard]] void* const* ArenaLightCell(void* pointer) noexcept;

  /**
   * What the range holds, for memory diagnostics.
   */
  struct ArenaUsage
  {
    /**
     * The address range reserved at start (2 GB, less in a crowded process).
     */
    std::size_t reservedBytes = 0;
    std::size_t committedBytes = 0;
    /**
     * Spans handed out so far, the range's high-water mark.
     */
    std::size_t spanBytes = 0;
    /**
     * Spans carved into small blocks (never given back).
     */
    std::size_t smallSpanBytes = 0;
    /**
     * Small blocks free on the shared lists (not the per-thread ones).
     */
    std::size_t smallFreeBytes = 0;
    /**
     * Freed large blocks' spans, waiting for a large request.
     */
    std::size_t freeRunBytes = 0;
    std::size_t freeRuns = 0;
    std::size_t lightCells = 0;
    /**
     * Per size class: its block size, spans carved for it, and its blocks free on the shared lists.
     */
    static constexpr std::size_t kClasses = 67;
    std::uint32_t classBytes[kClasses]{};
    std::uint32_t classSpans[kClasses]{};
    std::uint32_t classFreeBlocks[kClasses]{};
  };
  [[nodiscard]] ArenaUsage ArenaReadUsage() noexcept;

  /**
   * The range's first address and the bytes of it handed out so far (its high-water mark): every Lua object lies in
   * [base, base + bytes). The bytes only grow.
   */
  void ArenaUsedRange(std::uintptr_t& base, std::size_t& bytes) noexcept;
} // namespace lua
#endif

namespace lua
{
  /**
   * Additions made in our engine implementation, inert on 32-bit builds (no range there):
   * - `gArenaPrefetch` (lua_ArenaPrefetch): taking a small block asks for the next free block of its
   *   size, so the next allocation finds its list link in cache. The same blocks in the same order.
   * - `gArenaHugePages` (lua_ArenaHugePages, Linux): the range is committed in 2 MB steps for
   *   transparent huge pages (LargePageAdvice.h): table and string reads miss the TLB less. Addresses are unchanged.
   *   The environment variable SCFA_LUA_HUGEPAGES=0 turns it off before the first commit.
   */
  extern bool gArenaPrefetch;
  extern bool gArenaHugePages;

  /**
   * Zeroed host memory for the collector's large side tables (mark and leaf bitmaps, list buffers), which it reads at
   * random.
   */
  [[nodiscard]] void* LargeBufferAllocate(std::size_t bytes) noexcept;
  void LargeBufferFree(void* block, std::size_t bytes) noexcept;

  /**
   * A std::vector allocator over LargeBufferAllocate.
   */
  template <class T>
  struct LargeBufferAllocator
  {
    using value_type = T;
    LargeBufferAllocator() noexcept = default;
    template <class U>
    LargeBufferAllocator(
      const LargeBufferAllocator<U>&
    ) noexcept
    {}
    [[nodiscard]] T* allocate(
      const std::size_t count
    )
    {
      void* const block = LargeBufferAllocate(count * sizeof(T));
      if (block == nullptr) {
        scfa::MemoryRefused::Throw(count * sizeof(T));
      }
      return static_cast<T*>(block);
    }
    void deallocate(
      T* const block,
      const std::size_t count
    ) noexcept
    {
      LargeBufferFree(block, count * sizeof(T));
    }
    template <class U>
    [[nodiscard]] bool operator==(
      const LargeBufferAllocator<U>&
    ) const noexcept
    {
      return true;
    }
  };
} // namespace lua
