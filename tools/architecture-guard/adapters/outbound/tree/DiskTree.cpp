// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/tree/DiskTree.h"

#include "adapters/outbound/tree/FileState.h"

#include <algorithm>
#include <fstream>
#include <istream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>

namespace architecture_guard
{
  DiskTree::DiskTree(
    std::filesystem::path root,
    std::vector<std::string> names
  )
    : root_(std::move(root))
    , names_(std::move(names))
  {}

  std::filesystem::path DiskTree::Place(
    const std::string& path
  ) const
  {
    return root_ / std::filesystem::path(std::u8string(path.begin(), path.end())); // git writes UTF-8 everywhere
  }

  std::vector<std::string> DiskTree::Names()
  {
    return names_;
  }

  FileSight DiskTree::Look(
    const std::string& path
  )
  {
    const auto place = Place(path);
    const auto status = std::filesystem::symlink_status(place);
    if (!std::filesystem::exists(status)) {
      return {FileKind::Gone, {}};
    }
    // Windows has more kinds of links than the library knows by name; all of them are no plain file.
    return std::filesystem::is_regular_file(status) ? FileSight{FileKind::Plain, StateOfFile(place)}
                                                    : FileSight{FileKind::Link, {}};
  }

  std::optional<std::string> DiskTree::Text(
    const std::string& path
  )
  {
    std::ifstream file(Place(path), std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), {}};
    return file.is_open() && !file.bad() ? std::optional(std::move(text)) : std::nullopt;
  }

  std::vector<std::string> NamesFrom(
    std::istream& names
  )
  {
    std::vector<std::string> files;
    for (std::string name; std::getline(names, name, '\0');) {
      if (names.eof()) {
        throw std::runtime_error("the list of files ends in the middle of `" + name + "`");
      }
      if (!name.empty()) {
        files.push_back(std::move(name));
      }
    }
    std::ranges::sort(files);
    files.erase(std::ranges::unique(files).begin(), files.end());
    return files;
  }
} // namespace architecture_guard
