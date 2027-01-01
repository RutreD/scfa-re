// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "lua/LuaObject.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CScriptObject.h"
#include "moho/task/CTask.h"

namespace moho
{
  class CScrLuaInitForm;

  class CAiNavigatorImpl :
    public IAiNavigator,
    public CTask,
    public CScriptObject,
    public InstanceCounter<CAiNavigatorImpl>
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): a unit's own one sits in the
     * block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED

    CAiNavigatorImpl();

    explicit CAiNavigatorImpl(Unit* unit);

    ~CAiNavigatorImpl() override;

    /**
     * Loads reflected base lanes (`IAiNavigator`, `CScriptObject`, `CTask`)
     * followed by unit pointer, ignore-formation flag, and navigator status.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version);

    /**
     * Saves reflected base lanes (`IAiNavigator`, `CScriptObject`, `CTask`)
     * followed by unit pointer, ignore-formation flag, and navigator status.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version) const;

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    [[nodiscard]]
    Unit* GetUnit() override;

    void AbortMove() override;

    void BroadcastResumeTaskEvent() override;

    [[nodiscard]]
    EAiNavigatorStatus GetStatus() const override;

    void Func1() override;

    [[nodiscard]]
    SNavPath* GetNavPath() const override;

    void PushStack(LuaPlus::LuaState* luaState) override;

    [[nodiscard]]
    bool NavigatorMakeIdle() override;

  protected:
    /**
     * Loads `/lua/sim/Navigator.lua`, resolves `Navigator` table, then falls back
     * to CAiNavigatorImpl Lua metatable factory when needed.
     */
    [[nodiscard]]
    LuaPlus::LuaObject GetMetatable(LuaPlus::LuaState* luaState);

  public:
    static scfa::RType* sType;

    /**
     * Call after a change of `mStatus` or `mIgnoreFormation`, which the unit's tick reads.
     */
    void NoteNavigatorInput() const noexcept;

    Unit* mUnit;
    std::uint8_t mIgnoreFormation;
    EAiNavigatorStatus mStatus;
  };

  template <>
  class CScrLuaMetatableFactory<CAiNavigatorImpl> final : public CScrLuaObjectFactory
  {
  public:
    CScrLuaMetatableFactory();

    [[nodiscard]]
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    static CScrLuaMetatableFactory sInstance;
  };

  using CAiNavigatorImplSetGoal_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplSetDestUnit_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplAbortMove_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplGetGoalPos_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplGetStatus_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplHasGoodPath_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplFollowingLeader_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplIgnoreFormation_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplIsIgnorningFormation_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplAtGoal_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiNavigatorImplCanPathToGoal_LuaFuncDef = ::moho::CScrLuaBinder;

  CScrLuaInitForm* register_CAiNavigatorImplLuaInitFormAnchor();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplSetGoal_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplSetGoal_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplSetDestUnit_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplSetDestUnit_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplAbortMove_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplAbortMove_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplBroadcastResumeTaskEvent_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplSetSpeedThroughGoal_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplGetCurrentTargetPos_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplGetGoalPos_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplGetGoalPos_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplGetStatus_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplGetStatus_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplHasGoodPath_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplHasGoodPath_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplFollowingLeader_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplFollowingLeader_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplIgnoreFormation_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplIgnoreFormation_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplIsIgnorningFormation_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplAtgoal_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplAtGoal_LuaFuncDef();

  /**
   * Forwards startup thunk to `func_CAiNavigatorImplCanPathToGoal_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiNavigatorImplCanPathToGoal_LuaFuncDef();

  /**
   * Allocates and stores the startup Lua metatable-factory index for
   * `CScrLuaMetatableFactory<CAiNavigatorImpl>`.
   */
  int register_CScrLuaMetatableFactory_CAiNavigatorImpl_Index();

} // namespace moho
