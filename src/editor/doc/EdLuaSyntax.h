// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace scfa::editor
{
  /**
   * What a piece of Lua text is, for colouring it (the Script Editor).
   */
  enum class LuaSpanKind
  {
    Plain,
    Keyword,  // and, local, function, if ...
    Constant, // true, false, nil
    String,   // '...', "...", [[...]]
    Comment,
    Number,
    Call,     // a name called: Foo( or obj:Foo(
    Engine,   // the game's globals the map scripts use: ScenarioInfo, ScenarioUtils, import, LOG, ForkThread ...
    Operator, // punctuation and operators
  };

  struct LuaSpan
  {
    std::size_t start = 0;
    std::size_t end = 0;
    LuaSpanKind kind = LuaSpanKind::Plain;
  };

  /**
   * The text cut into coloured spans, in order and covering it (a span may run over lines: long comments and strings).
   */
  std::vector<LuaSpan> LuaSpans(const std::string& text);
} // namespace scfa::editor
