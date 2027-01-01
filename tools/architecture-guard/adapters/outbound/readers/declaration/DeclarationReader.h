// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Reads the lines of a module's declaration.
#pragma once

#include "application/ports/outbound/LanguageReader.h"

namespace architecture_guard
{
  class DeclarationReader final : public LanguageReader
  {
  public:
    bool Reads(std::string_view path) const override;
    void Lay(FactShelf& facts) const override;
    void Read(std::string_view text, FileId file, NamePool& names, FactShelf& facts) const override;
  };
} // namespace architecture_guard
