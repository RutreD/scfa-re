// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Turns the text of a file into facts.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md#a-kind-of-check-with-its-language-facts-and-word
#pragma once

#include "core/facts/table/FactTable.h"
#include "core/model/names/NamePool.h"

#include <string_view>

namespace architecture_guard
{
  class LanguageReader
  {
  public:
    virtual ~LanguageReader() = default;
    /**
     * Whether this reader finds facts in the file at `path`. Each reader that says so reads it.
     */
    virtual bool Reads(std::string_view path) const = 0;
    /**
     * Puts an empty table on the shelf for each kind of facts that the reader finds.
     */
    virtual void Lay(FactShelf& facts) const = 0;
    virtual void Read(std::string_view text, FileId file, NamePool& names, FactShelf& facts) const = 0;
  };
} // namespace architecture_guard
