// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/AppPrivate.h"

#include "imgui.h"

/**
 * The managed-window registries held the developer windows for WINX_Exit; those are Dear ImGui
 * windows now (issue #412), which WINX_Exit closes itself.
 */
ShellWindow* moho::sMainWindow = nullptr;
moho::WRenViewport* moho::ren_Viewport = nullptr;

// MohoApp's constructor and destructor are the compiler's; the argv release is
// wxApp::~wxApp. It overrides only OnInit (slot 11) and ExitMainLoop (slot 17)
// of wxApp's 42: slot 14, OnExit, is still wxAppBase::OnExit. D3D_Exit then
// clear sMainWindow and ren_Viewport - is not in the vtable and nothing in the
// image references it.

/**
 * Returns true: the engine initialises itself after wxEntry returns.
 */
bool moho::MohoApp::OnInit()
{
  return true;
}

/**
 * Clears wxApp::m_keepGoing, which WIN_AppExecute's loop polls.
 */
void moho::MohoApp::ExitMainLoop()
{
  m_keepGoing = FALSE;
}
/**
 * The input box: the label above an edit box holding the default value, then OK and Cancel.
 * wx laid them out with box sizers; Dear ImGui draws them (issue #412).
 */
moho::WInputBox::WInputBox(
  const char* const dialogTitle,
  const char* const defaultValue,
  const char* const labelText
)
  : platform::tools::ToolWindow(dialogTitle, 360, 140)
  , mLabel(labelText != nullptr ? labelText : "")
{
  std::snprintf(mText.data(), mText.size(), "%s", defaultValue != nullptr ? defaultValue : "");
}

void moho::WInputBox::Draw()
{
  ImGui::TextUnformatted(mLabel.c_str());
  ImGui::SetNextItemWidth(-1.0f);
  if (mFocusText) {
    ImGui::SetKeyboardFocusHere();
    mFocusText = false;
  }
  const bool entered = ImGui::InputText("##answer", mText.data(), mText.size(), ImGuiInputTextFlags_EnterReturnsTrue);
  if (ImGui::Button("OK") || entered) {
    mAccepted = true;
    mDone = true;
  }
  ImGui::SameLine();
  if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    mDone = true;
  }
}

void moho::WInputBox::OnCloseRequested()
{
  mDone = true;
}

/**
 * Shows the box and runs the window system until OK, Cancel or the close button; with OK the
 * edit box's text goes to `result`.
 */
bool moho::WInputBox::RunModal(
  fa::string* const result
)
{
  if (!IsValid()) {
    return false;
  }
  Show(true);
  WINX_RunModal([this]() {
    return mDone;
  });
  Show(false);
  if (mAccepted && result != nullptr) {
    *result = mText.data();
  }
  return mAccepted;
}

/**
 * Runs one modal input box and destroys it; true when the user pressed OK.
 */
bool moho::InputBox(
  const char* const dialogTitle,
  const char* const defaultValue,
  const char* const labelText,
  fa::string* const resultString
)
{
  WInputBox dialog(dialogTitle, defaultValue, labelText);
  return dialog.RunModal(resultString);
}

/**
 * Console-command callback registered as `InputBox`. Pops up a modal input box with the fixed prompt "What?", default
 * "default", and label "Type your answer below.".
 */
void moho::CON_InputBox(
  const fa::vector<fa::string>& args
)
{
  (void)args;

  fa::string enteredText;
  if (InputBox("What?", "default", "Type your answer below.", &enteredText)) {
    CON_Printf("You typed \"%s\"", enteredText.c_str());
  } else {
    CON_Printf("Canceled");
  }
}
namespace moho
{

  /**
   * The active world session (`moho::sWldSession`). Read directly (not through
   * `WLD_GetActiveSession()`) by `RenderCartographic` to gate the fog-of-war
   * `VisionRenderer` selection. Declared locally the same way
   * `Cartographic.cpp` declares it - no owning header for this global exists in
   * this tree yet.
   */
  extern CWldSession* sWldSession;
} // namespace moho
