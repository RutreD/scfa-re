// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host x64 regression tests; each CTest case gets its own 64-span arena.
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include "../../src/lua/LuaArena.cpp"

namespace
{
  bool failHostNew = false;

  class HostNewFailure
  {
  public:
    HostNewFailure()
    {
      failHostNew = true;
    }
    ~HostNewFailure()
    {
      failHostNew = false;
    }
    HostNewFailure(const HostNewFailure&) = delete;
    HostNewFailure& operator=(const HostNewFailure&) = delete;
  };

  class LuaArenaReuse : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_EQ(::testing::UnitTest::GetInstance()->test_to_run_count(), 1)
        << "Run through CTest: each Lua arena case requires a fresh process.";
      static bool ran = false;
      ASSERT_FALSE(ran) << "Repeated cases also require a fresh process.";
      ran = true;
      lua::ArenaReserve();
      ASSERT_GE(gReserveBytes, 64 * kSpanBytes);
      gReserveBytes = 64 * kSpanBytes;
    }
  };

  TEST_F(
    LuaArenaReuse,
    FullCapacity
  )
  {
    std::vector<void*> blocks(gReserveBytes / 16);
    void* const entireArena = lua::ArenaAllocate(gReserveBytes);
    ASSERT_TRUE(entireArena != nullptr);
    lua::ArenaFree(entireArena);

    // Do not call GoogleTest while host allocations are disabled.
    bool allocatedAll = true;
    bool payloadIntact = true;
    bool exhaustedSmall = false;
    bool exhaustedLarge = false;
    bool threw = false;
    try {
      const HostNewFailure failure;
      for (std::size_t index = 0; index < blocks.size(); ++index) {
        blocks[index] = lua::ArenaAllocate(16);
        if (!blocks[index]) {
          allocatedAll = false;
          break;
        }
        std::memset(blocks[index], static_cast<int>(index % 251), 16);
      }
      exhaustedSmall = lua::ArenaAllocate(16) == nullptr;
      exhaustedLarge = lua::ArenaAllocate(32768) == nullptr;
      for (std::size_t index = 0; index < blocks.size(); ++index) {
        if (blocks[index]) {
          payloadIntact &= static_cast<unsigned char*>(blocks[index])[0] == index % 251;
          lua::ArenaFree(blocks[index]);
        }
      }
    } catch (...) {
      threw = true;
    }
    ASSERT_FALSE(threw);
    EXPECT_TRUE(allocatedAll);
    EXPECT_TRUE(exhaustedSmall);
    EXPECT_TRUE(exhaustedLarge);
    EXPECT_TRUE(payloadIntact);
  }

  TEST_F(
    LuaArenaReuse,
    MixedSizes
  )
  {
    void* const entireArena = lua::ArenaAllocate(gReserveBytes);
    ASSERT_TRUE(entireArena != nullptr);
    lua::ArenaFree(entireArena);

    void* const small = lua::ArenaAllocate(16384);
    ASSERT_TRUE(reinterpret_cast<std::uintptr_t>(small) == gBase);
    std::memset(small, 53, 16384);
    void* const large = lua::ArenaAllocate(2 * kSpanBytes);
    ASSERT_TRUE(reinterpret_cast<std::uintptr_t>(large) == gBase + kSpanBytes);
    std::memset(large, 97, 2 * kSpanBytes);
    lua::ArenaFree(large);

    for (unsigned index = 0; index < 3; ++index) {
      void* const block = lua::ArenaAllocate(16384);
      ASSERT_TRUE(block != nullptr);
      std::memset(block, 42, 16384);
    }
    ASSERT_TRUE(static_cast<char*>(small)[0] == 53);
    ASSERT_TRUE(static_cast<char*>(small)[16383] == 53);
    ASSERT_TRUE(lua::ArenaAllocate(16384) != nullptr);
  }

  TEST_F(
    LuaArenaReuse,
    OversizedRejected
  )
  {
    // SIZE_MAX used to round to a zero-span block that overlapped the next allocation.
    EXPECT_EQ(lua::ArenaAllocate(std::numeric_limits<std::size_t>::max()), nullptr);
    EXPECT_EQ(lua::ArenaAllocate(gReserveBytes + 1u), nullptr);
    void* const live = lua::ArenaAllocate(gReserveBytes);
    ASSERT_NE(live, nullptr);
    std::memset(live, 61, 16384);
    EXPECT_EQ(lua::ArenaAllocate(16384), nullptr);
    EXPECT_EQ(static_cast<char*>(live)[16383], 61);
    lua::ArenaFree(live);
    EXPECT_EQ(lua::ArenaAllocate(16384), live);
  }

  TEST_F(
    LuaArenaReuse,
    ConcurrentReuse
  )
  {
    std::vector<void*> large;
    for (unsigned index = 0; index < 64; ++index) {
      void* const block = lua::ArenaAllocate(32768);
      ASSERT_TRUE(block != nullptr);
      large.push_back(block);
    }
    std::atomic<unsigned> finished = 0;
    std::vector<std::thread> threads;
    for (unsigned worker = 0; worker < 8; ++worker) {
      threads.emplace_back([&, worker] {
        for (unsigned index = worker; index < 64; index += 8) {
          lua::ArenaFree(large[index]);
        }
        ++finished;
      });
    }
    std::vector<void*> small;
    while (finished < 8) {
      if (void* const block = lua::ArenaAllocate(16384)) {
        std::memset(block, 73, 16384);
        small.push_back(block);
      }
    }
    for (auto& thread : threads) {
      thread.join();
    }
    while (void* const block = lua::ArenaAllocate(16384)) {
      std::memset(block, 73, 16384);
      small.push_back(block);
    }
    ASSERT_TRUE(small.size() == 256);
    for (std::size_t index = 0; index < small.size(); ++index) {
      ASSERT_TRUE(static_cast<char*>(small[index])[0] == 73);
      ASSERT_TRUE(static_cast<char*>(small[index])[16383] == 73);
      for (std::size_t other = 0; other < index; ++other) {
        ASSERT_TRUE(small[index] != small[other]);
      }
    }
  }
  /**
   * Everything a free changes: the calling thread's lists, the shared ones, the free runs, and the blocks.
   */
  struct ArenaState
  {
    ThreadLists mine;
    std::vector<FreeBlock*> batches;
    std::vector<LargeRun> runs;
    std::vector<unsigned char> memory;

    ArenaState()
      : mine(tLists)
      , runs(gFreeRuns, gFreeRuns + gFreeRunCount)
      , memory(
          reinterpret_cast<unsigned char*>(gBase),
          reinterpret_cast<unsigned char*>(gBase) + gNextSpan * kSpanBytes
        )
    {
      for (const GlobalClassLists& global : gGlobal) {
        batches.push_back(global.batches);
      }
    }

    void Restore() const
    {
      tLists = mine;
      for (std::uint32_t sizeClass = 0; sizeClass < kClassCount; ++sizeClass) {
        gGlobal[sizeClass].batches = batches[sizeClass];
      }
      std::copy(runs.begin(), runs.end(), gFreeRuns);
      gFreeRunCount = runs.size();
      std::memcpy(reinterpret_cast<void*>(gBase), memory.data(), memory.size());
    }
  };

  /**
   * The order in which the free blocks would be handed out, with a 0 behind each batch, and the free runs.
   */
  std::vector<std::uintptr_t> FreeOrder()
  {
    std::vector<std::uintptr_t> order;
    for (std::uint32_t sizeClass = 0; sizeClass < kClassCount; ++sizeClass) {
      std::size_t mine = 0;
      for (const FreeBlock* block = tLists.head[sizeClass]; block != nullptr; block = block->next) {
        order.push_back(reinterpret_cast<std::uintptr_t>(block));
        ++mine;
      }
      EXPECT_EQ(mine, tLists.count[sizeClass]);
      order.push_back(mine);
      for (const FreeBlock* batch = gGlobal[sizeClass].batches; batch != nullptr; batch = batch->nextBatch) {
        std::uint32_t blocks = 0;
        for (const FreeBlock* block = batch; block != nullptr; block = block->next) {
          order.push_back(reinterpret_cast<std::uintptr_t>(block));
          ++blocks;
        }
        EXPECT_EQ(blocks, BatchBlocks(sizeClass));
        order.push_back(0u);
      }
    }
    for (std::size_t index = 0; index < gFreeRunCount; ++index) {
      order.push_back(gFreeRuns[index].firstSpan);
      order.push_back(gFreeRuns[index].spans);
    }
    return order;
  }

  /**
   * The same blocks freed one by one and gathered by several threads: every free list in the same order.
   */
  TEST_F(
    LuaArenaReuse,
    GatheredFreesKeepTheOrder
  )
  {
    std::uint32_t seed = 20250131u;
    const auto random = [&seed](const std::uint32_t below) {
      seed = seed * 1664525u + 1013904223u;
      return (seed >> 8) % below;
    };
    constexpr std::size_t kSizes[] = {16, 24, 40, 64, 96, 256, 640, 4096, 16384, 70000};
    struct Memory : lua::ArenaFreeMemory
    {
      std::vector<std::unique_ptr<std::array<std::uint64_t, 160>>> pieces; // five lists' chunks

      Memory()
      {
        more = [](lua::ArenaFreeMemory& memory) noexcept {
          auto& self = static_cast<Memory&>(memory);
          self.pieces.push_back(std::make_unique<std::array<std::uint64_t, 160>>());
          self.next = reinterpret_cast<std::byte*>(self.pieces.back()->data());
          self.end = self.next + sizeof(*self.pieces.back());
          return true;
        };
      }
    };
    std::vector<lua::ArenaFreeList> lists(7);
    std::vector<Memory> memories(lists.size());
    std::vector<void*> live;
    for (int round = 0; round < 60; ++round) {
      const std::uint32_t blocks = round % 3 == 0 ? random(40) : random(9000);
      for (std::uint32_t index = 0; index < blocks; ++index) {
        // Mostly small ones: the arena has 64 spans.
        const std::uint32_t pick = random(100);
        const std::size_t bytes = kSizes[pick < 90u ? pick % 5u : (pick < 98u ? 5u + pick % 2u : 7u + random(3))];
        if (void* const block = lua::ArenaAllocate(bytes); block != nullptr) {
          live.push_back(block);
        }
      }
      for (std::size_t index = live.size(); index > 1u; --index) {
        std::swap(live[index - 1u], live[random(static_cast<std::uint32_t>(index))]);
      }
      const std::size_t kept = round % 5 == 4 ? 0u : live.size() / (2u + random(4));
      const std::vector<void*> dead(live.begin() + static_cast<std::ptrdiff_t>(kept), live.end());
      live.resize(kept);

      const ArenaState before;
      for (void* const block : dead) {
        lua::ArenaFree(block);
      }
      const std::vector<std::uintptr_t> expected = FreeOrder();
      before.Restore();

      std::vector<std::size_t> ends;
      for (std::size_t list = 1; list < lists.size(); ++list) {
        ends.push_back(dead.empty() ? 0u : random(static_cast<std::uint32_t>(dead.size()) + 1u)); // some stay empty
      }
      std::sort(ends.begin(), ends.end());
      ends.push_back(dead.size());
      std::vector<std::thread> threads;
      for (std::size_t list = 0; list < lists.size(); ++list) {
        threads.emplace_back([&, list] {
          for (std::size_t index = list == 0u ? 0u : ends[list - 1u]; index < ends[list]; ++index) {
            lists[list].Add(dead[index], memories[list]);
          }
        });
      }
      for (std::thread& thread : threads) {
        thread.join();
      }
      lua::ArenaFreeGathered(lists.data(), lists.size());
      for (Memory& memory : memories) {
        memory.next = memory.end = nullptr;
        memory.pieces.clear();
      }
      ASSERT_EQ(FreeOrder(), expected) << "round " << round << ", " << dead.size() << " blocks";
    }
  }
} // namespace

// clang's ThreadSanitizer runtime defines operator new itself, so the replacement (and with it the
// FullCapacity host-new check) is left out there; GCC's TSan and the other builds keep it.
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define SCFA_LUA_ARENA_RUNTIME_OWNS_NEW 1
#endif
#endif

#ifndef SCFA_LUA_ARENA_RUNTIME_OWNS_NEW
void* operator new(
  std::size_t bytes
)
{
  if (failHostNew) {
    throw std::bad_alloc();
  }
  if (void* const block = std::malloc(bytes != 0 ? bytes : 1)) {
    return block;
  }
  throw std::bad_alloc();
}

void operator delete(
  void* block
) noexcept
{
  std::free(block);
}
void operator delete(
  void* block,
  std::size_t
) noexcept
{
  std::free(block);
}

/**
 * Keep the replacement allocation family paired, including GoogleTest's
 * nothrow temporary-buffer path (for example std::stable_sort).
 */
void* operator new[](
  std::size_t bytes
)
{
  return ::operator new(bytes);
}
void* operator new(
  std::size_t bytes,
  const std::nothrow_t&
) noexcept
{
  try {
    return ::operator new(bytes);
  } catch (...) {
    return nullptr;
  }
}
void* operator new[](
  std::size_t bytes,
  const std::nothrow_t&
) noexcept
{
  return ::operator new(bytes, std::nothrow);
}
void operator delete[](
  void* block
) noexcept
{
  std::free(block);
}
void operator delete[](
  void* block,
  std::size_t
) noexcept
{
  std::free(block);
}
void operator delete(
  void* block,
  const std::nothrow_t&
) noexcept
{
  std::free(block);
}
void operator delete[](
  void* block,
  const std::nothrow_t&
) noexcept
{
  std::free(block);
}
#endif
