// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include "legacy/containers/Vector.h"
#include "moho/misc/ScrWatch.h"

namespace moho
{
  /**
   * The debugger's Locals and Globals: a Variable/Type/Value tree whose table rows open into
   * their fields the first time.
   */
  class ScrWatchCtrl
  {
  public:
    /**
     * An empty tree with the three columns at the widths given.
     */
    ScrWatchCtrl(int nameWidth, int typeWidth, int valueWidth);

    void Clear();

    /**
     * Shows `watches` as the top rows, sorted by name.
     */
    void Update(const fa::vector<ScrWatch>& watches);

    /**
     * The tree, its columns resizable; true when a column width changed this
     * frame, with the widths in `widths`.
     */
    bool Draw(const char* id, int widths[3]);

  private:
    struct Row
    {
      ScrWatch watch;
      fa::string type;
      fa::string value;
      bool listed = false; // its fields were added
      std::vector<std::unique_ptr<Row>> children;
    };

    static void AddWatch(std::vector<std::unique_ptr<Row>>& parent, const ScrWatch& watch);

    /**
     * Lists a table's fields under its row the first time it opens, sorted by name.
     */
    static void ListFields(Row& row);

    static void SortRows(std::vector<std::unique_ptr<Row>>& rows);
    void DrawRow(Row& row);

    std::vector<std::unique_ptr<Row>> mRows; // the hidden root's children
    int mWidths[3];
  };
} // namespace moho
