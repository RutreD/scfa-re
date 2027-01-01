// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "LuaRuntimeTypes.h"

#include <cstdint>

/**
 * Added in our engine implementation (lua_NameRecords, 64-bit): what a table read by a constant name needs of that
 * name, beside the constant itself. `t.name` used to go to the string for its hash first, which is a line of memory for
 * each name that a script uses, and only then to the table.
 *
 * `Proto::runConstants` is a copy of the constants for the interpreter, with a record for each in front of it, the
 * first one's last. It lies outside the memory that Lua counts and hands out, so no address in there changes, and it
 * isn't saved. The constants never change, and the function keeps their strings.
 *
 * A record also remembers the string that a read by its name gave last and that string's hash, for `t[Module.name]`,
 * where the next read uses it as key. That is a guess: a string freed since may have made room for another one at its
 * address. So a key is only ever found by comparing it in the table, and one that isn't found is looked up again with
 * the hash that the string itself has.
 */
namespace lua::name_records
{
  struct SRecord
  {
    std::uint32_t name; // the string's address as arena bits; 0: not a name, or the switch was off
    std::uint32_t hash;
    std::uint32_t value; // the string that was read by this name last, 0: none
    std::uint32_t valueHash;
  };

  [[nodiscard]] inline SRecord& Of(
    LuaPlus::TObject* const runConstants,
    const int index
  ) noexcept
  {
    return reinterpret_cast<SRecord*>(runConstants)[-1 - index];
  }

#if INTPTR_MAX != INT32_MAX // lua_NameRecords
  /**
   * For a function whose constants are complete.
   */
  void Make(Proto* proto);
  void Free(Proto* proto) noexcept;
#else
  inline void Make(
    Proto*
  )
  {}
  inline void Free(
    Proto*
  ) noexcept
  {}
#endif
} // namespace lua::name_records
