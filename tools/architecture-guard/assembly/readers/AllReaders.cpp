// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "assembly/readers/AllReaders.h"

#include "adapters/outbound/readers/cpp/CppReader.h"
#include "adapters/outbound/readers/declaration/DeclarationReader.h"

namespace architecture_guard
{
  std::vector<const LanguageReader*> AllReaders()
  {
    static const DeclarationReader declaration;
    static const CppReader cpp;
    return {&declaration, &cpp};
  }
} // namespace architecture_guard
