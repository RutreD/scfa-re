// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a run found and what it looked at. A run that could not judge says why; it never counts as passed.
#pragma once

#include "core/model/finding/Finding.h"
#include "core/rule/proof/Proof.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace architecture_guard
{
  enum class Obstacle : std::uint8_t
  {
    NoFiles,               ///< The tree has no file at all.
    NoRule,                ///< The program was put together without rules.
    NoModule,              ///< No file of the tree declares a module.
    NeededModule,          ///< A module that the caller asks for is not there.
    SameModuleName,        ///< Two modules are called alike.
    UnaskedModule,         ///< A module is there that the caller does not name, so nobody would miss it.
    MisspelledDeclaration, ///< A file is called like a declaration, but for the case of its letters.
    UnreadFile             ///< A file of a module cannot be read, or is no text.
  };

  struct Hindrance
  {
    Obstacle obstacle;
    std::string at; ///< The module or the file.

    bool operator==(const Hindrance&) const = default;
  };

  /**
   * Work, in counts: the same on every computer, whatever its speed.
   */
  struct Counts
  {
    std::size_t listed = 0;  ///< Files that the tree names.
    std::size_t looked = 0;  ///< Files of modules, whose state was asked for.
    std::size_t read = 0;    ///< Files whose text was read.
    std::size_t modules = 0; ///< Modules that were judged.
    std::size_t rules = 0;
    std::size_t samples = 0;
    std::size_t judged = 0; ///< Things that the rules looked at.
  };

  struct Outcome
  {
    std::vector<Finding> findings; ///< In the order of files and lines.
    std::vector<UnprovenRule> unproven;
    std::vector<Hindrance> hindrances;
    Counts counts;
  };

  enum class Result : std::uint8_t
  {
    Passed,
    Refused,
    NotJudged
  };

  inline Result ResultOf(
    const Outcome& outcome
  )
  {
    if (!outcome.unproven.empty() || !outcome.hindrances.empty()) {
      return Result::NotJudged;
    }
    return outcome.findings.empty() ? Result::Passed : Result::Refused;
  }
} // namespace architecture_guard
