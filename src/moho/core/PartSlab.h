// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <new>

#include "platform/PlatformDefines.h"

namespace moho
{
  /**
   * Added in our engine implementation: whether a new unit places its parts in the block behind
   * it (64-bit builds).
   */
  extern bool sim_UnitParts;

  /**
   * Added in our engine implementation (`sim_UnitParts`, 64-bit): the parts a unit always uses (intel manager, intel
   * handles, motion, command queue) come from a block allocated with the unit, right behind it, so going from the unit
   * to a part lands next to memory already loaded. While a `CScope` is open on a thread, the classes marked
   * SCFA_PART_SLAB_ALLOCATED take their memory from it; every other time, and once it is full, from the heap. Each
   * block carries a small header saying which, so `Free` gives heap blocks back and leaves the others to the unit's
   * own release. Nothing reads the addresses, so where a part lives changes no result.
   */
  class CPartSlab
  {
  public:
    [[nodiscard]] static void* Allocate(std::size_t size);
    static void Free(void* block) noexcept;
    /**
     * Closes any scope left open on this thread (a script error that jumped past a scope's end); each sim tick starts
     * with it.
     */
    static void ResetThread() noexcept;
    /**
     * Closes the open scope if it moves `cursor` (its owner is going away).
     */
    static void ForgetCursor(char** cursor) noexcept;

    class CScope
    {
    public:
      /**
       * Opens `[next, end)` (null: none) on this thread; every allocation moves `next` itself.
       */
      CScope(char*& next, char* end) noexcept;
      ~CScope();
      CScope(const CScope&) = delete;
      CScope& operator=(const CScope&) = delete;

    private:
      char** mOuterCursor;
      char* mOuterEnd;
    };
  };
} // namespace moho

#if SCFA_ARCH_64BIT // sim_UnitParts
#define SCFA_PART_SLAB_ALLOCATED                                                                                       \
  static void* operator new(std::size_t size)                                                                          \
  {                                                                                                                    \
    return ::moho::CPartSlab::Allocate(size);                                                                          \
  }                                                                                                                    \
  static void operator delete(void* block) noexcept                                                                    \
  {                                                                                                                    \
    ::moho::CPartSlab::Free(block);                                                                                    \
  }                                                                                                                    \
  /* placement new stays visible next to the class's own */                                                            \
  static void* operator new(std::size_t, void* where) noexcept                                                         \
  {                                                                                                                    \
    return where;                                                                                                      \
  }                                                                                                                    \
  static void operator delete(void*, void*) noexcept {}
#define SCFA_PART_SLAB_FREE(block) ::moho::CPartSlab::Free(block)
/* raw storage for a marked class, freed by its own operator delete: `Type::operator new(sizeof(Type), ...)` */
#define SCFA_PART_SLAB_RAW_NEW(Type, ...) Type::operator new(sizeof(Type) __VA_OPT__(, ) __VA_ARGS__)
#else
#define SCFA_PART_SLAB_ALLOCATED
#define SCFA_PART_SLAB_FREE(block) ::operator delete(block)
#define SCFA_PART_SLAB_RAW_NEW(Type, ...) ::operator new(sizeof(Type) __VA_OPT__(, ) __VA_ARGS__)
#endif
