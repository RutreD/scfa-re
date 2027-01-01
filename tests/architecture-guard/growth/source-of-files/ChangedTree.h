// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Another place where files come from: a change that is not on the disk yet, over the files that are.
#pragma once

#include "application/ports/outbound/SourceTree.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace architecture_guard::growth
{
  class ChangedTree final : public SourceTree
  {
  public:
    /**
     * @param change The new text of each file that is written, and nothing for one that is deleted.
     */
    ChangedTree(
      SourceTree& before,
      std::map<std::string, std::optional<std::string>> change
    )
      : before_(before)
      , change_(std::move(change))
    {}

    std::vector<std::string> Names() override
    {
      const auto known = before_.Names();
      std::set<std::string> names(known.begin(), known.end());
      for (const auto& [path, text] : change_) {
        text ? static_cast<void>(names.insert(path)) : static_cast<void>(names.erase(path));
      }
      return {names.begin(), names.end()};
    }

    FileSight Look(
      const std::string& path
    ) override
    {
      return change_.contains(path) ? FileSight{FileKind::Plain, {}} : before_.Look(path); // no state: never kept
    }

    std::optional<std::string> Text(
      const std::string& path
    ) override
    {
      const auto changed = change_.find(path);
      return changed == change_.end() ? before_.Text(path) : changed->second;
    }

  private:
    SourceTree& before_;
    std::map<std::string, std::optional<std::string>> change_;
  };
} // namespace architecture_guard::growth
