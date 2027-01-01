// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The program's own files in memory, where a fault can be planted, and its declaration as a second reader sees it.
#pragma once

#include "project-in-memory/ProjectInMemory.h"
#include "project-on-disk/WatchedFiles.h"

#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace architecture_guard
{
  inline const std::string kOwnRoot = "tools/architecture-guard/";

  inline RunInMemory OwnTree()
  {
    static const auto files = [] {
      std::map<std::string, std::string> read;
      for (const auto& path : WatchedFilesBelow(kOwnRoot)) {
        read[path] = TextOfWatched(path);
      }
      return read;
    }();
    RunInMemory run;
    for (const auto& [path, text] : files) {
      run.tree.Write(path, text);
    }
    return run;
  }

  /**
   * The parts and what each may use, read by a few lines of their own: when they and the program's reader disagree, one
   * of the two is wrong.
   */
  struct DeclaredParts
  {
    std::vector<std::string> parts;
    std::map<std::string, std::set<std::string>> uses;
    std::map<std::string, std::string> header; ///< The first one that the part offers.
  };

  inline DeclaredParts PartsOf(
    const std::string& text
  )
  {
    DeclaredParts declared;
    std::set<std::string> ofLayer;
    std::set<std::string>* uses = nullptr;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
      std::istringstream said(line.substr(0, line.find('#')));
      std::string word;
      std::string value;
      said >> word;
      if (word == "layer") {
        ofLayer.clear();
        uses = &ofLayer;
      } else if (word == "part") {
        said >> value;
        declared.parts.push_back(value);
        uses = &(declared.uses[value] = ofLayer);
      } else if (word == "use") {
        while (said >> value) {
          uses->insert(value);
        }
      } else if (word == "public" && said >> value) {
        declared.header.try_emplace(declared.parts.back(), value);
      }
    }
    return declared;
  }
} // namespace architecture_guard
