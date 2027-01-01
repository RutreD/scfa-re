// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/ui/UiRuntimeTypes.h"

namespace moho
{
  class CUIManager;

  class IUIManager
  {
  public:
    /**
     * Initializes UI manager runtime state for the current startup pass.
     */
    virtual bool Init() = 0;

    /**
     * Registers one input-window/host-window pair and pushes a CUIKeyHandler onto the input window. Returns the new
     * head's index, or -1 without an input window.
     */
    virtual int AddFrame(ShellWindow* inputWindow, ShellWindow* eventHostWindow) = 0;

    /**
     * Rebinds the UI manager to a new Lua state and recreates root frames.
     */
    virtual bool SetNewLuaState(LuaPlus::LuaState* state) = 0;

    [[nodiscard]] virtual bool HasFrames() const = 0;

    virtual void ClearFrames() = 0;

    virtual void UpdateFrameRate(float deltaSeconds) = 0;

    [[nodiscard]] virtual bool DoBeat() = 0;

    virtual void SetMinimized(bool minimized) = 0;

    virtual void ClearChildren(int frameIdx) = 0;

    virtual void OnResize(int frameIdx, int width, int height) = 0;

    virtual void SetUIControlsAlpha(float alpha) = 0;

    [[nodiscard]] virtual float GetUIControlsAlpha() const = 0;

    virtual void SetCursor(CMauiCursor* cursor) = 0;

    [[nodiscard]] virtual CMauiCursor* GetCursor() const = 0;

    virtual void ValidateFrame(int frameIdx) = 0;

    virtual void RenderFrames(int head, CD3DPrimBatcher* primBatcher) = 0;

    virtual void DrawUI(int head, CD3DPrimBatcher* primBatcher) = 0;

    virtual void DrawHead(int head, CD3DPrimBatcher* primBatcher) = 0;

    virtual void GetControlAtCursor(int* outViewport, float* outX, float* outY, CMauiControl** outControl) = 0;

    virtual void DumpControlsUnderMouse() = 0;

    virtual void DebugMouseOverControl(CD3DPrimBatcher* primBatcher) = 0;

    /**
     * Creates singleton UI manager instance on first request.
     */
    [[nodiscard]] static CUIManager* Create();
  };

  extern CUIManager* g_UIManager;

  struct UICommandModeData
  {
    fa::string mMode;
    LuaPlus::LuaObject mPayload{};

    /**
     * Default-constructs command-mode name and payload Lua-object lanes.
     */
    UICommandModeData();

    /**
     * Copy-constructs command-mode name and payload Lua-object lanes.
     */
    UICommandModeData(const UICommandModeData& other);

    /**
     * Releases one payload Lua object and one command-mode text lane.
     */
    ~UICommandModeData();
  };

  void UI_Init();

  void UI_Exit();

  [[nodiscard]] IUIManager* UI_GetManager();

  /**
   * Runs pending periodic UI Lua GC in the post-present frame idle window.
   */
  void UI_ProcessIdleGC();

  /**
   * Returns the global UI-manager singleton lane.
   */
  [[nodiscard]] CUIManager* GetUiManagerGlobalLaneA() noexcept;

  /**
   * Rebinds the UI manager to the user Lua state and runs
   * `/lua/ui/uimain.lua:StartFrontEndUI()`.
   */
  [[nodiscard]] bool UI_StartFrontEnd();

  /**
   * Rebinds UI to the user Lua state and runs
   * `/lua/ui/uimain.lua:StartSplashScreen()`.
   */
  [[nodiscard]] bool UI_StartSplashScreens();

  /**
   * Rebinds UI to the user Lua state and runs
   * `/lua/ui/uimain.lua:StartHostLobbyUI(...)`.
   */
  [[nodiscard]]
  bool UI_StartHostLobbyUI(
    const char* protocol,
    int port,
    const char* playerName,
    const char* gameName,
    const char* mapName
  );

  /**
   * Rebinds UI to the user Lua state and runs
   * `/lua/ui/uimain.lua:StartJoinLobbyUI(...)`.
   */
  [[nodiscard]] bool UI_StartJoinLobbyUI(const char* protocol, const char* endpoint, const char* playerName);

  /**
   * Rebinds UI to the supplied Lua state and runs
   * `/lua/ui/uimain.lua:StartGameUI()`.
   */
  [[nodiscard]] bool UI_StartGameUI(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation (the map editor, src/editor): called by `UI_StartGameUI` with the state the UI
   * was just bound to, before `uimain.lua`'s `StartGameUI` runs in it.
   */
  extern void (*gUIBeforeStartGameUI)(LuaPlus::LuaState* state);

  /**
   * Invokes `/lua/ui/uimain.lua:ShowEscapeDialog(showDialog)`.
   * @return False when nothing could ask: the interface has no Lua state, or its script failed (the log says how).
   */
  [[nodiscard]] bool ShowEscapeDialog(bool showDialog);

  /**
   * Invokes `/lua/ui/uimain.lua:UpdateDisconnectDialog()` on the active UI
   * Lua state.
   */
  [[nodiscard]] bool UI_UpdateDisconnectDialogCallback();

  /**
   * Added in our engine implementation (issue #190): in a game on a game server, the server has sent nothing for a
   * while (`quiet`), or is heard from again after that.
   */
  void UI_NoteServerGameQuiet(bool quiet);

  /**
   * Added in our engine implementation: `/lua/ui/uimain.lua:OnServerGameLost(why, wayBack)`: the game server is gone
   * for good. `why`: its own words, empty when the link was lost; `wayBack`: the launcher keeps the match.
   */
  void UI_NoteServerGameLost(const char* why, bool wayBack);

  /**
   * Added in our engine implementation: `/lua/ui/uimain.lua:OnServerPlayerAway(name, what, seconds)`: in a game on a
   * game server another player fell out ("lost", the seat is kept for `seconds`), is "returning", "back" or "gone".
   */
  void UI_NoteServerPlayerAway(const char* name, const char* what, int seconds);

  /**
   * Added in our engine implementation (issue #796): `/lua/ui/uimain.lua:OnServerFocusRefused(asked, kept)`, armies
   * numbered from 1: the game server kept the player on `kept` when they asked to watch `asked`.
   */
  void UI_NoteServerFocusRefused(int askedArmy, int keptArmy);

  /**
   * Added in our engine implementation (issue #721): `/lua/ui/uimain.lua:OnServerHostsDiffer(host, other)`, names: the
   * host this player plays from shows another game than the second host holds.
   */
  void UI_NoteServerHostsDiffer(const char* host, const char* other);

  /**
   * Added in our engine implementation (issue #275): the screen of a client started with /rejoin,
   * before it has a session.
   */
  [[nodiscard]] bool UI_StartRejoinScreen();

  /**
   * Added in our engine implementation (issue #275):
   * `/lua/ui/uimain.lua:UpdateRejoinScreen(stage, progress)`.
   */
  void UI_UpdateRejoinScreen(const char* stage, float progress);

  /**
   * Added in our engine implementation: the panel over a game that was left and whose simulation takes `seconds` so
   * far to stop, or below 0 when it has: `/scfa/modules/lua/ui/game/leaving.lua:Update(seconds)`.
   */
  void UI_UpdateLeavingScreen(float seconds);

  /**
   * Imports `/lua/ui/game/commandmode.lua`, invokes `GetCommandMode()` on the active UI Lua state, and extracts
   * `(modeString, payloadTable)` into `outCommandModeData` when the returned table is well-formed.
   */
  void UI_GetCommandMode(UICommandModeData& outCommandModeData);

  /**
   * Invokes `/lua/ui/game/commandmode.lua:StartCommandMode(modeName, payload)`.
   */
  void UI_StartCommandMode(const UICommandModeData& commandModeData);

  /**
   * Invokes `/lua/ui/game/commandmode.lua:EndCommandMode()` through the active
   * UI Lua state.
   */
  void UI_EndCommandMode();

  /**
   * Invokes `/lua/ui/uimain.lua:StartCursorText(x, y, text, color, duration, anchorToCursor)`.
   */
  void UI_StartCursorText(
    const SMauiMousePos& screenPos,
    const char* text,
    std::uint32_t colorValue,
    float durationSeconds,
    bool anchorToCursor
  );

  /**
   * Builds one Lua table from desync payload strings and invokes
   * `/lua/ui/uimain.lua:ShowDesyncDialog(sessionTick, payloadTable)`.
   */
  void UI_ShowDesyncDialog(int sessionTick, const fa::vector<fa::string>& payloadLines);
} // namespace moho
