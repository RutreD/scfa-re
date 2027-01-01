// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <print>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "moho/core/MemoryPool.h"
#include "moho/entity/FixedSlabPool.h"
#include "moho/entity/EntityMemoryManager.h"
#include "moho/unit/core/Unit.h"
#include "moho/sim/ReconBlip.h"
#include "moho/projectile/Projectile.h"
#include "moho/entity/CollisionBeamEntity.h"
#include "moho/entity/Prop.h"
#include "moho/entity/Shield.h"
#include "moho/entity/Entity.h"

#define TEST_ASSERT(cond)                                                                                              \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      fprintf(stderr, "TEST ASSERTION FAILED: %s at %s:%d\n", #cond, __FILE__, __LINE__);                              \
      std::abort();                                                                                                    \
    }                                                                                                                  \
  } while (false)

static void TestBasicAllocation()
{
  std::println("Running TestBasicAllocation...");
  moho::FixedSlabPool pool(sizeof(moho::Projectile), 16);

  void* ptr1 = pool.Allocate();
  TEST_ASSERT(ptr1 != nullptr);
  TEST_ASSERT(reinterpret_cast<std::uintptr_t>(ptr1) % 16 == 0);
  TEST_ASSERT(moho::slab_region::Owns(ptr1));

  void* ptr2 = pool.Allocate();
  TEST_ASSERT(ptr2 != nullptr);
  TEST_ASSERT(ptr2 != ptr1);
  TEST_ASSERT(reinterpret_cast<std::uintptr_t>(ptr2) % 16 == 0);
  TEST_ASSERT(moho::slab_region::Owns(ptr2));

  pool.Deallocate(ptr1);
  void* ptr3 = pool.Allocate();
  // In LIFO free list, ptr3 should reuse ptr1
  TEST_ASSERT(ptr3 == ptr1);

  pool.Deallocate(ptr2);
  pool.Deallocate(ptr3);

  TEST_ASSERT(pool.GetAllocatedCount() == 0);
  std::println("TestBasicAllocation passed.");
}

static void TestSlabReclamation()
{
  std::println("Running TestSlabReclamation...");
  moho::FixedSlabPool pool(sizeof(moho::Unit), 16);

  std::vector<void*> objects;
  objects.reserve(200);

  // Allocate 200 objects (~6 slabs)
  for (int i = 0; i < 200; ++i) {
    void* p = pool.Allocate();
    TEST_ASSERT(p != nullptr);
    objects.push_back(p);
  }

  TEST_ASSERT(pool.GetAllocatedCount() == 200);
  std::size_t peakSlabs = pool.GetActiveSlabCount();
  TEST_ASSERT(peakSlabs >= 3);

  // Deallocate all objects
  for (void* p : objects) {
    pool.Deallocate(p);
  }

  TEST_ASSERT(pool.GetAllocatedCount() == 0);
  // Unused slabs should have been reclaimed to OS, keeping at most kMaxCachedEmptySlabs (2)
  TEST_ASSERT(pool.GetCachedEmptySlabCount() <= moho::FixedSlabPool::kMaxCachedEmptySlabs);
  TEST_ASSERT(pool.GetActiveSlabCount() == 0);
  std::println("TestSlabReclamation passed.");
}

static void TestConcurrentAllocation()
{
  std::println("Running TestConcurrentAllocation...");
  moho::FixedSlabPool pool(sizeof(moho::Shield), 16);

  constexpr int kThreads = 8;
  constexpr int kOpsPerThread = 500;
  std::vector<std::thread> threads;
  threads.reserve(kThreads);

  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&pool]() {
      std::vector<void*> local;
      local.reserve(kOpsPerThread);
      for (int i = 0; i < kOpsPerThread; ++i) {
        local.push_back(pool.Allocate());
      }
      for (void* p : local) {
        pool.Deallocate(p);
      }
    });
  }

  for (auto& th : threads) {
    th.join();
  }

  TEST_ASSERT(pool.GetAllocatedCount() == 0);
  std::println("TestConcurrentAllocation passed.");
}

static void TestEntityMemoryManagerRouting()
{
  std::println("Running TestEntityMemoryManagerRouting...");
  moho::EntityMemoryManager& mgr = moho::EntityMemoryManager::Instance();

  // Verify known sizes resolve dynamically to pools via sizeof
  TEST_ASSERT(mgr.FindPoolForSize(sizeof(moho::Unit)) != nullptr);
  TEST_ASSERT(mgr.FindPoolForSize(sizeof(moho::ReconBlip)) != nullptr);
  TEST_ASSERT(mgr.FindPoolForSize(sizeof(moho::CollisionBeamEntity)) != nullptr);
  TEST_ASSERT(mgr.FindPoolForSize(sizeof(moho::Prop)) != nullptr);
  TEST_ASSERT(mgr.FindPoolForSize(sizeof(moho::Shield)) != nullptr);
  TEST_ASSERT(mgr.FindPoolForSize(sizeof(moho::Entity)) != nullptr);

  // Unknown size must return nullptr (fallback to global operator new)
  TEST_ASSERT(mgr.FindPoolForSize(12345) == nullptr);

  moho::sim_EntityPools = true;

  // Allocate pooled
  void* unitPtr = mgr.Allocate(sizeof(moho::Unit));
  TEST_ASSERT(unitPtr != nullptr);
  TEST_ASSERT(reinterpret_cast<std::uintptr_t>(unitPtr) % 16 == 0);
  TEST_ASSERT(moho::slab_region::Owns(unitPtr));

  // Allocate unpooled (fallback)
  void* fallbackPtr = mgr.Allocate(12345);
  TEST_ASSERT(fallbackPtr != nullptr);
  TEST_ASSERT(!moho::slab_region::Owns(fallbackPtr));

  mgr.Deallocate(unitPtr, sizeof(moho::Unit));
  mgr.Deallocate(fallbackPtr, 12345);

  TEST_ASSERT(mgr.GetTotalAllocatedCount() == 0);
  std::println("TestEntityMemoryManagerRouting passed.");
}

static void TestHeapPointerRangeCheckSafety()
{
  std::println("Running TestHeapPointerRangeCheckSafety...");
  moho::EntityMemoryManager& mgr = moho::EntityMemoryManager::Instance();

  // Pointer from heap
  void* heapPtr = ::operator new(1024);
  TEST_ASSERT(heapPtr != nullptr);
  TEST_ASSERT(!moho::slab_region::Owns(heapPtr));

  // Range check must safely bypass any slab header dereferencing and delete via global operator delete
  mgr.Deallocate(heapPtr, 1024);
  std::println("TestHeapPointerRangeCheckSafety passed.");
}

static void TestClearWithLiveBlocksSafety()
{
  std::println("Running TestClearWithLiveBlocksSafety...");
  moho::FixedSlabPool pool(sizeof(moho::Unit), 16);

  void* p1 = pool.Allocate();
  TEST_ASSERT(p1 != nullptr);
  TEST_ASSERT(pool.GetAllocatedCount() == 1);

  // Clear must NOT free active slabs containing live objects
  pool.Clear();
  TEST_ASSERT(pool.GetAllocatedCount() == 1);
  TEST_ASSERT(pool.GetActiveSlabCount() > 0);

  // Deallocate the remaining object
  pool.Deallocate(p1);
  TEST_ASSERT(pool.GetAllocatedCount() == 0);

  // Now Clear can safely free all slabs
  pool.Clear();
  TEST_ASSERT(pool.GetActiveSlabCount() == 0);
  TEST_ASSERT(pool.GetCachedEmptySlabCount() == 0);
  std::println("TestClearWithLiveBlocksSafety passed.");
}

static void TestSwitchAndHybridSafety()
{
  std::println("Running TestSwitchAndHybridSafety...");
  moho::EntityMemoryManager& mgr = moho::EntityMemoryManager::Instance();

  moho::sim_EntityPools = true;
  void* p1 = mgr.Allocate(sizeof(moho::Unit));
  TEST_ASSERT(p1 != nullptr);
  TEST_ASSERT(moho::slab_region::Owns(p1));
  TEST_ASSERT(mgr.GetTotalAllocatedCount() == 1);

  // Toggle switch off mid-simulation
  moho::sim_EntityPools = false;
  void* p2 = mgr.Allocate(sizeof(moho::Unit));
  TEST_ASSERT(p2 != nullptr);
  TEST_ASSERT(!moho::slab_region::Owns(p2));
  TEST_ASSERT(mgr.GetTotalAllocatedCount() == 1); // Pool count didn't increase

  // Deallocate p1 (must return to pool via Owns and magic check)
  mgr.Deallocate(p1, sizeof(moho::Unit));
  TEST_ASSERT(mgr.GetTotalAllocatedCount() == 0);

  // Deallocate p2 (must return to heap via Owns == false)
  mgr.Deallocate(p2, sizeof(moho::Unit));
  TEST_ASSERT(mgr.GetTotalAllocatedCount() == 0);

  // Default is false until replays are checked
  moho::sim_EntityPools = false;
  std::println("TestSwitchAndHybridSafety passed.");
}

/**
 * The checks abort on failure (TEST_ASSERT), worker threads included, which fails the run.
 */
TEST(
  FixedSlabPool,
  BasicAllocation
)
{
  TestBasicAllocation();
}
TEST(
  FixedSlabPool,
  SlabReclamation
)
{
  TestSlabReclamation();
}
TEST(
  FixedSlabPool,
  ConcurrentAllocation
)
{
  TestConcurrentAllocation();
}
TEST(
  FixedSlabPool,
  EntityMemoryManagerRouting
)
{
  TestEntityMemoryManagerRouting();
}
TEST(
  FixedSlabPool,
  HeapPointerRangeCheckSafety
)
{
  TestHeapPointerRangeCheckSafety();
}
TEST(
  FixedSlabPool,
  ClearWithLiveBlocksSafety
)
{
  TestClearWithLiveBlocksSafety();
}
TEST(
  FixedSlabPool,
  SwitchAndHybridSafety
)
{
  TestSwitchAndHybridSafety();
}

/**
 * The entity pool's blocks (MemoryPool): on a cache line in 64-bit builds, side by side on x86, never overlapping,
 * every one owned by the pool, also across chunks and for a block size that is no multiple of the alignment.
 */
TEST(
  MemoryPool,
  BlocksArePlacedAndOwned
)
{
  constexpr std::size_t kBlockBytes = 2488;
  constexpr std::size_t kPerChunk = 64;
  moho::MemoryPool pool(kBlockBytes, kPerChunk);
  std::vector<char*> blocks;
  for (std::size_t i = 0; i < kPerChunk * 2 + 1; ++i) {
    blocks.push_back(static_cast<char*>(pool.Allocate()));
  }
  for (char* const block : blocks) {
    ASSERT_NE(block, nullptr);
    EXPECT_TRUE(pool.Owns(block));
    EXPECT_TRUE(pool.Owns(block + kBlockBytes - 1));
#if SCFA_ARCH_64BIT
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(block) % 64u, 0u);
#endif
    std::memset(block, 0x5A, kBlockBytes);
  }
  std::vector<char*> sorted = blocks;
  std::ranges::sort(sorted);
  for (std::size_t i = 1; i < sorted.size(); ++i) {
    EXPECT_GE(static_cast<std::size_t>(sorted[i] - sorted[i - 1]), kBlockBytes);
  }
  int outside = 0;
  EXPECT_FALSE(pool.Owns(&outside));

  // A freed block comes back first.
  char* const freed = blocks[kPerChunk];
  pool.Deallocate(freed);
  EXPECT_EQ(pool.Allocate(), freed);
}

/**
 * Chunks that come at mixed addresses, as in a game where several pools and everything else share one heap: every block
 * is owned by its own pool and by no other.
 */
TEST(
  MemoryPool,
  ChunksAtMixedAddressesAreOwned
)
{
  constexpr std::size_t kPools = 3;
  constexpr std::size_t kPerPool = 200;
  // Holes in the heap, freed from the lowest up: an allocator that hands out the last freed one first goes downwards.
  std::vector<void*> holes;
  std::vector<void*> between;
  for (std::size_t i = 0; i < 400; ++i) {
    holes.push_back(std::malloc(320));
    between.push_back(std::malloc(24));
  }
  std::ranges::sort(holes, std::less<void*>{});
  for (void* const hole : holes) {
    std::free(hole);
  }

  std::vector<moho::MemoryPool> pools;
  std::vector<std::vector<char*>> blocks(kPools);
  for (std::size_t i = 0; i < kPools; ++i) {
    pools.emplace_back(256u, 1u); // one block to a chunk: each block shows where its chunk lies
  }
  for (std::size_t n = 0; n < kPerPool; ++n) {
    for (std::size_t i = 0; i < kPools; ++i) {
      blocks[i].push_back(static_cast<char*>(pools[i].Allocate()));
      ASSERT_NE(blocks[i].back(), nullptr);
      ASSERT_TRUE(pools[i].Owns(blocks[i].front())); // also between two chunks
    }
  }
  bool mixed = false;
  for (std::size_t i = 0; i < kPools; ++i) {
    mixed = mixed || !std::ranges::is_sorted(blocks[i], std::less<char*>{});
    for (const char* const block : blocks[i]) {
      for (std::size_t j = 0; j < kPools; ++j) {
        EXPECT_EQ(pools[j].Owns(block), i == j);
        EXPECT_EQ(pools[j].Owns(block + 255), i == j);
      }
    }
  }
  for (void* const separator : between) {
    std::free(separator);
  }
  if (!mixed) {
    GTEST_SKIP() << "this allocator handed out every chunk above the one before, so the order was not tested";
  }
}
