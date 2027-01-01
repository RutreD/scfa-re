// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "SourceLines.h"

#include <string>
#include <string_view>

/**
 * Every C and C++ file of the project carries the project's license line among its first five lines.
 *
 * A new file starts with it, after the `// scfa-re: ...` line. Only dependencies/ is skipped. A file that came from
 * someone else's work and carries our changes (the Lua and LuaPlus headers under src/lua/luaplus, the math functions
 * ported from musl in src/legacy/math/Libm.cpp) has the line too, above its own notice, which stays. A generated file
 * gets the line from its generator.
 */
namespace scfa::gates::license
{
  inline constexpr std::string_view kLine =
    "// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later";

  /**
   * Whether the file is a C or C++ file of the project's own, by its path from the root.
   */
  [[nodiscard]] bool Covers(std::string_view path);

  /**
   * Whether the line is among the text's first ones, whatever its line ends are.
   */
  [[nodiscard]] bool HasLine(std::string_view text);

  /**
   * The files without the line: all that git tracks below <root>, or <file> alone when it is not "".
   */
  [[nodiscard]] source::Finds Check(System& system, const std::string& root, const std::string& file);
} // namespace scfa::gates::license
