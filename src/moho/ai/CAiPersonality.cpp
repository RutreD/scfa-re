// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiPersonality.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "lua/LuaRuntimeTypes.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/Sim.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/math/X87Math.h"

using namespace moho;

namespace moho
{
  CScrLuaInitForm* func_CAiPersonalityGetPersonalityName_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetChatPersonality_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetDifficulty_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetArmySize_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetPlatoonSize_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetAttackFrequency_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetRepeatAttackFrequency_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetCounterForces_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetIntelGathering_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetCoordinatedAttacks_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetExpansionDriven_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetTechAdvancement_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetUpgradesDriven_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetDefenseDriven_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetEconomyDriven_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetFactoryTycoon_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetIntelBuildingTycoon_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetSuperWeaponTendency_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetFavouriteStructures_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetAirUnitsEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetTankUnitsEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetBotUnitsEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetSeaUnitsEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetSpecialtyForcesEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetSupportUnitsEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetDirectDamageEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetInDirectDamageEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetFavouriteUnits_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetSurvivalEmphasis_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetTeamSupport_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetFormationUse_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetTargetSpread_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetQuittingTendency_LuaFuncDef();
  CScrLuaInitForm* func_CAiPersonalityGetChatFrequency_LuaFuncDef();
} // namespace moho

namespace
{
  constexpr const char* kAiPersonalityModulePath = "/lua/aipersonality.lua";
  constexpr const char* kAiPersonalityClassName = "AIPersonality";
  constexpr const char* kAiPersonalityTemplateName = "AIPersonalityTemplate";
  constexpr const char* kDefaultPersonalityName = "AverageJoe";
  constexpr const char* kAiPersonalityLuaClassName = "CAiPersonality";
  constexpr const char* kAiPersonalityAdjustDelayName = "AdjustDelay";
  constexpr const char* kAiPersonalityAdjustDelayHelpText = "CAiPersonality:AdjustDelay()";

  constexpr const char* kAiPersonalityGetPersonalityNameName = "GetPersonalityName";
  constexpr const char* kAiPersonalityGetPersonalityNameHelpText = "CAiPersonality:GetPersonalityName()";
  constexpr const char* kAiPersonalityGetChatPersonalityName = "GetChatPersonality";
  constexpr const char* kAiPersonalityGetChatPersonalityHelpText = "CAiPersonality:GetChatPersonality()";
  constexpr const char* kAiPersonalityGetDifficultyName = "GetDifficulty";
  constexpr const char* kAiPersonalityGetDifficultyHelpText = "CAiPersonality:GetDifficulty()";
  constexpr const char* kAiPersonalityGetArmySizeName = "GetArmySize";
  constexpr const char* kAiPersonalityGetArmySizeHelpText = "CAiPersonality:GetArmySize()";
  constexpr const char* kAiPersonalityGetPlatoonSizeName = "GetPlatoonSize";
  constexpr const char* kAiPersonalityGetPlatoonSizeHelpText = "CAiPersonality:GetPlatoonSize()";
  constexpr const char* kAiPersonalityGetAttackFrequencyName = "GetAttackFrequency";
  constexpr const char* kAiPersonalityGetAttackFrequencyHelpText = "CAiPersonality:GetAttackFrequency()";
  constexpr const char* kAiPersonalityGetRepeatAttackFrequencyName = "GetRepeatAttackFrequency";
  constexpr const char* kAiPersonalityGetRepeatAttackFrequencyHelpText = "CAiPersonality:GetRepeatAttackFrequency()";
  constexpr const char* kAiPersonalityGetCounterForcesName = "GetCounterForces";
  constexpr const char* kAiPersonalityGetCounterForcesHelpText = "CAiPersonality:GetCounterForces()";
  constexpr const char* kAiPersonalityGetIntelGatheringName = "GetIntelGathering";
  constexpr const char* kAiPersonalityGetIntelGatheringHelpText = "CAiPersonality:GetIntelGathering()";
  constexpr const char* kAiPersonalityGetCoordinatedAttacksName = "GetCoordinatedAttacks";
  constexpr const char* kAiPersonalityGetCoordinatedAttacksHelpText = "CAiPersonality:GetCoordinatedAttacks()";
  constexpr const char* kAiPersonalityGetExpansionDrivenName = "GetExpansionDriven";
  constexpr const char* kAiPersonalityGetExpansionDrivenHelpText = "CAiPersonality:GetExpansionDriven()";
  constexpr const char* kAiPersonalityGetTechAdvancementName = "GetTechAdvancement";
  constexpr const char* kAiPersonalityGetTechAdvancementHelpText = "CAiPersonality:GetTechAdvancement()";
  constexpr const char* kAiPersonalityGetUpgradesDrivenName = "GetUpgradesDriven";
  constexpr const char* kAiPersonalityGetUpgradesDrivenHelpText = "CAiPersonality:GetUpgradesDriven()";
  constexpr const char* kAiPersonalityGetDefenseDrivenName = "GetDefenseDriven";
  constexpr const char* kAiPersonalityGetDefenseDrivenHelpText = "CAiPersonality:GetDefenseDriven()";
  constexpr const char* kAiPersonalityGetEconomyDrivenName = "GetEconomyDriven";
  constexpr const char* kAiPersonalityGetEconomyDrivenHelpText = "CAiPersonality:GetEconomyDriven()";
  constexpr const char* kAiPersonalityGetFactoryTycoonName = "GetFactoryTycoon";
  constexpr const char* kAiPersonalityGetFactoryTycoonHelpText = "CAiPersonality:GetFactoryTycoon()";
  constexpr const char* kAiPersonalityGetIntelBuildingTycoonName = "GetIntelBuildingTycoon";
  constexpr const char* kAiPersonalityGetIntelBuildingTycoonHelpText = "CAiPersonality:GetIntelBuildingTycoon()";
  constexpr const char* kAiPersonalityGetSuperWeaponTendencyName = "GetSuperWeaponTendency";
  constexpr const char* kAiPersonalityGetSuperWeaponTendencyHelpText = "CAiPersonality:GetSuperWeaponTendency()";
  constexpr const char* kAiPersonalityGetFavouriteStructuresName = "GetFavouriteStructures";
  constexpr const char* kAiPersonalityGetFavouriteStructuresHelpText = "CAiPersonality:GetFavouriteStructures()";
  constexpr const char* kAiPersonalityGetAirUnitsEmphasisName = "GetAirUnitsEmphasis";
  constexpr const char* kAiPersonalityGetAirUnitsEmphasisHelpText = "CAiPersonality:GetAirUnitsEmphasis()";
  constexpr const char* kAiPersonalityGetTankUnitsEmphasisName = "GetTankUnitsEmphasis";
  constexpr const char* kAiPersonalityGetTankUnitsEmphasisHelpText = "CAiPersonality:GetTankUnitsEmphasis()";
  constexpr const char* kAiPersonalityGetBotUnitsEmphasisName = "GetBotUnitsEmphasis";
  constexpr const char* kAiPersonalityGetBotUnitsEmphasisHelpText = "CAiPersonality:GetBotUnitsEmphasis()";
  constexpr const char* kAiPersonalityGetSeaUnitsEmphasisName = "GetSeaUnitsEmphasis";
  constexpr const char* kAiPersonalityGetSeaUnitsEmphasisHelpText = "CAiPersonality:GetSeaUnitsEmphasis()";
  constexpr const char* kAiPersonalityGetSpecialtyForcesEmphasisName = "GetSpecialtyForcesEmphasis";
  constexpr const char* kAiPersonalityGetSpecialtyForcesEmphasisHelpText =
    "CAiPersonality:GetSpecialtyForcesEmphasis()";
  constexpr const char* kAiPersonalityGetSupportUnitsEmphasisName = "GetSupportUnitsEmphasis";
  constexpr const char* kAiPersonalityGetSupportUnitsEmphasisHelpText = "CAiPersonality:GetSupportUnitsEmphasis()";
  constexpr const char* kAiPersonalityGetDirectDamageEmphasisName = "GetDirectDamageEmphasis";
  constexpr const char* kAiPersonalityGetDirectDamageEmphasisHelpText = "CAiPersonality:GetDirectDamageEmphasis()";
  constexpr const char* kAiPersonalityGetInDirectDamageEmphasisName = "GetInDirectDamageEmphasis";
  constexpr const char* kAiPersonalityGetInDirectDamageEmphasisHelpText = "CAiPersonality:GetInDirectDamageEmphasis()";
  constexpr const char* kAiPersonalityGetFavouriteUnitsName = "GetFavouriteUnits";
  constexpr const char* kAiPersonalityGetFavouriteUnitsHelpText = "CAiPersonality:GetFavouriteUnits()";
  constexpr const char* kAiPersonalityGetSurvivalEmphasisName = "GetSurvivalEmphasis";
  constexpr const char* kAiPersonalityGetSurvivalEmphasisHelpText = "CAiPersonality:GetSurvivalEmphasis()";
  constexpr const char* kAiPersonalityGetTeamSupportName = "GetTeamSupport";
  constexpr const char* kAiPersonalityGetTeamSupportHelpText = "CAiPersonality:GetTeamSupport()";
  constexpr const char* kAiPersonalityGetFormationUseName = "GetFormationUse";
  constexpr const char* kAiPersonalityGetFormationUseHelpText = "CAiPersonality:GetFormationUse()";
  constexpr const char* kAiPersonalityGetTargetSpreadName = "GetTargetSpread";
  constexpr const char* kAiPersonalityGetTargetSpreadHelpText = "CAiPersonality:GetTargetSpread()";
  constexpr const char* kAiPersonalityGetQuittingTendencyName = "GetQuittingTendency";
  constexpr const char* kAiPersonalityGetQuittingTendencyHelpText = "CAiPersonality:GetQuittingTendency()";
  constexpr const char* kAiPersonalityGetChatFrequencyName = "GetChatFrequency";
  constexpr const char* kAiPersonalityGetChatFrequencyHelpText = "CAiPersonality:GetChatFrequency()";
  constexpr std::int32_t kTemplateFieldCount = 33;
  constexpr float kDefaultDifficulty = 0.5f;

  scfa::RType* gCScriptObjectType = nullptr;
  scfa::RType* gSimType = nullptr;

  [[nodiscard]] scfa::RType* CachedCScriptObjectType()
  {
    if (!CScriptObject::sType) {
      CScriptObject::sType = scfa::CachedLookup<CScriptObject>(gCScriptObjectType);
    }
    return CScriptObject::sType;
  }

  [[nodiscard]] scfa::RType* CachedSimType()
  {
    if (!Sim::sType) {
      Sim::sType = scfa::CachedLookup<Sim>(gSimType);
    }
    return Sim::sType;
  }

  template <typename TObject>
  void WritePointerWithType(
    scfa::WriteArchive* const archive,
    TObject* const object,
    scfa::RType* const staticType,
    const scfa::TrackedPointerState state,
    const scfa::RRef& owner
  )
  {
    const scfa::RRef objectRef = scfa::MakeDerivedRef(object, staticType);
    scfa::WriteRawPointer(archive, objectRef, state, owner);
  }

  [[nodiscard]] const char* SafeCString(
    const char* value
  )
  {
    return value ? value : "";
  }

  /**
   * Loads `/lua/aipersonality.lua` and returns `AIPersonality` metatable,
   * falling back to `CScrLuaMetatableFactory<CAiPersonality>::sInstance`.
   */
  [[nodiscard]] LuaPlus::LuaObject LoadAiPersonalityMetatable(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject metatable;

    LuaPlus::LuaObject moduleObj = SCR_ImportLuaModule(state, kAiPersonalityModulePath);
    if (!moduleObj.IsNil()) {
      metatable = moduleObj.GetByName(kAiPersonalityClassName);
    }

    if (metatable.IsNil()) {
      scfa::Logf("No AIPersonality found, falling back to CAiPersonality.");
      metatable = CScrLuaMetatableFactory<CAiPersonality>::Instance().Get(state);
    }
    return metatable;
  }

  [[nodiscard]] LuaPlus::LuaObject FindTemplateRow(
    const LuaPlus::LuaObject& templateTable,
    const char* rowName
  )
  {
    const std::int32_t rowCount = templateTable.GetN();
    for (std::int32_t rowIndex = 1; rowIndex <= rowCount; ++rowIndex) {
      LuaPlus::LuaObject row = templateTable.GetByIndex(rowIndex);
      if (!row.IsTable() || row.GetN() != kTemplateFieldCount) {
        continue;
      }

      LuaPlus::LuaObject rowNameValue = row.GetByIndex(1);
      if (scfa::STR_EqualsNoCase(SafeCString(rowNameValue.GetString()), rowName)) {
        return row;
      }
    }
    return {};
  }

  void LoadRangeField(
    const LuaPlus::LuaObject& row,
    const std::int32_t fieldIndex,
    SAiPersonalityRange& outRange
  )
  {
    LuaPlus::LuaObject rangeObj = row.GetByIndex(fieldIndex);
    if (!rangeObj.IsTable()) {
      outRange = {};
      return;
    }

    outRange.mMinValue = static_cast<float>(rangeObj.GetByIndex(1).GetNumber());
    outRange.mMaxValue = static_cast<float>(rangeObj.GetByIndex(2).GetNumber());
  }

  void LoadStringListField(
    const LuaPlus::LuaObject& row,
    const std::int32_t fieldIndex,
    fa::vector<fa::string>& outList
  )
  {
    outList.clear();

    LuaPlus::LuaObject listObj = row.GetByIndex(fieldIndex);
    const std::int32_t count = listObj.GetN();
    if (count <= 0) {
      return;
    }

    outList.reserve(static_cast<std::size_t>(count));
    for (std::int32_t i = 1; i <= count; ++i) {
      LuaPlus::LuaObject itemObj = listObj.GetByIndex(i);
      fa::string value;
      value.assign_owned(SafeCString(itemObj.GetString()));
      outList.push_back(value);
    }
  }

} // namespace

scfa::RType* CAiPersonality::sType = nullptr;
CScrLuaMetatableFactory<CAiPersonality> CScrLuaMetatableFactory<CAiPersonality>::sInstance{};

/**
 * Reads one personality and two integer delay parameters, applies
 * difficulty-scaled adjustment, and returns one integer delay result.
 */
int moho::cfunc_CAiPersonalityAdjustDelayL(
  LuaPlus::LuaState* const state
)
{
  const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
  CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

  const LuaPlus::LuaStackObject delayArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    delayArg.TypeError("integer");
  }
  const int delay = fa::TruncateToInt(lua_tonumber(state->m_state, 2));

  const LuaPlus::LuaStackObject spreadArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    spreadArg.TypeError("integer");
  }
  const int spread = fa::TruncateToInt(lua_tonumber(state->m_state, 3));

  const float scaledAdjustment = (1.0f - personality->mDifficulty) * static_cast<float>(delay * spread);
  // The adjustment goes through a bare `fld`/`fistp` (round to nearest, ties to
  // even), not the `__ftol` truncation a cast gives.
  const int adjustedDelay = delay + fa::RoundToInt(scaledAdjustment);
  lua_pushnumber(state->m_state, static_cast<float>(adjustedDelay));
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityAdjustDelayL`.
 */
int moho::cfunc_CAiPersonalityAdjustDelay(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityAdjustDelayL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiPersonality:AdjustDelay()` Lua binder definition.
 */
CScrLuaInitForm* moho::func_CAiPersonalityAdjustDelay_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityAdjustDelayName,
    &moho::cfunc_CAiPersonalityAdjustDelay,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityAdjustDelayHelpText
  );
  return &binder;
}

namespace
{
  [[nodiscard]] CAiPersonality* ResolveAiPersonalityLuaSelf(
    lua_State* const luaContext,
    const char* const helpText
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (state == nullptr) {
      return nullptr;
    }

    moho::SCR_ExpectExactArgs(state, 1, helpText);

    const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
    return SCR_FromLua_CAiPersonality(personalityObject, state);
  }

  [[nodiscard]] float ComputeDifficultyScaledRange(
    const CAiPersonality* const personality,
    const SAiPersonalityRange& range
  ) noexcept
  {
    return ((1.0f - personality->mDifficulty) * range.mMinValue) + (range.mMaxValue * personality->mDifficulty);
  }

  int PushStringVectorTable(
    LuaPlus::LuaState* const state,
    const fa::vector<fa::string>& values
  )
  {
    LuaPlus::LuaObject resultTable;
    resultTable.AssignNewTable(state, static_cast<int>(values.size()), 0);

    // Each entry is a temporary `LuaObject::AssignString` handed to
    // `LuaObject::Insert(i, obj)`, i.e. the Lua-level `table.insert(t, i, v)`,
    // which records the length through `luaL_setn` (the weak sizes table) -- a
    // raw indexed store does not, and `table.getn` then disagrees once script
    // code appends by index.
    int luaIndex = 1;
    for (const fa::string& value : values) {
      LuaPlus::LuaObject entry;
      entry.AssignString(state, value.c_str());
      resultTable.Insert(luaIndex++, entry);
    }

    resultTable.PushStack(state);
    return 1;
  }

  template <SAiPersonalityRange CAiPersonality::* RangeMember>
  [[nodiscard]] int PushDifficultyScaledPersonalityRange(
    LuaPlus::LuaState* const state
  )
  {
    const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
    CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

    lua_State* const rawState = state->m_state;
    lua_pushnumber(rawState, ComputeDifficultyScaledRange(personality, personality->*RangeMember));
    (void)lua_gettop(rawState);
    return 1;
  }

  int LuaCallback_CAiPersonalityGetPersonalityName(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetPersonalityNameL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetChatPersonality(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetChatPersonalityL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetDifficulty(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetDifficultyL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetRepeatAttackFrequency(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetRepeatAttackFrequencyL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetCounterForces(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetCounterForcesL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetIntelGathering(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetIntelGatheringL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetCoordinatedAttacks(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetCoordinatedAttacksL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetExpansionDriven(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetExpansionDrivenL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetTechAdvancement(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetTechAdvancementL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetUpgradesDriven(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetUpgradesDrivenL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetDefenseDriven(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetDefenseDrivenL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetEconomyDriven(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetEconomyDrivenL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetFactoryTycoon(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetFactoryTycoonL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetIntelBuildingTycoon(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetIntelBuildingTycoonL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetSuperWeaponTendency(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetSuperWeaponTendencyL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetAirUnitsEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetAirUnitsEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetTankUnitsEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetTankUnitsEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetBotUnitsEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetBotUnitsEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetSeaUnitsEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetSeaUnitsEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetSpecialtyForcesEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetSpecialtyForcesEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetSupportUnitsEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetSupportUnitsEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetDirectDamageEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetDirectDamageEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetInDirectDamageEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetInDirectDamageEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetSurvivalEmphasis(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetSurvivalEmphasisL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetTeamSupport(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetTeamSupportL(moho::SCR_ResolveBindingState(luaContext));
  }

  int LuaCallback_CAiPersonalityGetFormationUse(
    lua_State* const luaContext
  )
  {
    return moho::cfunc_CAiPersonalityGetFormationUseL(moho::SCR_ResolveBindingState(luaContext));
  }

} // namespace

/**
 * Reads one `CAiPersonality` from Lua and pushes the personality-name string.
 */
int moho::cfunc_CAiPersonalityGetPersonalityNameL(
  LuaPlus::LuaState* const state
)
{
  const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
  CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

  lua_State* const rawState = state->m_state;
  lua_pushstring(rawState, personality->mPersonalityName.c_str());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the chat-personality string.
 */
int moho::cfunc_CAiPersonalityGetChatPersonalityL(
  LuaPlus::LuaState* const state
)
{
  const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
  CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

  lua_State* const rawState = state->m_state;
  lua_pushstring(rawState, personality->mChatPersonality.c_str());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the current difficulty value.
 */
int moho::cfunc_CAiPersonalityGetDifficultyL(
  LuaPlus::LuaState* const state
)
{
  const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
  CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

  lua_State* const rawState = state->m_state;
  lua_pushnumber(rawState, personality->mDifficulty);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * army-size value.
 */
int moho::cfunc_CAiPersonalityGetArmySizeL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mArmySize>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * platoon-size value.
 */
int moho::cfunc_CAiPersonalityGetPlatoonSizeL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mPlatoonSize>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * attack-frequency value.
 */
int moho::cfunc_CAiPersonalityGetAttackFrequencyL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mAttackFrequency>(state);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetArmySizeL`.
 */
int moho::cfunc_CAiPersonalityGetArmySize(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetArmySizeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetPlatoonSizeL`.
 */
int moho::cfunc_CAiPersonalityGetPlatoonSize(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetPlatoonSizeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetAttackFrequencyL`.
 */
int moho::cfunc_CAiPersonalityGetAttackFrequency(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetAttackFrequencyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * repeat-attack frequency.
 */
int moho::cfunc_CAiPersonalityGetRepeatAttackFrequencyL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mRepeatAttackFrequency>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * counter-forces value.
 */
int moho::cfunc_CAiPersonalityGetCounterForcesL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mCounterForces>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * intel-gathering value.
 */
int moho::cfunc_CAiPersonalityGetIntelGatheringL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mIntelGathering>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * coordinated-attacks value.
 */
int moho::cfunc_CAiPersonalityGetCoordinatedAttacksL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mCoordinatedAttacks>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * expansion-driven value.
 */
int moho::cfunc_CAiPersonalityGetExpansionDrivenL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mExpansionDriven>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * tech-advancement value.
 */
int moho::cfunc_CAiPersonalityGetTechAdvancementL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mTechAdvancement>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * upgrades-driven value.
 */
int moho::cfunc_CAiPersonalityGetUpgradesDrivenL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mUpgradesDriven>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * defense-driven value.
 */
int moho::cfunc_CAiPersonalityGetDefenseDrivenL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mDefenseDriven>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * economy-driven value.
 */
int moho::cfunc_CAiPersonalityGetEconomyDrivenL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mEconomyDriven>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * factory-tycoon value.
 */
int moho::cfunc_CAiPersonalityGetFactoryTycoonL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mFactoryTycoon>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * intel-building-tycoon value.
 */
int moho::cfunc_CAiPersonalityGetIntelBuildingTycoonL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mIntelBuildingTycoon>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * super-weapon-tendency value.
 */
int moho::cfunc_CAiPersonalityGetSuperWeaponTendencyL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mSuperWeaponTendency>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * air-units-emphasis value.
 */
int moho::cfunc_CAiPersonalityGetAirUnitsEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mAirUnitsEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * tank-units-emphasis value.
 */
int moho::cfunc_CAiPersonalityGetTankUnitsEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mTankUnitsEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * bot-units-emphasis value.
 */
int moho::cfunc_CAiPersonalityGetBotUnitsEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mBotUnitsEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted sea
 * units emphasis value.
 */
int moho::cfunc_CAiPersonalityGetSeaUnitsEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mSeaUnitsEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * specialty-forces emphasis value.
 */
int moho::cfunc_CAiPersonalityGetSpecialtyForcesEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mSpecialtyForcesEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * support-units emphasis value.
 */
int moho::cfunc_CAiPersonalityGetSupportUnitsEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mSupportUnitsEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * direct-damage-emphasis value.
 */
int moho::cfunc_CAiPersonalityGetDirectDamageEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mDirectDamageEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * indirect-damage-emphasis value.
 */
int moho::cfunc_CAiPersonalityGetInDirectDamageEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mIndirectDamageEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * survival-emphasis value.
 */
int moho::cfunc_CAiPersonalityGetSurvivalEmphasisL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mSurvivalEmphasis>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * team-support value.
 */
int moho::cfunc_CAiPersonalityGetTeamSupportL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mTeamSupport>(state);
}

/**
 * Reads one `CAiPersonality` from Lua and pushes the difficulty-weighted
 * formation-use value.
 */
int moho::cfunc_CAiPersonalityGetFormationUseL(
  LuaPlus::LuaState* const state
)
{
  return PushDifficultyScaledPersonalityRange<&CAiPersonality::mFormationUse>(state);
}

/**
 * Publishes the `CAiPersonality:GetPersonalityName()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetPersonalityName_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetPersonalityNameName,
    &LuaCallback_CAiPersonalityGetPersonalityName,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetPersonalityNameHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetChatPersonality()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetChatPersonality_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetChatPersonalityName,
    &LuaCallback_CAiPersonalityGetChatPersonality,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetChatPersonalityHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetDifficulty()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetDifficulty_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetDifficultyName,
    &LuaCallback_CAiPersonalityGetDifficulty,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetDifficultyHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetArmySize()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetArmySize_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetArmySizeName,
    &moho::cfunc_CAiPersonalityGetArmySize,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetArmySizeHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetPlatoonSize()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetPlatoonSize_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetPlatoonSizeName,
    &moho::cfunc_CAiPersonalityGetPlatoonSize,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetPlatoonSizeHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetAttackFrequency()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetAttackFrequency_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetAttackFrequencyName,
    &moho::cfunc_CAiPersonalityGetAttackFrequency,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetAttackFrequencyHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetRepeatAttackFrequency()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetRepeatAttackFrequency_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetRepeatAttackFrequencyName,
    &LuaCallback_CAiPersonalityGetRepeatAttackFrequency,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetRepeatAttackFrequencyHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetCounterForces()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetCounterForces_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetCounterForcesName,
    &LuaCallback_CAiPersonalityGetCounterForces,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetCounterForcesHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetIntelGathering()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetIntelGathering_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetIntelGatheringName,
    &LuaCallback_CAiPersonalityGetIntelGathering,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetIntelGatheringHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetCoordinatedAttacks()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetCoordinatedAttacks_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetCoordinatedAttacksName,
    &LuaCallback_CAiPersonalityGetCoordinatedAttacks,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetCoordinatedAttacksHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetExpansionDriven()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetExpansionDriven_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetExpansionDrivenName,
    &LuaCallback_CAiPersonalityGetExpansionDriven,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetExpansionDrivenHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetTechAdvancement()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetTechAdvancement_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetTechAdvancementName,
    &LuaCallback_CAiPersonalityGetTechAdvancement,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetTechAdvancementHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetUpgradesDriven()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetUpgradesDriven_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetUpgradesDrivenName,
    &LuaCallback_CAiPersonalityGetUpgradesDriven,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetUpgradesDrivenHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetDefenseDriven()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetDefenseDriven_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetDefenseDrivenName,
    &LuaCallback_CAiPersonalityGetDefenseDriven,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetDefenseDrivenHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetEconomyDriven()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetEconomyDriven_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetEconomyDrivenName,
    &LuaCallback_CAiPersonalityGetEconomyDriven,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetEconomyDrivenHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetFactoryTycoon()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetFactoryTycoon_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetFactoryTycoonName,
    &LuaCallback_CAiPersonalityGetFactoryTycoon,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetFactoryTycoonHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetIntelBuildingTycoon()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetIntelBuildingTycoon_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetIntelBuildingTycoonName,
    &LuaCallback_CAiPersonalityGetIntelBuildingTycoon,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetIntelBuildingTycoonHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetSuperWeaponTendency()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetSuperWeaponTendency_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetSuperWeaponTendencyName,
    &LuaCallback_CAiPersonalityGetSuperWeaponTendency,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetSuperWeaponTendencyHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetFavouriteStructures()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetFavouriteStructures_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetFavouriteStructuresName,
    &moho::cfunc_CAiPersonalityGetFavouriteStructures,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetFavouriteStructuresHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetAirUnitsEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetAirUnitsEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetAirUnitsEmphasisName,
    &LuaCallback_CAiPersonalityGetAirUnitsEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetAirUnitsEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetTankUnitsEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetTankUnitsEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetTankUnitsEmphasisName,
    &LuaCallback_CAiPersonalityGetTankUnitsEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetTankUnitsEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetBotUnitsEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetBotUnitsEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetBotUnitsEmphasisName,
    &LuaCallback_CAiPersonalityGetBotUnitsEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetBotUnitsEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetSeaUnitsEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetSeaUnitsEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetSeaUnitsEmphasisName,
    &LuaCallback_CAiPersonalityGetSeaUnitsEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetSeaUnitsEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetSpecialtyForcesEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetSpecialtyForcesEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetSpecialtyForcesEmphasisName,
    &LuaCallback_CAiPersonalityGetSpecialtyForcesEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetSpecialtyForcesEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetSupportUnitsEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetSupportUnitsEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetSupportUnitsEmphasisName,
    &LuaCallback_CAiPersonalityGetSupportUnitsEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetSupportUnitsEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetDirectDamageEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetDirectDamageEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetDirectDamageEmphasisName,
    &LuaCallback_CAiPersonalityGetDirectDamageEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetDirectDamageEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetInDirectDamageEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetInDirectDamageEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetInDirectDamageEmphasisName,
    &LuaCallback_CAiPersonalityGetInDirectDamageEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetInDirectDamageEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetFavouriteUnits()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetFavouriteUnits_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetFavouriteUnitsName,
    &moho::cfunc_CAiPersonalityGetFavouriteUnits,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetFavouriteUnitsHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetSurvivalEmphasis()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetSurvivalEmphasis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetSurvivalEmphasisName,
    &LuaCallback_CAiPersonalityGetSurvivalEmphasis,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetSurvivalEmphasisHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetTeamSupport()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetTeamSupport_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetTeamSupportName,
    &LuaCallback_CAiPersonalityGetTeamSupport,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetTeamSupportHelpText
  );
  return &binder;
}

/**
 * Publishes the `CAiPersonality:GetFormationUse()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetFormationUse_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetFormationUseName,
    &LuaCallback_CAiPersonalityGetFormationUse,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetFormationUseHelpText
  );
  return &binder;
}

/**
 * Reads one `CAiPersonality` and pushes `mFavouriteStructures` as Lua array
 * elements.
 */
int moho::cfunc_CAiPersonalityGetFavouriteStructuresL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  CAiPersonality* const personality =
    ResolveAiPersonalityLuaSelf(state->m_state, kAiPersonalityGetFavouriteStructuresHelpText);
  if (personality == nullptr) {
    return 0;
  }

  return PushStringVectorTable(state, personality->mFavouriteStructures);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetFavouriteStructuresL`.
 */
int moho::cfunc_CAiPersonalityGetFavouriteStructures(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetFavouriteStructuresL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads one `CAiPersonality` and pushes `mFavouriteUnits` as Lua array
 * elements.
 */
int moho::cfunc_CAiPersonalityGetFavouriteUnitsL(
  LuaPlus::LuaState* const state
)
{
  if (state == nullptr || state->m_state == nullptr) {
    return 0;
  }

  CAiPersonality* const personality =
    ResolveAiPersonalityLuaSelf(state->m_state, kAiPersonalityGetFavouriteUnitsHelpText);
  if (personality == nullptr) {
    return 0;
  }

  return PushStringVectorTable(state, personality->mFavouriteUnits);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetFavouriteUnitsL`.
 */
int moho::cfunc_CAiPersonalityGetFavouriteUnits(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetFavouriteUnitsL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads one `CAiPersonality` and pushes difficulty-scaled target spread.
 */
int moho::cfunc_CAiPersonalityGetTargetSpreadL(
  LuaPlus::LuaState* const state
)
{
  const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
  CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

  lua_State* const rawState = state->m_state;
  lua_pushnumber(rawState, ComputeDifficultyScaledRange(personality, personality->mTargetSpread));
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetTargetSpreadL`.
 */
int moho::cfunc_CAiPersonalityGetTargetSpread(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetTargetSpreadL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiPersonality:GetTargetSpread()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetTargetSpread_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetTargetSpreadName,
    &moho::cfunc_CAiPersonalityGetTargetSpread,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetTargetSpreadHelpText
  );
  return &binder;
}

/**
 * Reads one `CAiPersonality` and pushes difficulty-scaled quitting tendency.
 */
int moho::cfunc_CAiPersonalityGetQuittingTendencyL(
  LuaPlus::LuaState* const state
)
{
  const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
  CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

  lua_State* const rawState = state->m_state;
  lua_pushnumber(rawState, ComputeDifficultyScaledRange(personality, personality->mQuittingTendency));
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetQuittingTendencyL`.
 */
int moho::cfunc_CAiPersonalityGetQuittingTendency(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetQuittingTendencyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiPersonality:GetQuittingTendency()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetQuittingTendency_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetQuittingTendencyName,
    &moho::cfunc_CAiPersonalityGetQuittingTendency,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetQuittingTendencyHelpText
  );
  return &binder;
}

/**
 * Reads one `CAiPersonality` and pushes difficulty-scaled chat frequency.
 */
int moho::cfunc_CAiPersonalityGetChatFrequencyL(
  LuaPlus::LuaState* const state
)
{
  const LuaPlus::LuaObject personalityObject(LuaPlus::LuaStackObject(state, 1));
  CAiPersonality* const personality = SCR_FromLua_CAiPersonality(personalityObject, state);

  lua_State* const rawState = state->m_state;
  lua_pushnumber(rawState, ComputeDifficultyScaledRange(personality, personality->mChatFrequency));
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiPersonalityGetChatFrequencyL`.
 */
int moho::cfunc_CAiPersonalityGetChatFrequency(
  lua_State* const luaContext
)
{
  return cfunc_CAiPersonalityGetChatFrequencyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CAiPersonality:GetChatFrequency()` Lua binder.
 */
CScrLuaInitForm* moho::func_CAiPersonalityGetChatFrequency_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiPersonalityGetChatFrequencyName,
    &moho::cfunc_CAiPersonalityGetChatFrequency,
    &CScrLuaMetatableFactory<CAiPersonality>::Instance(),
    kAiPersonalityLuaClassName,
    kAiPersonalityGetChatFrequencyHelpText
  );
  return &binder;
}

/**
 * Allocates and stores the startup Lua metatable-factory index for
 * `CAiPersonality`.
 */
int moho::register_CScrLuaMetatableFactory_CAiPersonality_Index()
{
  const int index = CScrLuaObjectFactory::AllocateFactoryObjectIndex();
  CScrLuaMetatableFactory<CAiPersonality>::Instance().SetFactoryObjectIndexForRecovery(index);
  return index;
}

CScrLuaMetatableFactory<CAiPersonality>& CScrLuaMetatableFactory<CAiPersonality>::Instance()
{
  return sInstance;
}

namespace
{
  struct CAiPersonalityStartupBootstrap
  {
    CAiPersonalityStartupBootstrap()
    {
      (void)moho::register_CScrLuaMetatableFactory_CAiPersonality_Index();
    }
  };

  [[maybe_unused]] CAiPersonalityStartupBootstrap gCAiPersonalityStartupBootstrap;

} // namespace

LuaPlus::LuaObject CScrLuaMetatableFactory<CAiPersonality>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

/**
 * Parameterless CAiPersonality constructor taken by the reflection construct callback. Chains the default
 * `CScriptObject()` base ctor (no Lua metatable).
 */
CAiPersonality::CAiPersonality()
  : mSim(nullptr)
  , mPersonalityName()
  , mChatPersonality()
  , mArmySize{}
  , mPlatoonSize{}
  , mAttackFrequency{}
  , mRepeatAttackFrequency{}
  , mCounterForces{}
  , mIntelGathering{}
  , mCoordinatedAttacks{}
  , mExpansionDriven{}
  , mTechAdvancement{}
  , mUpgradesDriven{}
  , mDefenseDriven{}
  , mEconomyDriven{}
  , mFactoryTycoon{}
  , mIntelBuildingTycoon{}
  , mSuperWeaponTendency{}
  , mFavouriteStructures()
  , mAirUnitsEmphasis{}
  , mTankUnitsEmphasis{}
  , mBotUnitsEmphasis{}
  , mSeaUnitsEmphasis{}
  , mSpecialtyForcesEmphasis{}
  , mSupportUnitsEmphasis{}
  , mDirectDamageEmphasis{}
  , mIndirectDamageEmphasis{}
  , mFavouriteUnits()
  , mSurvivalEmphasis{}
  , mTeamSupport{}
  , mFormationUse{}
  , mTargetSpread{}
  , mQuittingTendency{}
  , mChatFrequency{}
{}

CAiPersonality::CAiPersonality(
  Sim* const sim
)
  : mSim(sim)
  , mPersonalityName()
  , mChatPersonality()
  , mArmySize{}
  , mPlatoonSize{}
  , mAttackFrequency{}
  , mRepeatAttackFrequency{}
  , mCounterForces{}
  , mIntelGathering{}
  , mCoordinatedAttacks{}
  , mExpansionDriven{}
  , mTechAdvancement{}
  , mUpgradesDriven{}
  , mDefenseDriven{}
  , mEconomyDriven{}
  , mFactoryTycoon{}
  , mIntelBuildingTycoon{}
  , mSuperWeaponTendency{}
  , mFavouriteStructures()
  , mAirUnitsEmphasis{}
  , mTankUnitsEmphasis{}
  , mBotUnitsEmphasis{}
  , mSeaUnitsEmphasis{}
  , mSpecialtyForcesEmphasis{}
  , mSupportUnitsEmphasis{}
  , mDirectDamageEmphasis{}
  , mIndirectDamageEmphasis{}
  , mFavouriteUnits()
  , mSurvivalEmphasis{}
  , mTeamSupport{}
  , mFormationUse{}
  , mTargetSpread{}
  , mQuittingTendency{}
  , mChatFrequency{}
  , mDifficulty(kDefaultDifficulty)
{
  if (mSim && mSim->mLuaState) {
    LuaPlus::LuaObject arg1;
    LuaPlus::LuaObject arg2;
    LuaPlus::LuaObject arg3;
    LuaPlus::LuaObject metatable = LoadAiPersonalityMetatable(mSim->mLuaState);
    CreateLuaObject(metatable, arg1, arg2, arg3);
  }

  mPersonalityName.assign_owned("None");
  mChatPersonality.assign_owned("None");
}

CAiPersonality::~CAiPersonality()
{
  // Member and base teardown only, including InstanceCounter<CAiPersonality>'s -1.
}

scfa::RType* CAiPersonality::GetClass() const
{
  scfa::RType* type = sType;
  if (!type) {
    type = scfa::LookupRType(typeid(CAiPersonality));
    sType = type;
  }
  return type;
}

scfa::RRef CAiPersonality::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

void CAiPersonality::ReadData()
{
  if (!mSim || !mSim->mLuaState) {
    return;
  }

  LuaPlus::LuaObject moduleObj = SCR_ImportLuaModule(mSim->mLuaState, kAiPersonalityModulePath);
  LuaPlus::LuaObject templateTable = SCR_GetLuaTableField(mSim->mLuaState, moduleObj, kAiPersonalityTemplateName);
  if (templateTable.IsNil()) {
    scfa::Logf("AIPersonalityTemplate not found.");
    return;
  }

  LuaPlus::LuaObject personalityTemplateRow = FindTemplateRow(templateTable, kDefaultPersonalityName);
  if (personalityTemplateRow.IsNil()) {
    scfa::Logf("Can't find the template for personality %s", kDefaultPersonalityName);
    return;
  }

  mPersonalityName.assign_owned(SafeCString(personalityTemplateRow.GetByIndex(1).GetString()));
  mChatPersonality.assign_owned(SafeCString(personalityTemplateRow.GetByIndex(2).GetString()));

  LoadRangeField(personalityTemplateRow, 3, mArmySize);
  LoadRangeField(personalityTemplateRow, 4, mPlatoonSize);
  LoadRangeField(personalityTemplateRow, 5, mAttackFrequency);
  LoadRangeField(personalityTemplateRow, 6, mRepeatAttackFrequency);
  LoadRangeField(personalityTemplateRow, 7, mCounterForces);
  LoadRangeField(personalityTemplateRow, 8, mIntelGathering);
  LoadRangeField(personalityTemplateRow, 9, mCoordinatedAttacks);
  LoadRangeField(personalityTemplateRow, 10, mExpansionDriven);
  LoadRangeField(personalityTemplateRow, 11, mTechAdvancement);
  LoadRangeField(personalityTemplateRow, 12, mUpgradesDriven);
  LoadRangeField(personalityTemplateRow, 13, mDefenseDriven);
  LoadRangeField(personalityTemplateRow, 14, mEconomyDriven);
  LoadRangeField(personalityTemplateRow, 15, mFactoryTycoon);
  LoadRangeField(personalityTemplateRow, 16, mIntelBuildingTycoon);
  LoadRangeField(personalityTemplateRow, 17, mSuperWeaponTendency);
  LoadStringListField(personalityTemplateRow, 18, mFavouriteStructures);
  LoadRangeField(personalityTemplateRow, 19, mAirUnitsEmphasis);
  LoadRangeField(personalityTemplateRow, 20, mTankUnitsEmphasis);
  LoadRangeField(personalityTemplateRow, 21, mBotUnitsEmphasis);
  LoadRangeField(personalityTemplateRow, 22, mSeaUnitsEmphasis);
  LoadRangeField(personalityTemplateRow, 23, mSpecialtyForcesEmphasis);
  LoadRangeField(personalityTemplateRow, 24, mSupportUnitsEmphasis);
  LoadRangeField(personalityTemplateRow, 25, mDirectDamageEmphasis);
  LoadRangeField(personalityTemplateRow, 26, mIndirectDamageEmphasis);
  LoadStringListField(personalityTemplateRow, 27, mFavouriteUnits);
  LoadRangeField(personalityTemplateRow, 28, mSurvivalEmphasis);
  LoadRangeField(personalityTemplateRow, 29, mTeamSupport);
  LoadRangeField(personalityTemplateRow, 30, mFormationUse);
  LoadRangeField(personalityTemplateRow, 31, mTargetSpread);
  LoadRangeField(personalityTemplateRow, 32, mQuittingTendency);
  LoadRangeField(personalityTemplateRow, 33, mChatFrequency);
}

void CAiPersonality::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Read(CachedCScriptObjectType(), this, owner);
  mSim = scfa::ReadPointerAs<Sim>(archive, owner, CachedSimType());
  archive->ReadString(&mPersonalityName);
  archive->ReadString(&mChatPersonality);

  scfa::RType* const rangeType = scfa::RTypeOf<SAiPersonalityRange>();
  SCFA_ASSERT(rangeType != nullptr);
  scfa::RType* const stringVectorType = scfa::RTypeOf<fa::vector<fa::string>>();
  SCFA_ASSERT(stringVectorType != nullptr);

  archive->Read(rangeType, &mArmySize, owner);
  archive->Read(rangeType, &mPlatoonSize, owner);
  archive->Read(rangeType, &mAttackFrequency, owner);
  archive->Read(rangeType, &mRepeatAttackFrequency, owner);
  archive->Read(rangeType, &mCounterForces, owner);
  archive->Read(rangeType, &mIntelGathering, owner);
  archive->Read(rangeType, &mCoordinatedAttacks, owner);
  archive->Read(rangeType, &mExpansionDriven, owner);
  archive->Read(rangeType, &mTechAdvancement, owner);
  archive->Read(rangeType, &mUpgradesDriven, owner);
  archive->Read(rangeType, &mDefenseDriven, owner);
  archive->Read(rangeType, &mEconomyDriven, owner);
  archive->Read(rangeType, &mFactoryTycoon, owner);
  archive->Read(rangeType, &mIntelBuildingTycoon, owner);
  archive->Read(rangeType, &mSuperWeaponTendency, owner);
  archive->Read(stringVectorType, &mFavouriteStructures, owner);
  archive->Read(rangeType, &mAirUnitsEmphasis, owner);
  archive->Read(rangeType, &mTankUnitsEmphasis, owner);
  archive->Read(rangeType, &mBotUnitsEmphasis, owner);
  archive->Read(rangeType, &mSeaUnitsEmphasis, owner);
  archive->Read(rangeType, &mSpecialtyForcesEmphasis, owner);
  archive->Read(rangeType, &mSupportUnitsEmphasis, owner);
  archive->Read(rangeType, &mDirectDamageEmphasis, owner);
  archive->Read(rangeType, &mIndirectDamageEmphasis, owner);
  archive->Read(stringVectorType, &mFavouriteUnits, owner);
  archive->Read(rangeType, &mSurvivalEmphasis, owner);
  archive->Read(rangeType, &mTeamSupport, owner);
  archive->Read(rangeType, &mFormationUse, owner);
  archive->Read(rangeType, &mTargetSpread, owner);
  archive->Read(rangeType, &mQuittingTendency, owner);
  archive->Read(rangeType, &mChatFrequency, owner);
  archive->ReadFloat(&mDifficulty);
}

void CAiPersonality::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef owner{};
  archive->Write(CachedCScriptObjectType(), const_cast<CAiPersonality*>(this), owner);
  WritePointerWithType(archive, mSim, CachedSimType(), scfa::TrackedPointerState::Unowned, owner);
  archive->WriteString(const_cast<fa::string*>(&mPersonalityName));
  archive->WriteString(const_cast<fa::string*>(&mChatPersonality));

  scfa::RType* const rangeType = scfa::RTypeOf<SAiPersonalityRange>();
  SCFA_ASSERT(rangeType != nullptr);
  scfa::RType* const stringVectorType = scfa::RTypeOf<fa::vector<fa::string>>();
  SCFA_ASSERT(stringVectorType != nullptr);

  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mArmySize), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mPlatoonSize), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mAttackFrequency), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mRepeatAttackFrequency), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mCounterForces), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mIntelGathering), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mCoordinatedAttacks), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mExpansionDriven), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mTechAdvancement), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mUpgradesDriven), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mDefenseDriven), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mEconomyDriven), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mFactoryTycoon), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mIntelBuildingTycoon), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mSuperWeaponTendency), owner);
  archive->Write(stringVectorType, const_cast<fa::vector<fa::string>*>(&mFavouriteStructures), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mAirUnitsEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mTankUnitsEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mBotUnitsEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mSeaUnitsEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mSpecialtyForcesEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mSupportUnitsEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mDirectDamageEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mIndirectDamageEmphasis), owner);
  archive->Write(stringVectorType, const_cast<fa::vector<fa::string>*>(&mFavouriteUnits), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mSurvivalEmphasis), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mTeamSupport), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mFormationUse), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mTargetSpread), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mQuittingTendency), owner);
  archive->Write(rangeType, const_cast<SAiPersonalityRange*>(&mChatFrequency), owner);
  archive->WriteFloat(mDifficulty);
}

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
  struct CAiPersonalityLuaFuncDefBootstrap
  {
    CAiPersonalityLuaFuncDefBootstrap()
    {
      (void)::moho::func_CAiPersonalityGetPersonalityName_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetChatPersonality_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetDifficulty_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetArmySize_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetPlatoonSize_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetAttackFrequency_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetRepeatAttackFrequency_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetCounterForces_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetIntelGathering_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetCoordinatedAttacks_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetExpansionDriven_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetTechAdvancement_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetUpgradesDriven_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetDefenseDriven_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetEconomyDriven_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetFactoryTycoon_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetIntelBuildingTycoon_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetSuperWeaponTendency_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetFavouriteStructures_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetAirUnitsEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetTankUnitsEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetBotUnitsEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetSeaUnitsEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetSpecialtyForcesEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetSupportUnitsEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetDirectDamageEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetInDirectDamageEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetFavouriteUnits_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetSurvivalEmphasis_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetTeamSupport_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetFormationUse_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetTargetSpread_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetQuittingTendency_LuaFuncDef();
      (void)::moho::func_CAiPersonalityGetChatFrequency_LuaFuncDef();
      (void)::moho::func_CAiPersonalityAdjustDelay_LuaFuncDef();
    }
  };

  const CAiPersonalityLuaFuncDefBootstrap gCAiPersonalityLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  void CAiPersonality::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CAiPersonality()), 0u);
  }

  struct CAiPersonalityConstruct : scfa::SerConstructHelper<CAiPersonality>
  {};
} // namespace moho

namespace
{
  moho::CAiPersonalityConstruct gCAiPersonalityConstruct;
} // namespace

namespace moho
{
  struct CAiPersonalitySerializer : scfa::SerSaveLoadHelper<CAiPersonality>
  {};
} // namespace moho

namespace
{
  moho::CAiPersonalitySerializer gCAiPersonalitySerializer;
} // namespace
