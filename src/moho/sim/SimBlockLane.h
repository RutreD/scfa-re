// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <utility>
#include <vector>

#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimThreadRole.h"

namespace moho
{
  /**
   * x64 only: which formation is "the same" as one a unit remembers. Each formation and projectile has a number, from a
   * list on the sim thread that hands out the last returned number first. 11-bone pose arrays, `unsigned int` storage
   * and the list of a step's new decals take numbers from it too.
   *
   * A unit keeps its formation's number until its next motion tick (`SInfoCache::mFormationNumber`), and
   * `IsSameFormationLayerWith` compares numbers. So a unit whose formation is gone counts as in the formation that got
   * the number next: the game's rules depend on that, as x86 compares addresses, which its allocator reuses.
   *
   * Tested in the x86 allocator: with cache trims off and every other object of the class moved out, 26901494 and
   * 26906026 still pass; without pose arrays they fail at the same beat and hash as a list of formations and
   * projectiles, and without projectiles too 26916583 fails at beat 4900.
   *
   * The memory comes from the general allocator: a number never depends on an address or on which thread frees what.
   * Other threads never touch the list; a number they take is new, and one they return is dropped.
   *
   * The sim thread frees no pose array there (27064121, ticks 7378 to 7381), so pose arrays take numbers and don't
   * return them. `IdPool`'s `BVIntSet` words take numbers as well and hold them while they live, and so does the list
   * of a step's new decals, which leaves the sim with its number (26992801, tick 4139).
   *
   * No function here catches refused memory: a lost number would change the game on one computer alone, so it ends.
   *
   * GUARDED(sim-parity): whether a unit's formation is "the same" as one that is gone does not depend on memory.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/order/threads-and-memory.md#memory-that-comes-back
   * - **Differs:** the 32-bit game compares addresses, and its allocator gives a freed one out again. Every other
   *   allocator does so in its own way.
   * - **Right:** the 32-bit game's answer.
   * - **Use:** moho::SimBlockLane's numbers.
   * - **Never:** a comparison with the address of an object that may be gone.
   * - **Test:** BlockLane.TheNextFormationCountsAsTheOneFreedLast
   */
  class SimBlockLane
  {
  public:
    using Number = std::uint64_t;
    static constexpr Number kNone = 0u;

    /**
     * The last returned number, or one never used before.
     */
    [[nodiscard]] static Number Take() noexcept
    {
      if (OnList()) {
        std::vector<Number>& numbers = Numbers();
        if (!numbers.empty()) {
          const Number number = numbers.back();
          numbers.pop_back();
          return number;
        }
      }
      return New();
    }

    static void Return(
      const Number number
    ) noexcept
    {
      if (OnList()) {
        Numbers().push_back(number);
      }
    }

    /**
     * Added in our engine implementation: pose arrays this thread makes while one exists take no number, as the pose
     * update that makes them has taken it already (`POSE_UpdateManipulators`).
     */
    class CNumberTaken
    {
    public:
      CNumberTaken() noexcept
      {
        tNumberTaken = true;
      }

      ~CNumberTaken()
      {
        tNumberTaken = false;
      }

      CNumberTaken(const CNumberTaken&) = delete;
      CNumberTaken& operator=(const CNumberTaken&) = delete;
    };

    /**
     * `Skip` for an 11-bone pose array.
     */
    static void SkipForPoseArray() noexcept
    {
      if (!tNumberTaken) {
        Skip();
      }
    }

    /**
     * Drops the last returned number: something that is never compared took it (an 11-bone pose array, a table array).
     */
    static void Skip() noexcept
    {
      if (OnList()) {
        std::vector<Number>& numbers = Numbers();
        if (!numbers.empty()) {
          numbers.pop_back();
        }
      }
    }

    /**
     * `count` decals are new in this step. As in the 32-bit game's list of them, the sixth place takes a number, and
     * the seventh decal gives it back. The count is that of the sim, not of what this player sees or a load sends
     * again.
     */
    static void NoteNewDecals(
      const std::size_t count
    ) noexcept
    {
      if (count > 4u) {
        const Number number = Take();
        if (count > 6u) {
          Return(number);
        }
      }
    }

    /**
     * Memory for an object with room for its number in front (`NumberOf`).
     */
    [[nodiscard]] static void* AllocateObject(
      const std::size_t size
    )
    {
      return static_cast<std::byte*>(::operator new(size + kHeaderBytes)) + kHeaderBytes;
    }

    static void FreeObject(
      void* const object
    ) noexcept
    {
      ::operator delete(static_cast<std::byte*>(object) - kHeaderBytes);
    }

    /**
     * The number of an object whose memory is from `AllocateObject`.
     */
    [[nodiscard]] static Number NumberOf(
      const void* const object
    ) noexcept
    {
      Number number = kNone;
      std::memcpy(&number, static_cast<const std::byte*>(object) - kHeaderBytes, sizeof(number));
      return number;
    }

    static void SetNumber(
      void* const object,
      const Number number
    ) noexcept
    {
      std::memcpy(static_cast<std::byte*>(object) - kHeaderBytes, &number, sizeof(number));
    }

    /**
     * While a keyframe loads the list stands still, so it only notes the storage: `AdoptHeldNumbers`
     * gives it the saved number.
     */
    static void NoteStorageAllocated(
      const void* const storage,
      const std::size_t bytes
    ) noexcept
    {
      if (bytes <= 768u || bytes > 896u || !IsSimThread()) {
        return;
      }
      const bool restoring = gSimKeyframeRestoring.load(std::memory_order_relaxed);
      AddHeld(HeldNumber{storage, bytes, restoring ? kNone : Take()});
    }

    /**
     * Whether `NoteStorageFreed` has anything to do for `storage`: it may hold a number. Any thread, while the sim's
     * thread neither takes nor returns one.
     */
    [[nodiscard]] static bool MayHoldNumber(
      const void* const storage
    ) noexcept
    {
      return HeldFilterSlot(storage) != 0u;
    }

    /**
     * An empty list frees null: it must not find a number that a load left without storage (`AdoptHeldNumbers`), as
     * the running game has no such entry.
     */
    static void NoteStorageFreed(
      const void* const storage
    ) noexcept
    {
      // This runs for every free of `unsigned int` storage, and nearly none of it holds a number.
      if (storage == nullptr || !IsSimThread() || HeldFilterSlot(storage) == 0u) {
        return;
      }
      std::vector<HeldNumber>& held = Held();
      for (std::size_t i = held.size(); i != 0u; --i) {
        if (held[i - 1u].storage == storage) {
          --HeldFilterSlot(storage);
          const Number number = held[i - 1u].number;
          held[i - 1u] = held.back();
          held.pop_back();
          Return(number);
          return;
        }
      }
    }

    /**
     * Added in our engine implementation (replay keyframes): the list is game state, as the next object of any of the
     * three kinds takes its last number.
     */
    [[nodiscard]] static const std::vector<Number>& FreeNumbers() noexcept
    {
      return Numbers();
    }

    /**
     * Added in our engine implementation (issue #779): takes the list out and leaves it empty, for a sim that must
     * not change the next game's list. Only while no sim runs.
     */
    [[nodiscard]] static std::vector<Number> TakeFreeNumbers() noexcept
    {
      return std::exchange(Numbers(), {});
    }

    /**
     * Replaces the list and drops the held numbers. Only while no sim runs.
     */
    static void SetFreeNumbers(
      std::vector<Number> numbers
    ) noexcept
    {
      Numbers() = std::move(numbers);
      for (const Number number : Numbers()) {
        NoteUsed(number);
      }
      Held().clear();
      std::memset(HeldFilterSlots(), 0, kHeldFilterSlots * sizeof(std::uint32_t));
    }

    /**
     * A number of the saved game: the new ones start after it.
     */
    static void NoteUsed(
      const Number number
    ) noexcept
    {
      Number next = NextNumber().load(std::memory_order_relaxed);
      while (next <= number && !NextNumber().compare_exchange_weak(next, number + 1u, std::memory_order_relaxed)) {}
    }

    /**
     * For an exact save: the number that a live storage holds.
     */
    [[nodiscard]] static Number HeldBy(
      const void* const storage
    ) noexcept
    {
      const std::vector<HeldNumber>& held = Held();
      for (std::size_t i = held.size(); storage != nullptr && i != 0u; --i) {
        if (held[i - 1u].storage == storage) {
          return held[i - 1u].number;
        }
      }
      return kNone;
    }

    /**
     * In an exact load: storage that was just made holds the number it had in the saved game, or none.
     */
    static void SetHeldBy(
      const void* const storage,
      const Number number
    ) noexcept
    {
      std::vector<HeldNumber>& held = Held();
      if (held.empty() || held.back().storage != storage) {
        return;
      }
      if (number != kNone) {
        held.back().number = number;
        NoteUsed(number);
      } else {
        --HeldFilterSlot(storage);
        held.pop_back();
      }
    }

    struct HeldNumber
    {
      const void* storage;
      std::size_t bytes;
      Number number;
    };

    [[nodiscard]] static const std::vector<HeldNumber>& HeldNumbers() noexcept
    {
      return Held();
    }

    /**
     * After the load of a save without `gSimArchiveHasLaneState`: each storage it noted gets a saved number of its
     * size. Which one is by order, as the storage has no name in the save. Saved numbers left over stay held, as a unit
     * can remember them.
     */
    static void AdoptHeldNumbers(
      std::vector<HeldNumber> saved
    ) noexcept
    {
      for (HeldNumber& held : Held()) {
        if (held.number != kNone) {
          continue;
        }
        for (HeldNumber& candidate : saved) {
          if (candidate.number != kNone && candidate.bytes == held.bytes) {
            held.number = std::exchange(candidate.number, kNone);
            break;
          }
        }
        if (held.number == kNone) {
          held.number = New();
        }
      }
      for (const HeldNumber& candidate : saved) {
        if (candidate.number != kNone) {
          AddHeld(HeldNumber{nullptr, candidate.bytes, candidate.number});
        }
      }
    }

  private:
    static inline thread_local bool tNumberTaken = false;

    /**
     * In front of an object; keeps the object's alignment.
     */
    static constexpr std::size_t kHeaderBytes = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
    static_assert(kHeaderBytes >= sizeof(Number));

    static constexpr std::size_t kHeldFilterSlots = 1uz << 16u;

    [[nodiscard]] static bool OnList() noexcept
    {
      return IsSimThread() && !gSimKeyframeRestoring.load(std::memory_order_relaxed);
    }

    /**
     * 64 bits: a billion a second would last 580 years.
     */
    [[nodiscard]] static Number New() noexcept
    {
      return NextNumber().fetch_add(1u, std::memory_order_relaxed);
    }

    [[nodiscard]] static std::atomic<Number>& NextNumber() noexcept
    {
      static std::atomic<Number> sNext{1u};
      return sNext;
    }

    /**
     * Held entries per hash of their storage: zero means no entry has it, and a shared slot only costs a walk.
     */
    [[nodiscard]] static std::uint32_t* HeldFilterSlots() noexcept
    {
      static std::uint32_t sSlots[kHeldFilterSlots] = {};
      return sSlots;
    }

    [[nodiscard]] static std::uint32_t& HeldFilterSlot(
      const void* const storage
    ) noexcept
    {
      const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(storage);
      return HeldFilterSlots()[((address >> 4u) ^ (address >> 20u)) & (kHeldFilterSlots - 1u)];
    }

    static void AddHeld(
      const HeldNumber& entry
    )
    {
      Held().push_back(entry);
      ++HeldFilterSlot(entry.storage);
    }

    [[nodiscard]] static std::vector<HeldNumber>& Held() noexcept
    {
      static std::vector<HeldNumber> sHeld;
      return sHeld;
    }

    [[nodiscard]] static std::vector<Number>& Numbers() noexcept
    {
      static std::vector<Number> sNumbers;
      return sNumbers;
    }
  };
} // namespace moho

#endif
