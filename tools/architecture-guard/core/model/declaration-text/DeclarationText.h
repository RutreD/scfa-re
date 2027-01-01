// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The language of the declaration: which line names a layer or a part, and whom the lines below it are about.
#pragma once

#include "core/model/declaration/Declaration.h"

#include <span>
#include <string>
#include <string_view>

namespace architecture_guard
{
  /**
   * The name of the file that makes the folder it lies in a module.
   */
  constexpr std::string_view kDeclarationFile = "architecture.module";

  struct DeclarationLine
  {
    std::string_view text; ///< Without its comment and the spaces around it; never empty.
    int line;
  };

  /**
   * The declaration that `lines` make. It refuses nothing: a word that nobody knows, one without a value or one that
   * stands in a wrong place is kept as an entry, for the rules to find.
   */
  Declaration DeclarationFrom(std::string_view file, std::span<const DeclarationLine> lines);

  /**
   * `line` without its comment and the spaces around it.
   */
  std::string_view WithoutComment(std::string_view line);
} // namespace architecture_guard
