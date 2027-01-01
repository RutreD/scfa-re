// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A line that takes in or begins a module of the language, not a file.
#pragma once

#include "core/model/names/NamePool.h"

#include <string_view>
#include <tuple>

namespace architecture_guard
{
  struct LanguageModuleFact
  {
    static constexpr std::string_view kKind = "language-module";

    Name what; ///< The words of the line that say so.
    int line;

    auto Fields()
    {
      return std::tie(what, line);
    }
  };
} // namespace architecture_guard
