// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

struct lua_State;

namespace LuaPlus
{
  class LuaState;
}

namespace moho
{
  /**
   * Added in our engine implementation (UI scaling and DPI, issues #455 and #409): the scale of the display the game's
   * main window is on, less what a picture of another resolution is enlarged by (ScreenSpaces::ScaleInPicture).
   */
  [[nodiscard]] float UI_GetDisplayScale();

  /**
   * Added in our engine implementation: called once per UI frame.
   */
  void UI_NoteDisplayScale(LuaPlus::LuaState* state);

  /**
   * pixels = ScfaUi_InterfaceSize([pixels]): a unit of the interface is so many pixels of the picture from here on
   * (UiPlacement.h), 1 by default. Answers what it is, or nil where Lua enlarges the interface itself (ui_EngineUnits).
   */
  int UI_InterfaceSizeForLua(lua_State* luaContext);
} // namespace moho
