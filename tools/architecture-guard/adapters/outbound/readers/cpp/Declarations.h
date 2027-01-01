// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Reads the declarations of namespaces, and in bodies those that begin with `extern` or an attribute.
#pragma once

#include "adapters/outbound/readers/cpp/CppToken.h"

#include <span>

namespace architecture_guard
{
  class OutsideReach;

  /**
   * Tells `reach` each declaration without its body that reaches outside, and what is defined. No macro is followed.
   * Where the preprocessor chooses, each way is read as if it were the only one.
   * @param macro Whose body `code` is, or null. Nobody knows here in which namespace it is used, so what it declares is
   *              told by its name. A name that comes from its parameters stays unknown.
   */
  void ReadDeclarations(std::span<const Token> code, const MacroHead* macro, OutsideReach& reach);
} // namespace architecture_guard
