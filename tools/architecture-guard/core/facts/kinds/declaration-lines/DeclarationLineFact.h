// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A line of the declaration of a module, so that an unchanged one is not read again.
#pragma once

#include "core/model/names/NamePool.h"

#include <string_view>
#include <tuple>

namespace architecture_guard
{
  struct DeclarationLineFact
  {
    static constexpr std::string_view kKind = "declaration-line";

    Name text;
    int line;

    auto Fields()
    {
      return std::tie(text, line);
    }
  };
} // namespace architecture_guard
