// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "LargePageRegion.h"

#include "LargePageAdvice.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <iterator>
#include <new>

namespace scfa
{
  namespace
  {
    constexpr std::size_t kLineBytes = LargePageRegion::kBlockAlignment;
    constexpr std::uint32_t kPageUnits = LargePageRegion::kPageBytes / LargePageRegion::kUnitBytes;
    constexpr std::uint32_t kReserveUnits = LargePageRegion::kReserveBytes / LargePageRegion::kUnitBytes;
    [[maybe_unused]] constexpr std::uint32_t kOpenStepUnits = 8u * kPageUnits;

    /**
     * Lies right before a block: the record of its run.
     */
    struct alignas(
      16
    ) BlockHeader
    {
      std::uint32_t run;
    };

    [[nodiscard]] std::uint32_t RunOf(
      const void* const block
    ) noexcept
    {
      return (static_cast<const BlockHeader*>(block) - 1)->run;
    }

#if SCFA_PLATFORM_LINUX // the pages above
    [[nodiscard]] std::uintptr_t ReserveRange(
      const std::size_t bytes,
      const int access
    ) noexcept
    {
      void* const range = ::mmap(nullptr, bytes, access, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
      return range != MAP_FAILED ? reinterpret_cast<std::uintptr_t>(range) : 0u;
    }
#endif
  } // namespace

  bool LargePageRegion::SystemHasPages() noexcept
  {
#if SCFA_PLATFORM_LINUX && SCFA_ARCH_64BIT // the kernel's own description of its large pages
    const LargePageRule rule = SystemLargePages();
    return rule.given && !rule.waits;
#else
    return false;
#endif
  }

  std::uint32_t LargePageRegion::ListOf(
    const std::uint32_t units
  ) noexcept
  {
    if (units < 8u) {
      return units;
    }
    const std::uint32_t doubling = static_cast<std::uint32_t>(std::bit_width(units)) - 1u; // 3 or more
    return (doubling - 2u) * 8u + ((units >> (doubling - 3u)) & 7u);
  }

  bool LargePageRegion::Open() noexcept
  {
    // GUARDED(sim-parity): equal results, shown by LargePageRegion.BlocksKeepTheirContents.
#if SCFA_PLATFORM_LINUX // the pages above
    if (!mTried) {
      mTried = true;
      const std::uintptr_t records = ReserveRange(kMaxRuns * sizeof(Run), PROT_READ | PROT_WRITE);
      const std::uintptr_t range = records != 0u ? ReserveRange(kReserveBytes + kPageBytes, PROT_NONE) : 0u;
      if (range != 0u) {
        mRuns = reinterpret_cast<Run*>(records);
        mBase.store((range + kPageBytes - 1u) / kPageBytes * kPageBytes, std::memory_order_relaxed);
      }
    }
#endif
    return mRuns != nullptr;
  }

  void* LargePageRegion::Allocate(
    const std::size_t bytes
  ) noexcept
  {
    if (bytes > kReserveBytes / 2u) {
      return nullptr;
    }
    const std::uint32_t units = static_cast<std::uint32_t>((bytes + kLineBytes + kUnitBytes - 1u) / kUnitBytes);
    std::unique_lock lock(mLock);
    if (!Open()) {
      return nullptr;
    }
    std::uint32_t run = FindFree(units);
    if (run != 0u) {
      Unlink(run);
    } else {
      run = Grow(units);
      if (run == 0u) {
        return nullptr;
      }
    }

    Run& taken = mRuns[run];
    std::uint32_t held = taken.heldUnits;
    taken.heldUnits = 0u;
    taken.free = false;
    if (taken.units > units) {
      const std::uint32_t rest = NewRecord();
      if (rest != 0u) { // else the block keeps the whole run
        held -= std::min(held, units);
        mRuns[rest] = {taken.start + units, taken.units - units, run, taken.after, 0u, 0u, held, true};
        taken.units = units;
        (taken.after != 0u ? mRuns[taken.after].before : mLast) = rest;
        taken.after = rest;
        Link(rest);
      }
    }

    // Blocks of one size begin on different lines, so that equal places of several grids don't share a cache set. The
    // units shift eight neighbours by 512 bytes each already, the line the next eight.
    const std::size_t spareLines = (taken.units * kUnitBytes - kLineBytes - bytes) / kLineBytes;
    const std::size_t line = mTurn++ / 8u % (spareLines + 1u);
    const std::uintptr_t block =
      mBase.load(std::memory_order_relaxed) + taken.start * kUnitBytes + (line + 1u) * kLineBytes;
    lock.unlock(); // the first write to a new page waits until the system has cleared 2 MB
    ::new (reinterpret_cast<void*>(block - sizeof(BlockHeader))) BlockHeader{run};
    return reinterpret_cast<void*>(block);
  }

  void LargePageRegion::Free(
    void* const block
  ) noexcept
  {
    std::uint32_t run = RunOf(block);
    const std::scoped_lock lock(mLock);
    if (run == 0u || mRuns[run].free) {
      std::abort(); // freed twice: what follows would hand out one block to two owners
    }
    mRuns[run].free = true;
    mRuns[run].heldUnits = mRuns[run].units;
    const std::uint32_t after = mRuns[run].after;
    if (after != 0u && mRuns[after].free) {
      Unlink(after);
      JoinAfter(run);
    }
    const std::uint32_t before = mRuns[run].before;
    if (before != 0u && mRuns[before].free) {
      Unlink(before);
      JoinAfter(before);
      run = before;
    }
    Link(run);
    if (mHeldUnits > mGiveBackAt) {
      GiveBack();
    }
  }

  std::size_t LargePageRegion::SizeOf(
    const void* const block
  ) const noexcept
  {
    const Run& run = mRuns[RunOf(block)];
    const std::uintptr_t end =
      mBase.load(std::memory_order_relaxed) + (std::size_t{run.start} + run.units) * kUnitBytes;
    return end - reinterpret_cast<std::uintptr_t>(block);
  }

  std::uint32_t LargePageRegion::FindFree(
    const std::uint32_t units
  ) const noexcept
  {
    // Its own list also holds shorter runs, so only a few are tried; every run of a later list is long enough.
    const std::uint32_t own = ListOf(units);
    std::uint32_t tries = 8u;
    for (std::uint32_t run = mLists[own]; run != 0u && tries != 0u; run = mRuns[run].next, --tries) {
      if (mRuns[run].units >= units) {
        return run;
      }
    }
    std::uint32_t word = (own + 1u) / 64u;
    if (word >= std::size(mFilled)) {
      return 0u;
    }
    std::uint64_t lists = mFilled[word] & (~std::uint64_t{0} << ((own + 1u) % 64u));
    while (lists == 0u) {
      if (++word == std::size(mFilled)) {
        return 0u;
      }
      lists = mFilled[word];
    }
    return mLists[word * 64u + static_cast<std::uint32_t>(std::countr_zero(lists))];
  }

  std::uint32_t LargePageRegion::Grow(
    const std::uint32_t units
  ) noexcept
  {
    const bool extend = mLast != 0u && mRuns[mLast].free;
    const std::uint32_t more = units - (extend ? std::min(units, mRuns[mLast].units) : 0u);
    if (more > kReserveUnits - mUsedUnits) {
      return 0u;
    }
#if SCFA_PLATFORM_LINUX // the pages above
    if (mUsedUnits + more > mOpenUnits) {
      const std::uint32_t wanted = (mUsedUnits + more + kOpenStepUnits - 1u) / kOpenStepUnits * kOpenStepUnits;
      const std::uint32_t end = std::min(wanted, kReserveUnits);
      void* const start = reinterpret_cast<void*>(mBase.load(std::memory_order_relaxed) + mOpenUnits * kUnitBytes);
      const std::size_t bytes = std::size_t{end - mOpenUnits} * kUnitBytes;
      if (::mprotect(start, bytes, PROT_READ | PROT_WRITE) != 0) {
        return 0u;
      }
      AskForLargePages(start, bytes);
      mOpenUnits = end;
    }
#endif
    if (extend) {
      Unlink(mLast);
      mRuns[mLast].units += more;
    } else {
      const std::uint32_t run = NewRecord();
      if (run == 0u) {
        return 0u;
      }
      mRuns[run] = {mUsedUnits, more, mLast, 0u, 0u, 0u, 0u, true};
      if (mLast != 0u) {
        mRuns[mLast].after = run;
      }
      mLast = run;
    }
    mUsedUnits += more;
    return mLast;
  }

  std::uint32_t LargePageRegion::NewRecord() noexcept
  {
    if (mUnusedRecord != 0u) {
      const std::uint32_t run = mUnusedRecord;
      mUnusedRecord = mRuns[run].next;
      return run;
    }
    return mRecords < kMaxRuns ? mRecords++ : 0u;
  }

  void LargePageRegion::DropRecord(
    const std::uint32_t run
  ) noexcept
  {
    mRuns[run].next = mUnusedRecord;
    mUnusedRecord = run;
  }

  void LargePageRegion::Link(
    const std::uint32_t run
  ) noexcept
  {
    const std::uint32_t list = ListOf(mRuns[run].units);
    mRuns[run].previous = 0u;
    mRuns[run].next = mLists[list];
    if (mLists[list] != 0u) {
      mRuns[mLists[list]].previous = run;
    }
    mLists[list] = run;
    mFilled[list / 64u] |= std::uint64_t{1} << (list % 64u);
    mHeldUnits += mRuns[run].heldUnits;
  }

  void LargePageRegion::Unlink(
    const std::uint32_t run
  ) noexcept
  {
    const Run& gone = mRuns[run];
    const std::uint32_t list = ListOf(gone.units);
    (gone.previous != 0u ? mRuns[gone.previous].next : mLists[list]) = gone.next;
    if (gone.next != 0u) {
      mRuns[gone.next].previous = gone.previous;
    }
    if (mLists[list] == 0u) {
      mFilled[list / 64u] &= ~(std::uint64_t{1} << (list % 64u));
    }
    mHeldUnits -= gone.heldUnits;
  }

  /**
   * Makes a free run and the free one after it, both out of their lists, one run.
   */
  void LargePageRegion::JoinAfter(
    const std::uint32_t run
  ) noexcept
  {
    const std::uint32_t gone = mRuns[run].after;
    mRuns[run].units += mRuns[gone].units;
    mRuns[run].heldUnits += mRuns[gone].heldUnits;
    mRuns[run].after = mRuns[gone].after;
    (mRuns[gone].after != 0u ? mRuns[mRuns[gone].after].before : mLast) = run;
    DropRecord(gone);
  }

  /**
   * Returns the whole 2 MB pages of the free runs to the system; the parts beside them stay.
   */
  void LargePageRegion::GiveBack() noexcept
  {
    mHeldUnits = 0u;
    for (const std::uint32_t first : mLists) {
      for (std::uint32_t run = first; run != 0u; run = mRuns[run].next) {
        Run& free = mRuns[run];
        const std::uint32_t begin = (free.start + kPageUnits - 1u) / kPageUnits * kPageUnits;
        const std::uint32_t end = (free.start + free.units) / kPageUnits * kPageUnits;
        if (free.heldUnits != 0u && begin < end) {
#if SCFA_PLATFORM_LINUX // the pages above
          void* const start = reinterpret_cast<void*>(mBase.load(std::memory_order_relaxed) + begin * kUnitBytes);
          (void)::madvise(start, std::size_t{end - begin} * kUnitBytes, MADV_DONTNEED);
#endif
          free.heldUnits = std::min(free.heldUnits, free.units - (end - begin));
        }
        mHeldUnits += free.heldUnits;
      }
    }
    mGiveBackAt = mHeldUnits + kKeptFreeBytes / kUnitBytes;
  }

  bool LargePageRegion::Consistent() noexcept
  {
    const std::scoped_lock lock(mLock);
    std::uint32_t end = mUsedUnits;
    std::uint32_t free = 0u;
    std::uint32_t held = 0u;
    for (std::uint32_t run = mLast, after = 0u; run != 0u; after = run, run = mRuns[run].before) {
      const Run& here = mRuns[run];
      if (
        here.start + here.units != end || here.after != after || here.units == 0u || here.heldUnits > here.units ||
        (here.free && after != 0u && mRuns[after].free)
      ) {
        return false;
      }
      end = here.start;
      free += here.free ? 1u : 0u;
      held += here.heldUnits;
    }
    for (std::uint32_t list = 0; list < kLists; ++list) {
      if ((mLists[list] != 0u) != ((mFilled[list / 64u] >> (list % 64u) & 1u) != 0u)) {
        return false;
      }
      for (std::uint32_t run = mLists[list]; run != 0u; run = mRuns[run].next, --free) {
        if (!mRuns[run].free || ListOf(mRuns[run].units) != list || free == 0u) {
          return false;
        }
      }
    }
    return end == 0u && free == 0u && held == mHeldUnits;
  }

  std::size_t LargePageRegion::UsedRangeBytes() noexcept
  {
    const std::scoped_lock lock(mLock);
    return std::size_t{mUsedUnits} * kUnitBytes;
  }

  std::size_t LargePageRegion::KeptFreeBytes() noexcept
  {
    const std::scoped_lock lock(mLock);
    return std::size_t{mHeldUnits} * kUnitBytes;
  }
} // namespace scfa
