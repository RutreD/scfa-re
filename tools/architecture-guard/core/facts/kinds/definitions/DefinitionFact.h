// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A function or variable of a namespace that the file defines. A declaration of it reaches no code outside.
#pragma once

#include "core/model/names/NamePool.h"

#include <string_view>
#include <tuple>

namespace architecture_guard
{
  struct DefinitionFact
  {
    static constexpr std::string_view kKind = "definition";

    Name name; ///< As `what` of a HandLinkFact.
    int line;
    bool byBrackets = false; ///< `a b(c);`, which defines a variable, or else only declares a function.

    auto Fields()
    {
      return std::tie(name, line, byBrackets);
    }
  };
} // namespace architecture_guard
