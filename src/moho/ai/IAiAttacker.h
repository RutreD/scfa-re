// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "moho/unit/Broadcaster.h"
#include "moho/math/Vector3.h"

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace scfa
{
  class RType;
} // namespace scfa

namespace scfa::core
{
  template <class T, std::size_t N>
  class FastVectorN;
} // namespace scfa::core

namespace scfa
{
  class ReadArchive;
  class RRef;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CAcquireTargetTask;
  class CAiTarget;
  class CollisionBeamEntity;
  class CTaskStage;
  class Entity;
  class Projectile;
  class Unit;
  class UnitWeapon;
  struct RUnitBlueprintWeapon;
  template <class T>
  struct WeakPtr;

  /**
   * melee tasks subscribe to.
   */
  class IAiAttacker : public Broadcaster<EAiAttackerEvent>
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive, int version, const scfa::RRef& ownerRef) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive, int version, const scfa::RRef& ownerRef);

    /**
     * Installs the interface vtable; the `Broadcaster` base self-links the
     * listener ring.
     */
    IAiAttacker();

    /**
     * Unlinks the listener ring (the base's destructor) and, in the deleting
     * form, frees the object.
     */
    virtual ~IAiAttacker();

    /**
     * Slots 1..28 are `_purecall` in the interface vtable and resolve to `CAiAttackerImpl`'s overrides, the only
     * implementation; names and signatures are that class's.
     */
    virtual void WeaponsOnDestroy() = 0;                                         // slot 1
    virtual Unit* GetUnit() = 0;                                                 // slot 2
    virtual bool WeaponsBusy() = 0;                                              // slot 3
    virtual CTaskStage* GetTaskStage() = 0;                                      // slot 4
    virtual UnitWeapon* CreateWeapon(RUnitBlueprintWeapon* weaponBlueprint) = 0; // slot 5
    virtual int GetWeaponCount() = 0;                                            // slot 6
    virtual UnitWeapon* GetWeapon(int index) = 0;                                // slot 7
    virtual void SetDesiredTarget(CAiTarget* target) = 0;                        // slot 8
    virtual CAiTarget* GetDesiredTarget() = 0;                                   // slot 9
    virtual void OnWeaponHaltFire() = 0;                                         // slot 10
    virtual bool CanAttackTarget(CAiTarget* target) = 0;                         // slot 11
    virtual bool PickTarget(Entity* targetEntity) = 0;                           // slot 12
    virtual Entity* FindBestEnemy(
      UnitWeapon* weapon,
      scfa::core::FastVectorN<WeakPtr<Entity>, 20>* blipsInRange,
      float maxRange,
      bool use3DDistance
    ) = 0;                                                                                                // slot 13
    virtual UnitWeapon* GetTargetWeapon(CAiTarget* target) = 0;                                           // slot 14
    virtual UnitWeapon* GetPrimaryWeapon() = 0;                                                           // slot 15
    virtual float GetMaxWeaponRange() = 0;                                                                // slot 16
    virtual bool
    VectorIsWithinWeaponAttackRange(UnitWeapon* weapon, const moho::math::Vector3f* targetPos) = 0;       // slot 17
    virtual bool VectorIsWithinAttackRange(const moho::math::Vector3f* targetPos) = 0;                    // slot 18
    virtual bool TargetIsWithinWeaponAttackRange(UnitWeapon* weapon, CAiTarget* target) = 0;              // slot 19
    virtual bool TargetIsWithinAttackRange(CAiTarget* target) = 0;                                        // slot 20
    virtual bool IsTooClose(CAiTarget* target) = 0;                                                       // slot 21
    virtual bool IsTargetExempt(Entity* target) = 0;                                                      // slot 22
    virtual CAiTarget* HasSlavedTarget(UnitWeapon** outWeapon) = 0;                                       // slot 23
    virtual void ResetReportingState() = 0;                                                               // slot 24
    virtual void TransmitProjectileImpactEvent(UnitWeapon* weapon, Projectile* projectile) = 0;           // slot 25
    virtual void TransmitBeamImpactEvent(UnitWeapon* weapon, CollisionBeamEntity* beam) = 0;              // slot 26
    virtual void ForceEngage(Entity* target) = 0;                                                         // slot 27
    virtual void PushStack(LuaPlus::LuaState* luaState) = 0;                                              // slot 28

  public:
    static scfa::RType* sType;
  };

  /**
   * Constructs/preregisters RTTI metadata for `Broadcaster<EAiAttackerEvent>`.
   */
  [[nodiscard]] scfa::RType* preregister_RBroadcasterRType_EAiAttackerEvent();

  /**
   * Registers the broadcaster reflection lane for `EAiAttackerEvent` and
   * installs process-exit cleanup.
   */
  void register_RBroadcasterRType_EAiAttackerEvent();

  /**
   * Registers the listener reflection lane for `EAiAttackerEvent` and installs
   * process-exit cleanup.
   */
  void register_RListenerRType_EAiAttackerEvent();

  /**
   * Constructs/preregisters RTTI metadata for
   * `fa::vector<moho::UnitWeapon*>`.
   */
  [[nodiscard]] scfa::RType* preregister_RVectorType_UnitWeaponPtr();

  /**
   * Constructs/preregisters RTTI metadata for
   * `fa::vector<moho::CAcquireTargetTask*>`.
   */
  [[nodiscard]] scfa::RType* preregister_RVectorType_CAcquireTargetTaskPtr();

  /**
   * Registers `fa::vector<UnitWeapon*>` reflection metadata and installs
   * process-exit cleanup.
   */
  void register_RVectorType_UnitWeaponPtr();

  /**
   * Registers `fa::vector<CAcquireTargetTask*>` reflection metadata and
   * installs process-exit cleanup.
   */
  void register_RVectorType_CAcquireTargetTaskPtr();
} // namespace moho
