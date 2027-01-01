// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/readers/declaration/DeclarationReader.h"

#include "core/facts/kinds/declaration-lines/DeclarationLineFact.h"
#include "core/facts/table/FactTable.h"
#include "core/model/declaration-text/DeclarationText.h"
#include "core/model/names/NamePool.h"
#include "core/model/paths/Paths.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace architecture_guard
{
  bool DeclarationReader::Reads(
    const std::string_view path
  ) const
  {
    return LastNameOf(path) == kDeclarationFile;
  }

  void DeclarationReader::Lay(
    FactShelf& facts
  ) const
  {
    facts.Table<DeclarationLineFact>();
  }

  void DeclarationReader::Read(
    std::string_view text,
    const FileId file,
    NamePool& names,
    FactShelf& facts
  ) const
  {
    if (constexpr std::string_view kByteOrderMark = "\xef\xbb\xbf"; text.starts_with(kByteOrderMark)) {
      text.remove_prefix(kByteOrderMark.size());
    }
    auto& lines = facts.Table<DeclarationLineFact>();
    for (int line = 1; !text.empty(); ++line) {
      const auto end = std::min(text.find_first_of("\r\n"), text.size());
      if (const auto said = WithoutComment(text.substr(0, end)); !said.empty()) {
        lines.Add(file, {names.Keep(said), line});
      }
      text.remove_prefix(end);
      text.remove_prefix(text.starts_with("\r\n") ? 2 : std::min<std::size_t>(1, text.size()));
    }
  }
} // namespace architecture_guard
