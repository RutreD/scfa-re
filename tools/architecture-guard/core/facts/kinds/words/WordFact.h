// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A name or a word of a text in the code of a file, once for each file. Words of comments are none.
#pragma once

#include "core/model/names/NamePool.h"

#include <string_view>
#include <tuple>

namespace architecture_guard
{
  struct WordFact
  {
    static constexpr std::string_view kKind = "word";

    Name word;
    int line;  ///< The first one.
    bool text; ///< Whether it stands in a text only, and is no name.

    auto Fields()
    {
      return std::tie(word, line, text);
    }
  };
} // namespace architecture_guard
