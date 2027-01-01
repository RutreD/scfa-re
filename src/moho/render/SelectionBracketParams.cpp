// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/SelectionBracketParams.h"

#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/ui/UiRuntimeTypes.h"

namespace
{
  void* gSelectionParamsSentinel = nullptr;

  void LoadLuaNumberIfPresent(
    LuaPlus::LuaState* const state,
    const LuaPlus::LuaObject& tableObject,
    const char* const fieldName,
    float& outValue
  )
  {
    const LuaPlus::LuaObject probe = moho::SCR_GetLuaTableField(state, tableObject, fieldName);
    if (probe.IsNil()) {
      return;
    }

    const LuaPlus::LuaObject field = moho::SCR_GetLuaTableField(state, tableObject, fieldName);
    outValue = static_cast<float>(field.GetNumber());
  }

  void LoadLuaUnsignedIfPresent(
    LuaPlus::LuaState* const state,
    const LuaPlus::LuaObject& tableObject,
    const char* const fieldName,
    std::uint32_t& outValue
  )
  {
    const LuaPlus::LuaObject probe = moho::SCR_GetLuaTableField(state, tableObject, fieldName);
    if (probe.IsNil()) {
      return;
    }

    const LuaPlus::LuaObject field = moho::SCR_GetLuaTableField(state, tableObject, fieldName);
    outValue = static_cast<std::uint32_t>(field.GetInteger());
  }
} // namespace

namespace moho
{
  /**
   * renderselectparams.lua overrides the keys it defines.
   */
  float ren_SelectionSizeFudge = 1.85f;
  float ren_SelectionHeightFudge = 0.12f;
  float ren_UnitSelectionScale = 0.75f;
  std::uint32_t ren_SelectColor = 0xFFFFFFFFu;
  float ren_SelectBracketMinPixelSize = 3.0f;
  float ren_SelectBracketSize = 0.2f;

  /**
   * Publishes the process-global selection-params import latch so `func_DrawSelectionBrackets`
   * (moho/render/SelectionBracketRenderer.cpp) can read and republish the same object this translation unit owns.
   */
  void*& SelectionParamsSentinel() noexcept
  {
    return gSelectionParamsSentinel;
  }

  /**
   * Imports `/lua/renderselectparams.lua`, reads `RenderSelectParams`, and
   * updates optional selection-bracket render tuning globals.
   */
  void* LoadLuaSelectionParams(
    void* const selectionParamsSentinel
  )
  {
    LuaPlus::LuaState* const state = USER_GetLuaState();
    LuaPlus::LuaObject importObject = SCR_ImportLuaModule(state, "/lua/renderselectparams.lua");
    if (!importObject.IsNil()) {
      LuaPlus::LuaObject renderSelectParams = SCR_GetLuaTableField(state, importObject, "RenderSelectParams");
      if (renderSelectParams.IsTable()) {
        LoadLuaNumberIfPresent(state, renderSelectParams, "ren_SelectionSizeFudge", ren_SelectionSizeFudge);
        LoadLuaNumberIfPresent(state, renderSelectParams, "ren_SelectionHeightFudge", ren_SelectionHeightFudge);
        LoadLuaNumberIfPresent(state, renderSelectParams, "ren_UnitSelectionScale", ren_UnitSelectionScale);
        LoadLuaUnsignedIfPresent(state, renderSelectParams, "ren_SelectColor", ren_SelectColor);
        LoadLuaNumberIfPresent(
          state, renderSelectParams, "ren_SelectBracketMinPixelSize", ren_SelectBracketMinPixelSize
        );
        LoadLuaNumberIfPresent(state, renderSelectParams, "ren_SelectBracketSize", ren_SelectBracketSize);
      }
    }

    return selectionParamsSentinel;
  }
} // namespace moho
