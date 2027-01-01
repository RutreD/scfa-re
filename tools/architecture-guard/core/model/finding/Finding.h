// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a rule refuses, as a record. The sentence for people is made from it by the adapter that writes for people.
#pragma once

#include <compare>
#include <string>

namespace architecture_guard
{
  struct Finding
  {
    std::string file;
    int line = 1;
    std::string rule;
    std::string refusal; ///< Which of the rule's refusals.
    std::string subject; ///< Who does it: a part, a layer, a module or a word.
    std::string object;  ///< What it reaches for.

    auto operator<=>(const Finding&) const = default;
    bool operator==(const Finding&) const = default;
  };
} // namespace architecture_guard
