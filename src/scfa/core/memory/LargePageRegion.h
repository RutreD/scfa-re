// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the engine's blocks of more than 4 KB (units, map grids, tables, the chunks of
// the object pools) from one reserved address range that can have 2 MB pages. The C library puts them in many areas
// that grow by small steps, and there the system gives 4 KB pages: the processor then spends several percent of a
// large battle's step on finding the address of a page. Linux only, and only where the system gives 2 MB pages without
// a wait (LargePageAdvice.h); on Android and elsewhere the caller's own heap serves every request.

#include "platform/PlatformDefines.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace scfa
{
  /**
   * A heap over one reserved range. Blocks are whole units of 512 bytes; a freed block joins its free neighbours, and
   * free memory beyond kKeptFreeBytes goes back to the system. Any thread may call it.
   */
  class LargePageRegion
  {
  public:
    // GUARDED(sim-parity): equal results, shown by LargePageRegion.BlocksKeepTheirContents.
#if SCFA_PLATFORM_LINUX && !SCFA_PLATFORM_ANDROID && SCFA_ARCH_64BIT // transparent huge pages, untested on phones
    static constexpr bool kSupported = true;
#else
    static constexpr bool kSupported = false;
#endif
    static constexpr std::size_t kReserveBytes =
      static_cast<std::size_t>(sizeof(void*) < 8u ? 512ull << 20 : 16ull << 30);
    static constexpr std::size_t kPageBytes = 2u * 1024u * 1024u;
    static constexpr std::size_t kUnitBytes = 512u;
    static constexpr std::size_t kBlockAlignment = 64u;
    static constexpr std::size_t kKeptFreeBytes = 64u * 1024u * 1024u;
    static constexpr std::uint32_t kMaxRuns = 1u << 17;

    /**
     * @brief Whether the system gives 2 MB pages, and never makes the first write to one wait. Takes no memory itself.
     */
    [[nodiscard]] static bool SystemHasPages() noexcept;

    constexpr LargePageRegion() noexcept = default;
    LargePageRegion(const LargePageRegion&) = delete;
    LargePageRegion& operator=(const LargePageRegion&) = delete;

    /**
     * @return A block that starts on a cache line, or null when the range has no room or the system gives none.
     */
    [[nodiscard]] void* Allocate(std::size_t bytes) noexcept;
    void Free(void* block) noexcept;
    /**
     * @return The bytes that may be used, at least those asked for.
     */
    [[nodiscard]] std::size_t SizeOf(const void* block) const noexcept;

    [[nodiscard]] bool Owns(
      const void* const block
    ) const noexcept
    {
      const std::uintptr_t base = mBase.load(std::memory_order_relaxed);
      return kSupported && base != 0u && reinterpret_cast<std::uintptr_t>(block) - base < kReserveBytes;
    }

    /**
     * For tests: whether the runs cover the used part of the range without a gap and the lists hold the free ones.
     */
    [[nodiscard]] bool Consistent() noexcept;
    [[nodiscard]] std::size_t UsedRangeBytes() noexcept;
    [[nodiscard]] std::size_t KeptFreeBytes() noexcept;

  private:
    /**
     * Neighbouring units that are one block, or free. 0 stands for "none" in every link.
     */
    struct Run
    {
      std::uint32_t start;
      std::uint32_t units;
      std::uint32_t before; // in the range
      std::uint32_t after;
      std::uint32_t previous;  // in the list of its size
      std::uint32_t next;      // there, or among the unused records
      std::uint32_t heldUnits; // of a free run: units that may still have memory
      bool free;
    };

    /**
     * Lists by size: one a unit below 8 units, then eight for each doubling.
     */
    static constexpr std::uint32_t kLists = 8u * 24u;
    [[nodiscard]] static std::uint32_t ListOf(std::uint32_t units) noexcept;

    [[nodiscard]] bool Open() noexcept;
    [[nodiscard]] std::uint32_t FindFree(std::uint32_t units) const noexcept;
    [[nodiscard]] std::uint32_t Grow(std::uint32_t units) noexcept;
    [[nodiscard]] std::uint32_t NewRecord() noexcept;
    void DropRecord(std::uint32_t run) noexcept;
    void Link(std::uint32_t run) noexcept;
    void Unlink(std::uint32_t run) noexcept;
    void JoinAfter(std::uint32_t run) noexcept;
    void GiveBack() noexcept;

    std::atomic<std::uintptr_t> mBase{0u};
    Run* mRuns = nullptr;
    std::mutex mLock;
    [[maybe_unused]] bool mTried = false; // only Linux opens the range
    std::uint32_t mRecords = 1u;          // records used so far, with the unused 0
    std::uint32_t mUnusedRecord = 0u;
    std::uint32_t mLast = 0u; // the run at the end of the used part
    std::uint32_t mUsedUnits = 0u;
    [[maybe_unused]] std::uint32_t mOpenUnits = 0u; // units that may be read and written
    std::uint32_t mHeldUnits = 0u;                  // the sum over the free runs
    std::uint32_t mGiveBackAt = kKeptFreeBytes / kUnitBytes;
    std::uint32_t mTurn = 0u; // spreads the blocks' first lines
    std::uint64_t mFilled[kLists / 64u]{};
    std::uint32_t mLists[kLists]{};
  };
} // namespace scfa
