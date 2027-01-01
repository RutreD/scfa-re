// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/ScrSourceCtrl.h"

#include <algorithm>

#include "scfa/core/containers/String.h"
#include "moho/misc/ScrFileCtrl.h"
#include "moho/misc/StartupHelpers.h"

#include "imgui.h"

namespace
{

  /**
   * The std::find_if predicate for a page by its file. Holds its own copy of
   * the name; find_if and _Find_if take it by value.
   */
  struct ScrFileCtrlHasPath
  {
    explicit ScrFileCtrlHasPath(
      const fa::string& sourcePath
    )
      : mSourcePath(sourcePath)
    {}

    bool operator()(
      const moho::ScrFileCtrl* const page
    ) const
    {
      return mSourcePath == page->mSourcePath;
    }

    fa::string mSourcePath;
  };
} // namespace

moho::ScrSourceCtrl::ScrSourceCtrl()
  : mPages()
{}

/**
 * The notebook destroyed its pages with itself.
 */
moho::ScrSourceCtrl::~ScrSourceCtrl()
{
  for (ScrFileCtrl* const page : mPages) {
    delete page;
  }
  mPages.clear();
}

void moho::ScrSourceCtrl::SetSelection(
  const int page
)
{
  mSelection = page;
  mSelectionRequest = page;
}

/**
 * The notebook's DeletePage: the page goes, and the selection moves to a neighbour.
 */
void moho::ScrSourceCtrl::DeletePage(
  const int page
)
{
  delete mPages[page];
  const int remaining = static_cast<int>(mPages.size()) - 1;
  if (mSelection >= remaining) {
    mSelection = remaining - 1;
  }
  mSelectionRequest = mSelection;
}

bool moho::ScrSourceCtrl::Open(
  const fa::string& fileName
)
{
  const fa::vector<ScrFileCtrl*>::iterator existing =
    std::find_if(mPages.begin(), mPages.end(), ScrFileCtrlHasPath(fileName));
  if (existing == mPages.end()) {
    ScrFileCtrl* const page = new ScrFileCtrl();
    if (!page->Load(fileName)) {
      delete page;
      return false;
    }
    mPages.push_back(page);
    SetSelection(static_cast<int>(mPages.size()) - 1);
    return true;
  }

  SetSelection(static_cast<int>(existing - mPages.begin()));
  return true;
}

void moho::ScrSourceCtrl::Close(
  const fa::string& fileName
)
{
  const fa::vector<ScrFileCtrl*>::iterator page =
    std::find_if(mPages.begin(), mPages.end(), ScrFileCtrlHasPath(fileName));
  if (page != mPages.end()) {
    DeletePage(static_cast<int>(page - mPages.begin()));
    mPages.erase(page);
  }
}

void moho::ScrSourceCtrl::CloseCurrent()
{
  const int selection = GetSelection();
  if (selection > -1) {
    DeletePage(selection);
    mPages.erase(mPages.begin() + selection);
  }
}

void moho::ScrSourceCtrl::ReloadAll()
{
  for (fa::vector<ScrFileCtrl*>::iterator page = mPages.begin(); page != mPages.end(); ++page) {
    (*page)->Load((*page)->mSourcePath);
  }
}

fa::string moho::ScrSourceCtrl::GetCurrentFileName() const
{
  const int selection = GetSelection();
  if (selection > -1) {
    return mPages[selection]->mSourcePath;
  }
  return fa::string();
}

void moho::ScrSourceCtrl::FindFirst(
  const fa::string& text
)
{
  const int selection = GetSelection();
  if (selection > -1) {
    mPages[selection]->FindFirst(text);
  }
}

void moho::ScrSourceCtrl::FindNext(
  const fa::string& text
)
{
  const int selection = GetSelection();
  if (selection > -1) {
    mPages[selection]->FindNext(text);
  }
}

void moho::ScrSourceCtrl::FindPrevious(
  const fa::string& text
)
{
  const int selection = GetSelection();
  if (selection > -1) {
    mPages[selection]->FindPrevious(text);
  }
}

void moho::ScrSourceCtrl::GotoLine(
  const int line
)
{
  const int selection = GetSelection();
  if (selection > -1) {
    mPages[selection]->GotoLine(line);
  }
}

void moho::ScrSourceCtrl::EnableBreakpoints(
  const bool enable
)
{
  for (fa::vector<ScrFileCtrl*>::iterator page = mPages.begin(); page != mPages.end(); ++page) {
    (*page)->EnableBreakpoints(enable);
  }
}

void moho::ScrSourceCtrl::RemoveBreakpoint(
  const fa::string& fileName,
  const int line
)
{
  const fa::vector<ScrFileCtrl*>::iterator page =
    std::find_if(mPages.begin(), mPages.end(), ScrFileCtrlHasPath(fileName));
  if (page != mPages.end()) {
    (*page)->RemoveBreakpoint(line);
  }
}

void moho::ScrSourceCtrl::RemoveAllBreakpoints()
{
  for (fa::vector<ScrFileCtrl*>::iterator page = mPages.begin(); page != mPages.end(); ++page) {
    (*page)->RemoveAllBreakpoints();
  }
}

bool moho::ScrSourceCtrl::SetCursorLine(
  const fa::string& fileName,
  const int line
)
{
  ClearCursor();

  const fa::vector<ScrFileCtrl*>::iterator page =
    std::find_if(mPages.begin(), mPages.end(), ScrFileCtrlHasPath(scfa::STR_ToLower(fileName.c_str())));
  if (page == mPages.end()) {
    return false;
  }

  SetSelection(static_cast<int>(page - mPages.begin()));
  return (*page)->SetCursorLine(line);
}

void moho::ScrSourceCtrl::ClearCursor()
{
  for (fa::vector<ScrFileCtrl*>::iterator page = mPages.begin(); page != mPages.end(); ++page) {
    (*page)->ClearCursor();
  }
}

/**
 * The notebook's tabs, each named by the file's base name (FILE_Base, as AddPage was given it),
 * and the selected page.
 */
void moho::ScrSourceCtrl::Draw()
{
  if (!ImGui::BeginTabBar("##sources", ImGuiTabBarFlags_FittingPolicyScroll)) {
    return;
  }
  for (int index = 0; index < static_cast<int>(mPages.size()); ++index) {
    ScrFileCtrl* const page = mPages[static_cast<std::size_t>(index)];
    const fa::string label = FILE_Base(page->mSourcePath.c_str(), false);
    ImGui::PushID(page);
    const ImGuiTabItemFlags flags = mSelectionRequest == index ? ImGuiTabItemFlags_SetSelected : 0;
    if (ImGui::BeginTabItem(label.c_str(), nullptr, flags)) {
      if (mSelectionRequest < 0) {
        mSelection = index;
      }
      page->Draw();
      ImGui::EndTabItem();
    }
    ImGui::PopID();
  }
  mSelectionRequest = -1;
  ImGui::EndTabBar();
}
