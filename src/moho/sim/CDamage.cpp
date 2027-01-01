// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CDamage.h"
#include "platform/NanSign.h"

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <typeinfo>

#include "legacy/containers/Vector.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/entity/Shield.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/CUnitMotion.h"
#include "legacy/containers/List.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/StatItem.h"
#include "moho/projectile/Projectile.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CArmyStats.h"
#include "moho/sim/CDamageEMethodTypeInfo.h"
#include "moho/sim/CDamageLuaFunctionRegistrations.h"
#include "moho/sim/CDebugCanvas.h"
#include "moho/sim/CPlatoon.h"
#include "moho/sim/SMinMax.h"
#include "moho/sim/Sim.h"
#include "moho/ui/SDebugLine.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  bool gCDamageTypeInfoPreregistered = false;

  [[nodiscard]] moho::CDamageTypeInfo* AcquireCDamageTypeInfo()
  {
    static moho::CDamageTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] LuaPlus::LuaObject CreateDamageLuaFactoryObject(
    moho::Sim* const sim
  )
  {
    LuaPlus::LuaObject scriptFactory{};
    moho::func_CreateLuaCDamage(&scriptFactory, sim->mLuaState);
    return scriptFactory;
  }

  /**
   * Returns true when one shield owns a collision primitive and that
   * primitive contains the target entity world-position lane.
   */
  bool ShieldContainsEntityPosition(
    moho::Shield* const shield,
    moho::Entity* const entity
  )
  {
    if (shield != nullptr) {
      moho::CColPrimitiveBase* const collisionShape = shield->CollisionExtents;
      if (collisionShape != nullptr) {
        return collisionShape->PointInShape(&entity->mVarDat.mCurTransform.pos_);
      }
    }

    scfa::Logf("invalid shield, or absent collision primitive!");
    return false;
  }

} // namespace

namespace moho
{
  scfa::RType* CDamage::sType = nullptr;

  /**
   * Copy-constructs one detached damage payload and re-links copied
   * instigator/target weak lanes into owner intrusive weak chains.
   */
  CDamage::CDamage(
    const CDamage& other
  )
    : CScriptObject()
    , mMethod(other.mMethod)
    , mInstigator(other.mInstigator) // `WeakPtr`'s copy constructor, linked at the head
    , mTarget(other.mTarget)
  {
    mRadius = other.mRadius;
    mMaxRadius = other.mMaxRadius;
    mOrigin = other.mOrigin;
    mAmount = other.mAmount;
    mType.assign(other.mType, 0, fa::string::npos);
    mDamageFriendly = other.mDamageFriendly;
    mDamageNeutral = other.mDamageNeutral;
    mDamageSelf = other.mDamageSelf;
    mVector = other.mVector;
  }

  /**
   * Creates script-backed CDamage object state and initializes runtime fields
   * used by damage apply helpers.
   */
  CDamage::CDamage(
    Sim* const sim
  )
    : CScriptObject(CreateDamageLuaFactoryObject(sim), LuaPlus::LuaObject{}, LuaPlus::LuaObject{}, LuaPlus::LuaObject{})
  {

    mRadius = 0.0f;
    mMaxRadius = 0.0f;
    mInstigator.ResetFromObject(nullptr);
    mTarget.ResetFromObject(nullptr);
    mAmount = platform::kPositiveNaN;
    mDamageFriendly = 1;
    mDamageNeutral = 1;
    mDamageSelf = 0;
    mVector = moho::math::Vector3f::Zero();
  }

  /**
   * Releases string storage and unlinks weak lanes before base teardown
   * (`InstanceCounter<CDamage>`'s -1, then `CScriptObject`).
   */
  CDamage::~CDamage()
  {
    mType.tidy(true, 0u);
    mTarget.ResetFromObject(nullptr);
    mInstigator.ResetFromObject(nullptr);
  }

  scfa::RType* CDamage::GetClass() const
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CDamage));
    }
    return sType;
  }

  scfa::RRef CDamage::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  CDamageTypeInfo::~CDamageTypeInfo() = default;

  const char* CDamageTypeInfo::GetName() const
  {
    return "CDamage";
  }

  /**
   * Adds reflected `CScriptObject` base lane at zero offset.
   */
  void CDamageTypeInfo::AddBaseScriptObject(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::CScriptObject>(typeInfo);
  }

  /**
   * Publishes `CDamage` reflected lanes in binary call order.
   */
  void CDamageTypeInfo::AddFields(
    scfa::RType* const typeInfo
  )
  {
    (void)typeInfo->AddField<moho::CDamageMethod>("Method", offsetof(CDamage, mMethod));
    (void)typeInfo->AddField<moho::SMinMax<float>>("MinMaxRadius", offsetof(CDamage, mRadius));
    typeInfo->AddField<moho::math::Vector3f>("Origin", offsetof(CDamage, mOrigin));
    typeInfo->AddField<float>("Amount", offsetof(CDamage, mAmount));
    typeInfo->AddField<fa::string>("Type", offsetof(CDamage, mType));
    typeInfo->AddField<bool>("DamageFriendly", offsetof(CDamage, mDamageFriendly));
    typeInfo->AddField<bool>("DamageNeutral", offsetof(CDamage, mDamageNeutral));
    typeInfo->AddField<bool>("DamageSelf", offsetof(CDamage, mDamageSelf));
    typeInfo->AddField<moho::math::Vector3f>("Vector", offsetof(CDamage, mVector));
  }

  void CDamageTypeInfo::Init()
  {
    size_ = sizeof(CDamage);
    AddBaseScriptObject(this);
    scfa::RType::Init();
    AddFields(this);
    Finish();
  }

  scfa::RType* preregister_CDamageTypeInfo()
  {
    scfa::RType* const typeInfo = AcquireCDamageTypeInfo();
    if (!gCDamageTypeInfoPreregistered) {
      scfa::PreRegisterRType(typeid(CDamage), typeInfo);
      gCDamageTypeInfoPreregistered = true;
    }
    return typeInfo;
  }

  void register_CDamageTypeInfo()
  {
    (void)preregister_CDamageTypeInfo();
  }

  /**
   * Applies one point-damage payload to a single target unit: - When `sim_ShowDamage` is enabled, draws a debug arrow
   * from impact - Skips the body entirely when `damage.mAmount == 0`.
   */
  void SIM_DoDamagePoint(
    Sim* const sim,
    const CDamage& damage
  )
  {
    Entity* const targetEntity = damage.mTarget.GetObjectPtr();

    // Optional debug overlay: arrow from impact origin to target, plus an
    // amount-scaled wire sphere when |amount * 0.01| exceeds 1e-6.
    if (sim_ShowDamage) {
      CDebugCanvas* const debugCanvas = sim->GetDebugCanvas();
      if (targetEntity != nullptr && debugCanvas != nullptr) {
        const moho::math::Vector3f& targetPosition = targetEntity->mVarDat.mCurTransform.pos_;
        SDebugLine debugLine{};
        debugLine.p0 = targetPosition;
        debugLine.p1.x = targetPosition.x - damage.mVector.x;
        debugLine.p1.y = targetPosition.y - damage.mVector.y;
        debugLine.p1.z = targetPosition.z - damage.mVector.z;
        debugLine.depth0 = -65536;
        debugLine.depth1 = -65536;
        debugCanvas->DebugDrawLine(debugLine);

        const float scaledAmount = damage.mAmount * 0.0099999998f;
        if (platform::Abs(0.000001f) <= platform::Abs(scaledAmount)) {
          const moho::math::Vector3f upAxis{0.0f, 1.0f, 0.0f};
          debugCanvas->AddWireSphere(targetPosition, upAxis, scaledAmount, static_cast<std::uint32_t>(-65536));
        }
      }
    }

    if (damage.mAmount == 0.0f) {
      return;
    }

    // Self-damage suppression: walk one step through the projectile
    // launcher chain on the instigator side, then early-return if the
    // resolved instigator equals the target.
    //
    // Binary edge case: when the instigator IS a projectile but has no
    // bound launcher weak-link, the comparison is skipped entirely
    // (control falls out of the self-damage block without performing
    // any equality test), so a launcher-less projectile cannot suppress
    // damage to itself via this path.
    if (!damage.mDamageSelf) {
      Entity* const directTarget = damage.mTarget.GetObjectPtr();
      if (Entity* const rawInstigator = damage.mInstigator.GetObjectPtr(); rawInstigator != nullptr) {
        Entity* resolvedInstigator = rawInstigator;
        bool runEqualityCheck = true;
        if (Projectile* const projectile = rawInstigator->IsProjectile(); projectile != nullptr) {
          if (Entity* const launcherEntity = projectile->GetLauncherEntity(); launcherEntity != nullptr) {
            resolvedInstigator = launcherEntity;
          } else {
            runEqualityCheck = false;
          }
        }
        if (runEqualityCheck && resolvedInstigator == directTarget) {
          return;
        }
      }
    }

    // Armor scaling + per-army handicap divisor for the target unit.
    float postArmorAmount = damage.mAmount;
    Unit* const targetUnit = (targetEntity != nullptr) ? targetEntity->IsUnit() : nullptr;
    if (targetUnit != nullptr) {
      const float armoredAmount = targetUnit->ProcessArmorOnDamage(damage.mAmount, damage.mType);
      CArmyImpl* const targetArmy = targetUnit->ArmyRef;
      float handicap = 0.0f;
      if (targetArmy != nullptr && targetArmy->mVarDat.mHandicapValue != 0.0f) {
        handicap = targetArmy->mVarDat.mHandicapExtra;
      }
      postArmorAmount = armoredAmount / (handicap + 1.0f);
      const float relativeDamage = postArmorAmount / damage.mAmount;

      if (postArmorAmount > 0.0f) {
        if (
          Entity* const scriptInstigator = damage.mInstigator.GetObjectPtr();
          scriptInstigator != nullptr && scriptInstigator->ArmyRef != nullptr
        ) {
          const int instigatorArmyIndex = scriptInstigator->ArmyRef->mConstDat.mArmyIndex + 1;
          targetUnit->RunScriptInt("OnDamageBy", instigatorArmyIndex);
        }
      }

      if (relativeDamage >= 2.0f) {
        const std::string_view typeView = damage.mType.view();
        targetUnit->CallString("OnExtraDamageDealt", std::string(typeView.data(), typeView.size()));
      }
    }

    // Instigator-side army-wide and per-platoon damage-dealt stats.
    if (damage.mInstigator.HasValue()) {
      if (
        Entity* const instigatorEntity = damage.mInstigator.GetObjectPtr();
        instigatorEntity != nullptr && instigatorEntity->ArmyRef != nullptr
      ) {
        CArmyImpl* const instigatorArmy = instigatorEntity->ArmyRef;
        CArmyStats* const armyStats = instigatorArmy->GetArmyStats();
        if (armyStats != nullptr) {
          CArmyStatItem* const dealtItem = ResolveArmyStatItemCachedCreate(armyStats, "DamageStats_TotalDamageDealt");
          if (dealtItem != nullptr) {
            dealtItem->SynchronizeAsFloat();
            (void)dealtItem->AddFloat(&postArmorAmount);
          }

          if (Unit* const instigatorUnit = instigatorEntity->IsUnit(); instigatorUnit != nullptr) {
            const RUnitBlueprint* const blueprint = instigatorUnit->GetBlueprint();
            (void)armyStats->AddBlueprintStatDelta("Units_TotalDamageDealt", blueprint, postArmorAmount);

            ESquadClass squadClass{};
            CPlatoon* const platoon = instigatorArmy->GetPlatoonFor(instigatorUnit, &squadClass);
            if (platoon != nullptr) {
              platoon->mDamageDealt += postArmorAmount;
            }
          }
        }
      }
    }

    // Target-side army-wide and per-platoon damage-received stats. The
    // binary gates both the instigator-side and target-side stat blocks
    // on the instigator weak-link being non-null and non-sentinel; that
    // behavior is preserved here (an unbound instigator skips target
    // stats too).
    if (damage.mInstigator.HasValue()) {
      if (
        Entity* const targetForStats = damage.mTarget.GetObjectPtr();
        targetForStats != nullptr && targetForStats->ArmyRef != nullptr
      ) {
        CArmyImpl* const targetArmy = targetForStats->ArmyRef;
        CArmyStats* const armyStats = targetArmy->GetArmyStats();
        if (armyStats != nullptr) {
          CArmyStatItem* const receivedItem =
            ResolveArmyStatItemCachedCreate(armyStats, "DamageStats_TotalDamageReceived");
          if (receivedItem != nullptr) {
            receivedItem->SynchronizeAsFloat();
            (void)receivedItem->AddFloat(&postArmorAmount);
          }

          if (Unit* const targetUnitForStats = targetForStats->IsUnit(); targetUnitForStats != nullptr) {
            const RUnitBlueprint* const targetBlueprint = targetUnitForStats->GetBlueprint();
            (void)armyStats->AddBlueprintStatDelta("Units_TotalDamageReceive", targetBlueprint, postArmorAmount);

            ESquadClass squadClass{};
            CPlatoon* const platoon = targetArmy->GetPlatoonFor(targetUnitForStats, &squadClass);
            if (platoon != nullptr) {
              platoon->mDamageReceived += postArmorAmount;
            }
          }
        }
      }
    }

    // Log and fire target's OnDamage script when the post-armor amount is
    // still positive after armor/handicap scaling.
    if (postArmorAmount > 0.0f) {
      Entity* const finalTarget = damage.mTarget.GetObjectPtr();
      const EntId targetId = (finalTarget != nullptr) ? finalTarget->id_ : EntId{0};
      sim->Logf("DealDamage(target=0x%08x, amt=%.1f)\n", targetId, postArmorAmount);

      const LuaPlus::LuaObject damagePayload = SCR_ToLua<moho::math::Vector3<float>>(sim->mLuaState, damage.mVector);
      if (finalTarget != nullptr) {
        const std::string_view typeView = damage.mType.view();
        finalTarget->RunScriptEntityOnDamage(
          damage.mInstigator, postArmorAmount, damagePayload, std::string(typeView.data(), typeView.size())
        );
      }
    }
  }

  /**
   * moho::IArmy::IsAlly is shadowed on CArmyImpl by the same-named cached-flag data
   * member, so replicate the ally-bitset membership test.
   */
  [[nodiscard]] bool ArmyIsAlly(
    const CArmyImpl* const army,
    const std::uint32_t armyIndex
  ) noexcept
  {
    if (army == nullptr || armyIndex == 0xFFFFFFFFu) {
      return false;
    }
    return army->mVarDat.mAllies.Contains(armyIndex);
  }

  [[nodiscard]] bool PointInsideSphere(
    const moho::math::Vector3f& point,
    const moho::math::Sphere3f& sphere
  ) noexcept
  {
    // The deltas are rounded to float, their squares summed (x + y) + z on the
    // x87 stack and stored as a float, the square root is stored as a float
    // again, and the point is inside when the radius is not below that length
    // (`fcompp` C0 clear; a NaN length counts as outside).
    const float dx = point.x - sphere.Center.x;
    const float dy = point.y - sphere.Center.y;
    const float dz = point.z - sphere.Center.z;
    const float lengthSq = ((dx * dx) + (dy * dy)) + (dz * dz);
    const float length = std::sqrt(lengthSq);
    return sphere.Radius >= length;
  }

  /**
   * Whether `damage` reaches `shield` from outside of it. Runs no script and changes nothing.
   */
  [[nodiscard]] bool DamageReachesShield(
    const CDamage& damage,
    const Shield* const shield
  )
  {
    if (shield == nullptr) {
      return false;
    }
    CColPrimitiveBase* const shieldShape = shield->CollisionExtents;
    if (shieldShape == nullptr) {
      return false;
    }

    if (!damage.mDamageFriendly) {
      const Entity* const instigator = damage.mInstigator.GetObjectPtr();
      const CArmyImpl* const shieldArmy = shield->ArmyRef;
      if (instigator != nullptr && shieldArmy != nullptr) {
        const CArmyImpl* const instigatorArmy = instigator->ArmyRef;
        const std::uint32_t instigatorIndex =
          instigatorArmy != nullptr ? static_cast<std::uint32_t>(instigatorArmy->mConstDat.mArmyIndex) : 0xFFFFFFFFu;
        if (ArmyIsAlly(shieldArmy, instigatorIndex)) {
          return false;
        }
      }
    }

    if (const moho::math::Sphere3f* const shieldSphere = shieldShape->GetSphere()) {
      moho::math::Sphere3f containmentSphere{};
      containmentSphere.Center = shieldSphere->Center;
      containmentSphere.Radius = shieldSphere->Radius - 0.1f;
      if (PointInsideSphere(damage.mOrigin, containmentSphere)) {
        return false;
      }
    }

    CollisionResult collisionScratch{};
    moho::math::Sphere3f damageSphere{};
    damageSphere.Center = damage.mOrigin;
    damageSphere.Radius = damage.mRadius;
    if (shieldShape->CollideSphere(&damageSphere, &collisionScratch)) {
      return true;
    }
    if (damage.mMethod != CDamage_RING_EFFECT) {
      return false;
    }
    damageSphere.Radius = damage.mMaxRadius;
    return shieldShape->CollideSphere(&damageSphere, &collisionScratch);
  }

  void SIM_DoDamage(
    Sim* const sim,
    fa::list<SShieldDamageEntry>& absorbingShields,
    const CDamage& damage
  )
  {
    // Most damage reaches no shield, and up to the first one that it does reach no script can change the list. A script
    // of a shield can: the walk goes on over the shields that stood in the list before it.
    const fa::list<Shield*>& shields = sim->mShields;
    auto first = shields.begin();
    while (first != shields.end() && !DamageReachesShield(damage, *first)) {
      ++first;
    }
    scfa::core::FastVectorN<Shield*, 64> rest{};
    for (; first != shields.end(); ++first) {
      rest.PushBack(*first);
    }

    for (Shield* const shield : rest) {
      if (!DamageReachesShield(damage, shield)) {
        continue;
      }
      if (damage.mAmount <= 0.0f) {
        // Damage is already spent -- model as 0.0f (harmless, since
        // ComputeShieldedDamage starts every entity from mAmount and no amount
        // remains to absorb).
        absorbingShields.push_back(SShieldDamageEntry{shield, 0.0f});
      } else {
        const float absorbed =
          shield->RunScriptOnGetDamageAbsorption(damage.mInstigator, damage.mAmount, std::string(damage.mType.c_str()));
        if (absorbed > 0.0f) {
          absorbingShields.push_back(SShieldDamageEntry{shield, absorbed});
        }
      }
    }
  }

  /**
   * Reduces `amount` by the absorption of every shield (from `absorbingShields`) whose collision volume contains
   * `entity`'s position, and returns the residual damage that reaches the entity.
   */
  [[nodiscard]] float ComputeShieldedDamageForEntity(
    Entity* const entity,
    const fa::list<SShieldDamageEntry>& absorbingShields,
    float amount
  )
  {
    for (const SShieldDamageEntry& entry : absorbingShields) {
      Shield* const shield = entry.shield;
      CColPrimitiveBase* const shieldShape = shield != nullptr ? shield->CollisionExtents : nullptr;
      if (shield != nullptr && shieldShape != nullptr) {
        const moho::math::Vector3f& entityPosition = entity->GetCurrentPosition();
        if (shieldShape->PointInShape(&entityPosition)) {
          amount -= entry.absorption;
        }
      } else {
        scfa::Logf("invalid shield, or absent collision primitive!");
      }
    }
    return amount;
  }

  /**
   * Gathers into `outResults` every entity in the annulus around `damage.mOrigin` that collides the outer sphere
   * (radius mMaxRadius) but not the inner sphere (radius mRadius).
   */
  void GatherEntitiesInDamageRing(
    const CDamage& damage,
    COGrid* const oGrid,
    scfa::core::FastVectorN<CollisionResult, 10>& outResults
  )
  {
    moho::math::Sphere3f innerSphere{};
    innerSphere.Center = damage.mOrigin;
    innerSphere.Radius = damage.mRadius;

    moho::math::Sphere3f outerSphere{};
    outerSphere.Center = damage.mOrigin;
    outerSphere.Radius = damage.mMaxRadius;

    // Box around the outer sphere.
    const moho::math::AxisAlignedBox3f outerBounds{
      moho::math::Vector3f{
        damage.mOrigin.x - damage.mMaxRadius,
        damage.mOrigin.y - damage.mMaxRadius,
        damage.mOrigin.z - damage.mMaxRadius,
      },
      moho::math::Vector3f{
        damage.mOrigin.x + damage.mMaxRadius,
        damage.mOrigin.y + damage.mMaxRadius,
        damage.mOrigin.z + damage.mMaxRadius,
      },
    };

    scfa::core::FastVectorN<Entity*, 20> gatheredEntities{};
    (void)oGrid->GatherUnmarkedEntities(
      outerBounds,
      static_cast<EEntityType>(ENTITYTYPE_Unit | ENTITYTYPE_Prop | ENTITYTYPE_Projectile | ENTITYTYPE_Entity),
      gatheredEntities
    );

    outResults.ResetStorageToInline();

    CollisionResult collisionScratch{};
    for (Entity* const candidate : gatheredEntities) {
      CColPrimitiveBase* const shape = candidate->CollisionExtents;
      if (shape != nullptr && shape->CollideSphere(&innerSphere, &collisionScratch)) {
        // Inside the inner radius -- excluded from the ring band.
        continue;
      }
      if (shape != nullptr && shape->CollideSphere(&outerSphere, &collisionScratch)) {
        collisionScratch.sourceEntity = candidate;
        outResults.PushBack(collisionScratch);
      }
    }
  }

  /**
   * Applies a ring-effect splash payload: first resolves the shields covering the origin (SIM_DoDamage), then for each
   * entity in the ring band that is a valid (non-ally, non-"NOSPLASHDAMAGE") target.
   */
  void func_DoDamageRing(
    Sim* const sim,
    const CDamage& damage
  )
  {
    fa::list<SShieldDamageEntry> absorbingShields;
    SIM_DoDamage(sim, absorbingShields, damage);

    scfa::core::FastVectorN<CollisionResult, 10> ringResults{};
    GatherEntitiesInDamageRing(damage, sim->mOGrid, ringResults);

    Entity* const instigator = damage.mInstigator.GetObjectPtr();

    const CollisionResult* const resultsBegin = ringResults.start_;
    const CollisionResult* const resultsEnd = ringResults.end_;
    for (const CollisionResult* result = resultsBegin; result != resultsEnd; ++result) {
      Entity* const target = result->sourceEntity;
      if (target == nullptr) {
        continue;
      }

      if (!damage.mDamageFriendly && instigator != nullptr) {
        CArmyImpl* const instigatorArmy = instigator->ArmyRef;
        if (instigatorArmy != nullptr) {
          CArmyImpl* const targetArmy = target->ArmyRef;
          const std::uint32_t targetIndex =
            targetArmy != nullptr ? static_cast<std::uint32_t>(targetArmy->mConstDat.mArmyIndex) : 0xFFFFFFFFu;
          if (ArmyIsAlly(instigatorArmy, targetIndex)) {
            continue;
          }
        }
      }

      if (target->IsInCategory("NOSPLASHDAMAGE")) {
        continue;
      }

      const float shieldedAmount = ComputeShieldedDamageForEntity(target, absorbingShields, damage.mAmount);
      if (shieldedAmount <= 0.0f) {
        continue;
      }

      CDamage pointDamage = damage;
      pointDamage.mAmount = shieldedAmount;
      const moho::math::Vector3f& targetPosition = target->GetCurrentPosition();
      pointDamage.mVector.x = targetPosition.x - damage.mOrigin.x;
      pointDamage.mVector.y = targetPosition.y - damage.mOrigin.y;
      pointDamage.mVector.z = targetPosition.z - damage.mOrigin.z;
      pointDamage.mTarget.Set(target);
      SIM_DoDamagePoint(sim, pointDamage);
    }
  }

  /**
   * Applies an area-effect splash payload: resolves the shields covering the origin (SIM_DoDamage), gathers every
   * entity in the damage sphere (radius mRadius) via COGrid::ForAllEntitiesIterator.
   */
  void SIM_DoDamageArea(
    Sim* const sim,
    const CDamage& damage
  )
  {
    fa::list<SShieldDamageEntry> absorbingShields;
    SIM_DoDamage(sim, absorbingShields, damage);

    moho::math::Sphere3f querySphere{};
    querySphere.Center = damage.mOrigin;
    querySphere.Radius = damage.mRadius;

    scfa::core::FastVectorN<CollisionResult, 10> areaResults{};
    sim->mOGrid->ForAllEntitiesIterator(
      areaResults,
      static_cast<EEntityType>(ENTITYTYPE_Unit | ENTITYTYPE_Prop | ENTITYTYPE_Projectile | ENTITYTYPE_Entity),
      querySphere
    );

    Entity* const instigator = damage.mInstigator.GetObjectPtr();

    const CollisionResult* const resultsBegin = areaResults.start_;
    const CollisionResult* const resultsEnd = areaResults.end_;
    for (const CollisionResult* result = resultsBegin; result != resultsEnd; ++result) {
      Entity* const target = result->sourceEntity;

      if (!damage.mDamageFriendly && instigator != nullptr) {
        CArmyImpl* const instigatorArmy = instigator->ArmyRef;
        if (instigatorArmy != nullptr) {
          CArmyImpl* const targetArmy = target->ArmyRef;
          const std::uint32_t targetIndex =
            targetArmy != nullptr ? static_cast<std::uint32_t>(targetArmy->mConstDat.mArmyIndex) : 0xFFFFFFFFu;
          if (ArmyIsAlly(instigatorArmy, targetIndex)) {
            continue;
          }
        }
      }

      if (target->IsInCategory("NOSPLASHDAMAGE")) {
        continue;
      }

      const float shieldedAmount = ComputeShieldedDamageForEntity(target, absorbingShields, damage.mAmount);
      if (shieldedAmount <= 0.0f) {
        continue;
      }

      CDamage pointDamage = damage;
      pointDamage.mAmount = shieldedAmount;
      const moho::math::Vector3f& targetPosition = target->GetCurrentPosition();
      pointDamage.mVector.x = targetPosition.x - damage.mOrigin.x;
      pointDamage.mVector.y = targetPosition.y - damage.mOrigin.y;
      pointDamage.mVector.z = targetPosition.z - damage.mOrigin.z;
      pointDamage.mTarget.Set(target);
      SIM_DoDamagePoint(sim, pointDamage);
    }

    // Then apply each absorbing shield's absorbed amount back onto the shield itself.
    for (const SShieldDamageEntry& entry : absorbingShields) {
      Shield* const shield = entry.shield;

      CDamage shieldDamage = damage;
      shieldDamage.mAmount = entry.absorption;
      const moho::math::Vector3f& shieldPosition = shield->GetCurrentPosition();
      shieldDamage.mVector.x = shieldPosition.x - damage.mOrigin.x;
      shieldDamage.mVector.y = shieldPosition.y - damage.mOrigin.y;
      shieldDamage.mVector.z = shieldPosition.z - damage.mOrigin.z;
      shieldDamage.mTarget.Set(shield);
      SIM_DoDamagePoint(sim, shieldDamage);
    }
  }

  /**
   * Returns true when `entity`'s position lies inside any of the shields recorded
   * in the damage's absorbing-shield list.
   */
  [[nodiscard]] bool EntityInsideAnyAbsorbingShield(
    const fa::list<SShieldDamageEntry>& absorbingShields,
    Entity* const entity
  )
  {
    if (entity == nullptr) {
      return false;
    }
    for (const SShieldDamageEntry& entry : absorbingShields) {
      if (ShieldContainsEntityPosition(entry.shield, entity)) {
        return true;
      }
    }
    return false;
  }

  /**
   * Applies a physics knockback impulse (not damage) to every category-matching, non-shielded, live unit that has
   * motion within the damage sphere (radius mRadius).
   */
  void SIM_MetaImpactArea(
    Sim* const sim,
    const CDamage& damage
  )
  {
    fa::list<SShieldDamageEntry> absorbingShields;
    SIM_DoDamage(sim, absorbingShields, damage);

    const EntityCategorySet* const category = sim->mRules->GetEntityCategory(damage.mType.c_str());

    moho::math::Sphere3f querySphere{};
    querySphere.Center = damage.mOrigin;
    querySphere.Radius = damage.mRadius;

    scfa::core::FastVectorN<CollisionResult, 10> impactResults{};
    sim->mOGrid->ForAllEntitiesIterator(impactResults, ENTITYTYPE_Unit, querySphere);

    Entity* const instigator = damage.mInstigator.GetObjectPtr();
    CArmyImpl* const instigatorArmy = instigator != nullptr ? instigator->ArmyRef : nullptr;

    for (const CollisionResult* result = impactResults.start_; result != impactResults.end_; ++result) {
      Unit* const unit = result->sourceEntity->IsUnit();
      if (unit == nullptr || unit->IsDead() || unit->UnitMotion == nullptr) {
        continue;
      }

      const std::uint32_t ordinal = unit->GetBlueprint()->mBlueprintOrdinal;
      if (category == nullptr || !category->mBits.Contains(ordinal)) {
        continue;
      }

      if (
        !damage.mDamageFriendly && instigatorArmy != nullptr &&
        ArmyIsAlly(instigatorArmy, static_cast<std::uint32_t>(static_cast<Entity*>(unit)->GetArmyIndex()))
      ) {
        continue;
      }

      if (EntityInsideAnyAbsorbingShield(absorbingShields, static_cast<Entity*>(unit))) {
        continue;
      }

      const moho::math::Vector3f& unitPosition = unit->GetPosition();
      const float dx = unitPosition.x - damage.mOrigin.x;
      const float dz = unitPosition.z - damage.mOrigin.z;
      const float horizontalDistance = std::sqrt(dx * dx + dz * dz);

      moho::math::Vector3f impulse{};
      impulse.x = dx;
      impulse.y = damage.mRadius - horizontalDistance;
      impulse.z = dz;
      impulse.Normalize();

      const float magnitude = (1.0f - (horizontalDistance / damage.mRadius) * 0.25f) * damage.mAmount;
      impulse.x *= magnitude;
      impulse.y *= magnitude;
      impulse.z *= magnitude;

      unit->UnitMotion->AddImpulse(impulse, true);
    }
  }

  /**
   * Dispatches one damage payload by `damage.mMethod` to the matching applier free function. The single-target lane
   * additionally skips the call when the target entity is already dead.
   */
  void SIM_Damage(
    Sim* const sim,
    const CDamage& damage
  )
  {
    switch (damage.mMethod) {
    case CDamage_AREA_EFFECT:
      SIM_DoDamageArea(sim, damage);
      return;
    case CDamage_RING_EFFECT:
      func_DoDamageRing(sim, damage);
      return;
    case CDamage_SINGLE_TARGET:
    default: {
      Entity* const targetEntity = damage.mTarget.GetObjectPtr();
      if (targetEntity == nullptr) {
        return;
      }
      if (!targetEntity->mVarDat.mIsDead) {
        SIM_DoDamagePoint(sim, damage);
      }
      return;
    }
    }
  }
} // namespace moho

namespace
{
  struct CDamageTypeInfoBootstrap
  {
    CDamageTypeInfoBootstrap()
    {
      (void)moho::register_CDamageTypeInfo();
    }
  };

  [[maybe_unused]] CDamageTypeInfoBootstrap gCDamageTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CDamageTypeInfo_13c59b,
  moho::register_CDamageTypeInfo
)

SCFA_PREREGISTER_INIT(
  preregister_CDamageTypeInfo_13c59b,
  moho::preregister_CDamageTypeInfo
)
