// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The heap for the engine's larger blocks (scfa/core/memory/LargePageRegion.h): blocks never overlap and keep their
// contents, freed neighbours become one block again, free memory goes back to the system, threads may share it; and
// the engine's allocator counts such a block the same when it is taken and freed.

#include "scfa/core/memory/LargePageRegion.h"
#include "scfa/core/utils/Global.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace
{
  constexpr std::size_t kMb = 1024u * 1024u;

  class LargePageRegion : public testing::Test
  {
  protected:
    void SetUp() override
    {
      if (!scfa::LargePageRegion::kSupported) {
        GTEST_SKIP() << "no range of 2 MB pages on this system";
      }
    }

    // The range stays reserved until the program ends, as the engine's does.
    scfa::LargePageRegion& mRegion = *new scfa::LargePageRegion;
  };

  struct Block
  {
    unsigned char* at;
    std::size_t bytes;
    unsigned char fill;
  };

  [[nodiscard]] Block Take(
    scfa::LargePageRegion& region,
    const std::size_t bytes,
    const unsigned char fill
  )
  {
    Block block{static_cast<unsigned char*>(region.Allocate(bytes)), bytes, fill};
    EXPECT_NE(block.at, nullptr);
    EXPECT_TRUE(region.Owns(block.at));
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(block.at) % 64u, 0u);
    EXPECT_GE(region.SizeOf(block.at), bytes);
    std::memset(block.at, fill, region.SizeOf(block.at));
    return block;
  }

  [[nodiscard]] bool Untouched(
    const scfa::LargePageRegion& region,
    const Block& block
  )
  {
    return std::all_of(block.at, block.at + region.SizeOf(block.at), [&block](const unsigned char byte) {
      return byte == block.fill;
    });
  }

  /**
   * Random requests and frees; every block is filled to its end and checked when it is freed.
   */
  void Exercise(
    scfa::LargePageRegion& region,
    const std::uint32_t seed,
    const int rounds,
    const std::size_t most
  )
  {
    std::mt19937 random(seed);
    std::vector<Block> live;
    for (int round = 0; round < rounds; ++round) {
      if (live.size() < 8u || (live.size() < 200u && random() % 2u == 0u)) {
        const std::size_t bytes = (std::size_t{4097u} << random() % 10u) + random() % 5000u;
        live.push_back(Take(region, std::min(bytes, most), static_cast<unsigned char>(random())));
      } else {
        const std::size_t at = random() % live.size();
        ASSERT_TRUE(Untouched(region, live[at]));
        region.Free(live[at].at);
        live[at] = live.back();
        live.pop_back();
      }
    }
    for (const Block& block : live) {
      ASSERT_TRUE(Untouched(region, block));
      region.Free(block.at);
    }
  }
} // namespace

TEST_F(
  LargePageRegion,
  BlocksKeepTheirContents
)
{
  for (std::uint32_t seed = 1; seed <= 20u; ++seed) {
    Exercise(mRegion, seed, 400, 4u * kMb);
    ASSERT_TRUE(mRegion.Consistent()) << seed;
  }
}

TEST_F(
  LargePageRegion,
  FreedNeighboursBecomeOneBlock
)
{
  std::vector<Block> blocks;
  for (int index = 0; index < 9; ++index) {
    blocks.push_back(Take(mRegion, kMb, 1u));
  }
  const std::size_t used = mRegion.UsedRangeBytes();
  for (const int index : {1, 3, 2, 5, 7, 6, 4}) { // each way a freed block can meet free neighbours
    mRegion.Free(blocks[static_cast<std::size_t>(index)].at);
    ASSERT_TRUE(mRegion.Consistent()) << index;
  }
  const Block joined = Take(mRegion, 7u * kMb, 2u);
  EXPECT_EQ(mRegion.UsedRangeBytes(), used);
  EXPECT_LT(blocks.front().at, joined.at);
  EXPECT_LT(joined.at, blocks.back().at);
  EXPECT_TRUE(Untouched(mRegion, blocks.front()));
  EXPECT_TRUE(Untouched(mRegion, blocks.back()));
  EXPECT_TRUE(mRegion.Consistent());
}

TEST_F(
  LargePageRegion,
  FreeMemoryGoesBack
)
{
  const std::size_t kept = scfa::LargePageRegion::kKeptFreeBytes;
  std::vector<Block> blocks;
  for (int index = 0; index < 40; ++index) {
    blocks.push_back(Take(mRegion, 10u * kMb, 3u));
  }
  for (std::size_t index = 0; index < blocks.size(); index += 2u) {
    mRegion.Free(blocks[index].at);
  }
  // Each of the 20 gaps may keep the part of a page at either end.
  EXPECT_LE(mRegion.KeptFreeBytes(), kept + 20u * 2u * scfa::LargePageRegion::kPageBytes);
  for (std::size_t index = 1; index < blocks.size(); index += 2u) {
    ASSERT_TRUE(Untouched(mRegion, blocks[index]));
    mRegion.Free(blocks[index].at);
  }
  EXPECT_LE(mRegion.KeptFreeBytes(), 2u * kept);
  EXPECT_TRUE(mRegion.Consistent());
  const Block again = Take(mRegion, 300u * kMb, 4u); // memory that went back can be used again
  EXPECT_TRUE(Untouched(mRegion, again));
  mRegion.Free(again.at);
  EXPECT_LE(mRegion.KeptFreeBytes(), 2u * kept);
}

TEST_F(
  LargePageRegion,
  EqualBlocksBeginOnDifferentLines
)
{
  // Blocks whose equal places share a cache set push each other out: 64 sets of 64 bytes, 8 or more lines each.
  std::set<std::uintptr_t> sets;
  for (int index = 0; index < 16; ++index) {
    sets.insert(reinterpret_cast<std::uintptr_t>(mRegion.Allocate(kMb)) % 4096u);
  }
  EXPECT_EQ(sets.size(), 16u);
}

TEST_F(
  LargePageRegion,
  RefusesWhatTheRangeCannotHold
)
{
  EXPECT_EQ(mRegion.Allocate(scfa::LargePageRegion::kReserveBytes), nullptr);
  EXPECT_EQ(mRegion.Allocate(static_cast<std::size_t>(-1)), nullptr);
  std::vector<void*> blocks;
  for (void* block = nullptr; (block = mRegion.Allocate(1024u * kMb)) != nullptr;) {
    blocks.push_back(block); // never touched
  }
  EXPECT_EQ(blocks.size(), scfa::LargePageRegion::kReserveBytes / (1024u * kMb) - 1u);
  EXPECT_TRUE(mRegion.Consistent());
  for (void* const block : blocks) {
    mRegion.Free(block);
  }
  EXPECT_TRUE(mRegion.Consistent());
  EXPECT_NE(mRegion.Allocate(4096u * kMb), nullptr);
}

TEST_F(
  LargePageRegion,
  ThreadsShareIt
)
{
  std::vector<std::jthread> threads;
  for (std::uint32_t seed = 1; seed <= 4u; ++seed) {
    threads.emplace_back([this, seed] {
      Exercise(mRegion, seed, 3000, 64u * 1024u);
    });
  }
  threads.clear();
  EXPECT_TRUE(mRegion.Consistent());
}

TEST_F(
  LargePageRegion,
  TheEngineCountsABlockTheSameBothWays
)
{
#if __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: the thread sanitizer keeps its own operator new, which nothing counts";
#endif
  const auto inUse = [] {
    scfa::HeapStats stats{};
    scfa::GetHeapInfo(&stats);
    return stats.inUse;
  };
  const std::size_t before = inUse();
  {
    const auto block = std::make_unique_for_overwrite<unsigned char[]>(3u * kMb);
    [[maybe_unused]] static unsigned char* volatile seen; // else the compiler may leave out a block that nobody reads
    seen = block.get();
    const std::size_t during = inUse();
    EXPECT_GE(during - before, 3u * kMb);
    EXPECT_LT(during - before, 3u * kMb + 64u * 1024u);
  }
  for (int round = 0; round < 64; ++round) { // blocks with unused bytes at their end
    ::operator delete(::operator new(5100u));
  }
  EXPECT_LT(inUse() - before + 1024u, 2048u); // what the small blocks of this function change
}

TEST_F(
  LargePageRegion,
  TheEnginesAlignedBlocksKeepTheirAlignment
)
{
  for (const std::size_t alignment : {32u, 64u, 128u, 4096u}) {
    for (const std::size_t bytes : {100u, 4097u, 70000u, 3000000u}) {
      void* const block = ::operator new(bytes, std::align_val_t{alignment});
      EXPECT_EQ(reinterpret_cast<std::uintptr_t>(block) % alignment, 0u) << alignment << ' ' << bytes;
      std::memset(block, 6, bytes);
      ::operator delete(block, std::align_val_t{alignment});
    }
  }
}
