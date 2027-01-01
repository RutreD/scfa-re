// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// All that a rule may look at: one module's declaration, its files, and the facts of those files with each include
// already led to the file that it means. It is worked out once for a module, and every rule reads the same rows.
#pragma once

#include "core/facts/table/FactTable.h"
#include "core/model/declaration/Declaration.h"
#include "core/model/names/NamePool.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace architecture_guard
{
  struct ModuleFile
  {
    std::string path; ///< From the project's root.
    FileId id;        ///< Under which its facts stand on the shelf.
    bool link;        ///< A link in the file system, which shows a file of another place.
    bool read;        ///< Whether a reader knows its language.
    std::size_t part = kNone;
  };

  /**
   * What an include leads to.
   */
  enum class Reach : std::uint8_t
  {
    OwnFile,
    Outside,
    Unreadable, ///< Nobody can read which file the line names.
    Unclear,    ///< More than one file of the module fits, and the search paths of a compiler choose.
    Shortened   ///< No file from here, but a file of the module ends so: only a compiler's search path knows.
  };

  struct Inclusion
  {
    std::size_t from; ///< Which file.
    std::size_t to;   ///< Which file, for OwnFile and Shortened.
    Name path;
    int line;
    Reach reach;
  };

  /**
   * A file of the module that an inclusion may mean: one row for an OwnFile, more for an Unclear one.
   */
  struct Fit
  {
    std::size_t inclusion;
    std::size_t file;
  };

  /**
   * A declaration by hand whose other side does not lie in the same part.
   */
  struct OutsideLink
  {
    std::size_t from; ///< Which file.
    Name what;
    int line;
    bool named;                ///< Whether `what` tells it from every other one.
    std::size_t owner = kNone; ///< The part that defines it, or kNone when it lies outside the module.
  };

  struct ModuleEvidence
  {
    const Declaration& declaration;
    std::span<const Word> words; ///< Those that the rules bring.
    const NamePool& names;
    const FactShelf& facts;
    std::vector<ModuleFile> files; ///< By their paths.
    std::vector<Inclusion> inclusions;
    std::vector<Fit> fits;
    std::vector<OutsideLink> outsideLinks;

    const Part& PartOf(
      const std::size_t file
    ) const
    {
      return declaration.parts[files[file].part];
    }
  };

  /**
   * `files` are those below the module's root, but for its declaration.
   */
  ModuleEvidence EvidenceOf(
    const Declaration& declaration,
    std::span<const Word> words,
    const NamePool& names,
    const FactShelf& facts,
    std::vector<ModuleFile> files
  );
} // namespace architecture_guard
