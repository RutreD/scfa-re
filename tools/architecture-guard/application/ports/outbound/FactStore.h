// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Keeps the facts of files between two runs, so that an unchanged file is not read again. Verdicts are never kept.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md#a-store
#pragma once

#include "core/facts/table/FactTable.h"
#include "core/model/names/NamePool.h"

#include <memory>
#include <span>
#include <string>

namespace architecture_guard
{
  struct KeptFile
  {
    std::string path;
    std::string state; ///< Of FileSight, never empty.
    FileId id;
  };

  /**
   * What one check recalls: it puts the facts on the shelf, and the names into the pool, that it was opened for.
   */
  class FactSession
  {
  public:
    virtual ~FactSession() = default;
    /**
     * Puts the facts of `file` on the shelf, when they are kept for exactly this state.
     */
    virtual bool Recall(const KeptFile& file) = 0;
  };

  class FactStore
  {
  public:
    virtual ~FactStore() = default;
    /**
     * Each check opens a session of its own, so that nothing of an earlier check is used in it. `names` and `facts` may
     * refer to texts of the store afterwards, so the store outlives both.
     * @param facts Has the table of each kind that a reader finds. What is kept and does not fit them counts as nothing
     *              kept, for every file.
     */
    virtual std::unique_ptr<FactSession> Open(NamePool& names, FactShelf& facts) = 0;
    /**
     * Keeps the facts of `files`, and of no others.
     */
    virtual void Keep(std::span<const KeptFile> files, const NamePool& names, const FactShelf& facts) = 0;
  };
} // namespace architecture_guard
