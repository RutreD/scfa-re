// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CScriptObject.h"

#include "legacy/containers/String.h"

struct lua_State;

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class Sim;

  struct SAiPersonalityRange
  {
    float mMinValue;
    float mMaxValue;
  };

  class CAiPersonality : public CScriptObject, public InstanceCounter<CAiPersonality>
  {
  public:
    /**
     * Parameterless (no-Sim) constructor used by the reflection construct callback.
     */
    CAiPersonality();

    /**
     * Initializes scripting/metatable state and personality defaults.
     */
    explicit CAiPersonality(Sim* sim);

    ~CAiPersonality() override;

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Loads `/lua/aipersonality.lua`, finds `AIPersonalityTemplate["AverageJoe"]`,
     * and fills all profile ranges/string lists.
     */
    void ReadData();

    /**
     * Builds a new `CAiPersonality` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads reflected CAiPersonality state fields from one read archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves reflected CAiPersonality state fields into one write archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    static scfa::RType* sType;

    Sim* mSim;
    fa::string mPersonalityName;
    fa::string mChatPersonality;
    SAiPersonalityRange mArmySize;
    SAiPersonalityRange mPlatoonSize;
    SAiPersonalityRange mAttackFrequency;
    SAiPersonalityRange mRepeatAttackFrequency;
    SAiPersonalityRange mCounterForces;
    SAiPersonalityRange mIntelGathering;
    SAiPersonalityRange mCoordinatedAttacks;
    SAiPersonalityRange mExpansionDriven;
    SAiPersonalityRange mTechAdvancement;
    SAiPersonalityRange mUpgradesDriven;
    SAiPersonalityRange mDefenseDriven;
    SAiPersonalityRange mEconomyDriven;
    SAiPersonalityRange mFactoryTycoon;
    SAiPersonalityRange mIntelBuildingTycoon;
    SAiPersonalityRange mSuperWeaponTendency;
    fa::vector<fa::string> mFavouriteStructures;
    SAiPersonalityRange mAirUnitsEmphasis;
    SAiPersonalityRange mTankUnitsEmphasis;
    SAiPersonalityRange mBotUnitsEmphasis;
    SAiPersonalityRange mSeaUnitsEmphasis;
    SAiPersonalityRange mSpecialtyForcesEmphasis;
    SAiPersonalityRange mSupportUnitsEmphasis;
    SAiPersonalityRange mDirectDamageEmphasis;
    SAiPersonalityRange mIndirectDamageEmphasis;
    fa::vector<fa::string> mFavouriteUnits;
    SAiPersonalityRange mSurvivalEmphasis;
    SAiPersonalityRange mTeamSupport;
    SAiPersonalityRange mFormationUse;
    SAiPersonalityRange mTargetSpread;
    SAiPersonalityRange mQuittingTendency;
    SAiPersonalityRange mChatFrequency;
    float mDifficulty;
  };

  template <>
  class CScrLuaMetatableFactory<CAiPersonality> final : public CScrLuaObjectFactory
  {
  public:
    [[nodiscard]]
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    static CScrLuaMetatableFactory sInstance;
  };

  /**
   * Allocates and stores the startup Lua metatable-factory index for
   * `CAiPersonality`.
   */
  int register_CScrLuaMetatableFactory_CAiPersonality_Index();

  using CAiPersonalityGetPersonalityName_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetChatPersonality_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetDifficulty_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityAdjustDelay_LuaFuncDef = ::moho::CScrLuaBinder;

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityAdjustDelayL`.
   */
  int cfunc_CAiPersonalityAdjustDelay(lua_State* luaContext);

  /**
   * Publishes the `CAiPersonality:AdjustDelay()` Lua binder definition.
   */
  CScrLuaInitForm* func_CAiPersonalityAdjustDelay_LuaFuncDef();

  /**
   * Applies one difficulty-scaled delay adjustment and returns the final
   * integer delay value.
   */
  int cfunc_CAiPersonalityAdjustDelayL(LuaPlus::LuaState* state);

  /**
   * Returns one personality-name string for the current Lua-side personality
   * object.
   */
  int cfunc_CAiPersonalityGetPersonalityNameL(LuaPlus::LuaState* state);

  /**
   * Returns one chat-personality string for the current Lua-side personality
   * object.
   */
  int cfunc_CAiPersonalityGetChatPersonalityL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty scalar for the current Lua-side personality object.
   */
  int cfunc_CAiPersonalityGetDifficultyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetArmySizeL`.
   */
  int cfunc_CAiPersonalityGetArmySize(lua_State* luaContext);

  /**
   * Publishes the `CAiPersonality:GetArmySize()` Lua binder definition.
   */
  CScrLuaInitForm* func_CAiPersonalityGetArmySize_LuaFuncDef();

  /**
   * Returns one difficulty-weighted army-size value.
   */
  int cfunc_CAiPersonalityGetArmySizeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetPlatoonSizeL`.
   */
  int cfunc_CAiPersonalityGetPlatoonSize(lua_State* luaContext);

  /**
   * Publishes the `CAiPersonality:GetPlatoonSize()` Lua binder definition.
   */
  CScrLuaInitForm* func_CAiPersonalityGetPlatoonSize_LuaFuncDef();

  /**
   * Returns one difficulty-weighted platoon-size value.
   */
  int cfunc_CAiPersonalityGetPlatoonSizeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetAttackFrequencyL`.
   */
  int cfunc_CAiPersonalityGetAttackFrequency(lua_State* luaContext);

  /**
   * Publishes the `CAiPersonality:GetAttackFrequency()` Lua binder definition.
   */
  CScrLuaInitForm* func_CAiPersonalityGetAttackFrequency_LuaFuncDef();

  /**
   * Returns one difficulty-weighted attack-frequency value.
   */
  int cfunc_CAiPersonalityGetAttackFrequencyL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted repeat-attack-frequency value.
   */
  int cfunc_CAiPersonalityGetRepeatAttackFrequencyL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted counter-forces value.
   */
  int cfunc_CAiPersonalityGetCounterForcesL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted intel-gathering value.
   */
  int cfunc_CAiPersonalityGetIntelGatheringL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted coordinated-attacks value.
   */
  int cfunc_CAiPersonalityGetCoordinatedAttacksL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted expansion-driven value.
   */
  int cfunc_CAiPersonalityGetExpansionDrivenL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted tech-advancement value.
   */
  int cfunc_CAiPersonalityGetTechAdvancementL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted upgrades-driven value.
   */
  int cfunc_CAiPersonalityGetUpgradesDrivenL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted defense-driven value.
   */
  int cfunc_CAiPersonalityGetDefenseDrivenL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted economy-driven value.
   */
  int cfunc_CAiPersonalityGetEconomyDrivenL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted factory-tycoon value.
   */
  int cfunc_CAiPersonalityGetFactoryTycoonL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted intel-building-tycoon value.
   */
  int cfunc_CAiPersonalityGetIntelBuildingTycoonL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted super-weapon-tendency value.
   */
  int cfunc_CAiPersonalityGetSuperWeaponTendencyL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted air-units-emphasis value.
   */
  int cfunc_CAiPersonalityGetAirUnitsEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted tank-units-emphasis value.
   */
  int cfunc_CAiPersonalityGetTankUnitsEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted bot-units-emphasis value.
   */
  int cfunc_CAiPersonalityGetBotUnitsEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted sea-units-emphasis value.
   */
  int cfunc_CAiPersonalityGetSeaUnitsEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted specialty-forces-emphasis value.
   */
  int cfunc_CAiPersonalityGetSpecialtyForcesEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted support-units-emphasis value.
   */
  int cfunc_CAiPersonalityGetSupportUnitsEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted direct-damage-emphasis value.
   */
  int cfunc_CAiPersonalityGetDirectDamageEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted indirect-damage-emphasis value.
   */
  int cfunc_CAiPersonalityGetInDirectDamageEmphasisL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetFavouriteStructuresL`.
   */
  int cfunc_CAiPersonalityGetFavouriteStructures(lua_State* luaContext);

  /**
   * Pushes `mFavouriteStructures` as one Lua array-table of strings.
   */
  int cfunc_CAiPersonalityGetFavouriteStructuresL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetFavouriteUnitsL`.
   */
  int cfunc_CAiPersonalityGetFavouriteUnits(lua_State* luaContext);

  /**
   * Pushes `mFavouriteUnits` as one Lua array-table of strings.
   */
  int cfunc_CAiPersonalityGetFavouriteUnitsL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted survival-emphasis value.
   */
  int cfunc_CAiPersonalityGetSurvivalEmphasisL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted team-support value.
   */
  int cfunc_CAiPersonalityGetTeamSupportL(LuaPlus::LuaState* state);

  /**
   * Returns one difficulty-weighted formation-use value.
   */
  int cfunc_CAiPersonalityGetFormationUseL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetTargetSpreadL`.
   */
  int cfunc_CAiPersonalityGetTargetSpread(lua_State* luaContext);

  /**
   * Publishes the `CAiPersonality:GetTargetSpread()` Lua binder definition.
   */
  CScrLuaInitForm* func_CAiPersonalityGetTargetSpread_LuaFuncDef();

  /**
   * Returns one difficulty-weighted target-spread value.
   */
  int cfunc_CAiPersonalityGetTargetSpreadL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetQuittingTendencyL`.
   */
  int cfunc_CAiPersonalityGetQuittingTendency(lua_State* luaContext);

  /**
   * Publishes the `CAiPersonality:GetQuittingTendency()` Lua binder definition.
   */
  CScrLuaInitForm* func_CAiPersonalityGetQuittingTendency_LuaFuncDef();

  /**
   * Returns one difficulty-weighted quitting-tendency value.
   */
  int cfunc_CAiPersonalityGetQuittingTendencyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAiPersonalityGetChatFrequencyL`.
   */
  int cfunc_CAiPersonalityGetChatFrequency(lua_State* luaContext);

  /**
   * Publishes the `CAiPersonality:GetChatFrequency()` Lua binder definition.
   */
  CScrLuaInitForm* func_CAiPersonalityGetChatFrequency_LuaFuncDef();

  /**
   * Returns one difficulty-weighted chat-frequency value.
   */
  int cfunc_CAiPersonalityGetChatFrequencyL(LuaPlus::LuaState* state);

  using CAiPersonalityGetArmySize_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetPlatoonSize_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetAttackFrequency_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetRepeatAttackFrequency_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetCounterForces_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetIntelGathering_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetCoordinatedAttacks_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetExpansionDriven_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetTechAdvancement_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetUpgradesDriven_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetDefenseDriven_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetEconomyDriven_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetFactoryTycoon_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetIntelBuildingTycoon_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetSuperWeaponTendency_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetFavouriteStructures_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetAirUnitsEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetTankUnitsEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetBotUnitsEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetSeaUnitsEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetSpecialtyForcesEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetSupportUnitsEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetDirectDamageEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetInDirectDamageEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetFavouriteUnits_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetSurvivalEmphasis_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetTeamSupport_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetFormationUse_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetTargetSpread_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetQuittingTendency_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiPersonalityGetChatFrequency_LuaFuncDef = ::moho::CScrLuaBinder;

} // namespace moho
