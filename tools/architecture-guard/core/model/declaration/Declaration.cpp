// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/model/declaration/Declaration.h"

#include "core/model/paths/Paths.h"

#include <algorithm>

namespace architecture_guard
{
  namespace
  {
    bool Says(
      const Declaration& declaration,
      const Owner owner,
      const std::size_t at,
      const std::string_view word,
      const std::string_view value
    )
    {
      return std::ranges::any_of(declaration.entries, [&](const Entry& entry) {
        return entry.owner == owner && entry.at == at && entry.word == word && entry.value == value;
      });
    }
  } // namespace

  std::size_t PartIn(
    const Declaration& declaration,
    const std::string_view folder
  )
  {
    const auto part = std::ranges::find(declaration.parts, folder, &Part::folder);
    return part == declaration.parts.end() ? kNone : static_cast<std::size_t>(part - declaration.parts.begin());
  }

  bool Permits(
    const Declaration& declaration,
    const std::size_t part,
    const std::string_view word,
    const std::string_view value
  )
  {
    return Says(declaration, Owner::Part, part, word, value) ||
      (declaration.parts[part].layer != kNone && SaysOfLayer(declaration, declaration.parts[part].layer, word, value));
  }

  bool SaysOfLayer(
    const Declaration& declaration,
    const std::size_t layer,
    const std::string_view word,
    const std::string_view value
  )
  {
    return Says(declaration, Owner::Layer, layer, word, value);
  }

  std::string_view InModule(
    const Declaration& declaration,
    const std::string_view path
  )
  {
    return PathWithin(path, declaration.root);
  }
} // namespace architecture_guard
