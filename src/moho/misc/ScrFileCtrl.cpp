// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/ScrFileCtrl.h"

#include <algorithm>
#include <string>

#include "imgui.h"

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"
#include "moho/misc/CVirtualFileSystem.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/ScrBreakpoint.h"
#include "moho/misc/ScrDebugHooks.h"

namespace
{
  /**
   * ScrFileLine::mMarkerState is the row's image; -1 shows none. Draw paints them as
   * shapes.
   */
  constexpr int kNoMarker = -1;
  constexpr int kCursorMarker = 0;
  constexpr int kCursorOnBreakpointMarker = 1;
  constexpr int kCursorOnDisabledBreakpointMarker = 2;
  constexpr int kBreakpointMarker = 3;
  constexpr int kDisabledBreakpointMarker = 4;

  /**
   * The marker column's picture: a red disc for a breakpoint (hollow when disabled), a yellow
   * arrow for the cursor, over it when both.
   */
  void DrawMarker(
    const int marker,
    const ImVec2 origin,
    const float height
  )
  {
    if (marker == kNoMarker) {
      return;
    }
    ImDrawList* const drawList = ImGui::GetWindowDrawList();
    const float radius = height * 0.32f;
    const ImVec2 centre(origin.x + radius + 2.0f, origin.y + height * 0.5f);
    const ImU32 red = IM_COL32(220, 40, 40, 255);
    if (marker == kBreakpointMarker || marker == kCursorOnBreakpointMarker) {
      drawList->AddCircleFilled(centre, radius, red);
    } else if (marker == kDisabledBreakpointMarker || marker == kCursorOnDisabledBreakpointMarker) {
      drawList->AddCircle(centre, radius, red, 0, 1.5f);
    }
    if (marker == kCursorMarker || marker == kCursorOnBreakpointMarker || marker == kCursorOnDisabledBreakpointMarker) {
      const float left = origin.x + 2.0f;
      const float top = origin.y + height * 0.2f;
      const float bottom = origin.y + height * 0.8f;
      drawList->AddTriangleFilled(
        ImVec2(left, top),
        ImVec2(left, bottom),
        ImVec2(left + height * 0.6f, origin.y + height * 0.5f),
        IM_COL32(255, 220, 40, 255)
      );
    }
  }
} // namespace

moho::ScrFileCtrl::ScrFileCtrl()
  : mCursorLine(0)
  , mSourcePath()
  , mLines()
{}

moho::ScrFileCtrl::~ScrFileCtrl() = default;

/**
 * Reads the script through the file system's memory map (see the changed in our engine implementation in the body) and
 * lists one row per line.
 */
bool moho::ScrFileCtrl::Load(
  const fa::string& fileName
)
{
  Clear();
  if (fileName.empty()) {
    return false;
  }

  fa::string diskPath;
  (void)DISK_GetVFS()->FindFile(&diskPath, fileName.c_str(), nullptr);
  if (diskPath.empty()) {
    return false;
  }

  // The file is read the way the Lua loader reads it (DISK_MemoryMapFile). The lines are split as getline
  // split them: no carriage return, and a last line without a newline dropped. A line of 1024 characters or
  // more is cut there.
  const scfa::MemBuffer<const char> file = DISK_MemoryMapFile(diskPath.c_str());
  if (file.mBegin == nullptr) {
    return false;
  }

  constexpr std::size_t kMaxLineLength = 1023;
  int lineNumber = 1;
  const char* lineStart = file.mBegin;
  for (const char* cursor = file.mBegin; cursor != file.mEnd; ++cursor) {
    if (*cursor != '\n') {
      continue;
    }
    std::size_t length = static_cast<std::size_t>(cursor - lineStart);
    if (length > 0 && lineStart[length - 1] == '\r') {
      --length;
    }
    const std::string line(lineStart, std::min(length, kMaxLineLength));
    mLines.push_back(ScrFileLine(lineNumber++, line.c_str()));
    lineStart = cursor + 1;
  }

  mSourcePath = fileName;
  LoadBreakpoints();
  return true;
}

void moho::ScrFileCtrl::Clear()
{
  mLines.clear();
  mCursorLine = 0;
  mSelectedLine = -1;
  mScrollToLine = -1;
}

void moho::ScrFileCtrl::SelectLine(
  const int index
)
{
  mSelectedLine = index;
  mScrollToLine = index;
}

void moho::ScrFileCtrl::FindFirst(
  const fa::string& text
)
{
  const int lineCount = static_cast<int>(mLines.size());
  bool found = false;
  for (int index = 0; !found && index < lineCount; ++index) {
    found = mLines[index].mSourceText.find(text.c_str(), 0, text.size()) != fa::string::npos;
    if (found) {
      SelectLine(index);
    }
  }
}

void moho::ScrFileCtrl::FindNext(
  const fa::string& text
)
{
  const int selected = mSelectedLine;
  if (selected < 0) {
    return;
  }

  const int lineCount = static_cast<int>(mLines.size());
  bool found = false;
  for (int index = selected + 1; !found && index < lineCount; ++index) {
    found = mLines[index].mSourceText.find(text.c_str(), 0, text.size()) != fa::string::npos;
    if (found) {
      SelectLine(index);
    }
  }
}

void moho::ScrFileCtrl::FindPrevious(
  const fa::string& text
)
{
  const int selected = mSelectedLine;
  if (selected < 0) {
    return;
  }

  bool found = false;
  for (int index = selected - 1; !found && index > -1; --index) {
    found = mLines[index].mSourceText.find(text.c_str(), 0, text.size()) != fa::string::npos;
    if (found) {
      SelectLine(index);
    }
  }
}

void moho::ScrFileCtrl::GotoLine(
  const int line
)
{
  const int index = line - 1;
  if (index > -1 && index < static_cast<int>(mLines.size())) {
    SelectLine(index);
  }
}

void moho::ScrFileCtrl::EnableBreakpoints(
  const bool enable
)
{
  const int lineCount = static_cast<int>(mLines.size());
  for (int index = 0; index < lineCount; ++index) {
    ScrFileLine& fileLine = mLines[index];
    switch (fileLine.mMarkerState) {
    case kCursorOnBreakpointMarker:
    case kCursorOnDisabledBreakpointMarker:
      fileLine.mMarkerState = enable ? kCursorOnBreakpointMarker : kCursorOnDisabledBreakpointMarker;
      break;
    case kBreakpointMarker:
    case kDisabledBreakpointMarker:
      fileLine.mMarkerState = enable ? kBreakpointMarker : kDisabledBreakpointMarker;
      break;
    }
  }
}

void moho::ScrFileCtrl::RemoveBreakpoint(
  const int line
)
{
  const int index = line - 1;
  if (index < 0 || index >= static_cast<int>(mLines.size())) {
    return;
  }

  ScrFileLine& fileLine = mLines[index];
  switch (fileLine.mMarkerState) {
  case kCursorOnBreakpointMarker:
  case kCursorOnDisabledBreakpointMarker:
    fileLine.mMarkerState = kCursorMarker;
    break;
  case kBreakpointMarker:
  case kDisabledBreakpointMarker:
    fileLine.mMarkerState = kNoMarker;
    break;
  }
}

void moho::ScrFileCtrl::RemoveAllBreakpoints()
{
  const int lineCount = static_cast<int>(mLines.size());
  for (int index = 0; index < lineCount; ++index) {
    RemoveBreakpoint(index + 1);
  }
}

bool moho::ScrFileCtrl::SetCursorLine(
  const int line
)
{
  const int index = line - 1;
  if (index > -1 && index < static_cast<int>(mLines.size())) {
    ScrFileLine& fileLine = mLines[index];
    mCursorLine = line;
    switch (fileLine.mMarkerState) {
    case kNoMarker:
      fileLine.mMarkerState = kCursorMarker;
      break;
    case kBreakpointMarker:
      fileLine.mMarkerState = kCursorOnBreakpointMarker;
      break;
    case kDisabledBreakpointMarker:
      fileLine.mMarkerState = kCursorOnDisabledBreakpointMarker;
      break;
    }
    mScrollToLine = index;
    return true;
  }

  scfa::Warnf("bad cursor position: %s(%i)", mSourcePath.c_str(), line);
  return false;
}

void moho::ScrFileCtrl::ClearCursor()
{
  if (mCursorLine < 1) {
    return;
  }

  const int index = mCursorLine - 1;
  ScrFileLine& fileLine = mLines[index];
  mCursorLine = 0;
  switch (fileLine.mMarkerState) {
  case kCursorMarker:
    fileLine.mMarkerState = kNoMarker;
    break;
  case kCursorOnBreakpointMarker:
    fileLine.mMarkerState = kBreakpointMarker;
    break;
  case kCursorOnDisabledBreakpointMarker:
    fileLine.mMarkerState = kDisabledBreakpointMarker;
    break;
  }
}

void moho::ScrFileCtrl::ToggleBreakpoint(
  const int item
)
{
  if (item < 0 || item >= static_cast<int>(mLines.size())) {
    return;
  }
  ScrFileLine& fileLine = mLines[item];
  switch (fileLine.mMarkerState) {
  case kNoMarker:
    fileLine.mMarkerState = kBreakpointMarker;
    SCR_AddBreakpoint(ScrBreakpoint(mSourcePath, item + 1));
    break;
  case kCursorMarker:
    fileLine.mMarkerState = kCursorOnBreakpointMarker;
    SCR_AddBreakpoint(ScrBreakpoint(mSourcePath, item + 1));
    break;
  case kCursorOnBreakpointMarker:
  case kCursorOnDisabledBreakpointMarker:
    fileLine.mMarkerState = kCursorMarker;
    SCR_RemoveBreakpoint(ScrBreakpoint(mSourcePath, item + 1));
    break;
  case kBreakpointMarker:
  case kDisabledBreakpointMarker:
    fileLine.mMarkerState = kNoMarker;
    SCR_RemoveBreakpoint(ScrBreakpoint(mSourcePath, item + 1));
    break;
  }
}

void moho::ScrFileCtrl::LoadBreakpoints()
{
  fa::vector<ScrBreakpoint> breakpoints;
  SCR_EnumerateBreakpoints(mSourcePath, breakpoints);
  for (const ScrBreakpoint& breakpoint : breakpoints) {
    const int index = breakpoint.line - 1;
    if (index >= 0 && index < static_cast<int>(mLines.size())) {
      mLines[index].mMarkerState = breakpoint.enabled ? kBreakpointMarker : kDisabledBreakpointMarker;
    } else {
      scfa::Warnf("Bad breakpoint: %s(%d)", breakpoint.name.c_str(), breakpoint.line);
    }
  }
}

/**
 * Draws the marker, the line number and the source of each row in view.
 */
void moho::ScrFileCtrl::Draw()
{
  constexpr ImGuiTableFlags kFlags =
    ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit;
  if (!ImGui::BeginTable("##lines", 3, kFlags)) {
    return;
  }
  const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
  ImGui::TableSetupColumn("image", ImGuiTableColumnFlags_WidthFixed, rowHeight * 1.4f);
  ImGui::TableSetupColumn("line", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("00000").x);
  ImGui::TableSetupColumn("source", ImGuiTableColumnFlags_WidthStretch);

  if (mScrollToLine >= 0) {
    ImGui::SetScrollY(static_cast<float>(mScrollToLine) * rowHeight - ImGui::GetWindowHeight() * 0.4f);
    mScrollToLine = -1;
  }

  ImGuiListClipper clipper;
  clipper.Begin(static_cast<int>(mLines.size()), rowHeight);
  while (clipper.Step()) {
    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
      const ScrFileLine& line = mLines[static_cast<std::size_t>(row)];
      ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);
      ImGui::TableSetColumnIndex(0);
      DrawMarker(line.mMarkerState, ImGui::GetCursorScreenPos(), ImGui::GetTextLineHeight());
      ImGui::PushID(row);
      const bool selected = row == mSelectedLine;
      if (
        ImGui::Selectable(
          "##row", selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick
        )
      ) {
        mSelectedLine = row;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          ToggleBreakpoint(row);
        }
      }
      ImGui::PopID();
      ImGui::TableSetColumnIndex(1);
      ImGui::TextUnformatted(line.mLineNumberText.c_str());
      ImGui::TableSetColumnIndex(2);
      ImGui::TextUnformatted(line.mSourceText.c_str());
    }
  }
  ImGui::EndTable();
}
