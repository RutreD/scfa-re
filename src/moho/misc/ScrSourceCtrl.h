// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

namespace moho
{
  class ScrFileCtrl;

  /**
   * The debugger's open sources, Dear ImGui tabs since issue #413 (Draw).
   */
  class ScrSourceCtrl
  {
  public:
    ScrSourceCtrl();

    ~ScrSourceCtrl();

    ScrSourceCtrl(const ScrSourceCtrl&) = delete;
    ScrSourceCtrl& operator=(const ScrSourceCtrl&) = delete;

    /**
     * Selects the file's page, or loads it into a new one; false when it can't be read.
     */
    bool Open(const fa::string& fileName);

    void Close(const fa::string& fileName);

    void CloseCurrent();

    void ReloadAll();

    [[nodiscard]] fa::string GetCurrentFileName() const;

    void FindFirst(const fa::string& text);
    void FindNext(const fa::string& text);
    void FindPrevious(const fa::string& text);

    void GotoLine(int line);

    void EnableBreakpoints(bool enable);

    void RemoveBreakpoint(const fa::string& fileName, int line);

    void RemoveAllBreakpoints();

    bool SetCursorLine(const fa::string& fileName, int line);

    void ClearCursor();

    /**
     * The tabs and the selected page.
     */
    void Draw();

    /**
     * Notebook::GetSelection: the selected page, -1 when none.
     */
    [[nodiscard]] int GetSelection() const
    {
      return mSelection;
    }

  public:
    fa::vector<ScrFileCtrl*> mPages;

  private:
    int mSelection = -1;
    /**
     * A selection made in code, which the tab bar is told on its next Draw.
     */
    int mSelectionRequest = -1;

    void SetSelection(int page);
    void DeletePage(int page);
  };
} // namespace moho
