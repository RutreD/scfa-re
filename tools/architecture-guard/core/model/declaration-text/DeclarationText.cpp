// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/model/declaration-text/DeclarationText.h"

#include "core/model/paths/Paths.h"

#include <algorithm>

namespace architecture_guard
{
  namespace
  {
    constexpr std::string_view kSpaces = " \t\r";

    std::string_view Trimmed(
      const std::string_view text
    )
    {
      const auto first = text.find_first_not_of(kSpaces);
      return first == std::string_view::npos ? std::string_view{}
                                             : text.substr(first, text.find_last_not_of(kSpaces) - first + 1);
    }

    /**
     * Where a duty of the owner named last belongs, or null when that owner has one already.
     */
    std::string* PlaceOfDuty(
      Declaration& declaration,
      const Owner owner,
      const std::size_t at
    )
    {
      auto& duty = owner == Owner::Part ? declaration.parts[at].duty
        : owner == Owner::Layer         ? declaration.layers[at].duty
                                        : declaration.duty;
      return duty.empty() ? &duty : nullptr;
    }
  } // namespace

  std::string_view WithoutComment(
    const std::string_view line
  )
  {
    return Trimmed(line.substr(0, line.find('#')));
  }

  Declaration DeclarationFrom(
    const std::string_view file,
    const std::span<const DeclarationLine> lines
  )
  {
    Declaration declaration;
    declaration.file = file;
    declaration.root = FolderOf(file);
    Owner owner = Owner::Module;
    std::size_t at = 0;
    for (const auto& [text, line] : lines) {
      const auto space = std::min(text.find_first_of(kSpaces), text.size());
      const auto word = text.substr(0, space);
      auto rest = Trimmed(text.substr(space));
      const bool one = !rest.empty() && rest.find_first_of(kSpaces) == std::string_view::npos;
      if (word == "module" && one && line == lines.front().line) {
        declaration.module = rest;
      } else if (word == "layer" && one) {
        owner = Owner::Layer;
        at = declaration.layers.size();
        declaration.layers.push_back({std::string(rest), line, {}});
      } else if (word == "part" && one) {
        owner = Owner::Part;
        at = declaration.parts.size();
        const auto layer = declaration.layers.empty() ? kNone : declaration.layers.size() - 1;
        declaration.parts.push_back({std::string(rest), line, layer, {}});
      } else if (auto* duty = word == "duty" && !rest.empty() ? PlaceOfDuty(declaration, owner, at) : nullptr) {
        *duty = rest;
      } else {
        do {
          const auto end = std::min(rest.find_first_of(kSpaces), rest.size());
          declaration.entries.push_back({std::string(word), std::string(rest.substr(0, end)), line, owner, at});
          rest = Trimmed(rest.substr(end));
        } while (!rest.empty());
      }
    }
    return declaration;
  }
} // namespace architecture_guard
