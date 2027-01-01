// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <mutex>

#include "moho/core/MemoryPool.h"

namespace moho
{
  /**
   * Added in our engine implementation (sim_EntityPool, startup only): the switch's value when the first
   * entity is allocated.
   */
  extern bool sim_EntityPool;

  /**
   * Added in our engine implementation: Entity and its subclasses come from one free list per object size, so entities
   * of a type sit together in memory. `sim_EntityPool` is read once, at the first allocation, so every block is freed
   * the way it was allocated. A size with no pool, and every size with the switch off, uses the global allocator.
   * Projectiles never come here: they keep their own allocator (see Projectile::operator new).
   */
  class EntityPool
  {
  public:
    static EntityPool* sInstance;

  public:
    EntityPool();

    void* Allocate(std::size_t size);
    void Dellocate(void* ptr, std::size_t size) noexcept;

  private:
    [[nodiscard]] static bool Active() noexcept;

    MultiMemoryPool mPool;
    std::mutex mLock;
  };
} // namespace moho
