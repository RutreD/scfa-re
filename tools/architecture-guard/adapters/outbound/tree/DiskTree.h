// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A project on the disk. Which files belong to it, the caller says: that is what git knows.
#pragma once

#include "application/ports/outbound/SourceTree.h"

#include <filesystem>
#include <iosfwd>
#include <string>
#include <vector>

namespace architecture_guard
{
  class DiskTree final : public SourceTree
  {
  public:
    /**
     * @param names From `root`, as `NamesFrom` returns them.
     */
    DiskTree(std::filesystem::path root, std::vector<std::string> names);
    std::vector<std::string> Names() override;
    FileSight Look(const std::string& path) override;
    std::optional<std::string> Text(const std::string& path) override;

  private:
    std::filesystem::path Place(const std::string& path) const;

    std::filesystem::path root_;
    std::vector<std::string> names_;
  };

  /**
   * The names that `git ls-files -z` wrote, each once and in order.
   * @throws std::runtime_error When the last one is cut off, for then others may be missing too.
   */
  std::vector<std::string> NamesFrom(std::istream& names);
} // namespace architecture_guard
