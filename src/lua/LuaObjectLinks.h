// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (lua_GcUpdate): the list of a root state's LuaObjects, whose newest is in front.
// A sim collection signs every LuaObject it read. Unlinking a signed one, or giving it another value where it is,
// tells the next collection what it named; one with another value goes to the front, where the new ones are. So that
// collection reads the new ones only. The sign is the lowest bit of the back link: a value is copied whole, and would
// take a sign beside it along. 32-bit builds have no lua_GcUpdate, and sign nothing.
//
// The new ones, unsigned, stand before the collection's marker, all behind it are signed. So what follows a LuaObject
// has the same sign as it, or is the marker, and a back link is handed on as it is, without a look at the neighbour:
// that one is seldom in the cache.

#include <cstdint>

#include "lua/LuaObject.h"
#include "moho/sim/SimThreadRole.h"

namespace lua::object_links
{
  using LuaPlus::LuaObject;

  inline constexpr bool kSigns = sizeof(void*) == 8u;
  inline constexpr std::uintptr_t kSign = kSigns ? 1u : 0u;

  /**
   * Takes a signed `object` off its list and tells the next collection what it named (LuaGcUpdate.inl). The sim's
   * thread. A call of its own, as nearly every LuaObject goes in the step it came in, unsigned.
   */
  void UnlinkSigned(LuaObject& object) noexcept;

  [[nodiscard]] inline bool IsSigned(
    const LuaObject& object
  ) noexcept
  {
    return (reinterpret_cast<std::uintptr_t>(object.m_prev) & kSign) != 0u;
  }

  inline void Sign(
    LuaObject& object
  ) noexcept
  {
    object.m_prev = reinterpret_cast<LuaObject**>(reinterpret_cast<std::uintptr_t>(object.m_prev) | kSign);
  }

  /**
   * The link that points at `object`.
   */
  [[nodiscard]] inline LuaObject** BackLink(
    const LuaObject& object
  ) noexcept
  {
    return reinterpret_cast<LuaObject**>(reinterpret_cast<std::uintptr_t>(object.m_prev) & ~kSign);
  }

  /**
   * Puts `object`, unsigned, in front of the list that begins at `*first`, whose first one has no sign.
   */
  inline void LinkInFront(
    LuaObject& object,
    LuaObject** const first
  ) noexcept
  {
    LuaObject* const next = *first;
    __builtin_assume((reinterpret_cast<std::uintptr_t>(first) & kSign) == 0u);
    object.m_next = next;
    *first = &object;
    next->m_prev = &object.m_next;
    object.m_prev = first;
  }

  /**
   * Takes `object` off its list. Its links and value stay as they are.
   */
  inline void Unlink(
    LuaObject& object
  ) noexcept
  {
    if (IsSigned(object)) [[unlikely]] {
      UnlinkSigned(object);
      return;
    }
    LuaObject* const next = object.m_next;
    LuaObject** const link = object.m_prev;
    *link = next;
    next->m_prev = link;
  }

  /**
   * Comes before every store into the value of a linked LuaObject. No collection may run between the two.
   */
  inline void BeforeNewValue(
    LuaObject& object
  ) noexcept
  {
    if (IsSigned(object)) [[unlikely]] {
      MOHO_ASSERT_NOT_SIM_WORKER("LuaObject used-object list");
      UnlinkSigned(object);
      LinkInFront(object, &object.m_state->m_headObject.m_next);
    }
  }
} // namespace lua::object_links
