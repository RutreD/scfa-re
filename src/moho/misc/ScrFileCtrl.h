// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/ScrFileLine.h"

namespace moho
{
  /**
   * One open Lua source in the debugger: its lines, each with its breakpoint and cursor marker,
   * the line number and the text. Double-clicking a line sets or clears its breakpoint, as
   * activating the list's row did.
   */
  class ScrFileCtrl
  {
  public:
    ScrFileCtrl();

    ~ScrFileCtrl();

    /**
     * Reads the file's lines through the VFS and marks its breakpoints. False when the name is
     * empty or the file can't be read.
     */
    bool Load(const fa::string& fileName);

    void Clear();

    /**
     * What they do: Select and show the first line holding `text`, the next one after the selected line, or the one
     * before it.
     */
    void FindFirst(const fa::string& text);
    void FindNext(const fa::string& text);
    void FindPrevious(const fa::string& text);

    void GotoLine(int line);

    void EnableBreakpoints(bool enable);

    void RemoveBreakpoint(int line);

    void RemoveAllBreakpoints();

    bool SetCursorLine(int line);

    void ClearCursor();

    /**
     * Sets a breakpoint on the line, or clears the one it has.
     */
    void ToggleBreakpoint(int index);

    /**
     * The lines, with the markers and the striped rows OnGetItemImage,
     * OnGetItemText and OnGetItemAttr gave the list.
     */
    void Draw();

  private:
    void LoadBreakpoints();

    /**
     * The selected row and showing it (SetItemState(.., LIST_STATE_SELECTED), EnsureVisible).
     */
    void SelectLine(int index);

  public:
    int mCursorLine;                // one-based, 0 when none
    fa::string mSourcePath;         // the mounted path the page shows
    fa::vector<ScrFileLine> mLines; // the file, one entry a line
    int mSelectedLine = -1;         // zero-based, -1 when none
    int mScrollToLine = -1;         // zero-based row to bring into view on the next Draw
  };
} // namespace moho
