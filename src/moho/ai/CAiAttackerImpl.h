// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include "legacy/containers/Vector.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/EAiAttackerEvent.h"
#include "moho/ai/IAiAttacker.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/misc/WeakPtr.h"
#include "moho/script/CScriptObject.h"
#include "moho/task/CTaskThread.h"
#include "moho/math/Vector3.h"

#include <cstddef>
#include <cstdint>

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace scfa::core
{
  template <class T, std::size_t N>
  class FastVectorN;
}

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  template <class T>
  struct WeakPtr;
  struct RUnitBlueprintWeapon;
  class CAcquireTargetTask;
  class CollisionBeamEntity;
  class CScrLuaInitForm;
  class Entity;
  class Projectile;
  class Unit;
  class UnitWeapon;

  /**
   * Added in our engine implementation: a weapon's search leaves the walk over the ground to the last test, and the
   * check mode that compares its answers with the plain search.
   */
  extern bool sim_TargetRayLast;
  extern bool sim_TargetRayLastCheck;

  /**
   * `CScriptObject`. Both constructors run the two base constructors,
   * and the destructor ends in both base destructors.
   */
  class CAiAttackerImpl : public IAiAttacker, public CScriptObject
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): one made for a unit while its part scope is
     * open sits in the block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED
    /**
     * Attacker targeting outcome recorded into `mReportingState` and
     * broadcast to listeners by `SetState`. These are the
     * `moho::CAiAttackerImpl::State` values the acquire-target task scheduler
     * feeds to `SetState` each tick.
     */
    enum class State : std::int32_t
    {
      AAS_CannotTarget = 0,
      AAS_CanTarget = 1,
      AAS_2 = 2,
      AAS_CannotAttack = 3,
      AAS_NoTarget = 4,
      AAS_TargetExempt = 5,
      AAS_6 = 6,
      AAS_7 = 7,
      AAS_OverShotCount = 8,
    };

    /**
     * The `mReportingState` is left at zero.
     */
    CAiAttackerImpl() noexcept;

    /**
     * Gameplay constructor. Runs the same lane initialization as the deserialization ctor above, binds `mUnit`, reports
     * `AAS_CannotTarget`, and starts the attacker's own task thread on the owning brain's third task stage.
     */
    explicit CAiAttackerImpl(Unit* unit);

    ~CAiAttackerImpl() override;

    void WeaponsOnDestroy() override;

    Unit* GetUnit() override;

    bool WeaponsBusy() override;

    CTaskStage* GetTaskStage() override;

    UnitWeapon* CreateWeapon(RUnitBlueprintWeapon* weaponBlueprint) override;

    int GetWeaponCount() override;

    UnitWeapon* GetWeapon(int index) override;

    void SetDesiredTarget(CAiTarget* target) override;

    CAiTarget* GetDesiredTarget() override;

    void OnWeaponHaltFire() override;

    bool CanAttackTarget(CAiTarget* target) override;

    bool PickTarget(Entity* targetEntity) override;

    Entity* FindBestEnemy(
      UnitWeapon* weapon,
      scfa::core::FastVectorN<WeakPtr<Entity>, 20>* blipsInRange,
      float maxRange,
      bool use3DDistance
    ) override;

    /**
     * `FindBestEnemy` with the tests that need far memory last (sim_TargetRayLast) or in their first order.
     */
    template <bool kRayLast>
    [[nodiscard]] Entity* FindBestEnemyBy(
      UnitWeapon* weapon,
      scfa::core::FastVectorN<WeakPtr<Entity>, 20>* entities,
      float range,
      bool use3DDistance
    );

    UnitWeapon* GetTargetWeapon(CAiTarget* target) override;

    UnitWeapon* GetPrimaryWeapon() override;

    float GetMaxWeaponRange() override;

    bool VectorIsWithinWeaponAttackRange(UnitWeapon* weapon, const moho::math::Vector3f* targetPos) override;

    bool VectorIsWithinAttackRange(const moho::math::Vector3f* targetPos) override;

    bool TargetIsWithinWeaponAttackRange(UnitWeapon* weapon, CAiTarget* target) override;

    bool TargetIsWithinAttackRange(CAiTarget* target) override;

    bool IsTooClose(CAiTarget* target) override;

    bool IsTargetExempt(Entity* target) override;

    CAiTarget* HasSlavedTarget(UnitWeapon** outWeapon) override;

    void ResetReportingState() override;

    void TransmitProjectileImpactEvent(UnitWeapon* weapon, Projectile* projectile) override;

    void TransmitBeamImpactEvent(UnitWeapon* weapon, CollisionBeamEntity* beam) override;

    void ForceEngage(Entity* target) override;

    void PushStack(LuaPlus::LuaState* luaState) override;

    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

  public:
    /**
     * Applies a null/clear desired-target payload to the attacker and unlinks
     * the temporary weak-target node from owner chain state.
     */
    void Stop();

    /**
     * Added in our engine implementation: every weapon of the unit lets go of its target.
     */
    void DropWeaponTargets();

    /**
     * Records a new targeting `State` into `mReportingState` and broadcasts it to
     * the attacker's listeners, but only when the state actually changes.
     */
    void SetState(State state);

    /**
     * Finds the best enemy projectile to intercept for `weapon`: gathers projectiles within the weapon's tracking
     * radius of this unit, filters them by liveness, enemy allegiance, weapon layer/height caps.
     */
    [[nodiscard]] Entity* TrackToTarget(UnitWeapon* weapon);

    /**
     * Loads the serialized attacker state lanes and repopulates owned pointer
     * vectors.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves attacker base, pointer-vector, stage/thread, desired-target, and
     * reporting-state lanes.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads owned `UnitWeapon*` and `CAcquireTargetTask*` pointer vectors.
     */
    static void DeserializePointerVectors(scfa::ReadArchive* archive, CAiAttackerImpl* object);

    /**
     * Saves owned `UnitWeapon*` and `CAcquireTargetTask*` pointer vectors.
     */
    static void SerializePointerVectors(scfa::WriteArchive* archive, const CAiAttackerImpl* object);

    /**
     * Builds a default attacker for an archive load and hands it back
     * unowned; its members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    // `WeaponExtraData` / `TryGetWeaponExtraData` / `ReadExtraDataValue` used to
    // sit here, reading a weapon through a `WeaponEmitterEntryView` reach-in
    // whose `extraKey` and `extraRef` were `UnitWeapon::mBone`
    // and the first word of `UnitWeapon::mTarget.targetEntity` all along, and
    // whose `extraValue` was `Entity::id_` reached
    // through the weak node's owner-link slot. `Unit::GetExtraData`, their only
    // caller, now reads those two typed fields directly.

  public:
    static scfa::RType* sType;

    Unit* mUnit = nullptr;
    CTaskStage mStage;
    fa::vector<UnitWeapon*> mWeapons;
    CAiTarget mDesiredTarget;
    WeakPtr<CTaskThread> mThread;
    fa::vector<CAcquireTargetTask*> mTasks;
    EAiAttackerEvent mReportingState{};
  };

  /**
   * Allocates one attacker sidecar bound to `unit`. The sibling of `AI_CreateBuilder` / `AI_CreateSiloBuilder` /
   * `AI_CreateTransport`, and the only way `Unit`'s gameplay constructor obtains one.
   */
  [[nodiscard]] CAiAttackerImpl* AI_CreateAttacker(Unit* unit);

  /**
   * Underlying Lua function-definition publishers referenced by this thunk pack.
   */
  CScrLuaInitForm* func_CAiAttackerImplGetUnit_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplGetWeaponCount_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplSetDesiredTarget_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplGetDesiredTarget_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplStop_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplCanAttackTarget_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplFindBestEnemy_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplGetTargetWeapon_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplIsWithinAttackRange_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplIsTooClose_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplIsTargetExempt_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplHasSlavedTarget_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplResetReportingState_LuaFuncDef();
  CScrLuaInitForm* func_CAiAttackerImplForceEngage_LuaFuncDef();

  CScrLuaInitForm* register_CAiAttackerImplLuaInitFormAnchor();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplGetUnit_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplGetUnit_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplGetWeaponCount_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplGetWeaponCount_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplSetDesiredTarget_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplSetDesiredTarget_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplGetDesiredTarget_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplGetDesiredTarget_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplStop_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplStop_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplCanAttackTarget_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplCanAttackTarget_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplFindBestEnemy_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplFindBestEnemy_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplGetTargetWeapon_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplGetTargetWeapon_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplIsWithinAttackRange_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplIsWithinAttackRange_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplIsTooClose_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplIsTooClose_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplIsTargetExempt_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplIsTargetExempt_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplHasSlavedTarget_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplHasSlavedTarget_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplResetReportingState_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplResetReportingState_LuaFuncDef();

  /**
   * Forwards the startup thunk to `func_CAiAttackerImplForceEngage_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CAiAttackerImplForceEngage_LuaFuncDef();

  /**
   * Allocates and stores the startup Lua factory index lane for
   * `CScrLuaMetatableFactory<CAiAttackerImpl>`.
   */
  int register_CScrLuaMetatableFactory_CAiAttackerImpl_Index();

  using CAiAttackerImplGetUnit_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplGetWeaponCount_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplSetDesiredTarget_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplGetDesiredTarget_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplStop_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplCanAttackTarget_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplFindBestEnemy_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplGetTargetWeapon_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplGetPrimaryWeapon_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplGetMaxWeaponRange_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplIsWithinAttackRange_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplIsTooClose_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplIsTargetExempt_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplHasSlavedTarget_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplResetReportingState_LuaFuncDef = ::moho::CScrLuaBinder;

  using CAiAttackerImplForceEngage_LuaFuncDef = ::moho::CScrLuaBinder;

} // namespace moho
