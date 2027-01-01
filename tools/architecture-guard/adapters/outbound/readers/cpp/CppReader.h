// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Reads C and C++ in one pass over the text: what a file includes, the words of its code, and where it reaches outside
// code without a header. It follows no include and no macro.
#pragma once

#include "application/ports/outbound/LanguageReader.h"

namespace architecture_guard
{
  class CppReader final : public LanguageReader
  {
  public:
    bool Reads(std::string_view path) const override;
    void Lay(FactShelf& facts) const override;
    void Read(std::string_view text, FileId file, NamePool& names, FactShelf& facts) const override;
  };
} // namespace architecture_guard
