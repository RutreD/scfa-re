// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A type of a namespace that the file defines, or that it only names as one: `class A;`, `void b(struct A&);`.
#pragma once

#include "core/model/names/NamePool.h"

#include <string_view>
#include <tuple>

namespace architecture_guard
{
  struct TypeFact
  {
    static constexpr std::string_view kKind = "type";

    Name name; ///< With its namespaces.
    int line;
    bool defined;

    auto Fields()
    {
      return std::tie(name, line, defined);
    }
  };
} // namespace architecture_guard
