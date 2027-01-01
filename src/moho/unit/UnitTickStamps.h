// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "platform/PlatformDefines.h"
#include "scfa/core/containers/Rect2.h"

/**
 * Added in our engine implementation (sim_UnitTicksAhead, 64-bit, `UnitTickAhead.h`): while unit ticks computed ahead
 * wait for their turn, whoever changes something such a tick may have read says so here. A tick that read a stamped
 * object is dropped and runs as before. Every call costs one thread-local test outside of that time, and on every
 * thread but the one that runs the units' turns.
 */
namespace moho
{
  class CScriptObject;
  class Entity;

#if SCFA_ARCH_64BIT // sim_UnitTicksAhead
  /**
   * Where this thread is with the unit ticks. Only the thread that runs the units' turns ever leaves `Off`.
   */
  enum class EUnitTicksAhead : std::uint8_t
  {
    Off,
    Compared,  // sim_UnitComputeCheck: each unit's tick is computed in its turn and compared with the ordinary one
    Noting,    // the units' turns run, and their order is noted for the next tick
    Prepared,  // so they do, and ticks computed ahead wait for theirs
    Navigators // sim_NavigatorsAhead: the armies tick, with answers for the navigators (NavigatorsAhead.h)
  };
  inline constinit thread_local EUnitTicksAhead tUnitTicksAhead = EUnitTicksAhead::Off;
  /**
   * How many units moved on the ground in the ordinary ticks of this step (sim thread). This one add is all a unit's
   * turn does for sim_UnitTicksAhead while too few units move.
   */
  inline constinit std::size_t gUnitsMoved = 0u;

  [[nodiscard]] inline bool UNIT_TicksPrepared() noexcept
  {
    return tUnitTicksAhead == EUnitTicksAhead::Prepared;
  }

  /**
   * Whether anything worked out ahead wants the notes below.
   */
  [[nodiscard]] inline bool UNIT_WantsNotes() noexcept
  {
    return tUnitTicksAhead >= EUnitTicksAhead::Prepared;
  }

  /**
   * The functions behind the notes keep the registers of their caller, which then pays one compare for a note while
   * no tick is computed ahead, and saves nothing for it.
   */
  namespace unit_ticks_detail
  {
    [[gnu::noinline, clang::preserve_most]] void StampOwn(const Entity& entity) noexcept;
    [[gnu::noinline, clang::preserve_most]] void StampSeen(const Entity& entity) noexcept;
    [[gnu::noinline, clang::preserve_most]] void StampGone(const Entity& entity) noexcept;
    [[gnu::noinline, clang::preserve_most]] void StampObject(const void* object) noexcept;
    [[gnu::noinline, clang::preserve_most]] void StampStates(const void* states, std::uint64_t changed) noexcept;
    [[gnu::noinline, clang::preserve_most]] void StampShape(const Entity& entity) noexcept;
    [[gnu::noinline, clang::preserve_most]] void StampGround(const scfa::Rect2i& cells) noexcept;
    [[gnu::noinline, clang::preserve_most]] void StampScriptObject(const CScriptObject* const* slot) noexcept;
  } // namespace unit_ticks_detail

  /**
   * Something only `entity`'s own tick reads changed, and comparing the unit's plain values would not show it.
   */
  inline void UNIT_NoteOwnInput(
    const Entity& entity
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampOwn(entity);
    }
  }

  /**
   * Something changed that the ticks of units around `entity`, or in its formation, read of it.
   */
  inline void UNIT_NoteSeenInput(
    const Entity& entity
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampSeen(entity);
    }
  }

  /**
   * `entity` died or is about to be deleted.
   */
  inline void UNIT_NoteGone(
    const Entity& entity
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampGone(entity);
    }
  }

  /**
   * A formation, an order or an animation actor (`&CAniActor::mPoseEdited`) changed.
   */
  inline void UNIT_NoteInputObject(
    const void* const object
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampObject(object);
    }
  }

  /**
   * The bits `changed` of the unit states at `states` changed.
   */
  inline void UNIT_NoteStates(
    const void* const states,
    const std::uint64_t changed
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampStates(states, changed);
    }
  }

  /**
   * `entity`'s collision shape changed, or is about to go.
   */
  inline void UNIT_NoteShape(
    const Entity& entity
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampShape(entity);
    }
  }

  /**
   * Heights, terrain types or occupied cells changed in `cells`.
   */
  inline void UNIT_NoteGround(
    const scfa::Rect2i& cells
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampGround(cells);
    }
  }

  /**
   * A script call got hold of the object in `slot`: what it does with it is not known here, so its unit counts as
   * changed.
   */
  inline void UNIT_NoteScriptObject(
    const CScriptObject* const* const slot
  ) noexcept
  {
    if (UNIT_WantsNotes()) [[unlikely]] {
      unit_ticks_detail::StampScriptObject(slot);
    }
  }
#else
  inline void UNIT_NoteOwnInput(
    const Entity&
  ) noexcept
  {}
  inline void UNIT_NoteSeenInput(
    const Entity&
  ) noexcept
  {}
  inline void UNIT_NoteGone(
    const Entity&
  ) noexcept
  {}
  inline void UNIT_NoteInputObject(
    const void*
  ) noexcept
  {}
  inline void UNIT_NoteStates(
    const void*,
    std::uint64_t
  ) noexcept
  {}
  inline void UNIT_NoteShape(
    const Entity&
  ) noexcept
  {}
  inline void UNIT_NoteGround(
    const scfa::Rect2i&
  ) noexcept
  {}
  inline void UNIT_NoteScriptObject(
    const CScriptObject* const*
  ) noexcept
  {}
#endif
} // namespace moho
