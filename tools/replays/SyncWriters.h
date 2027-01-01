// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/940

// Which functions of the game's Lua write a key of `Sync`, and whether the router runs them with a player's focus
// (src/remote/SyncPolicy.h, kSyncWriters): for a key whose content depends on the player and that no route explains.

#include "Files.h"

#include <cstddef>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::replays
{
  /**
   * A line of the game's Lua, counted from 1.
   */
  struct LuaPlace
  {
    std::string file;
    std::size_t line = 0;

    auto operator<=>(const LuaPlace&) const = default;
  };
  [[nodiscard]] std::string TextOf(const LuaPlace& place);

  /**
   * The game's Lua, with who calls whom. The interface's files are in it, but nobody looks there: they run on a
   * player's computer.
   */
  class LuaSource
  {
  public:
    using Texts = std::map<std::string, std::string>; ///< by path: `lua/sim/unit.lua`

    LuaSource() = default;
    explicit LuaSource(const Texts& texts);

    [[nodiscard]] bool Empty() const
    {
      return files_.empty();
    }
    /**
     * The function with a name that the line is in, the innermost one; `(main chunk)` when it is in none.
     */
    [[nodiscard]] std::string FunctionAt(const LuaPlace& place) const;
    /**
     * The functions that call one of the name <function>, each with a place. A thread is known by the field that it is
     * kept in: `self.Field = ForkThread(self.Function)`.
     */
    [[nodiscard]] std::map<std::string, LuaPlace> CallersOf(std::string_view function) const;
    /**
     * The lines that write each of <keys>: `Sync.K = `, `Sync.K[...] = `, `Sync['K'] = `, `table.insert(Sync.K, ...)`,
     * and a local name for `Sync.K` that is assigned to in the lines behind it.
     */
    [[nodiscard]] std::map<std::string, std::set<LuaPlace>> WritersOf(const std::set<std::string>& keys) const;

  private:
    struct File
    {
      std::vector<std::string> lines;
      std::vector<std::string> functions; ///< that each line is in
    };
    void AddCalls(const std::string& path, const File& file);

    std::map<std::string, File> files_;
    std::map<std::string, std::map<std::string, LuaPlace>, std::less<>> callers_; ///< by the called function
  };

  /**
   * The Lua files of a folder or of an archive (.nx2, .scd, .zip), by their paths in lower case.
   */
  [[nodiscard]] LuaSource::Texts ReadLua(const fs::path& path);

  /**
   * What the router covers, by name (remote::CoveredSyncWriters).
   */
  using Covered = std::map<std::string, std::string, std::less<>>;
  [[nodiscard]] Covered CoveredByTheRouter();

  /**
   * How the router covers <function>: by itself, or through one that calls it, <depth> calls away at most. Empty when
   * it does not.
   */
  [[nodiscard]] std::string
  CoverageOf(const LuaSource& lua, const Covered& covered, const std::string& function, int depth = 2);
} // namespace scfa::replays
