// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

// Added in our engine implementation, server mode (plan WP6.1, M0.4): headless
// `--sync-writers <file>`. Attributes every write to the sim's Lua `Sync` table to the Lua call
// site that made it.
//
// Lua 5.0 hooks fire on calls, returns, lines and counts, not on table writes, so the attribution
// uses metamethods: a `__newindex` on `Sync` (its keys are cleared every beat by `ResetSyncTable`,
// so each beat's first write to a key passes through it), one on every table stored under a key
// (the persistent `AIBrainData`, `UnitData`, `ReleaseIds`, `Reclaim` and each beat's new ones),
// and a `table.insert` wrapper for appends to those tables (which bypass metamethods). Each one
// records the key and its caller's `source:line`; a write made from C++ (no Lua caller) is
// recorded as such, and writes of nil are not counted. Every table in the sim shares a default
// metatable (empty in the game's Lua); a recorded table gets a copy of it with the `__newindex`.
// They are installed on the sim thread at the start of the first beat whose state has `Sync`
// (`moho::gSimBeforeBeat`), so writes made during session setup, before the first beat, are not
// seen. Every new key after that is seen (a top-level key's first write each beat, each new entry
// of a stored table); an overwrite of an existing entry is not.

namespace scfa::headless
{
  class CSyncWriters
  {
  public:
    /**
     * Sets the sim's before-beat hook that installs the recorder; call before the sim runs.
     */
    void Enable();

    /**
     * Writes "key<TAB>writes<TAB>call site" lines, sorted, and returns a one-line summary.
     */
    [[nodiscard]] std::string Write(const std::string& path) const;
  };
} // namespace scfa::headless
