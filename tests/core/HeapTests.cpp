// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa/core/utils/Global: the engine allocator's public edges. The memory hook sees every allocation and free that
// goes through the engine's operator new / delete, GetHeapInfo reports the live heap, and Die hands its formatted
// message to the die handler. The hook records only on the test's own thread while a test arms it, into a fixed
// array, so it never allocates itself.

#include "lua/LuaArena.h"
#include "scfa/core/utils/Global.h"
#include "platform/PlatformDefines.h"

#if SCFA_PLATFORM_WINDOWS
#include "CommitLimit.h"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
  struct HookCall
  {
    int op;
    int size;
    void* ptr;
  };

  thread_local bool tArmed = false;
  thread_local int tCount = 0;
  thread_local HookCall tCalls[64];

  void RecordingHook(
    const int op,
    const int size,
    ...
  )
  {
    if (!tArmed || tCount >= 64) {
      return;
    }
    va_list va;
    va_start(va, size);
    void* const ptr = va_arg(va, void*);
    va_end(va);
    tCalls[tCount++] = HookCall{op, size, ptr};
  }

  /**
   * Arms the hook for one scope and removes it afterwards, so other tests run without it.
   */
  struct ArmedHook
  {
    ArmedHook()
    {
      tCount = 0;
      scfa::SetMemHook(&RecordingHook);
      tArmed = true;
    }
    ~ArmedHook()
    {
      tArmed = false;
      scfa::SetMemHook(nullptr);
    }
  };

  const HookCall* FindCall(
    const int op,
    const void* ptr
  )
  {
    for (int i = 0; i < tCount; ++i) {
      if (tCalls[i].op == op && tCalls[i].ptr == ptr) {
        return &tCalls[i];
      }
    }
    return nullptr;
  }

  void ThrowingDieHandler(
    const char* message
  )
  {
    throw std::runtime_error(message);
  }

  /**
   * Reads the byte at <offset>, which the optimizer cannot leave out.
   */
  char ReadAt(
    const char* const block,
    const std::size_t offset
  )
  {
    return *const_cast<const volatile char*>(block + offset);
  }

  /**
   * Whether AddressSanitizer looks at each read and write of this program.
   */
#if defined(__SANITIZE_ADDRESS__)
  constexpr bool kWatched = true;
#elifdef __has_feature
#if __has_feature(address_sanitizer)
  constexpr bool kWatched = true;
#else
  constexpr bool kWatched = false;
#endif
#else
  constexpr bool kWatched = false;
#endif

#if SCFA_PLATFORM_WINDOWS && !SCFA_ARCH_64BIT
  std::atomic<int> gExitRounds{0};
  std::atomic<int> gSpoiledBlocks{0};

  /**
   * Takes blocks, marks each as its own and gives them back; counts those another thread wrote to meanwhile.
   */
  void TakeAndGiveBlocks(
    const int rounds,
    const unsigned mark
  )
  {
    constexpr std::size_t kBytes = 1024;
    std::array<unsigned*, 3072> blocks; // 3 MB: more than a thread's cache keeps, so each round uses the shared lists
    for (int round = 0; round < rounds; ++round) {
      for (unsigned*& block : blocks) {
        block = static_cast<unsigned*>(::operator new(kBytes));
        std::fill_n(block, kBytes / sizeof(unsigned), mark);
      }
      for (unsigned* const block : blocks) {
        if (std::count(block, block + kBytes / sizeof(unsigned), mark) != kBytes / sizeof(unsigned)) {
          ++gSpoiledBlocks;
        }
        ::operator delete(block);
      }
    }
  }

  /**
   * Runs after the engine's own callback (.CRT$XLB), so the ending thread has given its cache of blocks back.
   */
  void __stdcall AtThreadExit(
    void*,
    const DWORD reason,
    void*
  )
  {
    if (reason == DLL_THREAD_DETACH) {
      TakeAndGiveBlocks(gExitRounds.load(), ::GetCurrentThreadId());
    }
  }
#endif
} // namespace

#if SCFA_PLATFORM_WINDOWS && !SCFA_ARCH_64BIT
#pragma comment(linker, "/INCLUDE:_gHeapTestThreadExit")
#pragma const_seg(".CRT$XLY")
extern "C" const PIMAGE_TLS_CALLBACK gHeapTestThreadExit = &AtThreadExit;
#pragma const_seg()
#endif

/**
 * The builds with AddressSanitizer are worth something only while they see the engine's own blocks. On Windows they do
 * so by the row engine-blocks of cmake/settings/diagnose.cmake (https://github.com/Draiget/scfa-re/issues/903).
 */
TEST(
  Heap,
  AFaultInAnEngineBlockIsSeen
)
{
  if (!kWatched) {
    GTEST_SKIP() << "only a build with AddressSanitizer looks at each read";
  }
  for (const std::size_t size : {std::size_t{24}, std::size_t{1} << 20}) {
    char* block = nullptr;
    {
      ArmedHook hook;
      block = static_cast<char*>(::operator new(size));
    }
    EXPECT_NE(FindCall(0, block), nullptr) << "the engine did not give this block";
    EXPECT_DEATH(static_cast<void>(ReadAt(block, size)), "heap-buffer-overflow");
    ::operator delete(block);
    EXPECT_DEATH(static_cast<void>(ReadAt(block, 0)), "heap-use-after-free");
  }
}

/**
 * Units take blocks that begin at a cache line (sim_UnitLineAlign, src/moho/unit/core/Unit.h). They come from C++'s
 * library and not from the engine. Bytes that only fill up to the line are no fault to AddressSanitizer everywhere, so
 * this reads after the delete.
 */
TEST(
  Heap,
  AFaultInAnAlignedBlockIsSeen
)
{
  if (!kWatched) {
    GTEST_SKIP() << "only a build with AddressSanitizer looks at each read";
  }
  constexpr std::align_val_t kLine{64};
  constexpr std::size_t kSize = 1024;
  char* const block = static_cast<char*>(::operator new(kSize, kLine));
  EXPECT_EQ(reinterpret_cast<std::uintptr_t>(block) % 64, 0u);
  ::operator delete(block, kSize, kLine);
  EXPECT_DEATH(static_cast<void>(ReadAt(block, 512)), "heap-use-after-free");
}

/**
 * Allocations report (0, requested size, block); frees report (1, size, block), where the size is the block's on
 * x86 and 0 on x64 (the x64 free path has no size to hand over).
 */
TEST(
  Heap,
  MemHookSeesAllocationsAndFrees
)
{
#if __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: ThreadSanitizer brings its own new and delete (src/scfa/core/utils/Global.cpp)";
#endif
  void* small = nullptr;
  void* large = nullptr;
  {
    ArmedHook hook;
    small = ::operator new(24);
    large = ::operator new(1u << 20);
    ::operator delete(small);
    ::operator delete(large);
  }

  const HookCall* const smallNew = FindCall(0, small);
  ASSERT_NE(smallNew, nullptr);
  EXPECT_EQ(smallNew->size, 24);
  const HookCall* const largeNew = FindCall(0, large);
  ASSERT_NE(largeNew, nullptr);
  EXPECT_EQ(largeNew->size, 1 << 20);
  EXPECT_NE(FindCall(1, small), nullptr);
  EXPECT_NE(FindCall(1, large), nullptr);

  // Removed again: nothing more is recorded.
  const int before = tCount;
  tArmed = true;
  delete new int(5);
  tArmed = false;
  EXPECT_EQ(tCount, before);
}

TEST(
  Heap,
  HeapInfoCountsALiveMegabyte
)
{
#if __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: ThreadSanitizer brings its own new and delete (src/scfa/core/utils/Global.cpp)";
#endif
  scfa::GetHeapInfo(nullptr); // ignored

  scfa::HeapStats before{};
  scfa::GetHeapInfo(&before);
  EXPECT_GE(before.committed, before.inUse);
  EXPECT_GE(before.reserved, before.committed);

  // Scalar operator new, the path the memory hook test proves goes through the engine allocator on every platform.
  constexpr std::size_t kBytes = 4u << 20;
  auto* const block = static_cast<char*>(::operator new(kBytes));
  block[kBytes - 1] = 1;
  scfa::HeapStats during{};
  scfa::GetHeapInfo(&during);
  EXPECT_GE(during.inUse + during.inSmallBlocks, before.inUse + before.inSmallBlocks + kBytes / 2)
    << "a live 4 MB block shows in the counters";
  ::operator delete(block);

  scfa::HeapStats after{};
  scfa::GetHeapInfo(&after);
  EXPECT_LT(after.inUse + after.inSmallBlocks, during.inUse + during.inSmallBlocks);
}

#if SCFA_PLATFORM_WINDOWS
/**
 * The system refuses the commit for real (a job object's limit). Nothing between the limit and its lift may allocate
 * for the test itself, so the blocks stand in fixed arrays and the assertions come afterwards
 * (https://github.com/Draiget/scfa-re/issues/1308).
 */
TEST(
  Heap,
  RefusedMemoryIsNullAndTheHeapStaysUsable
)
{
  if (kWatched) {
    GTEST_SKIP() << "AddressSanitizer needs memory of its own for each block";
  }
  constexpr std::size_t kSpare = 16u << 20;
  constexpr std::size_t kLargeBytes = 1u << 20;
  constexpr std::size_t kSmallBytes = 1024;
  constexpr int kRepeats = 500;
  static std::array<void*, 256> large;
  static std::array<void*, 65536> small;
  large.fill(nullptr);
  small.fill(nullptr);

  // Fills <blocks> until the engine gives null, writing to each one.
  const auto fill = [](auto& blocks, const std::size_t bytes) {
    std::size_t count = 0;
    while (count < blocks.size() && (blocks[count] = ::operator new(bytes, std::nothrow)) != nullptr) {
      std::memset(blocks[count++], 0x5A, bytes);
    }
    return count;
  };

  std::size_t largeCount = 0;
  std::size_t smallCount = 0;
  std::size_t takenBefore = 0;
  std::size_t takenAfter = 0;
  bool limited = false;
  {
    const CommitLimit limit(kSpare);
    limited = limit.Holds();
    if (limited) {
      largeCount = fill(large, kLargeBytes);
      smallCount = fill(small, kSmallBytes);
      takenBefore = TakenAddressSpace();
      for (int i = 0; i < kRepeats; ++i) {
        for (const std::size_t bytes : {kLargeBytes, 4 * kSpare}) {
          if (void* const block = ::operator new(bytes, std::nothrow)) {
            std::memset(block, 0x5A, bytes);
            ::operator delete(block);
          }
        }
      }
      takenAfter = TakenAddressSpace();
    }
  }

  ASSERT_TRUE(limited) << "the job object did not take the limit";
  EXPECT_GT(largeCount, 0u);
  EXPECT_LT(largeCount, large.size()) << "no large block was refused";
  EXPECT_LT(smallCount, small.size()) << "no small block was refused";
  // One range may stay reserved for the next request of its size; one per request may not.
  EXPECT_LT(takenAfter, takenBefore + 4 * kSpare + kSpare) << "refused requests keep address space";

  for (const std::size_t bytes : {kSmallBytes, kLargeBytes, 4 * kSpare}) {
    void* const block = ::operator new(bytes, std::nothrow);
    ASSERT_NE(block, nullptr) << bytes << " bytes after the limit was lifted";
    std::memset(block, 0x5A, bytes);
    ::operator delete(block);
  }
  for (void* const block : small) {
    ::operator delete(block);
  }
  for (void* const block : large) {
    ::operator delete(block);
  }
}
#endif // SCFA_PLATFORM_WINDOWS

#if SCFA_PLATFORM_WINDOWS && !SCFA_ARCH_64BIT
/**
 * A thread without a cache of blocks (it ends, or the cache was refused) takes each block from the lists all threads
 * share.
 */
TEST(
  Heap,
  AThreadWithoutACacheSharesTheListsSafely
)
{
  gSpoiledBlocks = 0;
  gExitRounds = 10;
  std::atomic<bool> done{false};
  std::thread other([&done] {
    while (!done.load()) {
      TakeAndGiveBlocks(1, 0x0BADF00Du);
    }
  });
  for (int i = 0; i < 20; ++i) {
    std::thread([] {}).join(); // Windows lets one thread end at a time, so the other side is `other`
  }
  gExitRounds = 0;
  done = true;
  other.join();
  EXPECT_EQ(gSpoiledBlocks.load(), 0) << "two threads had the same block";
}
#endif

#if SCFA_ARCH_64BIT
/**
 * Freed blocks wait on their thread's own lists, which go to the other threads when it ends. A thread that only frees
 * gives them back too: fewer here than it would hand over while it runs.
 */
TEST(
  Heap,
  AThreadThatOnlyFreesGivesItsBlocksToTheOthers
)
{
#if __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: ThreadSanitizer brings its own new and delete (src/scfa/core/utils/Global.cpp)";
#endif
  if (kWatched) {
    GTEST_SKIP() << "a build with AddressSanitizer has no block pool";
  }
  constexpr std::size_t kBytes = 3800;
  std::array<void*, 7> given{};
  for (void*& block : given) {
    block = ::operator new(kBytes);
  }
  std::thread([&given] {
    for (void* const block : given) {
      ::operator delete(block);
    }
  }).join();

  std::vector<void*> taken(1000);
  for (void*& block : taken) {
    block = ::operator new(kBytes);
  }
  const auto back = std::ranges::count_if(given, [&taken](const void* const block) {
    return std::ranges::contains(taken, block);
  });
  EXPECT_EQ(back, std::ssize(given));
  for (void* const block : taken) {
    ::operator delete(block);
  }
}

TEST(
  Heap,
  AThreadThatOnlyFreesGivesItsLuaBlocksToTheOthers
)
{
  constexpr std::size_t kBytes = 3000;
  std::array<void*, 3> given{};
  for (void*& block : given) {
    block = lua::ArenaAllocate(kBytes);
    ASSERT_NE(block, nullptr);
  }
  const lua::ArenaUsage before = lua::ArenaReadUsage();
  std::size_t sizeClass = 0;
  while (before.classBytes[sizeClass] < kBytes) {
    ++sizeClass;
  }
  std::thread([&given] {
    for (void* const block : given) {
      lua::ArenaFree(block);
    }
  }).join();
  EXPECT_EQ(lua::ArenaReadUsage().classFreeBlocks[sizeClass], before.classFreeBlocks[sizeClass] + given.size());
}

/**
 * The same when it frees them all at once, as the collector's threads gather them.
 */
TEST(
  Heap,
  AThreadThatOnlyFreesGatheredLuaBlocksGivesThemToTheOthers
)
{
  constexpr std::size_t kBytes = 3000;
  std::array<void*, 3> given{};
  for (void*& block : given) {
    block = lua::ArenaAllocate(kBytes);
    ASSERT_NE(block, nullptr);
  }
  const lua::ArenaUsage before = lua::ArenaReadUsage();
  std::size_t sizeClass = 0;
  while (before.classBytes[sizeClass] < kBytes) {
    ++sizeClass;
  }
  std::thread([&given] {
    alignas(8) std::array<std::byte, lua::ArenaFreeMemory::kLeast> room{};
    lua::ArenaFreeMemory memory{room.data(), room.data() + room.size(), [](lua::ArenaFreeMemory&) noexcept {
      return false;
    }};
    lua::ArenaFreeList list;
    for (void* const block : given) {
      list.Add(block, memory);
    }
    lua::ArenaFreeGathered(&list, 1u);
  }).join();
  EXPECT_EQ(lua::ArenaReadUsage().classFreeBlocks[sizeClass], before.classFreeBlocks[sizeClass] + given.size());
}
#endif

TEST(
  Heap,
  DieFormatsItsMessageForTheDieHandler
)
{
  const scfa::die_handler_t previous = scfa::SetDieHandler(&ThrowingDieHandler);
  try {
    scfa::Die("fatal %s %d", "code", 7);
    ADD_FAILURE() << "Die returned";
  } catch (const std::runtime_error& error) {
    EXPECT_STREQ(error.what(), "fatal code 7");
  }
  EXPECT_EQ(scfa::SetDieHandler(previous), &ThrowingDieHandler) << "SetDieHandler returns the handler it replaces";
}
