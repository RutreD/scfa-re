// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CArmyLuaFunctionRegistrations.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "legacy/math/X87Math.h"
#include "scfa/core/containers/String.h"
#include "lua/LuaTableIterator.h"
#include "moho/console/CConAlias.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_Color.h"
#include "moho/misc/XDataError.h"
#include "moho/resource/RResId.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CSimConFunc.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/SUnitConstructionParams.h"
#include "moho/unit/core/Unit.h"
#include "lua/LuaCrashDump.h"

namespace
{
  constexpr const char* kGlobalLuaClassName = "<global>";
  constexpr const char* kCreateInitialArmyUnitName = "CreateInitialArmyUnit";
  constexpr const char* kCreateInitialArmyUnitHelpText = "CreateInitialArmyUnit(armyName, initialUnitName";
  constexpr const char* kSetArmyColorIndexName = "SetArmyColorIndex";
  constexpr const char* kSetArmyColorIndexHelpText = "SetArmyColorIndex(army,index)";
  constexpr const char* kAddBuildRestrictionName = "AddBuildRestriction";
  constexpr const char* kAddBuildRestrictionHelpText =
    "AddBuildRestriction(army,category) - Add a category to the restricted list";
  constexpr const char* kRemoveBuildRestrictionName = "RemoveBuildRestriction";
  constexpr const char* kRemoveBuildRestrictionHelpText =
    "RemoveBuildRestriction(army,category) - Remove a category from the restricted list";
  constexpr const char* kGameColorsScriptPath = "/lua/gameColors.lua";
  constexpr const char* kGameColorsTableName = "GameColors";
  constexpr const char* kPlayerColorsTableName = "PlayerColors";
  constexpr const char* kArmyColorsTableName = "ArmyColors";
  constexpr const char* kCivilianArmyColorFieldName = "CivilianArmyColor";
  constexpr const char* kUnidentifiedColorFieldName = "UnidentifiedColor";

  /**
   * Returns process-static Lua state used for game-color table loading.
   */
  [[nodiscard]] LuaPlus::LuaState* GetColorLuaState()
  {
    static LuaPlus::LuaState sColorLuaState(LuaPlus::LuaState::LIB_OSIO);
    lua::NameLuaVm(sColorLuaState.m_state, "Colors"); // diagnostics label only
    return &sColorLuaState;
  }

  [[nodiscard]] std::uint32_t ResolvePlayerColorByIndex(
    LuaPlus::LuaState* const state,
    const int colorIndex
  )
  {
    LuaPlus::LuaObject* const gameColorsRoot = moho::GetColors();

    const LuaPlus::LuaObject gameColors = (*gameColorsRoot)[kGameColorsTableName];
    const LuaPlus::LuaObject playerColors = gameColors[kPlayerColorsTableName];
    const LuaPlus::LuaObject colorObject = playerColors.GetByIndex(colorIndex + 1);
    return moho::SCR_DecodeColor(state, colorObject);
  }

  [[nodiscard]] std::uint32_t ResolveArmyColorByIndex(
    LuaPlus::LuaState* const state,
    const int colorIndex
  )
  {
    LuaPlus::LuaObject* const gameColorsRoot = moho::GetColors();

    const LuaPlus::LuaObject gameColors = (*gameColorsRoot)[kGameColorsTableName];
    const LuaPlus::LuaObject armyColors = gameColors[kArmyColorsTableName];
    const LuaPlus::LuaObject colorObject = armyColors.GetByIndex(colorIndex + 1);
    return moho::SCR_DecodeColor(state, colorObject);
  }

  [[nodiscard]] std::uint32_t ResolveGameColorField(
    LuaPlus::LuaState* const state,
    const char* const fieldName
  )
  {
    LuaPlus::LuaObject* const gameColorsRoot = moho::GetColors();

    const LuaPlus::LuaObject gameColors = (*gameColorsRoot)[kGameColorsTableName];
    const LuaPlus::LuaObject colorObject = gameColors[fieldName];
    return moho::SCR_DecodeColor(state, colorObject);
  }

  [[nodiscard]] std::uint32_t ResolvePlayerColorCount(
    LuaPlus::LuaState* const /*state*/
  )
  {
    LuaPlus::LuaObject* const gameColorsRoot = moho::GetColors();

    const LuaPlus::LuaObject gameColors = (*gameColorsRoot)[kGameColorsTableName];
    const LuaPlus::LuaObject playerColors = gameColors[kPlayerColorsTableName];
    return static_cast<std::uint32_t>(playerColors.GetCount());
  }

  template <moho::CScrLuaInitForm* (*Target)()>
  [[nodiscard]] moho::CScrLuaInitForm* ForwardArmyLuaRegistrationThunk() noexcept
  {
    return Target();
  }
} // namespace

namespace moho
{
  int cfunc_CreateInitialArmyUnit(lua_State* luaContext);
  int cfunc_SetArmyColorIndex(lua_State* luaContext);
  int cfunc_AddBuildRestriction(lua_State* luaContext);
  int cfunc_RemoveBuildRestriction(lua_State* luaContext);
  int cfunc_CreateInitialArmyUnitL(LuaPlus::LuaState* state);
  int cfunc_SetArmyColorIndexL(LuaPlus::LuaState* state);
  int cfunc_AddBuildRestrictionL(LuaPlus::LuaState* state);
  int cfunc_RemoveBuildRestrictionL(LuaPlus::LuaState* state);

  std::unique_lock<std::recursive_mutex> LockColorLuaState()
  {
    static std::recursive_mutex sColorLuaStateMutex;
    return std::unique_lock<std::recursive_mutex>(sColorLuaStateMutex);
  }

  /**
   * Lazily creates and loads the static `sGameColorsObj` table by executing `/lua/gameColors.lua`; throws `XDataError`
   * when script load fails.
   */
  [[nodiscard]] LuaPlus::LuaObject* GetColors()
  {
    const auto colorLock = LockColorLuaState();
    static LuaPlus::LuaObject sGameColorsObject;
    static bool sLoadOnce = true;

    if (sLoadOnce) {
      LuaPlus::LuaState* const colorState = GetColorLuaState();
      sGameColorsObject.AssignNewTable(colorState, 0, 0);
      if (!moho::SCR_LuaDoScript(colorState, kGameColorsScriptPath, &sGameColorsObject)) {
        throw moho::XDataError("Fault reading gameColors");
      }
      sLoadOnce = false;
    }

    return &sGameColorsObject;
  }

  /**
   * int idx Resolves one configured player color entry by index and decodes it into packed ARGB.
   */
  std::uint32_t GetPlayerColor(
    const int idx
  )
  {
    const auto colorLock = LockColorLuaState();
    LuaPlus::LuaState* const colorState = GetColorLuaState();
    return ResolvePlayerColorByIndex(colorState, idx);
  }

  /**
   * int idx Resolves one configured army color entry by index and decodes it into packed ARGB.
   */
  std::uint32_t GetArmyColor(
    const int idx
  )
  {
    const auto colorLock = LockColorLuaState();
    LuaPlus::LuaState* const colorState = GetColorLuaState();
    return ResolveArmyColorByIndex(colorState, idx);
  }

  /**
   * Returns the number of configured player colors.
   */
  std::uint32_t GetPlayerColorCount()
  {
    const auto colorLock = LockColorLuaState();
    LuaPlus::LuaState* const colorState = GetColorLuaState();
    return ResolvePlayerColorCount(colorState);
  }

  /**
   * Decodes the configured civilian army color token into packed ARGB.
   */
  std::uint32_t GetCivilianArmyColor()
  {
    const auto colorLock = LockColorLuaState();
    LuaPlus::LuaState* const colorState = GetColorLuaState();
    return ResolveGameColorField(colorState, kCivilianArmyColorFieldName);
  }

  /**
   * Decodes the configured unidentified color token into packed ARGB.
   */
  std::uint32_t GetUnidentifiedColor()
  {
    const auto colorLock = LockColorLuaState();
    LuaPlus::LuaState* const colorState = GetColorLuaState();
    return ResolveGameColorField(colorState, kUnidentifiedColorFieldName);
  }

  /**
   * int packedColor Scans the configured army-color table and returns the first index whose decoded color matches
   * `packedColor`; defaults to `3` when not found.
   */
  int func_GetColorIndex(
    const int packedColor
  )
  {
    const auto colorLock = LockColorLuaState();
    LuaPlus::LuaState* const colorState = GetColorLuaState();

    LuaPlus::LuaObject* const gameColorsRoot = GetColors();

    const LuaPlus::LuaObject gameColors = (*gameColorsRoot)[kGameColorsTableName];
    const LuaPlus::LuaObject armyColors = gameColors[kArmyColorsTableName];
    LuaPlus::LuaTableIterator iter(armyColors, 1);

    int colorIndex = 0;
    while (iter.IsValid()) {
      const int decodedColor = static_cast<int>(moho::SCR_DecodeColor(colorState, iter.GetValue()));
      if (packedColor == decodedColor) {
        return colorIndex;
      }

      iter.Next();
      ++colorIndex;
    }

    return 3;
  }

  /**
   * Publishes the global Lua binder definition for `CreateInitialArmyUnit`.
   */
  CScrLuaInitForm* func_CreateInitialArmyUnit_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCreateInitialArmyUnitName,
      &cfunc_CreateInitialArmyUnit,
      nullptr,
      kGlobalLuaClassName,
      kCreateInitialArmyUnitHelpText
    );
    return &binder;
  }

  /**
   * Publishes the global Lua binder definition for `SetArmyColorIndex`.
   */
  CScrLuaInitForm* func_SetArmyColorIndex_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetArmyColorIndexName,
      &cfunc_SetArmyColorIndex,
      nullptr,
      kGlobalLuaClassName,
      kSetArmyColorIndexHelpText
    );
    return &binder;
  }

  /**
   * Publishes the global Lua binder definition for `AddBuildRestriction`.
   */
  CScrLuaInitForm* func_AddBuildRestriction_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kAddBuildRestrictionName,
      &cfunc_AddBuildRestriction,
      nullptr,
      kGlobalLuaClassName,
      kAddBuildRestrictionHelpText
    );
    return &binder;
  }

  /**
   * Publishes the global Lua binder definition for `RemoveBuildRestriction`.
   */
  CScrLuaInitForm* func_RemoveBuildRestriction_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kRemoveBuildRestrictionName,
      &cfunc_RemoveBuildRestriction,
      nullptr,
      kGlobalLuaClassName,
      kRemoveBuildRestrictionHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CreateInitialArmyUnitL`.
   */
  int cfunc_CreateInitialArmyUnit(
    lua_State* const luaContext
  )
  {
    return cfunc_CreateInitialArmyUnitL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyColorIndexL`.
   */
  int cfunc_SetArmyColorIndex(
    lua_State* const luaContext
  )
  {
    return cfunc_SetArmyColorIndexL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Reads `(army, colorIndex)`, resolves one configured player color by index,
   * and writes both army color lanes.
   */
  int cfunc_SetArmyColorIndexL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetArmyColorIndexHelpText);

    const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
    CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

    LuaPlus::LuaStackObject colorIndexArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      colorIndexArg.TypeError("integer");
    }

    const int colorIndex = static_cast<int>(fa::TruncateToInt64(lua_tonumber(rawState, 2)));
    const std::uint32_t packedColor = GetPlayerColor(colorIndex);
    army->mVarDat.mPlayerColorBgra = packedColor;
    army->mVarDat.mArmyColorBgra = packedColor;
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_AddBuildRestrictionL`.
   */
  int cfunc_AddBuildRestriction(
    lua_State* const luaContext
  )
  {
    return cfunc_AddBuildRestrictionL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_RemoveBuildRestrictionL`.
   */
  int cfunc_RemoveBuildRestriction(
    lua_State* const luaContext
  )
  {
    return cfunc_RemoveBuildRestrictionL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Reads `(army, initialUnitName)`, resolves one unit blueprint from rules,
   * and creates one initial unit at that army start position.
   */
  int cfunc_CreateInitialArmyUnitL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kCreateInitialArmyUnitHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);

    const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
    CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

    LuaPlus::LuaStackObject initialUnitArg(state, 2);
    const char* initialUnitName = lua_tostring(rawState, 2);
    if (!initialUnitName) {
      initialUnitArg.TypeError("string");
      initialUnitName = "";
    }

    // The name is copied into a string and canonized through `STR_CopyFilename`
    // (lowercase, `/` -> `\`) into the `RResId` before the rules lookup; the
    // error reports the raw, uncanonized name.
    const fa::string initialUnitBlueprintName(initialUnitName);
    RResId blueprintId{};
    (void)scfa::STR_CopyFilename(&blueprintId.name, &initialUnitBlueprintName);

    RUnitBlueprint* blueprint = nullptr;
    if (sim && sim->mRules) {
      blueprint = sim->mRules->GetUnitBlueprint(blueprintId);
    }
    if (!blueprint) {
      LuaPlus::LuaState::Error(state, "No such initial unit: %s", initialUnitBlueprintName.c_str());
    }

    moho::math::Vector2f startPosition{};
    army->GetArmyStartPos(startPosition);

    SUnitConstructionParams constructionParams{
      0, moho::math::Vector3f{startPosition.x, 0.0f, startPosition.y}, army, blueprint, nullptr, true
    };
    constructionParams.mTransform.orient_.w = 1.0f;
    constructionParams.mTransform.orient_.x = 0.0f;
    constructionParams.mTransform.orient_.y = 0.0f;
    constructionParams.mTransform.orient_.z = 0.0f;
    constructionParams.mUseLayerOverride = 1;

    // Routing this through `Sim::CreateUnitForScript` added `Sim::CreateUnit`'s
    // unit-cap gate, which returns nullptr (and fires the army brain's
    // `OnUnitCapLimitReached`) whenever
    // `GetArmyUnitCostTotal() + General.CapCost > GetUnitCap()`. At game start
    // the army's cap has not been configured yet, so the very first unit an
    // army creates -- its commander -- was the one the gate rejected, leaving
    // `SetArmyStart() failed` and no ACU on the map. The cap belongs on the
    // ordinary build paths (factory, mobile build, upgrade, brain spawns), all
    // of which keep calling `CreateUnitForScript`; the scenario's initial unit
    // deliberately predates it.

    Unit* const unit = sim ? sim->CreateInitialArmyUnit(constructionParams) : nullptr;
    if (!unit) {
      LuaPlus::LuaState::Error(state, "SetArmyStart() errors");
    }

    unit->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Reads `(army, categorySet)` and applies one build restriction to that army.
   */
  int cfunc_AddBuildRestrictionL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kAddBuildRestrictionHelpText);

    const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
    CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

    const LuaPlus::LuaObject restrictionObject(LuaPlus::LuaStackObject(state, 2));
    void* const restriction = static_cast<void*>(func_GetCObj_EntityCategory(restrictionObject));
    army->AddBuildRestriction(restriction);
    return 0;
  }

  /**
   * Reads `(army, categorySet)` and removes one build restriction from that
   * army.
   */
  int cfunc_RemoveBuildRestrictionL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kRemoveBuildRestrictionHelpText);

    const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
    CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

    const LuaPlus::LuaObject restrictionObject(LuaPlus::LuaStackObject(state, 2));
    void* const restriction = static_cast<void*>(func_GetCObj_EntityCategory(restrictionObject));
    army->RemoveBuildRestriction(restriction);
    return 0;
  }

  /**
   * Forwards `register_GetArmyBrain_LuaFuncDef` to `func_GetArmyBrain_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetArmyBrain_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_GetArmyBrain_LuaFuncDef>();
  }

  /**
   * Forwards `register_GenerateArmyStart_LuaFuncDef` to `func_GenerateArmyStart_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GenerateArmyStart_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_GenerateArmyStart_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetArmyPlans_LuaFuncDef` to `func_SetArmyPlans_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyPlans_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetArmyPlans_LuaFuncDef>();
  }

  /**
   * Forwards `register_InitializeArmyAI_LuaFuncDef` to `func_InitializeArmyAI_LuaFuncDef`.
   */
  CScrLuaInitForm* register_InitializeArmyAI_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_InitializeArmyAI_LuaFuncDef>();
  }

  /**
   * Forwards `register_ArmyInitializePrebuiltUnits_LuaFuncDef` to `func_ArmyInitializePrebuiltUnits_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ArmyInitializePrebuiltUnits_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_ArmyInitializePrebuiltUnits_LuaFuncDef>();
  }

  /**
   * Forwards `register_ArmyGetHandicap_LuaFuncDef` to `func_ArmyGetHandicap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ArmyGetHandicap_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_ArmyGetHandicap_LuaFuncDef>();
  }

  /**
   * Forwards `register_GetArmyUnitCap_LuaFuncDef` to `func_GetArmyUnitCap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_GetArmyUnitCap_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_GetArmyUnitCap_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetArmyUnitCap_LuaFuncDef` to `func_SetArmyUnitCap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyUnitCap_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetArmyUnitCap_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetIgnoreArmyUnitCap_LuaFuncDef` to `func_SetIgnoreArmyUnitCap_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetIgnoreArmyUnitCap_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetIgnoreArmyUnitCap_LuaFuncDef>();
  }

  /**
   * Forwards `register_CreateInitialArmyUnit_LuaFuncDef` to `func_CreateInitialArmyUnit_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CreateInitialArmyUnit_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_CreateInitialArmyUnit_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetAlliance_LuaFuncDef` to `func_SetAlliance_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetAlliance_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetAlliance_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetAllianceOneWay_LuaFuncDef` to `func_SetAllianceOneWay_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetAllianceOneWay_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetAllianceOneWay_LuaFuncDef>();
  }

  /**
   * Forwards `register_IsEnemySim_LuaFuncDef` to `func_IsEnemySim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IsEnemySim_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_IsEnemySim_LuaFuncDef>();
  }

  /**
   * Forwards `register_IsNeutralSim_LuaFuncDef` to `func_IsNeutralSim_LuaFuncDef`.
   */
  CScrLuaInitForm* register_IsNeutralSim_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_IsNeutralSim_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetArmyFactionIndex_LuaFuncDef` to `func_SetArmyFactionIndex_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyFactionIndex_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetArmyFactionIndex_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetArmyColor_LuaFuncDef` to `func_SetArmyColor_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyColor_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetArmyColor_LuaFuncDef>();
  }

  moho::CConAlias gConAlias_SetArmyColor("SetArmyColor", "SetArmyColor(army,r,g,b)", "DoSimCommand SetArmyColor");

  CSimConFunc gSimConFunc_SetArmyColor(false, "SetArmyColor", &Sim::SetArmyColor);

  /**
   * Forwards `register_AddBuildRestriction_LuaFuncDef` to `func_AddBuildRestriction_LuaFuncDef`.
   */
  CScrLuaInitForm* register_AddBuildRestriction_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_AddBuildRestriction_LuaFuncDef>();
  }

  /**
   * Forwards `register_RemoveBuildRestriction_LuaFuncDef` to `func_RemoveBuildRestriction_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RemoveBuildRestriction_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_RemoveBuildRestriction_LuaFuncDef>();
  }

  /**
   * Forwards `register_ArmyIsOutOfGame_LuaFuncDef` to `func_ArmyIsOutOfGame_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ArmyIsOutOfGame_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_ArmyIsOutOfGame_LuaFuncDef>();
  }

  /**
   * Forwards `register_SetArmyOutOfGame_LuaFuncDef` to `func_SetArmyOutOfGame_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SetArmyOutOfGame_LuaFuncDef()
  {
    return ForwardArmyLuaRegistrationThunk<&func_SetArmyOutOfGame_LuaFuncDef>();
  }

} // namespace moho

namespace
{
  /**
   * Drives this file's Lua binder registrations.
   *
   * Nothing in this tree reproduces that array, so a thunk that no source line
   * names is simply never run - the binder is never constructed, the form never
   * joins its init-form set, and the global it publishes is missing at runtime
   * with no diagnostic beyond FAF's own "access to nonexistent global
   * variable".
   *
   * This object is that call, and it is also the source-level invocation
   * that keeps the thunks out of the linker's dead-strip.
   */
  struct CArmyLuaFunctionRegistrationsLuaBinderBootstrap
  {
    CArmyLuaFunctionRegistrationsLuaBinderBootstrap()
    {
      (void)::moho::register_GetArmyBrain_LuaFuncDef();
      (void)::moho::register_GenerateArmyStart_LuaFuncDef();
      (void)::moho::register_SetArmyPlans_LuaFuncDef();
      (void)::moho::register_InitializeArmyAI_LuaFuncDef();
      (void)::moho::register_ArmyInitializePrebuiltUnits_LuaFuncDef();
      (void)::moho::register_ArmyGetHandicap_LuaFuncDef();
      (void)::moho::register_GetArmyUnitCap_LuaFuncDef();
      (void)::moho::register_SetArmyUnitCap_LuaFuncDef();
      (void)::moho::register_SetIgnoreArmyUnitCap_LuaFuncDef();
      (void)::moho::register_CreateInitialArmyUnit_LuaFuncDef();
      (void)::moho::register_SetAlliance_LuaFuncDef();
      (void)::moho::register_SetAllianceOneWay_LuaFuncDef();
      (void)::moho::register_IsEnemySim_LuaFuncDef();
      (void)::moho::register_IsNeutralSim_LuaFuncDef();
      (void)::moho::register_SetArmyFactionIndex_LuaFuncDef();
      (void)::moho::register_SetArmyColor_LuaFuncDef();
      (void)::moho::register_AddBuildRestriction_LuaFuncDef();
      (void)::moho::register_RemoveBuildRestriction_LuaFuncDef();
      (void)::moho::register_ArmyIsOutOfGame_LuaFuncDef();
      (void)::moho::register_SetArmyOutOfGame_LuaFuncDef();
    }
  };

  const CArmyLuaFunctionRegistrationsLuaBinderBootstrap gCArmyLuaFunctionRegistrationsLuaBinderBootstrap{};
} // namespace

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CArmyLuaFunctionRegistrationsLuaFuncDefBootstrap
  {
    CArmyLuaFunctionRegistrationsLuaFuncDefBootstrap()
    {
      (void)::moho::func_CreateInitialArmyUnit_LuaFuncDef();
      (void)::moho::func_SetArmyColorIndex_LuaFuncDef();
      (void)::moho::func_AddBuildRestriction_LuaFuncDef();
      (void)::moho::func_RemoveBuildRestriction_LuaFuncDef();
    }
  };

  const CArmyLuaFunctionRegistrationsLuaFuncDefBootstrap gCArmyLuaFunctionRegistrationsLuaFuncDefBootstrap{};
} // namespace
