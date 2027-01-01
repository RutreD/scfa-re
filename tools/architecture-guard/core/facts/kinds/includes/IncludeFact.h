// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// One line of a source that takes in another file.
#pragma once

#include "core/model/names/NamePool.h"

#include <string_view>
#include <tuple>

namespace architecture_guard
{
  struct IncludeFact
  {
    static constexpr std::string_view kKind = "include";

    Name path; ///< As it is written. Empty when nobody can read which file it is: a macro names it, or `#include_next`.
    int line;
    bool angled = false; ///< In `<>`: the compiler does not look beside the file then.

    auto Fields()
    {
      return std::tie(path, line, angled);
    }
  };
} // namespace architecture_guard
