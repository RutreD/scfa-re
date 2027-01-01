// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/core/TypePool.h"

#include "moho/console/CConCommand.h"
#include "moho/core/MemoryPool.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace moho
{
  bool sim_TypePools = true;
  TConVar<bool> gTConVar_sim_TypePools(
    "sim_TypePools",
    "64-bit: tasks, commands, effects, decals, collision primitives, economy events and other often walked sim "
    "classes each come from their own dense pool of cache-line blocks (read once per class, at its first object).",
    &sim_TypePools
  );

  namespace
  {
    class CSpin
    {
    public:
      explicit CSpin(
        std::atomic_flag& flag
      ) noexcept
        : mFlag(flag)
      {
        while (mFlag.test_and_set(std::memory_order_acquire)) {}
      }
      ~CSpin()
      {
        mFlag.clear(std::memory_order_release);
      }
      CSpin(const CSpin&) = delete;
      CSpin& operator=(const CSpin&) = delete;

    private:
      std::atomic_flag& mFlag;
    };

    /**
     * Blocks per chunk: about 64 KB of objects, at least 64 of them.
     */
    [[nodiscard]] std::size_t ChunkBlocks(
      const std::size_t blockSize
    ) noexcept
    {
      const std::size_t blocks = (64u * 1024u) / (blockSize == 0u ? 1u : blockSize);
      return blocks < 64u ? 64u : blocks;
    }
  } // namespace

  CTypePool::CTypePool(
    const std::size_t blockSize
  ) noexcept
    : CTypePool(blockSize, sim_TypePools, ChunkBlocks(blockSize))
  {}

  CTypePool::CTypePool(
    const std::size_t blockSize,
    const bool& wanted,
    const std::size_t chunkBlocks
  ) noexcept
    : mBlockSize(blockSize)
    , mWanted(&wanted)
    , mChunkBlocks(chunkBlocks)
  {}

  void* CTypePool::Allocate(
    const std::size_t size
  )
  {
    if (size == mBlockSize) {
      std::size_t refused = 0; // told without the lock: a game that ends there would leave the others spinning on it
      {
        const CSpin lock(mLock);
        if (mState < 0) {
          if (*mWanted) {
            const scfa::WithRefusalRule throwing{scfa::RefusalRule()};
            try {
              mPool = new MemoryPool(mBlockSize, mChunkBlocks);
            } catch (const scfa::MemoryRefused& refusal) {
              refused = refusal.Bytes();
            }
          }
          if (refused == 0) { // else the next request asks again
            mState = mPool != nullptr ? 1 : 0;
          }
        }
        if (mState == 1) {
          if (void* const block = mPool->Allocate()) {
            return block;
          }
          refused = size;
        }
      }
      if (refused != 0) {
        scfa::MemoryRefused::Throw(refused);
      }
    }
    return ::operator new(size);
  }

  void CTypePool::Free(
    void* const block
  ) noexcept
  {
    if (block == nullptr) {
      return;
    }
    {
      const CSpin lock(mLock);
      if (mState == 1 && mPool->Owns(block)) {
        mPool->Deallocate(block);
        return;
      }
    }
    ::operator delete(block);
  }
} // namespace moho
