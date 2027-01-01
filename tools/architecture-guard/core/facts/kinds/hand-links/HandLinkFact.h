// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Something that reaches code outside the file without its header.
#pragma once

#include "core/model/names/NamePool.h"

#include <string_view>
#include <tuple>

namespace architecture_guard
{
  struct HandLinkFact
  {
    static constexpr std::string_view kKind = "hand-link";

    /**
     * The name with its namespaces, only the last one for what C sees. For a pragma its words, without space.
     */
    Name what;
    /**
     * With its namespaces for what C sees, too: its definition may stand there without saying `extern "C"` again.
     */
    Name whole;
    int line;
    bool named = true; ///< Whether `what` tells it from every other one, so that a declaration can permit it.
    bool function = false;

    auto Fields()
    {
      return std::tie(what, whole, line, named, function);
    }
  };
} // namespace architecture_guard
