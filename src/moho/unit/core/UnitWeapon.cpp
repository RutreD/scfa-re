// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/CAniActor.h"
#include "scfa/core/reflection/Reflection.h"
#include "platform/NanSign.h"
#include <utility>
#include "moho/collision/AxisAlignedProbe.h"
#include "moho/lua/ScrLuaUserData.h"
#include "moho/unit/core/UnitWeapon.h"
#include "platform/Interlocked.h"
#include "legacy/math/X87Math.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <intrin.h>
#include <limits>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Global.h"
#include "moho/audio/CSimSoundManager.h"
#include "moho/audio/CSndParams.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/IAiAttacker.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/entity/EntityCategorySetVectorReflection.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RBlueprint.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/projectile/Projectile.h"
#include "moho/serialization/SBlackListInfoVectorReflection.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CArmyStats.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"
#include "moho/effects/rendering/IEffectManager.h"
#include "moho/entity/CollisionBeamEntity.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/sim/CDamage.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/STIMap.h"
#include "moho/task/CTask.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CFireWeaponTask.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/sim/SimStartupRegistrations.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/unit/UnitTickStamps.h"

namespace
{
  constexpr const char* kUnitWeaponLuaClassName = "UnitWeapon";
  constexpr const char* kUnitWeaponPlaySoundName = "PlaySound";
  constexpr const char* kUnitWeaponPlaySoundHelpText = "UnitWeapon:PlaySound(weapon,ParamTable)";
  constexpr const char* kUnitWeaponSetEnabledName = "SetEnabled";
  constexpr const char* kUnitWeaponSetEnabledHelpText = "UnitWeapon:SetEnabled(enabled)";
  constexpr const char* kUnitWeaponSetWeaponBusyName = "SetWeaponBusy";
  constexpr const char* kUnitWeaponSetWeaponBusyHelpText = "UnitWeapon:SetWeaponBusy(busy)";
  constexpr const char* kUnitWeaponSetTargetEntityName = "SetTargetEntity";
  constexpr const char* kUnitWeaponSetTargetEntityHelpText = "UnitWeapon:SetTarget(entity)";
  constexpr const char* kUnitWeaponSetTargetGroundName = "SetTargetGround";
  constexpr const char* kUnitWeaponSetTargetGroundHelpText = "UnitWeapon:SetTarget(location)";
  constexpr const char* kUnitWeaponResetTargetName = "ResetTarget";
  constexpr const char* kUnitWeaponResetTargetHelpText = "UnitWeapon:ResetTarget()";
  constexpr const char* kUnitWeaponCreateProjectileName = "CreateProjectile";
  constexpr const char* kUnitWeaponCreateProjectileHelpText = "UnitWeapon:CreateProjectile(muzzlebone)";
  constexpr const char* kUnitWeaponDoInstaHitName = "DoInstaHit";
  constexpr const char* kUnitWeaponDoInstaHitHelpText =
    "UnitWeapon:DoInstaHit(bone, r,g,b, glow, width, texture, lifetime)";
  constexpr const char* kUnitWeaponGetProjectileBlueprintName = "GetProjectileBlueprint";
  constexpr const char* kUnitWeaponGetProjectileBlueprintHelpText = "blueprint = UnitWeapon:GetProjectileBlueprint()";
  constexpr const char* kUnitWeaponHasTargetName = "WeaponHasTarget";
  constexpr const char* kUnitWeaponHasTargetHelpText = "bool = UnitWeapon:HasTarget()";
  constexpr const char* kUnitWeaponFireWeaponName = "FireWeapon";
  constexpr const char* kUnitWeaponFireWeaponHelpText = "bool = UnitWeapon:FireWeapon()";
  constexpr const char* kUnitWeaponIsFireControlName = "IsFireControl";
  constexpr const char* kUnitWeaponIsFireControlHelpText = "UnitWeapon:IsFireControl(label)";
  constexpr const char* kUnitWeaponGetCurrentTargetName = "GetCurrentTarget";
  constexpr const char* kUnitWeaponGetCurrentTargetHelpText = "UnitWeapon:GetCurrentTarget()";
  constexpr const char* kUnitWeaponGetCurrentTargetPosName = "GetCurrentTargetPos";
  constexpr const char* kUnitWeaponGetCurrentTargetPosHelpText = "UnitWeapon:GetCurrentTargetPos()";
  constexpr const char* kUnitWeaponCanFireName = "CanFire";
  constexpr const char* kUnitWeaponCanFireHelpText = "UnitWeapon:CanFire()";
  constexpr const char* kUnitWeaponSetTargetingPrioritiesName = "SetTargetingPriorities";
  constexpr const char* kUnitWeaponSetTargetingPrioritiesHelpText = "Set the targeting priorities for the unit";
  constexpr const char* kUnitWeaponGetFiringRandomnessName = "GetFiringRandomness";
  constexpr const char* kUnitWeaponGetFiringRandomnessHelpText = "Get the firing randomness";
  constexpr const char* kUnitWeaponGetFireClockPctName = "GetFireClockPct";
  constexpr const char* kUnitWeaponGetFireClockPctHelpText = "Get the firing clock percent (0 - 1)";
  constexpr const char* kUnitWeaponChangeProjectileBlueprintName = "ChangeProjectileBlueprint";
  constexpr const char* kUnitWeaponChangeProjectileBlueprintHelpText = "Change the projectile blueprint of a weapon";
  constexpr const char* kUnitWeaponTransferTargetName = "TransferTarget";
  constexpr const char* kUnitWeaponTransferTargetHelpText = "Transfer target from 1 weapon to another";
  constexpr const char* kUnitWeaponBeenDestroyedName = "BeenDestroyed";
  constexpr const char* kUnitWeaponBeenDestroyedHelpText = "UnitWeapon:BeenDestroyed()";
  constexpr const char* kUnitWeaponGetBlueprintName = "GetBlueprint";
  constexpr const char* kUnitWeaponGetBlueprintHelpText = "blueprint = UnitWeapon:GetBlueprint()";
  constexpr const char* kUnitWeaponSetFireControlName = "SetFireControl";
  constexpr const char* kUnitWeaponSetFireControlHelpText = "UnitWeapon:SetFireControl(label)";
  constexpr const char* kUnitWeaponChangeFiringToleranceName = "ChangeFiringTolerance";
  constexpr const char* kUnitWeaponChangeFiringToleranceHelpText = "UnitWeapon:ChangeFiringTolerance(value)";
  constexpr const char* kUnitWeaponChangeRateOfFireName = "ChangeRateOfFire";
  constexpr const char* kUnitWeaponChangeRateOfFireHelpText = "UnitWeapon:ChangeRateOfFire(value)";
  constexpr const char* kUnitWeaponChangeMinRadiusName = "ChangeMinRadius";
  constexpr const char* kUnitWeaponChangeMinRadiusHelpText = "UnitWeapon:ChangeMinRadius(value)";
  constexpr const char* kUnitWeaponChangeMaxRadiusName = "ChangeMaxRadius";
  constexpr const char* kUnitWeaponChangeMaxRadiusHelpText = "UnitWeapon:ChangeMaxRadius(value)";
  constexpr const char* kUnitWeaponChangeMaxHeightDiffName = "ChangeMaxHeightDiff";
  constexpr const char* kUnitWeaponChangeMaxHeightDiffHelpText = "UnitWeapon:ChangeMaxHeightDiff(value)";
  constexpr const char* kUnitWeaponChangeDamageTypeName = "ChangeDamageType";
  constexpr const char* kUnitWeaponChangeDamageTypeHelpText = "UnitWeapon:ChangeDamageType(typeName)";
  constexpr const char* kUnitWeaponChangeDamageRadiusName = "ChangeDamageRadius";
  constexpr const char* kUnitWeaponChangeDamageRadiusHelpText = "UnitWeapon:ChangeDamageRadius(value)";
  constexpr const char* kUnitWeaponChangeDamageName = "ChangeDamage";
  constexpr const char* kUnitWeaponChangeDamageHelpText = "UnitWeapon:ChangeDamage(value)";
  constexpr const char* kUnitWeaponSetFiringRandomnessName = "SetFiringRandomness";
  constexpr const char* kUnitWeaponSetFiringRandomnessHelpText = "Set the firing randomness";
  constexpr const char* kUnitWeaponSetFireTargetLayerCapsName = "SetFireTargetLayerCaps";
  constexpr const char* kUnitWeaponSetFireTargetLayerCapsHelpText = "UnitWeapon:SetFireTargetLayerCaps(mask)";

  /**
   * Returns cached `UnitWeapon` metatable object from Lua object-factory
   * storage.
   */
  [[nodiscard]] LuaPlus::LuaObject GetUnitWeaponFactory(
    LuaPlus::LuaState* const state
  )
  {
    return moho::CScrLuaMetatableFactory<moho::UnitWeapon>::Instance().Get(state);
  }

  /**
   * Unlinks each blacklist-row weak-entity lane in `[begin, end)` from its
   * owner-chain intrusive list.
   */
  void UnlinkBlacklistWeakEntityRange(
    moho::SBlackListInfo* begin,
    moho::SBlackListInfo* end
  ) noexcept
  {
    for (; begin != end; ++begin) {
      // That is WeakPtr<Entity>::UnlinkFromOwnerChain spelled inline, so it
      // belongs on the node, not here.
      //
      // It also matters that our version clears the node afterwards. The
      // original could afford that because its element destructor is trivial;
      // ours is not -- ~WeakPtr gained a body in 8316e257 -- so the
      // blacklist.clear() at the sole call site below would walk that stale
      // chain a second time for a node no longer in it. UnlinkFromOwnerChain
      // zeroes both words on success, which makes the destructor pass a no-op.
      (void)begin->mEntity.UnlinkFromOwnerChain();
    }
  }

  /**
   * Unlinks weak-owner lanes in the blacklist element range and rewinds the
   * logical vector end back to begin without releasing capacity storage.
   */
  [[nodiscard]] moho::SBlackListInfo* ResetBlacklistRangeToBegin(
    fa::vector<moho::SBlackListInfo>& blacklist
  ) noexcept
  {
    if (!blacklist.empty()) {
      // Ours still calls this first -- but the node is left cleared, so the destructors clear() then runs are no-ops
      // rather than a second walk.
      UnlinkBlacklistWeakEntityRange(blacklist.begin(), blacklist.end());
      blacklist.clear();
    }

    return blacklist.begin();
  }

  /**
   * The `Sound{}` userdata holds a `CSndParams*`, so the reflection upcast
   * yields the *slot*, not the object.
   *
   * A local copy of this resolver used to upcast to the *object* type and
   * return `upcast.mObj` undereferenced, handing back the address of the
   * pointer variable inside the Lua userdata block. Use the canonical
   * accessor rather than a second copy of it.
   */

  [[nodiscard]] bool IsFiniteVector3(
    const moho::math::Vector3f& value
  ) noexcept
  {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
  }

  /**
   * Invoked from `UnitWeapon::TargetSolutionStatusGun`, which itself calls this via `UnitWeapon::TargetIsTooClose` /
   * `TargetSolutionStatusGun`'s own public overload.
   */
  [[nodiscard]] moho::ESolutionStatus EvaluateTargetSolutionStatusGun(
    moho::UnitWeapon* const weapon,
    const moho::math::Vector3f& targetPosition,
    float* const inOutDistanceSq
  )
  {
    if (weapon == nullptr || weapon->mUnit == nullptr) {
      return moho::ESolutionStatus::TRS_NoSolution;
    }

    float distanceSq = 0.0f;
    if (inOutDistanceSq != nullptr && *inOutDistanceSq > 0.0f) {
      distanceSq = *inOutDistanceSq;
    } else {
      const moho::math::Vector3f& weaponPosition = weapon->mUnit->GetPosition();
      const float dx = targetPosition.x - weaponPosition.x;
      const float dz = targetPosition.z - weaponPosition.z;
      distanceSq = (dx * dx) + (dz * dz);
    }

    // The max-radius lane is lazily squared and tested first; the min-radius
    // lane is only squared once the target is known to be inside max range.
    const moho::RUnitBlueprintWeapon* const blueprint = weapon->mAttributes.mBlueprint;
    if (blueprint != nullptr && weapon->mAttributes.mMaxRadiusSq < 0.0f) {
      weapon->mAttributes.mMaxRadiusSq = blueprint->MaxRadius * blueprint->MaxRadius;
    }
    if (distanceSq > weapon->mAttributes.mMaxRadiusSq) {
      return moho::ESolutionStatus::TRS_OutsideMaxRange;
    }

    if (blueprint != nullptr && weapon->mAttributes.mMinRadiusSq < 0.0f) {
      weapon->mAttributes.mMinRadiusSq = blueprint->MinRadius * blueprint->MinRadius;
    }
    if (distanceSq <= weapon->mAttributes.mMinRadiusSq) {
      return moho::ESolutionStatus::TRS_InsideMinRange;
    }

    float maxHeightDiff = weapon->mAttributes.mMaxHeightDiff;
    if (maxHeightDiff < 0.0f && weapon->mAttributes.mBlueprint != nullptr) {
      maxHeightDiff = weapon->mAttributes.mBlueprint->MaxHeightDiff;
    }
    const float heightDiff = platform::Abs(targetPosition.y - weapon->mUnit->GetPosition().y);
    if (heightDiff > maxHeightDiff) {
      return moho::ESolutionStatus::TRS_OutsideMaxRange;
    }

    if (weapon->mWeaponBlueprint != nullptr && weapon->mWeaponBlueprint->HeadingArcRange < 180.0f) {
      moho::math::Vector3f muzzlePosition = weapon->mUnit->GetPosition();
      if (weapon->mBone >= 0) {
        muzzlePosition = weapon->mUnit->GetBoneWorldTransform(weapon->mBone).pos_;
      }

      // The target heading is stored as float; the unit heading comes from
      // ToAngle, whose own quaternion operands go straight into `fpatan`, and
      // is subtracted while still on the x87 stack.
      const moho::math::Quaternionf& unitOrientation = weapon->mUnit->GetTransform().orient_;
      const float headingY = ((unitOrientation.z * unitOrientation.x) + (unitOrientation.w * unitOrientation.y)) * 2.0f;
      const float headingX =
        1.0f - (((unitOrientation.y * unitOrientation.y) + (unitOrientation.x * unitOrientation.x)) * 2.0f);
      const float headingToTarget = fa::Atan2Difference(
        targetPosition.x - muzzlePosition.x, targetPosition.z - muzzlePosition.z, headingY, headingX
      );

      constexpr float kDegreesToRadians = 0.017453292f;
      const float headingArcCenter = weapon->mWeaponBlueprint->HeadingArcCenter * kDegreesToRadians;
      const float headingArcRange = weapon->mWeaponBlueprint->HeadingArcRange * kDegreesToRadians;
      const float headingDelta = moho::NormalizeAngleSignedRadians(headingToTarget - headingArcCenter);
      if (platform::Abs(headingDelta) > headingArcRange) {
        return moho::ESolutionStatus::TRS_NoSolution;
      }
    }

    if (inOutDistanceSq != nullptr) {
      *inOutDistanceSq = distanceSq;
    }

    return moho::ESolutionStatus::TRS_Available;
  }

  constexpr float kBombDropHeadingDotThreshold = 0.866f;
  constexpr std::uint32_t kBombDropInnerCircleDepth = 0xFFFF7F3Fu;
  constexpr std::uint32_t kBombDropOuterCircleDepth = 0xFF7F3F00u;

  [[nodiscard]] bool ShouldRenderBombDropZone(
    moho::Sim* const sim
  )
  {
    return sim != nullptr && moho::ReadSimConVar(sim, moho::gSimConVar_AI_RenderBombDropZone);
  }

  /**
   * Tests whether one entity blueprint category-bit ordinal is present in one
   * category-set bit vector.
   */
  [[nodiscard]] bool EntityCategoryContainsBlueprint(
    const moho::REntityBlueprint* const blueprint,
    const moho::EntityCategorySet& categorySet
  ) noexcept
  {
    SCFA_ASSERT(blueprint != nullptr);
    return blueprint != nullptr && categorySet.Bits().Contains(blueprint->mBlueprintOrdinal);
  }

  /**
   * Validates one entity target against weapon layer/category constraints and
   * resolves above/below-water aim-point pick requirements.
   */
  [[nodiscard]] bool CanWeaponAttackEntityTarget(
    moho::Entity* const targetEntity,
    moho::UnitWeapon* const weapon
  )
  {
    if (targetEntity == nullptr) {
      return false;
    }

    moho::RUnitBlueprintWeapon* const weaponBlueprint = weapon->mWeaponBlueprint;
    if (weaponBlueprint->IgnoreIfDisabled != 0u && weapon->mEnabled == 0u) {
      return false;
    }

    const moho::ELayer targetLayer = targetEntity->mVarDat.mLayerMask;
    if ((weapon->mFireTargetLayerCaps & targetLayer) == 0) {
      return false;
    }

    if (targetLayer == moho::LAYER_Seabed) {
      std::int32_t targetPoint = 0;
      if (weaponBlueprint->AboveWaterTargetsOnly != 0u) {
        if (moho::Unit* const targetUnit = targetEntity->IsUnit(); targetUnit != nullptr) {
          if (!targetUnit->PickTargetPointAboveWater(targetPoint)) {
            return false;
          }
        } else if (moho::ReconBlip* const targetBlip = targetEntity->IsReconBlip(); targetBlip != nullptr) {
          if (!targetBlip->PickTargetPointAboveWater(targetPoint)) {
            return false;
          }
        } else {
          return false;
        }
      } else if (weaponBlueprint->BelowWaterTargetsOnly != 0u) {
        if (moho::Unit* const targetUnit = targetEntity->IsUnit(); targetUnit != nullptr) {
          if (!targetUnit->PickTargetPointBelowWater(targetPoint)) {
            return false;
          }
        } else if (moho::ReconBlip* const targetBlip = targetEntity->IsReconBlip(); targetBlip != nullptr) {
          if (!targetBlip->PickTargetPointBelowWater(targetPoint)) {
            return false;
          }
        } else {
          return false;
        }
      }
    }

    const moho::REntityBlueprint* const blueprint = targetEntity->BluePrint;
    if (blueprint == nullptr) {
      return false;
    }

    // `mCat1` is the blueprint's `TargetRestrictDisallow` set and `mCat2` its
    // `TargetRestrictOnlyAllow` set. So membership rejects for the first and
    // *non*-membership rejects for the second
    //
    // Both tests were inverted here, which rejected almost every target: 463 of
    // the 538 weapon entries in `gamedata/units` carry a `TargetRestrictDisallow`
    // list, so the first test alone suppressed auto-acquisition and explicit
    // attack orders for every ACU and basic tank in the game. The matching
    // UI-side copy in `UserUnit::WeaponAllowsBlueprint` was already correct,
    // which is why the attack cursor appeared while no order ever survived.
    if (!weapon->mCat1.Bits().mWords.empty() && EntityCategoryContainsBlueprint(blueprint, weapon->mCat1)) {
      return false;
    }
    if (!weapon->mCat2.Bits().mWords.empty() && !EntityCategoryContainsBlueprint(blueprint, weapon->mCat2)) {
      return false;
    }

    return true;
  }

  void UpdateProjectileBlueprintFromText(
    moho::UnitWeapon* const weapon,
    const char* const blueprintText
  )
  {
    if (weapon == nullptr || blueprintText == nullptr || blueprintText[0] == '\0') {
      return;
    }

    moho::RResId projectileId{};
    scfa::STR_InitFilename(&projectileId.name, blueprintText);
    weapon->mProjectileBlueprint = (weapon->mSim != nullptr && weapon->mSim->mRules != nullptr)
      ? weapon->mSim->mRules->GetProjectileBlueprint(projectileId)
      : nullptr;

    if (weapon->mUnit != nullptr && weapon->mUnit->AiSiloBuild != nullptr) {
      weapon->mUnit->AiSiloBuild->SiloUpdateProjectileBlueprint();
    }
  }

  template <class T>
  [[nodiscard]] T* ReadTrackedPointer(
    scfa::ReadArchive& archive,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(&archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    const scfa::RRef source{tracked.object, tracked.type};
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<T>());
    if (upcast.mObj) {
      return static_cast<T*>(upcast.mObj);
    }

    const char* const expectedTypeName = scfa::RTypeOf<T>() ? scfa::RTypeOf<T>()->GetName() : "null";
    const char* const actualTypeName = source.GetTypeName();
    const fa::string errorMessage = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expectedTypeName ? expectedTypeName : "null",
      actualTypeName ? actualTypeName : "null"
    );
    throw scfa::SerializationError(errorMessage.c_str());
  }

  template <class T>
  [[nodiscard]] scfa::RRef MakeTrackedRef(
    T* object
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = scfa::RTypeOf<T>();
    if (!object) {
      return out;
    }

    scfa::RType* runtimeType = out.mType;
    try {
      runtimeType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      runtimeType = out.mType;
    }

    if (!runtimeType || !out.mType) {
      out.mObj = object;
      out.mType = runtimeType ? runtimeType : out.mType;
      return out;
    }

    std::int32_t baseOffset = 0;
    const bool derived = runtimeType->IsDerivedFrom(out.mType, &baseOffset);
    SCFA_ASSERT(derived);
    if (!derived) {
      out.mObj = object;
      out.mType = runtimeType;
      return out;
    }

    out.mObj = scfa::CompleteObject(object, baseOffset);
    out.mType = runtimeType;
    return out;
  }

  [[nodiscard]] scfa::RRef MakeLayerRef(
    moho::ELayer* const layerMask
  )
  {
    scfa::RRef out{};
    out.mObj = layerMask;
    out.mType = scfa::RTypeOf<moho::ELayer>();
    return out;
  }

  template <class T>
  void WriteTrackedPointer(
    scfa::WriteArchive& archive,
    T* pointer,
    const scfa::TrackedPointerState state,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::RRef pointerRef = MakeTrackedRef(pointer);
    scfa::WriteRawPointer(&archive, pointerRef, state, ownerRef);
  }

  [[nodiscard]] const moho::math::Vector3f& GetRecoveredInvalidAimingVector() noexcept
  {
    static bool initialized = false;
    static moho::math::Vector3f invalid{};
    if (!initialized) {
      const float qnan = platform::kPositiveNaN;
      invalid = moho::math::Vector3f{qnan, qnan, qnan};
      initialized = true;
    }

    return invalid;
  }

} // namespace

namespace moho
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.4), declared in
   * ID3DDeviceResources.h.
   */
  DeviceTextureLookupHook sDeviceTextureLookup = nullptr;

  scfa::RType* UnitWeapon::sType = nullptr;
  scfa::RType* UnitWeapon::sPointerType = nullptr;

  /**
   * Public entry point onto the `CanWeaponAttackEntityTarget` body (file-static
   * in this TU).
   */
  bool WeaponCanAttackEntityTarget(
    Entity* const targetEntity,
    UnitWeapon* const weapon
  )
  {
    return CanWeaponAttackEntityTarget(targetEntity, weapon);
  }

  /**
   * Public entry point onto the `ResetBlacklistRangeToBegin` body (file-static in this TU), so out-of-TU callers can
   * clear a weapon's target blacklist by name.
   */
  void WeaponResetBlacklist(
    UnitWeapon& weapon
  )
  {
    (void)ResetBlacklistRangeToBegin(weapon.mBlacklist);
  }

  int cfunc_UnitWeaponSetTargetEntity(lua_State* luaContext);
  int cfunc_UnitWeaponSetTargetEntityL(LuaPlus::LuaState* state);
  int cfunc_UnitWeaponSetTargetGround(lua_State* luaContext);
  int cfunc_UnitWeaponSetTargetGroundL(LuaPlus::LuaState* state);
  int cfunc_UnitWeaponResetTarget(lua_State* luaContext);
  int cfunc_UnitWeaponResetTargetL(LuaPlus::LuaState* state);
  int cfunc_UnitWeaponCreateProjectile(lua_State* luaContext);
  int cfunc_UnitWeaponCreateProjectileL(LuaPlus::LuaState* state);
  int cfunc_UnitWeaponDoInstaHit(lua_State* luaContext);
  int cfunc_UnitWeaponDoInstaHitL(LuaPlus::LuaState* state);
  int cfunc_UnitWeaponGetProjectileBlueprint(lua_State* luaContext);
  int cfunc_UnitWeaponHasTarget(lua_State* luaContext);
  int cfunc_UnitWeaponFireWeapon(lua_State* luaContext);
  int cfunc_UnitWeaponFireWeaponL(LuaPlus::LuaState* state);
  int cfunc_UnitWeaponIsFireControl(lua_State* luaContext);
  int cfunc_UnitWeaponGetCurrentTarget(lua_State* luaContext);
  int cfunc_UnitWeaponGetCurrentTargetPos(lua_State* luaContext);
  int cfunc_UnitWeaponCanFire(lua_State* luaContext);
  int cfunc_UnitWeaponSetTargetingPriorities(lua_State* luaContext);
  int cfunc_UnitWeaponGetFiringRandomness(lua_State* luaContext);
  int cfunc_UnitWeaponGetFireClockPct(lua_State* luaContext);
  int cfunc_UnitWeaponChangeProjectileBlueprint(lua_State* luaContext);
  int cfunc_UnitWeaponTransferTarget(lua_State* luaContext);
  int cfunc_UnitWeaponBeenDestroyed(lua_State* luaContext);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponPlaySoundL`.
   */
  int cfunc_UnitWeaponPlaySound(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponPlaySoundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:PlaySound(weapon,ParamTable)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponPlaySound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponPlaySoundName,
      &moho::cfunc_UnitWeaponPlaySound,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponPlaySoundHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, soundParams)` and queues one weapon-owner sound request.
   */
  int cfunc_UnitWeaponPlaySoundL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponPlaySoundHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaObject paramsObject(LuaPlus::LuaStackObject(state, 2));
    CSndParams* const params = *func_GetCObj_CSndParams(paramsObject);

    if (sim && sim->mSoundManager) {
      Entity* const entity = weapon->mUnit ? static_cast<Entity*>(weapon->mUnit) : nullptr;
      sim->mSoundManager->AddEntitySound(entity, params);
    }

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetEnabledL`.
   */
  int cfunc_UnitWeaponSetEnabled(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetEnabledL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:SetEnabled(enabled)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetEnabled_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetEnabledName,
      &moho::cfunc_UnitWeaponSetEnabled,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetEnabledHelpText
    );
    return &binder;
  }

  /**
   * Updates enabled state and unstages the fire task thread when re-enabled.
   */
  int cfunc_UnitWeaponSetEnabledL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetEnabledHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject enabledArg(state, 2);
    const bool enabled = enabledArg.GetBoolean();
    weapon->mEnabled = enabled;
    // Added in our engine implementation: a weapon that is switched off lets go of its target, so its beam ends.
    if (!enabled && SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes)) {
      CAiTarget noTarget{};
      noTarget.targetPoint = -1;
      weapon->SetTarget(&noTarget);
    }
    if (enabled) {
      weapon->mFireWeaponTask->RunNextStep();
    }
#if SCFA_ARCH_64BIT // sim_FireSleep
    else if (weapon->mFireWeaponTask->FireClock() == 0) {
      TaskSleepWake(weapon->mFireWeaponTask->mOwnerThread); // its next run parks the thread
    }
#endif

    lua_settop(rawState, 1);
    return 1;
  }

  /**
   * FAF addition (FA-Binary-Patches#179): forwards to `cfunc_UnitWeaponSetWeaponBusyL`.
   */
  int cfunc_UnitWeaponSetWeaponBusy(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetWeaponBusyL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * FAF addition (FA-Binary-Patches#179): publishes `UnitWeapon:SetWeaponBusy(busy)`.
   */
  CScrLuaInitForm* func_UnitWeaponSetWeaponBusy_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetWeaponBusyName,
      &moho::cfunc_UnitWeaponSetWeaponBusy,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetWeaponBusyHelpText
    );
    return &binder;
  }

  /**
   * FAF addition (FA-Binary-Patches#179): sets the weapon's fire lock (`mWeaponBusy`); nil and false clear it.
   * Registered on every version, so game data can call it; without `sim_FixPerWeaponBusy` it only stores the value.
   */
  int cfunc_UnitWeaponSetWeaponBusyL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetWeaponBusyHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    weapon->mWeaponBusy = lua_toboolean(state->m_state, 2) != 0 ? 1u : 0u;
    return 0;
  }

  /**
   * Publishes `UnitWeapon:SetTargetEntity(entity)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetTargetEntity_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetTargetEntityName,
      &moho::cfunc_UnitWeaponSetTargetEntity,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetTargetEntityHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetTargetEntityL`.
   */
  int cfunc_UnitWeaponSetTargetEntity(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetTargetEntityL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(weapon, unitTarget)`, validates entity-targeting gates, and
   * applies one target transition when targeting is allowed.
   */
  int cfunc_UnitWeaponSetTargetEntityL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetTargetEntityHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    Unit* const targetUnit = SCR_FromLua_Unit(targetObject);
    Entity* const targetEntity = (targetUnit != nullptr) ? static_cast<Entity*>(targetUnit) : nullptr;
    if (CanWeaponAttackEntityTarget(targetEntity, weapon)) {
      CAiTarget target{};
      (void)target.UpdateTarget(targetEntity);
      weapon->SetTarget(&target);
    }

    return 0;
  }

  /**
   * Publishes `UnitWeapon:SetTargetGround(location)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetTargetGround_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetTargetGroundName,
      &moho::cfunc_UnitWeaponSetTargetGround,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetTargetGroundHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetTargetGroundL`.
   */
  int cfunc_UnitWeaponSetTargetGround(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetTargetGroundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(weapon, position)`, validates ground-targeting gates, and
   * applies one target transition when targeting is allowed.
   */
  int cfunc_UnitWeaponSetTargetGroundL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetTargetGroundHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaObject locationObject(LuaPlus::LuaStackObject(state, 2));
    const moho::math::Vector3f location = SCR_FromLuaCopy<moho::math::Vector3f>(locationObject);

    CAiTarget groundTarget{};
    groundTarget.position = location;
    groundTarget.targetType = EAiTargetType::AITARGET_Ground;
    groundTarget.targetEntity.ClearLinkState();
    groundTarget.targetPoint = -1;
    groundTarget.targetIsMobile = false;

    if (UnitWeapon::CanAttackTarget(&groundTarget, weapon)) {
      weapon->SetTarget(&groundTarget);
    }

    return 0;
  }

  /**
   * Publishes `UnitWeapon:ResetTarget()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponResetTarget_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponResetTargetName,
      &moho::cfunc_UnitWeaponResetTarget,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponResetTargetHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponResetTargetL`.
   */
  int cfunc_UnitWeaponResetTarget(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponResetTargetL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one weapon from Lua and retargets it to an empty `AITARGET_None` target through `UnitWeapon::SetTarget`,
   * so losing the target runs `OnLostTarget`, the shooter/blip bookkeeping and the aim-spot pick.
   */
  int cfunc_UnitWeaponResetTargetL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponResetTargetHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    CAiTarget clearedTarget{};
    clearedTarget.targetType = EAiTargetType::AITARGET_None;
    clearedTarget.targetEntity.ClearLinkState();
    clearedTarget.targetPoint = -1;
    clearedTarget.targetIsMobile = false;

    weapon->SetTarget(&clearedTarget);
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponCreateProjectileL`.
   */
  int cfunc_UnitWeaponCreateProjectile(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponCreateProjectileL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:CreateProjectile(muzzlebone)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponCreateProjectile_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponCreateProjectileName,
      &moho::cfunc_UnitWeaponCreateProjectile,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponCreateProjectileHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, muzzlebone)`, spawns one projectile, and pushes the
   * projectile Lua object when creation succeeds.
   */
  int cfunc_UnitWeaponCreateProjectileL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponCreateProjectileHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    Entity* const ownerEntity = weapon->mUnit ? static_cast<Entity*>(weapon->mUnit) : nullptr;
    LuaPlus::LuaStackObject muzzleBoneArg(state, 2);
    const std::int32_t muzzleBoneIndex = ENTSCR_ResolveBoneIndex(ownerEntity, muzzleBoneArg, true);

    Projectile* const projectile = weapon->CreateProjectile(muzzleBoneIndex);
    if (projectile == nullptr) {
      return 0;
    }

    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Publishes `UnitWeapon:DoInstaHit(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponDoInstaHit_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponDoInstaHitName,
      &moho::cfunc_UnitWeaponDoInstaHit,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponDoInstaHitHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponDoInstaHitL`.
   */
  int cfunc_UnitWeaponDoInstaHit(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponDoInstaHitL(moho::SCR_ResolveBindingState(luaContext));
  }

  int cfunc_UnitWeaponDoInstaHitL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 9, kUnitWeaponDoInstaHitHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);
    Entity* const ownerEntity = (weapon->mUnit != nullptr) ? static_cast<Entity*>(weapon->mUnit) : nullptr;

    LuaPlus::LuaStackObject boneArg(state, 2);
    const std::int32_t boneIndex = ENTSCR_ResolveBoneIndex(ownerEntity, boneArg, false);

    LuaPlus::LuaStackObject redArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      redArg.TypeError("number");
    }
    LuaPlus::LuaStackObject greenArg(state, 4);
    if (lua_type(rawState, 4) != LUA_TNUMBER) {
      greenArg.TypeError("number");
    }
    LuaPlus::LuaStackObject blueArg(state, 5);
    if (lua_type(rawState, 5) != LUA_TNUMBER) {
      blueArg.TypeError("number");
    }
    LuaPlus::LuaStackObject glowArg(state, 6);
    if (lua_type(rawState, 6) != LUA_TNUMBER) {
      glowArg.TypeError("number");
    }
    LuaPlus::LuaStackObject widthArg(state, 7);
    if (lua_type(rawState, 7) != LUA_TNUMBER) {
      widthArg.TypeError("number");
    }
    LuaPlus::LuaStackObject textureArg(state, 8);
    const char* textureName = lua_tostring(rawState, 8);
    if (textureName == nullptr) {
      textureArg.TypeError("string");
      textureName = "";
    }
    // Resolve the texture sheet handle up front. DoInstaHit hardcodes the beam
    // texture and never dereferences the handle -- it just keeps it alive, then
    // releases it. Added in our engine implementation (plan WPL.4): through the
    // client's sDeviceTextureLookup (ID3DDeviceResources.h); without a client the
    // handle stays empty.
    ID3DDeviceResources::TextureResourceHandle textureSheet{};
    if (sDeviceTextureLookup != nullptr) {
      sDeviceTextureLookup(textureSheet, textureName);
    }

    LuaPlus::LuaStackObject lifetimeArg(state, 9);
    if (lua_type(rawState, 9) != LUA_TNUMBER) {
      lifetimeArg.TypeError("number");
    }

    const moho::math::Quaternionf colorAndGlow{
      static_cast<float>(lua_tonumber(rawState, 6)),
      static_cast<float>(lua_tonumber(rawState, 3)),
      static_cast<float>(lua_tonumber(rawState, 4)),
      static_cast<float>(lua_tonumber(rawState, 5))
    };
    const float beamWidth = static_cast<float>(lua_tonumber(rawState, 7));

    // Beam lifetime = seconds * 10 (ticks), floored at 1 tick.
    const float scaledLifetime = static_cast<float>(lua_tonumber(rawState, 9)) * 10.0f;
    const float beamLifetime = (scaledLifetime > 1.0f) ? scaledLifetime : 1.0f;

    weapon->DoInstaHit(colorAndGlow, boneIndex, beamWidth, beamLifetime, textureSheet);
    return 0;
  }

  /**
   * Applies one insta-hit's impact. If the beam struck a projectile, detonate it (Projectile::Impact).
   */
  void ApplyInstaHitDamageAndTrackShot(
    CollisionBeamHelper& helper,
    UnitWeapon& weapon
  )
  {
    Unit* const firingUnit = weapon.mUnit;

    // helper.mEntity is the entity the beam actually struck this pass; HasValue()
    // folds the null / sentinel(==0x04) test.
    if (helper.mEntity.HasValue()) {
      Entity* const impactEntity = helper.mEntity.GetObjectPtr();
      if (
        Projectile* const impactProjectile = (impactEntity != nullptr) ? impactEntity->IsProjectile() : nullptr;
        impactProjectile != nullptr
      ) {
        impactProjectile->Impact();
      } else {
        CDamage damage(firingUnit->SimulationRef);
        damage.mTarget = helper.mEntity;
        damage.mInstigator.Set(static_cast<Entity*>(firingUnit));
        damage.mAmount = weapon.mAttributes.GetDamage();
        damage.mType.assign(weapon.mAttributes.GetName(), 0, fa::string::npos);
        const moho::math::Vector3f& firingPosition = firingUnit->GetPosition();
        const moho::math::Vector3f& impactPosition = impactEntity->mVarDat.mCurTransform.pos_;
        damage.mVector.x = firingPosition.x - impactPosition.x;
        damage.mVector.y = firingPosition.y - impactPosition.y;
        damage.mVector.z = firingPosition.z - impactPosition.z;
        damage.mOrigin = firingPosition;
        SIM_Damage(firingUnit->SimulationRef, damage);
      }
    }

    if (firingUnit == nullptr || !firingUnit->RealtimeStatsEnabled) {
      return;
    }
    if (!weapon.mTarget.targetEntity.HasValue()) {
      return;
    }

    CArmyStats* const armyStats = firingUnit->ArmyRef->GetArmyStats();
    const bool impactResolved = helper.mEntity.HasValue();
    const fa::string statPath =
      fa::string("RealTimeStats_") + firingUnit->GetUniqueName() + (impactResolved ? "_Shots_Hit" : "_Shots_Missed");
    CArmyStatItem* const shotItem = armyStats->GetItem(statPath.c_str());
    shotItem->SynchronizeAsInt();
    (void)shotItem->AddPrimaryBits(1);
  }

  /**
   * Fires one instant-hit beam from `bone`: resolves the collision result, applies impact damage / shot-tracking, then
   * spawns a one-shot white beam from the bone world position to the collision point.
   */
  void UnitWeapon::DoInstaHit(
    const moho::math::Quaternionf& colorAndGlow,
    std::int32_t bone,
    float thickness,
    float lifetime,
    std::shared_ptr<RD3DTextureResource> textureSheet
  )
  {
    (void)textureSheet; // Owned handle intentionally unused (see doc block).

    CollisionBeamHelper helper;
    CreateCollisionBeamHelper(&helper, bone);
    ApplyInstaHitDamageAndTrackShot(helper, *this);

    const VTransform boneTransform = mUnit->GetBoneWorldTransform(bone);

    SCreateBeamParams beamParams;
    beamParams.mStart = boneTransform.pos_;
    beamParams.mEnd = helper.mPos;
    beamParams.mLifetime = lifetime;
    beamParams.mWidth = thickness;
    beamParams.mTexture = "/textures/particles/beam_white_01.dds";
    beamParams.mSpawnTransform.mOrientation = {
      colorAndGlow.w,
      colorAndGlow.x,
      colorAndGlow.y,
      colorAndGlow.z,
    };

    mSim->mEffectManager->CreateBeam(beamParams);
  }

  /**
   * Publishes `blueprint = UnitWeapon:GetProjectileBlueprint()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetProjectileBlueprint_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponGetProjectileBlueprintName,
      &moho::cfunc_UnitWeaponGetProjectileBlueprint,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponGetProjectileBlueprintHelpText
    );
    return &binder;
  }

  /**
   * Publishes `bool = UnitWeapon:HasTarget()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponHasTarget_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponHasTargetName,
      &moho::cfunc_UnitWeaponHasTarget,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponHasTargetHelpText
    );
    return &binder;
  }

  /**
   * Publishes `bool = UnitWeapon:FireWeapon()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponFireWeapon_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponFireWeaponName,
      &moho::cfunc_UnitWeaponFireWeapon,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponFireWeaponHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponFireWeaponL`.
   */
  int cfunc_UnitWeaponFireWeapon(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponFireWeaponL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one weapon from Lua and fires it through `UnitWeapon::Fire`.
   */
  int cfunc_UnitWeaponFireWeaponL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponFireWeaponHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);
    // `UnitWeapon::Fire`, which skips a stunned unit and records the realtime
    // fire stats before `OnFire`.
    weapon->Fire();
    return 0;
  }

  /**
   * Publishes `UnitWeapon:IsFireControl(label)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponIsFireControl_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponIsFireControlName,
      &moho::cfunc_UnitWeaponIsFireControl,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponIsFireControlHelpText
    );
    return &binder;
  }

  /**
   * Compares one label string against `UnitWeapon::mLabel` (case-insensitive)
   * and pushes one boolean result.
   */
  int cfunc_UnitWeaponIsFireControlL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponIsFireControlHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject labelArg(state, 2);
    const char* labelText = lua_tostring(rawState, 2);
    if (labelText == nullptr) {
      labelArg.TypeError("string");
      labelText = "";
    }

    const bool isFireControlLabel = (_stricmp(labelText, weapon->mLabel.c_str()) == 0);
    lua_pushboolean(rawState, isFireControlLabel ? 1 : 0);
    (void)lua_gettop(rawState);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponIsFireControlL`.
   */
  int cfunc_UnitWeaponIsFireControl(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponIsFireControlL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:GetCurrentTarget()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetCurrentTarget_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponGetCurrentTargetName,
      &moho::cfunc_UnitWeaponGetCurrentTarget,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponGetCurrentTargetHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:GetCurrentTargetPos()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetCurrentTargetPos_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponGetCurrentTargetPosName,
      &moho::cfunc_UnitWeaponGetCurrentTargetPos,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponGetCurrentTargetPosHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:CanFire()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponCanFire_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponCanFireName,
      &moho::cfunc_UnitWeaponCanFire,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponCanFireHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:SetTargetingPriorities(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetTargetingPriorities_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetTargetingPrioritiesName,
      &moho::cfunc_UnitWeaponSetTargetingPriorities,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetTargetingPrioritiesHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:GetFiringRandomness()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetFiringRandomness_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponGetFiringRandomnessName,
      &moho::cfunc_UnitWeaponGetFiringRandomness,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponGetFiringRandomnessHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:GetFireClockPct()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetFireClockPct_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponGetFireClockPctName,
      &moho::cfunc_UnitWeaponGetFireClockPct,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponGetFireClockPctHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:ChangeProjectileBlueprint(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeProjectileBlueprint_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeProjectileBlueprintName,
      &moho::cfunc_UnitWeaponChangeProjectileBlueprint,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeProjectileBlueprintHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:TransferTarget(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponTransferTarget_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponTransferTargetName,
      &moho::cfunc_UnitWeaponTransferTarget,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponTransferTargetHelpText
    );
    return &binder;
  }

  /**
   * Publishes `UnitWeapon:BeenDestroyed()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponBeenDestroyed_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponBeenDestroyedName,
      &moho::cfunc_UnitWeaponBeenDestroyed,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponBeenDestroyedHelpText
    );
    return &binder;
  }

  /**
   * Pushes the current projectile blueprint Lua table for this weapon.
   */
  int cfunc_UnitWeaponGetProjectileBlueprintL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponGetProjectileBlueprintHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    LuaPlus::LuaObject blueprintObject = weapon->mProjectileBlueprint->GetLuaBlueprint(state);
    blueprintObject.PushStack(state);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetProjectileBlueprintL`.
   */
  int cfunc_UnitWeaponGetProjectileBlueprint(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponGetProjectileBlueprintL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes whether this weapon currently has any non-none target payload.
   */
  int cfunc_UnitWeaponHasTargetL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponHasTargetHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const bool hasTarget = weapon->mTarget.targetType != EAiTargetType::AITARGET_None;
    lua_pushboolean(rawState, hasTarget ? 1 : 0);
    (void)lua_gettop(rawState);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponHasTargetL`.
   */
  int cfunc_UnitWeaponHasTarget(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponHasTargetL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes the current target entity Lua object, or `nil` when target is empty.
   */
  int cfunc_UnitWeaponGetCurrentTargetL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponGetCurrentTargetHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    if (Entity* const targetEntity = weapon->mTarget.targetEntity.GetObjectPtr(); targetEntity != nullptr) {
      targetEntity->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetCurrentTargetL`.
   */
  int cfunc_UnitWeaponGetCurrentTarget(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponGetCurrentTargetL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes current weapon target position or `nil` when target position is invalid.
   */
  int cfunc_UnitWeaponGetCurrentTargetPosL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponGetCurrentTargetPosHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const moho::math::Vector3f targetPosition = weapon->mTarget.GetTargetPosGun(false);
    if (!IsFiniteVector3(targetPosition)) {
      lua_pushnil(rawState);
      return 1;
    }

    LuaPlus::LuaObject targetPositionObject = SCR_ToLua<moho::math::Vector3<float>>(state, targetPosition);
    targetPositionObject.PushStack(state);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetCurrentTargetPosL`.
   */
  int cfunc_UnitWeaponGetCurrentTargetPos(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponGetCurrentTargetPosL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Evaluates target/silo/range gates and pushes one fire-availability boolean.
   */
  int cfunc_UnitWeaponCanFireL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponCanFireHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    bool canFire = false;
    if (
      weapon != nullptr && weapon->mTarget.HasTarget() && UnitWeapon::CanFire(weapon, &weapon->mTarget) &&
      weapon->CheckSilo()
    ) {
      const moho::math::Vector3f targetPosition = weapon->mTarget.GetTargetPosGun(true);
      canFire = weapon->TargetSolutionStatusGun(&targetPosition, nullptr) == ESolutionStatus::TRS_Available;
    }

    lua_pushboolean(rawState, canFire ? 1 : 0);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponCanFireL`.
   */
  int cfunc_UnitWeaponCanFire(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponCanFireL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Rebuilds `mTargetPriorities` from a Lua table of `EntityCategory` values.
   */
  int cfunc_UnitWeaponSetTargetingPrioritiesL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetTargetingPrioritiesHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaObject prioritiesObject(LuaPlus::LuaStackObject(state, 2));
    if (!prioritiesObject.IsTable()) {
      LuaPlus::LuaState::Error(state, "Handed in an invalid table to priority categories");
      return 0;
    }

    weapon->mTargetPriorities.clear();
    const int count = prioritiesObject.GetCount();
    for (int index = 1; index <= count; ++index) {
      const LuaPlus::LuaObject categoryObject = prioritiesObject[index];
      EntityCategorySet* const categorySet = func_GetCObj_EntityCategory(categoryObject);
      if (categorySet == nullptr) {
        LuaPlus::LuaState::Error(state, "Handed in an invalid table to priority categories");
        return 0;
      }
      moho::PushBackEntityCategorySetVector(weapon->mTargetPriorities, *categorySet);
    }

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetTargetingPrioritiesL`.
   */
  int cfunc_UnitWeaponSetTargetingPriorities(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetTargetingPrioritiesL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes the current weapon firing-randomness scalar.
   */
  int cfunc_UnitWeaponGetFiringRandomnessL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponGetFiringRandomnessHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    lua_pushnumber(rawState, weapon->mFiringRandomness);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetFiringRandomnessL`.
   */
  int cfunc_UnitWeaponGetFiringRandomness(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponGetFiringRandomnessL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes normalized fire cooldown progress in `[0, 1]`.
   */
  int cfunc_UnitWeaponGetFireClockPctL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponGetFireClockPctHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    float rateOfFire = weapon->mAttributes.mRateOfFire;
    if (rateOfFire < 0.0f) {
      rateOfFire = weapon->mAttributes.mBlueprint->RateOfFire;
    }

    const float fireClockPct = 1.0f - (static_cast<float>(weapon->mFireWeaponTask->FireClock()) / (10.0f / rateOfFire));
    lua_pushnumber(rawState, fireClockPct);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetFireClockPctL`.
   */
  int cfunc_UnitWeaponGetFireClockPct(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponGetFireClockPctL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves a projectile blueprint id from Lua text and updates this weapon.
   */
  int cfunc_UnitWeaponChangeProjectileBlueprintL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeProjectileBlueprintHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject blueprintArg(state, 2);
    const char* const blueprintText = lua_tostring(rawState, 2);
    if (blueprintText == nullptr) {
      blueprintArg.TypeError("string");
      return 0;
    }

    weapon->ChangeProjectileBlueprint(fa::string(blueprintText));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeProjectileBlueprintL`.
   */
  int cfunc_UnitWeaponChangeProjectileBlueprint(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeProjectileBlueprintL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Retargets the second weapon onto the first weapon's current target through `UnitWeapon::SetTarget`, so the full
   * transition runs: same-target no-op, blacklist aging / `OnLostTarget` / `OnGotTarget`.
   */
  int cfunc_UnitWeaponTransferTargetL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponTransferTargetHelpText);

    const LuaPlus::LuaObject sourceWeaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const sourceWeapon = SCR_FromLua_UnitWeapon(sourceWeaponObject, state);

    const LuaPlus::LuaObject destinationWeaponObject(LuaPlus::LuaStackObject(state, 2));
    UnitWeapon* const destinationWeapon = SCR_FromLua_UnitWeapon(destinationWeaponObject, state);

    destinationWeapon->SetTarget(&sourceWeapon->mTarget);
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponTransferTargetL`.
   */
  int cfunc_UnitWeaponTransferTarget(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponTransferTargetL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes true when the passed weapon handle resolves to no live object.
   */
  int cfunc_UnitWeaponBeenDestroyedL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponBeenDestroyedHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    const UnitWeapon* const weapon = SCR_FromLua_UnitWeaponOpt(weaponObject, state);
    lua_pushboolean(rawState, weapon == nullptr ? 1 : 0);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponBeenDestroyedL`.
   */
  int cfunc_UnitWeaponBeenDestroyed(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponBeenDestroyedL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves a weapon from arg#1 and pushes the indexed `Weapon[]` blueprint
   * entry for that weapon.
   */
  int cfunc_UnitWeaponGetBlueprintL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kUnitWeaponGetBlueprintHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const RUnitBlueprint* const unitBlueprint = weapon->mUnit->GetBlueprint();
    LuaPlus::LuaObject blueprintObject = unitBlueprint->GetLuaBlueprint(state);
    LuaPlus::LuaObject weaponArrayObject = blueprintObject["Weapon"];
    // Added in our engine implementation: a weapon's number leaves out the dummy weapons before it, the list doesn't.
    const int listIndex = SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes) && weapon->mWeaponBlueprint != nullptr
      ? static_cast<int>(weapon->mWeaponBlueprint->WeaponIndex)
      : weapon->mWeaponIndex;
    LuaPlus::LuaObject weaponEntryObject = weaponArrayObject[listIndex + 1];
    weaponEntryObject.PushStack(state);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetBlueprintL`.
   */
  int cfunc_UnitWeaponGetBlueprint(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponGetBlueprintL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `blueprint = UnitWeapon:GetBlueprint()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetBlueprint_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponGetBlueprintName,
      &moho::cfunc_UnitWeaponGetBlueprint,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponGetBlueprintHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetFireControlL`.
   */
  int cfunc_UnitWeaponSetFireControl(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetFireControlL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:SetFireControl(label)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetFireControl_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetFireControlName,
      &moho::cfunc_UnitWeaponSetFireControl,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetFireControlHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, label)` and rewrites `UnitWeapon::mLabel`.
   */
  int cfunc_UnitWeaponSetFireControlL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetFireControlHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject labelArg(state, 2);
    const char* labelText = lua_tostring(rawState, 2);
    if (labelText == nullptr) {
      labelArg.TypeError("string");
      labelText = "";
    }

    weapon->mLabel = labelText;
    return 1;
  }

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mFiringTolerance`.
   */
  int cfunc_UnitWeaponChangeFiringToleranceL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeFiringToleranceHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    weapon->mAttributes.mFiringTolerance = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeFiringToleranceL`.
   */
  int cfunc_UnitWeaponChangeFiringTolerance(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeFiringToleranceL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeFiringTolerance(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeFiringTolerance_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeFiringToleranceName,
      &moho::cfunc_UnitWeaponChangeFiringTolerance,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeFiringToleranceHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mRateOfFire`.
   */
  int cfunc_UnitWeaponChangeRateOfFireL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeRateOfFireHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    weapon->mAttributes.mRateOfFire = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeRateOfFireL`.
   */
  int cfunc_UnitWeaponChangeRateOfFire(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeRateOfFireL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeRateOfFire(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeRateOfFire_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeRateOfFireName,
      &moho::cfunc_UnitWeaponChangeRateOfFire,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeRateOfFireHelpText
    );
    return &binder;
  }

  /**
   * Writes min radius and cached squared radius, then marks unit focus dirty.
   */
  int cfunc_UnitWeaponChangeMinRadiusL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeMinRadiusHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    const float minRadius = static_cast<float>(lua_tonumber(rawState, 2));
    weapon->mAttributes.mMinRadius = minRadius;
    weapon->mAttributes.mMinRadiusSq = minRadius * minRadius;
    if (weapon->mUnit) {
      weapon->mUnit->NeedSyncGameData = true;
    }
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeMinRadiusL`.
   */
  int cfunc_UnitWeaponChangeMinRadius(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeMinRadiusL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeMinRadius(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeMinRadius_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeMinRadiusName,
      &moho::cfunc_UnitWeaponChangeMinRadius,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeMinRadiusHelpText
    );
    return &binder;
  }

  /**
   * Writes max radius and cached squared radius, then marks unit focus dirty.
   */
  int cfunc_UnitWeaponChangeMaxRadiusL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeMaxRadiusHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    const float maxRadius = static_cast<float>(lua_tonumber(rawState, 2));
    weapon->mAttributes.mMaxRadius = maxRadius;
    weapon->mAttributes.mMaxRadiusSq = maxRadius * maxRadius;
    if (weapon->mUnit) {
      weapon->mUnit->NeedSyncGameData = true;
    }
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeMaxRadiusL`.
   */
  int cfunc_UnitWeaponChangeMaxRadius(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeMaxRadiusL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeMaxRadius(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeMaxRadius_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeMaxRadiusName,
      &moho::cfunc_UnitWeaponChangeMaxRadius,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeMaxRadiusHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mMaxHeightDiff`.
   */
  int cfunc_UnitWeaponChangeMaxHeightDiffL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeMaxHeightDiffHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    weapon->mAttributes.mMaxHeightDiff = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeMaxHeightDiffL`.
   */
  int cfunc_UnitWeaponChangeMaxHeightDiff(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeMaxHeightDiffL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeMaxHeightDiff(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeMaxHeightDiff_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeMaxHeightDiffName,
      &moho::cfunc_UnitWeaponChangeMaxHeightDiff,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeMaxHeightDiffHelpText
    );
    return &binder;
  }

  /**
   * Resolves a weapon from arg#1 and rewrites its damage type string from arg#2.
   */
  int cfunc_UnitWeaponChangeDamageTypeL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeDamageTypeHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject damageTypeArg(state, 2);
    const char* const damageTypeName = lua_tostring(rawState, 2);
    if (damageTypeName == nullptr) {
      damageTypeArg.TypeError("string");
    }

    weapon->mAttributes.SetType(fa::string(damageTypeName));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeDamageTypeL`.
   */
  int cfunc_UnitWeaponChangeDamageType(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeDamageTypeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeDamageType(typeName)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeDamageType_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeDamageTypeName,
      &moho::cfunc_UnitWeaponChangeDamageType,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeDamageTypeHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mDamageRadius`.
   */
  int cfunc_UnitWeaponChangeDamageRadiusL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeDamageRadiusHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    weapon->mAttributes.mDamageRadius = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeDamageRadiusL`.
   */
  int cfunc_UnitWeaponChangeDamageRadius(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeDamageRadiusL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeDamageRadius(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeDamageRadius_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeDamageRadiusName,
      &moho::cfunc_UnitWeaponChangeDamageRadius,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeDamageRadiusHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mDamage`.
   */
  int cfunc_UnitWeaponChangeDamageL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponChangeDamageHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    weapon->mAttributes.mDamage = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UnitWeaponChangeDamageL`.
   */
  int cfunc_UnitWeaponChangeDamage(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponChangeDamageL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:ChangeDamage(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeDamage_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponChangeDamageName,
      &moho::cfunc_UnitWeaponChangeDamage,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponChangeDamageHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, value)` and writes `UnitWeapon::mFiringRandomness`.
   */
  int cfunc_UnitWeaponSetFiringRandomnessL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetFiringRandomnessHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      valueArg.TypeError("number");
    }

    weapon->SetFiringRandomness(static_cast<float>(lua_tonumber(rawState, 2)));
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetFiringRandomnessL`.
   */
  int cfunc_UnitWeaponSetFiringRandomness(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetFiringRandomnessL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:SetFiringRandomness(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetFiringRandomness_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetFiringRandomnessName,
      &moho::cfunc_UnitWeaponSetFiringRandomness,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetFiringRandomnessHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(weapon, layerName)` and writes one fire-target layer mask lane.
   */
  int cfunc_UnitWeaponSetFireTargetLayerCapsL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kUnitWeaponSetFireTargetLayerCapsHelpText);

    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, 1));
    UnitWeapon* const weapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    ELayer layerMask = LAYER_None;
    scfa::RRef enumRef = MakeLayerRef(&layerMask);

    const LuaPlus::LuaStackObject layerArg(state, 2);
    const char* const layerName = lua_tostring(rawState, 2);
    if (layerName == nullptr) {
      layerArg.TypeError("string");
    }
    SCR_GetEnum(state, layerName, enumRef);

    weapon->SetFireTargetLayerCaps(layerMask);
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetFireTargetLayerCapsL`.
   */
  int cfunc_UnitWeaponSetFireTargetLayerCaps(
    lua_State* const luaContext
  )
  {
    return cfunc_UnitWeaponSetFireTargetLayerCapsL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes `UnitWeapon:SetFireTargetLayerCaps(mask)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetFireTargetLayerCaps_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kUnitWeaponSetFireTargetLayerCapsName,
      &moho::cfunc_UnitWeaponSetFireTargetLayerCaps,
      &CScrLuaMetatableFactory<UnitWeapon>::Instance(),
      kUnitWeaponLuaClassName,
      kUnitWeaponSetFireTargetLayerCapsHelpText
    );
    return &binder;
  }

  /**
   * Copies this weapon label into caller-provided output string storage.
   */
  fa::string* UnitWeapon::GetLabel(
    fa::string* const outLabel
  ) const
  {
    *outLabel = mLabel;
    return outLabel;
  }

  /**
   * Copies this weapon primary target category set into caller-provided
   * output storage.
   */
  EntityCategorySet* UnitWeapon::GetCat1(
    EntityCategorySet* const outCategory
  ) const
  {
    *outCategory = mCat1;
    return outCategory;
  }

  /**
   * Copies this weapon secondary target category set into caller-provided
   * output storage.
   */
  EntityCategorySet* UnitWeapon::GetCat2(
    EntityCategorySet* const outCategory
  ) const
  {
    *outCategory = mCat2;
    return outCategory;
  }

  /**
   * Returns the configured muzzle/bone index lane.
   */
  std::int32_t UnitWeapon::GetBone() const
  {
    return mBone;
  }

  /**
   * Resolves one projectile blueprint id text into a projectile blueprint
   * resource and updates this weapon's silo-dependent projectile lane.
   */
  void UnitWeapon::ChangeProjectileBlueprint(
    const fa::string& blueprint
  )
  {
    if (blueprint.empty()) {
      return;
    }

    UpdateProjectileBlueprintFromText(this, blueprint.c_str());
  }

  /**
   * Dispatches the weapon script callback lane `OnGotTarget`.
   */
  void UnitWeapon::NotifyOnGotTarget()
  {
    (void)RunScript("OnGotTarget");
  }

  /**
   * Writes this weapon world position into caller-provided output storage,
   * using muzzle-bone transform when a valid muzzle bone is configured.
   */
  moho::math::Vector3f* UnitWeapon::GetTransform(
    moho::math::Vector3f* const outPosition
  ) const
  {
    VTransform transform{};
    const VTransform* source = nullptr;
    if (mBone >= 0) {
      transform = mUnit->GetBoneWorldTransform(mBone);
      source = &transform;
    } else {
      source = &mUnit->GetTransform();
    }

    *outPosition = source->pos_;
    return outPosition;
  }

  UnitWeapon::UnitWeapon()
    : CScriptEvent(LuaPlus::LuaObject{})
    , mSim(nullptr)
    , mWeaponBlueprint(nullptr)
    , mProjectileBlueprint(nullptr)
    , mAttacker(nullptr)
    , mAttributes(nullptr)
    , mUnit(nullptr)
    , mWeaponIndex(0)
    , mBone(-1)
    , mEnabled(0u)
    , mLabel()
    , mTarget()
    , mFireWeaponTask(nullptr)
    , mCanFire(0u)
    , mWeaponBusy(0u)
    , mCat1{}
    , mCat2{}
    , mFireTargetLayerCaps(LAYER_None)
    , mFiringRandomness(0.0f)
    , mTargetPriorities()
    , mBlacklist()
    , mRetargetProbeCount(0)
    , mAimReachable(1u)
    , mAimingAt(GetRecoveredInvalidAimingVector())
    , mShotsAtTarget(0)
  {
    mTarget.targetType = EAiTargetType::AITARGET_None;
    mTarget.targetEntity.ClearLinkState();
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;

    // Default member initialization already seeds both sets.
  }

  /**
   * Binds this weapon to one attacker/blueprint lane, allocates and stages the fire task thread, creates script-object
   * state, and applies parsed category restrictions from weapon blueprint text lanes.
   */
  UnitWeapon::UnitWeapon(
    CAiAttackerImpl* const attackerImpl,
    RUnitBlueprintWeapon* const weaponBlueprint,
    const int weaponIndex
  )
    : CScriptEvent(LuaPlus::LuaObject{})
    , mSim(attackerImpl->GetUnit()->SimulationRef)
    , mWeaponBlueprint(weaponBlueprint)
    , mProjectileBlueprint(nullptr)
    , mAttacker(attackerImpl)
    , mAttributes(weaponBlueprint)
    , mUnit(attackerImpl->GetUnit())
    , mWeaponIndex(weaponIndex)
    , mBone(-1)
    , mEnabled(1u)
    , mLabel("Default")
    , mTarget()
    , mFireWeaponTask(nullptr)
    , mCanFire(1u)
    , mWeaponBusy(0u)
    , mCat1{}
    , mCat2{}
    , mFireTargetLayerCaps(LAYER_None)
    , mFiringRandomness(weaponBlueprint->FiringRandomness)
    , mTargetPriorities()
    , mBlacklist()
    , mRetargetProbeCount(0)
    , mAimReachable(1u)
    , mAimingAt(GetRecoveredInvalidAimingVector())
    , mShotsAtTarget(0)
  {
    mTarget.targetType = EAiTargetType::AITARGET_None;
    mTarget.targetEntity.ClearLinkState();
    mTarget.targetPoint = -1;
    mTarget.targetIsMobile = false;

    const EntityCategoryHelper categoryUniverse{mSim->mRules};
    mCat1.ResetToEmpty(categoryUniverse);
    mCat2.ResetToEmpty(categoryUniverse);

    if (!mWeaponBlueprint->ProjectileId.name.empty()) {
      mProjectileBlueprint = mSim->mRules->GetProjectileBlueprint(mWeaponBlueprint->ProjectileId);
    }

    mFireWeaponTask = new CFireWeaponTask(this);
    // `CTask::CreateTaskThread(task, stage, false)`.
    (void)CTask::CreateTaskThread(mFireWeaponTask, attackerImpl->GetTaskStage(), false);

    CreateInstance();
    (void)ResetBlacklistRangeToBegin(mBlacklist);
    (void)RunScript("OnCreate");

    if (!mWeaponBlueprint->TargetRestrictDisallow.empty()) {
      mCat1 = mSim->mRules->ParseEntityCategory(mWeaponBlueprint->TargetRestrictDisallow.c_str());
      mUnit->NeedSyncGameData = true;
    }

    if (!mWeaponBlueprint->TargetRestrictOnlyAllow.empty()) {
      mCat2 = mSim->mRules->ParseEntityCategory(mWeaponBlueprint->TargetRestrictOnlyAllow.c_str());
      mUnit->NeedSyncGameData = true;
    }
  }

  /**
   * Resolves weapon script class from blueprint label/index and binds one Lua
   * script instance for this weapon object.
   */
  void UnitWeapon::CreateInstance()
  {
    const LuaPlus::LuaObject unitLuaObject = mUnit->GetLuaObject();
    LuaPlus::LuaState* const state = unitLuaObject.GetActiveState();
    if (state == nullptr) {
      return;
    }

    LuaPlus::LuaObject weaponBlueprintClass{};
    if (!mWeaponBlueprint->Label.empty()) {
      weaponBlueprintClass.AssignString(state, mWeaponBlueprint->Label.c_str());
    } else {
      weaponBlueprintClass.AssignInteger(state, mWeaponIndex);
    }

    LuaPlus::LuaObject scriptClass = mUnit->GetWeaponClass(weaponBlueprintClass);
    if (!scriptClass) {
      const fa::string classNameText = !mWeaponBlueprint->Label.empty()
        ? scfa::STR_Printf("\"%s\"", mWeaponBlueprint->Label.c_str())
        : scfa::STR_Printf("%d", mWeaponIndex);

      const RUnitBlueprint* const ownerBlueprint = mUnit->GetBlueprint();
      scfa::Logf(
        "%s:GetWeaponClass(%s) produced nil, falling back to Weapon",
        ownerBlueprint ? ownerBlueprint->mBlueprintId.c_str() : "<unknown>",
        classNameText.c_str()
      );

      LuaPlus::LuaObject weaponModule = SCR_Import(state, "/lua/sim/Weapon.lua");
      if (!weaponModule.IsNil()) {
        LuaPlus::LuaObject weaponClass = weaponModule.GetByName("Weapon");
        if (!weaponClass.IsNil()) {
          scriptClass = weaponClass;
        }
      }

      if (scriptClass.IsNil()) {
        scfa::Logf(" can't locate Weapon, using UnitWeapon itself");
        scriptClass = GetUnitWeaponFactory(state);
      }
    }

    LuaPlus::LuaObject nilArg1{};
    LuaPlus::LuaObject nilArg2{};
    CreateLuaObject(scriptClass, unitLuaObject, nilArg1, nilArg2);
  }

  /**
   * Erases the half-open range `[rangeBegin, rangeEnd)` from the weapon's targeting-priorities vector lane by copying
   * the surviving tail entries down over the erased window.
   */
  EntityCategorySet* EraseTargetPrioritiesRange(
    UnitWeapon& weapon,
    EntityCategorySet** const outIterator,
    EntityCategorySet* const rangeBegin,
    EntityCategorySet* const rangeEnd
  )
  {
    auto& priorities = weapon.mTargetPriorities;
    if (rangeBegin != rangeEnd) {
      EntityCategorySet* const liveEnd = priorities.data() + priorities.size();
      // Shift `[rangeEnd, liveEnd)` down to `rangeBegin` using the MSVC8
      // move-copy helper (`std::copy` on trivially-copyable lane). The
      // resulting `newEnd` is the new logical end of the vector after the
      // range has been erased.
      EntityCategorySet* const newEnd = std::copy(rangeEnd, liveEnd, rangeBegin);

      // Shrink the active size lane to the new end. `fa::vector::resize` runs
      // `~EntityCategorySet` on every slot in `[newEnd, liveEnd)`.
      priorities.resize(static_cast<std::size_t>(newEnd - priorities.data()));
    }

    if (outIterator != nullptr) {
      *outIterator = rangeBegin;
    }
    return rangeBegin;
  }

  /**
   * Releases the owned fire-task lane and clears the target-priorities vector lane via the range-erase helper before
   * member/base teardown finishes the remaining containers.
   */
  UnitWeapon::~UnitWeapon()
  {
    if (mFireWeaponTask != nullptr) {
      delete mFireWeaponTask;
      mFireWeaponTask = nullptr;
    }

    if (!mTargetPriorities.empty()) {
      EntityCategorySet* eraseResult = nullptr;
      (void)EraseTargetPrioritiesRange(
        *this, &eraseResult, mTargetPriorities.data(), mTargetPriorities.data() + mTargetPriorities.size()
      );
    }

    // Unlink each blacklist entry's mEntity WeakPtr from its owner chain before
    // the fa::vector<SBlackListInfo> member destructor frees the storage.
    // SBlackListInfo has no destructor and WeakPtr<Entity>::~WeakPtr is
    // trivial, so the member vector teardown would leave every blacklisted
    // entity's weak node dangling in its owner chain -> use-after-free when
    // that entity later walks or tears down the chain.
    (void)ResetBlacklistRangeToBegin(mBlacklist);
  }

  /**
   * Evaluates one weapon-owner fire gate lane (state, movement, water level, bomb-drop release timing, and heading
   * constraints) for one target payload.
   */
  bool UnitWeapon::CanFire(
    UnitWeapon* const weapon,
    CAiTarget* const targetData
  )
  {
    if (weapon == nullptr || weapon->mUnit == nullptr || weapon->mWeaponBlueprint == nullptr) {
      return false;
    }

    Unit* const ownerUnit = weapon->mUnit;
    const RUnitBlueprint* const unitBlueprint = ownerUnit->GetBlueprint();
    if (unitBlueprint == nullptr) {
      return false;
    }

    if (
      ownerUnit->VarDat().mStunTicks != 0 ||
      // FA-Binary-Patches #179: the weapon's own fire lock replaces the unit's busy state
      (SCFA_IsSimFixActive(EScfaSimFix::PerWeaponBusy) ? weapon->mWeaponBusy != 0u
                                                       : ownerUnit->IsUnitState(UNITSTATE_Busy)) ||
      (unitBlueprint->Air.CanFly != 0u && ownerUnit->mVarDat.mLayerMask != LAYER_Air)
    ) {
      return false;
    }

    if (unitBlueprint->AI.NeedUnpack != 0u && !ownerUnit->IsUnitState(UNITSTATE_Immobile)) {
      return false;
    }

    const RUnitBlueprintWeapon* const weaponBlueprint = weapon->mWeaponBlueprint;
    if (weaponBlueprint->AboveWaterFireOnly != 0u || weaponBlueprint->BelowWaterFireOnly != 0u) {
      const STIMap* const mapData =
        (ownerUnit->SimulationRef != nullptr) ? ownerUnit->SimulationRef->mMapData : nullptr;
      moho::math::Vector3f muzzlePosition{};
      weapon->GetTransform(&muzzlePosition);
      // Added in our engine implementation (water bodies): the level at the
      // muzzle.
      const float waterElevation =
        mapData != nullptr ? mapData->GetWaterElevationAt(muzzlePosition.x, muzzlePosition.z) : -10000.0f;
      const bool isAboveWater = muzzlePosition.y > waterElevation;

      if (weaponBlueprint->AboveWaterFireOnly != 0u && !isAboveWater) {
        return false;
      }
      if (weaponBlueprint->BelowWaterFireOnly != 0u && isAboveWater) {
        return false;
      }
    }

    if (unitBlueprint->Air.Winged == 0u) {
      return weapon->mCanFire != 0u;
    }

    if (weaponBlueprint->AutoInitiateAttackCommand != 0u) {
      const moho::math::Vector3f velocity = ownerUnit->GetVelocity();
      const float velocityMagnitude =
        std::sqrt((velocity.x * velocity.x) + (velocity.y * velocity.y) + (velocity.z * velocity.z));
      const float velocityLane = velocityMagnitude * 10.0f;
      const float speedGate =
        std::as_const(*ownerUnit).GetAttributes().moveSpeedMult * unitBlueprint->Air.MaxAirspeed * 0.25f;
      if (speedGate > velocityLane) {
        return false;
      }
    }

    if (weaponBlueprint->NeedToComputeBombDrop == 0u || targetData == nullptr || !targetData->HasTarget()) {
      return weapon->mCanFire != 0u;
    }

    if (!ownerUnit->IsUnitState(UNITSTATE_MakingAttackRun)) {
      return false;
    }

    moho::math::Vector3f targetPosition = targetData->GetTargetPosGun(false);
    if (unitBlueprint->Air.PredictAheadForBombDrop > 0.0f && targetData->targetIsMobile) {
      if (Entity* const targetEntity = targetData->GetEntity(); targetEntity != nullptr) {
        if (Unit* const targetUnit = targetEntity->IsUnit(); targetUnit != nullptr) {
          moho::math::Vector3f predictedTargetPosition{};
          targetUnit->PredictAheadBomb(&predictedTargetPosition, unitBlueprint->Air.PredictAheadForBombDrop);
          targetPosition = predictedTargetPosition;
        } else {
          targetPosition = moho::math::Vector3f::ZERO;
        }
      }
    }

    moho::math::Vector3f bombDropPosition{};
    ownerUnit->CalcBombDrop(&bombDropPosition, targetPosition);
    if (!moho::IsValidVector3f(bombDropPosition)) {
      return false;
    }

    const moho::math::Vector3f& unitPosition = ownerUnit->GetPosition();
    const float bombDx = bombDropPosition.x - unitPosition.x;
    const float bombDz = bombDropPosition.z - unitPosition.z;
    const float bombDropDistance = std::sqrt((bombDx * bombDx) + (bombDz * bombDz));
    const float bombDropThreshold = weaponBlueprint->BombDropThreshold;

    if (ShouldRenderBombDropZone(ownerUnit->SimulationRef)) {
      if (CDebugCanvas* const debugCanvas = ownerUnit->SimulationRef->GetDebugCanvas(); debugCanvas != nullptr) {
        const moho::math::Vector3f upAxis{0.0f, 1.0f, 0.0f};
        debugCanvas->AddWireCircle(upAxis, bombDropPosition, bombDropThreshold, kBombDropInnerCircleDepth, 6u);
        debugCanvas->AddWireCircle(upAxis, bombDropPosition, bombDropThreshold * 2.0f, kBombDropOuterCircleDepth, 6u);
      }
    }

    if (bombDropDistance >= bombDropThreshold * 2.0f) {
      return false;
    }
    if (!(bombDropDistance >= bombDropThreshold)) {
      return weapon->mCanFire != 0u;
    }

    const moho::math::Vector3f forward = moho::QuatForwardAxis(ownerUnit->GetTransform().orient_);

    // In the outer release window, the release point must have been passed
    // while the target remains ahead.
    const float releaseDot = (bombDz * forward.z) + (bombDx * forward.x);
    if (releaseDot > 0.0f) {
      return false;
    }

    const float targetDot =
      ((targetPosition.z - unitPosition.z) * forward.z) + ((targetPosition.x - unitPosition.x) * forward.x);
    if (kBombDropHeadingDotThreshold > targetDot) {
      return false;
    }

    return weapon->mCanFire != 0u;
  }

  /**
   * Computes this weapon forward vector from either owner transform or muzzle
   * bone world transform quaternion lanes.
   */
  moho::math::Vector3f UnitWeapon::GetForwardVector(
    const UnitWeapon* const weapon
  )
  {
    if (weapon == nullptr || weapon->mUnit == nullptr) {
      return moho::math::Vector3f::Zero();
    }

    moho::math::Quaternionf orientation{};
    if (weapon->mBone >= 0) {
      orientation = weapon->mUnit->GetBoneWorldTransform(weapon->mBone).orient_;
    } else {
      orientation = weapon->mUnit->GetTransform().orient_;
    }

    const float w = orientation.w;
    const float x = orientation.x;
    const float y = orientation.y;
    const float z = orientation.z;

    return moho::math::Vector3f{
      ((w * y) + (x * z)) * 2.0f,
      ((y * z) - (w * x)) * 2.0f,
      1.0f - (((x * x) + (y * y)) * 2.0f),
    };
  }

  /**
   * Returns whether `entity` is present in weapon blacklist rows.
   */
  bool UnitWeapon::IsEntityBlacklisted(
    const UnitWeapon* const weapon,
    const Entity* const entity
  )
  {
    if (weapon == nullptr || entity == nullptr) {
      return false;
    }

    for (const SBlackListInfo& entry : weapon->mBlacklist) {
      if (entry.mEntity.GetObjectPtr() == entity) {
        return true;
      }
    }

    return false;
  }

  /**
   * Returns true when this weapon does not require counted-projectile silo
   * storage, or when required silo storage is currently available.
   */
  bool UnitWeapon::CheckSilo()
  {
    if (mWeaponBlueprint == nullptr || mWeaponBlueprint->CountedProjectile == 0u) {
      return true;
    }

    if (mUnit == nullptr || mUnit->AiSiloBuild == nullptr) {
      return true;
    }

    return mUnit->AiSiloBuild->SiloGetStorageCount(static_cast<ESiloType>(mWeaponBlueprint->NukeWeapon)) != 0;
  }

  /**
   * Validates whether `weapon` can attack the current `target` payload, with
   * entity-layer/category checks and ground height-vs-water gating.
   */
  bool UnitWeapon::CanAttackTarget(
    CAiTarget* const target,
    UnitWeapon* const weapon
  )
  {
    const EAiTargetType targetType = target->targetType;
    if (targetType == EAiTargetType::AITARGET_None) {
      return false;
    }

    RUnitBlueprintWeapon* const weaponBlueprint = weapon->mWeaponBlueprint;
    if (weaponBlueprint->IgnoreIfDisabled != 0u && weapon->mEnabled == 0u) {
      return false;
    }

    if (targetType == EAiTargetType::AITARGET_Entity) {
      Entity* const targetEntity = target->GetEntity();
      return targetEntity != nullptr && CanWeaponAttackEntityTarget(targetEntity, weapon);
    }

    if (targetType != EAiTargetType::AITARGET_Ground) {
      return true;
    }

    if (weaponBlueprint->CannotAttackGround != 0u) {
      return false;
    }

    const moho::math::Vector3f targetPosition = target->GetTargetPosGun(false);
    STIMap* const mapData = (weapon->mUnit != nullptr && weapon->mUnit->SimulationRef != nullptr)
      ? weapon->mUnit->SimulationRef->mMapData
      : nullptr;
    if (mapData == nullptr || mapData->mHeightField == nullptr) {
      return false;
    }
    const float terrainElevation = GetHeightFieldElevation(mapData->mHeightField, targetPosition.x, targetPosition.z);
    const float waterElevation =
      mapData->GetWaterElevationAt(targetPosition.x, targetPosition.z); // Added in our engine implementation

    if (terrainElevation > waterElevation) {
      return (weapon->mFireTargetLayerCaps & LAYER_Land) != 0;
    }
    if (waterElevation > terrainElevation) {
      return (weapon->mFireTargetLayerCaps & LAYER_Water) != 0;
    }

    return false;
  }

  /**
   * Evaluates one gun target-position lane and returns one range/heading
   * solution status.
   */
  ESolutionStatus UnitWeapon::TargetSolutionStatusGun(
    const moho::math::Vector3f* const targetPosition,
    float* const inOutDistanceSq
  )
  {
    return EvaluateTargetSolutionStatusGun(this, *targetPosition, inOutDistanceSq);
  }

  /**
   * Evaluates melee target reachability using collision-shell probes for large
   * mobile targets and footprint-edge touch checks for unit targets.
   */
  ESolutionStatus UnitWeapon::TargetIsTooCloseMelee(
    Entity* const targetEntity
  )
  {
    if (targetEntity->IsMobile()) {
      const SFootprint& targetFootprint = targetEntity->GetFootprint();
      std::uint8_t targetSize = targetFootprint.mSizeZ;
      if (targetFootprint.mSizeX > targetSize) {
        targetSize = targetFootprint.mSizeX;
      }

      if (targetSize > 1u) {
        CollisionResult collisionResult{};

        const SFootprint& ownerFootprint = mUnit->GetFootprint();
        const moho::math::Vector3f& ownerPosition = mUnit->GetPosition();
        const float ownerHalfSizeX = static_cast<float>(ownerFootprint.mSizeX) * 0.5f;
        const float ownerHalfSizeZ = static_cast<float>(ownerFootprint.mSizeZ) * 0.5f;
        // `fld; fistp` (round to nearest), then the low 16 bits (`movsx word`).
        const std::int16_t ownerGridMinX = static_cast<std::int16_t>(fa::RoundToInt(ownerPosition.x - ownerHalfSizeX));
        const std::int16_t ownerGridMinZ = static_cast<std::int16_t>(fa::RoundToInt(ownerPosition.z - ownerHalfSizeZ));

        const moho::math::Vector3f probeCenter{
          static_cast<float>(ownerGridMinX) + ownerHalfSizeX,
          0.0f,
          static_cast<float>(ownerGridMinZ) + ownerHalfSizeZ,
        };

        constexpr float kMeleeProbeHalfHeight = 1000.0f;
        const moho::math::Box3f outerProbe = BuildAxisAlignedCollisionProbe(
          probeCenter, moho::math::Vector3f{ownerHalfSizeX + 1.0f, kMeleeProbeHalfHeight, ownerHalfSizeZ + 1.0f}
        );
        const moho::math::Box3f innerProbe = BuildAxisAlignedCollisionProbe(
          probeCenter, moho::math::Vector3f{ownerHalfSizeX, kMeleeProbeHalfHeight, ownerHalfSizeZ}
        );

        CColPrimitiveBase* const targetCollisionShape = targetEntity->CollisionExtents;
        if (targetCollisionShape != nullptr && targetCollisionShape->CollideBox(&outerProbe, &collisionResult)) {
          collisionResult.sourceEntity = targetEntity;
          if (!targetCollisionShape->CollideBox(&innerProbe, &collisionResult)) {
            return ESolutionStatus::TRS_Available;
          }
        }

        return ESolutionStatus::TRS_OutsideMaxRange;
      }
    }

    if (Unit* const targetUnit = targetEntity->IsUnit(); targetUnit != nullptr) {
      const moho::math::Vector3f& targetPosition = targetEntity->GetCurrentPosition();
      const SCoordsVec2 targetFootprintCenter{targetPosition.x, targetPosition.z};
      const RUnitBlueprint* const targetBlueprint = targetUnit->GetBlueprint();
      const scfa::Rect2i targetFootprintRect = targetBlueprint->GetFootprintRect(targetFootprintCenter);

      const moho::math::Vector3f& ownerPosition = mUnit->GetPosition();
      const SCoordsVec2 ownerFootprintCenter{ownerPosition.x, ownerPosition.z};
      const RUnitBlueprint* const ownerBlueprint = mUnit->GetBlueprint();
      const scfa::Rect2i ownerFootprintRect = ownerBlueprint->GetFootprintRect(ownerFootprintCenter);

      if (targetFootprintRect.Touches(ownerFootprintRect)) {
        return ESolutionStatus::TRS_Available;
      }
    }

    return ESolutionStatus::TRS_OutsideMaxRange;
  }

  /**
   * Returns one melee/gun target-solution status for a direct target entity
   * lane.
   */
  ESolutionStatus UnitWeapon::GetSolutionStatus(
    Entity* const targetEntity
  )
  {
    if (targetEntity == nullptr) {
      return ESolutionStatus::TRS_OutsideMaxRange;
    }

    if (mUnit->mIsMelee) {
      return TargetIsTooCloseMelee(targetEntity);
    }

    const moho::math::Vector3f& targetPosition = targetEntity->GetCurrentPosition();
    return TargetSolutionStatusGun(&targetPosition, nullptr);
  }

  /**
   * Returns one melee/gun solution status for the current `CAiTarget` payload.
   */
  ESolutionStatus UnitWeapon::TargetIsTooClose(
    CAiTarget* const targetData
  )
  {
    if (mUnit->mIsMelee) {
      if (Entity* const targetEntity = targetData->GetEntity(); targetEntity != nullptr) {
        return TargetIsTooCloseMelee(targetEntity);
      }
    }

    const moho::math::Vector3f targetPosition = targetData->GetTargetPosGun(true);
    return TargetSolutionStatusGun(&targetPosition, nullptr);
  }

  /**
   * Unlinks the resolved-impact and bound-target weak-entity links from their
   * owner chains before teardown.
   */
  CollisionBeamHelper::~CollisionBeamHelper()
  {
    mEntity.UnlinkFromOwnerChain();
    mTarget.targetEntity.UnlinkFromOwnerChain();
  }

  /**
   * Zero-initializes the impact lane, the bound source target, and the resolved weak-entity link.
   * `CreateCollisionBeamHelper` overwrites every other field before the helper is used.
   */
  CollisionBeamHelper::CollisionBeamHelper()
    : mImpactType(IMPACT_Invalid)
    , mTarget{}
    , mEntity{}
    , mPos{}
    , mBeamLength(0.0f)
    , mLine{}
    , mLineScale(0.0f)
  {}

  /**
   * Ages the per-weapon target blacklist: decrements each row's remaining-tick counter and erases rows whose entity is
   * gone, has moved off its recorded spot, or whose counter has reached zero.
   */
  void UnitWeapon::AgeBlacklist()
  {
    for (auto it = mBlacklist.begin(); it != mBlacklist.end();) {
      SBlackListInfo& row = *it;
      --row.mValue;

      const Entity* const blacklistedEntity = row.mEntity.GetObjectPtr();
      const bool entityGone = (blacklistedEntity == nullptr);

      bool entityMoved = false;
      if (!entityGone) {
        // The original tests whether the blacklisted entity moved this tick by
        // comparing its current world position against its previous-tick world
        // position. `moho::math::Vector3f::Compare` returns true when the vectors DIFFER.
        entityMoved = blacklistedEntity->mVarDat.mCurTransform.pos_ != blacklistedEntity->mVarDat.mLastTransform.pos_;
      }

      if (entityGone || entityMoved || row.mValue <= 0) {
        it = mBlacklist.erase(it);
      } else {
        ++it;
      }
    }
  }

  namespace
  {
    /**
     * Resolves one army-stat float lane by path, marks it float-typed, and
     * atomically replaces its stored value with `value`.
     */
    void SetArmyFloatStat(
      CArmyStats& armyStats,
      const char* const statPath,
      const float value
    )
    {
      CArmyStatItem* const item = ResolveArmyStatItemCachedCreate(&armyStats, statPath);
      item->SynchronizeAsFloat();

      (void)platform::AtomicExchange(&item->mPrimaryValueBits, std::bit_cast<std::int32_t>(value));
    }

    /**
     * Returns whether two AI targets currently resolve to the same target: same target type, same raw target entity,
     * and (for ground targets only) the same ground position.
     */
    [[nodiscard]] bool AiTargetsAreSame(
      const CAiTarget& current,
      const CAiTarget& candidate
    ) noexcept
    {
      if (current.targetType != candidate.targetType) {
        return false;
      }
      if (current.targetEntity.GetObjectPtr() != candidate.targetEntity.GetObjectPtr()) {
        return false;
      }
      if (candidate.targetType == EAiTargetType::AITARGET_Ground) {
        // `moho::math::Vector3f::Compare` returns true when the vectors DIFFER, so the
        // targets are "same" only when the ground positions do NOT differ.
        return candidate.position == current.position;
      }
      return true;
    }

    /**
     * When `weapon` is the unit's controlling weapon for its current target, rebinds the owning unit's target-blip
     * lane: binds it directly to a recon blip target, resolves a unit target to its recon blip, or clears it otherwise.
     */
    void MaintainTargetBlip(
      UnitWeapon& weapon
    )
    {
      Unit* const unit = weapon.mUnit;
      if (unit == nullptr) {
        return;
      }

      CAiAttackerImpl* const attacker = unit->AiAttacker;
      if (attacker == nullptr) {
        return;
      }

      // Only the weapon that "owns" this target drives the unit's target blip.
      UnitWeapon* const targetWeapon = attacker->GetTargetWeapon(&weapon.mTarget);
      const bool weaponControlsTarget =
        (targetWeapon != nullptr) ? (&weapon == targetWeapon) : (&weapon == attacker->GetPrimaryWeapon());
      if (!weaponControlsTarget) {
        return;
      }

      Entity* const targetEntity = weapon.mTarget.targetEntity.GetObjectPtr();
      if (targetEntity != nullptr) {
        if (targetEntity->IsReconBlip() != nullptr) {
          // Target is already a recon blip: bind the blip lane straight to it.
          unit->TargetBlipEntityRef.ResetFromObject(targetEntity);
          unit->NeedSyncGameData = true;
          return;
        }

        if (Unit* const targetUnit = targetEntity->IsUnit(); targetUnit != nullptr) {
          // Real unit target: resolve the owning army's recon blip for it.
          CAiReconDBImpl* const reconDb = (unit->ArmyRef != nullptr) ? unit->ArmyRef->GetReconDB() : nullptr;
          ReconBlip* const reconBlip = (reconDb != nullptr) ? reconDb->ReconGetBlip(targetUnit) : nullptr;
          unit->SetTargetBlipEntity(reconBlip);
          return;
        }
      }

      // No bindable target: clear the blip lane.
      unit->TargetBlipEntityRef.UnlinkFromOwnerChain();
      unit->NeedSyncGameData = true;
    }

    /**
     * Records this weapon's realtime fire statistics for the owning unit: increments shots-fired, stores the configured
     * max fire range, accumulates the actual target range into the total/average lanes.
     */
    void AccountFireRangeStats(
      Unit& unit,
      UnitWeapon& weapon
    )
    {
      CArmyStats* const armyStats = (unit.ArmyRef != nullptr) ? unit.ArmyRef->GetArmyStats() : nullptr;
      if (armyStats == nullptr) {
        return;
      }

      const fa::string statPrefix = fa::string("RealTimeStats_") + unit.GetUniqueName();

      // _Shots_Fired: integer counter, atomically incremented by one.
      const fa::string shotsFiredPath = statPrefix + "_Shots_Fired";
      {
        CArmyStatItem* const shotsFired = armyStats->GetItem(shotsFiredPath.c_str());
        shotsFired->Synchronize();
        (void)shotsFired->AddPrimaryBits(1);
      }

      // Number of shots fired so far, used to average the fire-range lanes.
      const int shotCount = armyStats->TraverseTables(shotsFiredPath.c_str(), true)->GetInt(false);

      // _Shots_MaxFireRange: store the weapon's configured max radius.
      {
        const fa::string statPath = statPrefix + "_Shots_MaxFireRange";
        const float maxFireRange = weapon.mWeaponBlueprint->MaxRadius;
        SetArmyFloatStat(*armyStats, statPath.c_str(), maxFireRange);
      }

      // Actual range to the current target point.
      const moho::math::Vector3f& unitPosition = unit.GetPosition();
      const moho::math::Vector3f targetPosition = weapon.mTarget.GetTargetPosGun(false);
      const float dx = targetPosition.x - unitPosition.x;
      const float dy = targetPosition.y - unitPosition.y;
      const float dz = targetPosition.z - unitPosition.z;
      const float targetRange = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));

      // _Shots_TotalFireRange: accumulate the actual range, then average it.
      {
        const fa::string totalPath = statPrefix + "_Shots_TotalFireRange";

        CArmyStatItem* const totalRange = ResolveArmyStatItemCachedCreate(armyStats, totalPath.c_str());
        totalRange->SynchronizeAsFloat();
        float rangeDelta = targetRange;
        (void)totalRange->AddFloat(&rangeDelta);

        const float accumulatedTotal = armyStats->TraverseTablesCreate(totalPath.c_str())->GetFloat(false);

        // _Shots_AvgFireRange: accumulated total divided by the shots-fired count.
        const fa::string avgPath = statPrefix + "_Shots_AvgFireRange";
        const float averageRange = accumulatedTotal / static_cast<float>(shotCount);
        SetArmyFloatStat(*armyStats, avgPath.c_str(), averageRange);
      }
    }
  } // namespace

  /**
   * Replaces this weapon's active AI target. No-ops when the new target equals the current one. Otherwise: ages the
   * blacklist (or runs the `OnLostTarget` script when losing a target).
   */
  void UnitWeapon::SetTarget(
    CAiTarget* const target
  )
  {
    if (AiTargetsAreSame(mTarget, *target)) {
      return;
    }

    const bool hadTarget = (mTarget.targetType != EAiTargetType::AITARGET_None);
    const bool wantsTarget = (target->targetType != EAiTargetType::AITARGET_None);

    if (hadTarget) {
      if (wantsTarget) {
        AgeBlacklist();
      } else {
        RunScript("OnLostTarget");
      }
    } else if (wantsTarget) {
      AgeBlacklist();
    }

    if (Entity* const previousTargetEntity = mTarget.GetEntity(); previousTargetEntity != nullptr) {
      if (previousTargetEntity->mVarDat.mIsDead == 0u && previousTargetEntity->DestroyQueuedFlag == 0u) {
        if (mUnit != nullptr) {
          previousTargetEntity->RemoveShooter(static_cast<Entity*>(mUnit));
        }
      }
    }

    mTarget = *target;
#if SCFA_ARCH_64BIT
    POSE_WakeActor(
      mUnit != nullptr ? mUnit->AniActor : nullptr
    ); // Added in our engine implementation (sim_PoseSleep): aim input
#endif
    if (mUnit != nullptr) {
      UNIT_NoteOwnInput(*mUnit); // its body may turn to the target
    }

    MaintainTargetBlip(*this);

    PickNewTargetAimSpot();

    // Add this unit to the new target entity's shooter set.
    if (Entity* const newTargetEntity = mTarget.GetEntity(); newTargetEntity != nullptr) {
      if (newTargetEntity->mVarDat.mIsDead == 0u && newTargetEntity->DestroyQueuedFlag == 0u) {
        Entity* const ownerEntity = (mUnit != nullptr) ? static_cast<Entity*>(mUnit) : nullptr;
        newTargetEntity->AddShooter(ownerEntity);
      }
    }

    if (!hadTarget && wantsTarget) {
      RunScript("OnGotTarget");
    }

    // Restage the fire task so it re-evaluates against the new target next tick.
    mFireWeaponTask->RunNextStep();

    mRetargetProbeCount = 0;
    mAimReachable = 1u;
    mShotsAtTarget = 0;
  }

  /**
   * Performs one weapon fire when the owning unit is not stunned. When the unit has realtime-stats accounting enabled,
   * records shots-fired, max/total/average fire-range statistics.
   */
  void UnitWeapon::Fire()
  {
    Unit* const unit = mUnit;
    if (unit->VarDat().mStunTicks != 0) {
      return;
    }

    if (unit != nullptr && unit->IsRealtimeStatsEnabled()) {
      AccountFireRangeStats(*unit, *this);
    }

    RunScript("OnFire");
    ++mShotsAtTarget;
  }

  /**
   * Scans collision candidates, applies script and ally filters, and returns
   * the nearest surviving collision lane.
   */
  EntityLineCollision* UnitWeapon::GetClosestCollision(
    scfa::fastvector_n<EntityLineCollision, 10>* const collisions,
    UnitWeapon* const weapon,
    Unit* const ownerUnit,
    const bool ignoreAlly
  )
  {
    if (collisions == nullptr) {
      return nullptr;
    }

    if (collisions->begin() == nullptr || collisions->begin() == collisions->end()) {
      return nullptr;
    }

    std::int32_t closestIndex = -1;
    float closestDistance = scfa::pInf;

    // The loop re-reads BOTH `start` and `end` from the container on every
    // iteration and refreshes the base on every path through the body, rather
    // than reading through a hoisted pointer.
    //
    // That is not incidental. The body runs the `OnCollisionCheck` script, and
    // this container is a `fastvector_n<EntityLineCollision, 10>` - a script that
    // pushes an eleventh entry spills the run out of the inline window onto the
    // heap, and any pointer captured before that call is left aiming at storage
    // the container no longer uses. Caching begin/end/count across the call
    // leaves the loop walking a stale buffer and returning a pointer into it.
    for (std::size_t index = 0; index < static_cast<std::size_t>(collisions->end() - collisions->begin()); ++index) {
      Entity* const candidateEntity = collisions->begin()[index].entity;
      if (candidateEntity != nullptr && !candidateEntity->RunScriptOnCollisionCheckWeapon(weapon)) {
        continue;
      }

      if (ignoreAlly && ownerUnit != nullptr) {
        // The entity is re-read after the script, not the value loaded ahead of
        // it.
        Entity* const allyCheckEntity = collisions->begin()[index].entity;
        Unit* const candidateUnit = (allyCheckEntity != nullptr) ? allyCheckEntity->IsUnit() : nullptr;
        if (
          candidateUnit != nullptr && candidateUnit->mVarDat.mLayerMask == LAYER_Air && ownerUnit->ArmyRef != nullptr
        ) {
          const std::uint32_t candidateArmyIndex = (candidateUnit->ArmyRef != nullptr)
            ? static_cast<std::uint32_t>(candidateUnit->ArmyRef->mConstDat.mArmyIndex)
            : std::numeric_limits<std::uint32_t>::max();
          if (!ownerUnit->ArmyRef->IsEnemy(candidateArmyIndex)) {
            continue;
          }
        }
      }

      EntityLineCollision& candidate = collisions->begin()[index];
      if (closestDistance > candidate.distanceFromLineStart) {
        if (candidate.entity == nullptr || candidate.entity->IsUnit() != ownerUnit) {
          closestIndex = static_cast<std::int32_t>(index);
          closestDistance = collisions->begin()[index].distanceFromLineStart;
        }
      }
    }

    if (closestIndex < 0) {
      return nullptr;
    }

    return collisions->begin() + closestIndex;
  }

  /**
   * Logs and checksums current target lanes, then picks one target-point
   * according to weapon above/below-water targeting rules.
   */
  void UnitWeapon::PickNewTargetAimSpot()
  {
    const Entity* const targetEntity = mTarget.targetEntity.GetObjectPtr();

    if (mSim->IsSyncLogOn()) {
      const char* targetEntityText = "NULL";
      fa::string targetEntityIdText{};
      if (targetEntity != nullptr) {
        targetEntityIdText = scfa::STR_Printf("0x%08x", static_cast<std::uint32_t>(targetEntity->id_));
        targetEntityText = targetEntityIdText.c_str();
      }

      mSim->Logf(
        "UnitWeapon::PickNewTargetAimSpot() for 0x%08x, mTarget.mEntity=%s\n",
        static_cast<std::uint32_t>(mUnit->id_),
        targetEntityText
      );
    }

    const std::int32_t ownerUnitId = mUnit->id_;
    mSim->mContext.Update(&ownerUnitId, 4u);

    const std::int32_t targetEntityId = (targetEntity != nullptr) ? targetEntity->id_ : -1;
    mSim->mContext.Update(&targetEntityId, 4u);

    if (mTarget.targetType == EAiTargetType::AITARGET_None) {
      return;
    }

    if (mWeaponBlueprint->AboveWaterTargetsOnly != 0u) {
      if (Entity* const entity = mTarget.targetEntity.GetObjectPtr(); entity != nullptr) {
        if (Unit* const targetUnit = entity->IsUnit(); targetUnit != nullptr) {
          targetUnit->PickTargetPointAboveWater(mTarget.targetPoint);
        } else if (ReconBlip* const targetBlip = entity->IsReconBlip(); targetBlip != nullptr) {
          targetBlip->PickTargetPointAboveWater(mTarget.targetPoint);
        }
      }
      return;
    }

    if (mWeaponBlueprint->BelowWaterTargetsOnly != 0u) {
      if (Entity* const entity = mTarget.targetEntity.GetObjectPtr(); entity != nullptr) {
        if (Unit* const targetUnit = entity->IsUnit(); targetUnit != nullptr) {
          targetUnit->PickTargetPointBelowWater(mTarget.targetPoint);
        } else if (ReconBlip* const targetBlip = entity->IsReconBlip(); targetBlip != nullptr) {
          targetBlip->PickTargetPointBelowWater(mTarget.targetPoint);
        }
      }
      return;
    }

    mTarget.PickTargetPoint();
  }

  /**
   * Spawns one projectile from the requested muzzle bone and applies launch
   * orientation/randomness, damage payload, velocity, and lifetime lanes.
   */
  Projectile* UnitWeapon::CreateProjectile(
    const std::int32_t muzzleBoneIndex
  )
  {
    if (mProjectileBlueprint == nullptr) {
      const char* const weaponName =
        (mWeaponBlueprint != nullptr) ? mWeaponBlueprint->DisplayName.c_str() : "UnknownWeapon";
      const RUnitBlueprint* const unitBlueprint = (mUnit != nullptr) ? mUnit->GetBlueprint() : nullptr;
      const char* const unitName = (unitBlueprint != nullptr) ? unitBlueprint->mBlueprintId.c_str() : "UnknownUnit";
      scfa::Logf("%s:%s:CreateProjectile: no projectile blueprint, doing an instahit only.", unitName, weaponName);
      // Width 0.1, lifetime 1, no texture, glow 1 / blue 0.25.
      DoInstaHit(moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.25f}, muzzleBoneIndex, 0.1f, 1.0f, {});
      return nullptr;
    }

    if (mUnit == nullptr) {
      return nullptr;
    }

    VTransform launchTransform = mUnit->GetBoneWorldTransform(muzzleBoneIndex);
    if (mProjectileBlueprint->Physics.StraightDownOrdinance != 0u) {
      launchTransform.orient_ = COORDS_Orient(moho::math::Vector3f{0.0f, -1.0f, 0.0f});
    } else if (mWeaponBlueprint != nullptr && mWeaponBlueprint->UseFiringSolutionInsteadOfAimBone != 0u) {
      const moho::math::Vector3f& invalidAimingVector = GetRecoveredInvalidAimingVector();
      if (mAimingAt != invalidAimingVector) {
        // NormalizeVectorInto (zero at length <= 0), then COORDS_Orient
        // unconditionally.
        moho::math::Vector3f aimDirection{};
        (void)NormalizeVectorInto(&aimDirection, mAimingAt);
        launchTransform.orient_ = COORDS_Orient(aimDirection);
      }
    }

    if (mFiringRandomness > 0.0f && mSim != nullptr && mSim->mRngState != nullptr) {
      constexpr float kDegreesToRadians = 0.017453292f;
      const float pitchJitter = mSim->mRngState->FRandGaussian() * mFiringRandomness * kDegreesToRadians;
      const float headingJitter = mSim->mRngState->FRandGaussian() * mFiringRandomness * kDegreesToRadians;
      const moho::math::Quaternionf jitterOrientation = COORDS_Orient(headingJitter, pitchJitter);
      // `J0*L0 - J1*L1 - J2*L2 - J3*L3` (positive in lane 0), whose cross-term
      // signs are `L * J` - the launch orientation on the LEFT and the jitter
      // on the right, the same order every other composition site in this
      // binary uses.
      launchTransform.orient_ = MultiplyQuat(launchTransform.orient_, jitterOrientation);
    }

    const float damageRadius = (mAttributes.mDamageRadius < 0.0f && mAttributes.mBlueprint != nullptr)
      ? mAttributes.mBlueprint->DamageRadius
      : mAttributes.mDamageRadius;
    const float damage = (mAttributes.mDamage < 0.0f && mAttributes.mBlueprint != nullptr)
      ? mAttributes.mBlueprint->Damage
      : mAttributes.mDamage;
    const fa::string damageType = mAttributes.GetName();
    const bool ignoreAlly = (mWeaponBlueprint != nullptr) ? (mWeaponBlueprint->IgnoresAlly != 0u) : false;

    Projectile* const projectile = PROJ_Create(
      mSim,
      mProjectileBlueprint,
      mUnit->ArmyRef,
      static_cast<Entity*>(mUnit),
      launchTransform,
      damage,
      damageRadius,
      damageType,
      mTarget,
      ignoreAlly
    );
    if (projectile == nullptr) {
      return nullptr;
    }

    if (mWeaponBlueprint != nullptr && mWeaponBlueprint->MuzzleVelocity != 0.0f) {
      const moho::math::Vector3f targetPosition = mTarget.GetTargetPosGun(false);
      const float deltaX = launchTransform.pos_.x - targetPosition.x;
      const float deltaY = launchTransform.pos_.y - targetPosition.y;
      const float deltaZ = launchTransform.pos_.z - targetPosition.z;
      const float targetDistance = std::sqrt(((deltaZ * deltaZ) + (deltaY * deltaY)) + (deltaX * deltaX));

      const float muzzleVelocity = mWeaponBlueprint->GetMuzzleVelocity(targetDistance, mSim->mRngState);
      moho::math::Vector3f& projectileVelocity = projectile->mVelocity;
      (void)moho::math::Vector3f::Normalize(&projectileVelocity);
      projectileVelocity.x *= muzzleVelocity;
      projectileVelocity.y *= muzzleVelocity;
      projectileVelocity.z *= muzzleVelocity;
    }

    if (mWeaponBlueprint != nullptr && mWeaponBlueprint->ProjectileLifetime > 0.0f) {
      projectile->SetLifetime(mWeaponBlueprint->ProjectileLifetime);
    }

    if (mWeaponBlueprint != nullptr && mWeaponBlueprint->ProjectileLifetimeUsesMultiplier > 0.0f) {
      const float scaledLifetimeSeconds = (mWeaponBlueprint->MaxRadius / mWeaponBlueprint->MuzzleVelocity) *
        mWeaponBlueprint->ProjectileLifetimeUsesMultiplier;
      projectile->SetLifetime(scaledLifetimeSeconds);
    }

    if (
      mWeaponBlueprint != nullptr && mWeaponBlueprint->ReTargetOnMiss != 0u && mAttacker != nullptr &&
      mTarget.targetEntity.GetObjectPtr() != nullptr
    ) {
      mAttacker->TransmitProjectileImpactEvent(this, projectile);
    }

    return projectile;
  }

  /**
   * Places a beam center line from the requested muzzle bone along its forward axis, scaled to the weapon's maximum
   * beam length, then resolves the nearest entity collision and terrain/water surface intersection along it.
   */
  void UnitWeapon::CreateCollisionBeamHelper(
    CollisionBeamHelper* const outHelper,
    const std::int32_t bone
  )
  {
    // Resolve the beam reach: weapon blueprint override, else the (clamped)
    // attribute max radius, else the blueprint max radius.
    float beamReach = mWeaponBlueprint->MaximumBeamLength;
    if (!(beamReach > 0.0f)) {
      beamReach = mAttributes.mMaxRadius;
      if (beamReach < 0.0f) {
        beamReach = mAttributes.mBlueprint->MaxRadius;
      }
    }
    const float maxBeamLength = beamReach;

    // Copy the current weapon target and reset the resolved-impact lanes.
    outHelper->mTarget = mTarget;
    outHelper->mPos = GetRecoveredInvalidAimingVector();
    outHelper->mBeamLength = maxBeamLength;
    outHelper->mImpactType = IMPACT_Invalid;

    // Forward (Z) axis of the firing bone.
    const VTransform boneTransform = mUnit->GetBoneWorldTransform(bone);
    const moho::math::Quaternionf& q = boneTransform.orient_;
    moho::math::Vector3f forward{
      ((q.z * q.x) + (q.y * q.w)) * 2.0f,
      ((q.z * q.y) - (q.x * q.w)) * 2.0f,
      1.0f - (((q.x * q.x) + (q.y * q.y)) * 2.0f),
    };

    const moho::math::Vector3f beamStart = boneTransform.pos_;

    // Far endpoint at full reach, used to size the swept segment.
    const moho::math::Vector3f reachEnd{
      (forward.x * maxBeamLength) + boneTransform.pos_.x,
      (forward.y * maxBeamLength) + boneTransform.pos_.y,
      (forward.z * maxBeamLength) + boneTransform.pos_.z,
    };

    // Planar (XZ) length of the swept segment, used to clamp very-short beams.
    const float planarDx = boneTransform.pos_.x - reachEnd.x;
    const float planarDz = boneTransform.pos_.z - reachEnd.z;
    const float planarLength = std::sqrt((planarDx * planarDx) + (planarDz * planarDz));

    float reachScale;
    // `fcomip; jbe` picks the unit scale for an unordered compare too.
    if (!(planarLength > 0.001f)) {
      reachScale = 1.0f;
    } else {
      reachScale = maxBeamLength / planarLength;
      if ((maxBeamLength / planarLength) > 5.0f) {
        reachScale = 5.0f;
      }
    }
    const float sweepLength = reachScale * maxBeamLength;

    // Swept segment end point and beam center-line midpoint.
    const moho::math::Vector3f sweepEnd{
      (forward.x * sweepLength) + boneTransform.pos_.x,
      boneTransform.pos_.y + (forward.y * sweepLength),
      boneTransform.pos_.z + (forward.z * sweepLength),
    };

    outHelper->mLine.Origin = moho::math::Vector3f{
      ((forward.x * sweepLength) * 0.5f) + boneTransform.pos_.x,
      boneTransform.pos_.y + ((forward.y * sweepLength) * 0.5f),
      boneTransform.pos_.z + ((forward.z * sweepLength) * 0.5f),
    };
    outHelper->mLine.Direction = forward;
    outHelper->mLineScale = sweepLength * 0.5f;

    // Gather entity collisions along the segment and pick the nearest valid hit.
    scfa::fastvector_n<EntityLineCollision, 10> collisions;
    mSim->mOGrid->GetEntityCollisionsInLine(collisions, beamStart, sweepEnd);

    if (collisions.begin() != collisions.end()) {
      const bool ignoreAlly = (mWeaponBlueprint->IgnoresAlly != 0u);
      if (
        EntityLineCollision* const closest = GetClosestCollision(&collisions, this, mUnit, ignoreAlly);
        closest != nullptr
      ) {
        Entity* const hitEntity = closest->entity;
        outHelper->mPos = closest->position;
        outHelper->mEntity.Set(hitEntity);

        // Distance from the beam start to the contact point (using a per-entity
        // reference position depending on what the beam hit).
        Entity* const boundEntity = outHelper->mEntity.GetObjectPtr();
        moho::math::Vector3f referencePoint{};
        if (boundEntity != nullptr && (static_cast<std::uint32_t>(boundEntity->id_) & 0xF0000000u) == 0x40000000u) {
          referencePoint = closest->position;
        } else if (boundEntity != nullptr && boundEntity->IsUnit() == nullptr) {
          referencePoint = boundEntity->mVarDat.mCurTransform.pos_;
        } else if (boundEntity != nullptr) {
          referencePoint = boundEntity->GetBoneWorldTransform(-1).pos_;
        }

        const float dx = beamStart.x - referencePoint.x;
        const float dy = beamStart.y - referencePoint.y;
        const float dz = beamStart.z - referencePoint.z;
        outHelper->mBeamLength = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
      }
    }

    // Resolve the terrain/water surface intersection along the centered segment.
    GeomLine3 surfaceLine{};
    surfaceLine.pos = moho::math::Vector3f{
      outHelper->mLine.Origin.x - (outHelper->mLine.Direction.x * outHelper->mLineScale),
      outHelper->mLine.Origin.y - (outHelper->mLine.Direction.y * outHelper->mLineScale),
      outHelper->mLine.Origin.z - (outHelper->mLine.Direction.z * outHelper->mLineScale),
    };
    surfaceLine.dir = outHelper->mLine.Direction;
    surfaceLine.closest = 0.0f;
    surfaceLine.farthest = outHelper->mLineScale * 2.0f;

    CColHitResult surfaceHit{};
    surfaceHit.distance = platform::kPositiveNaN;
    surfaceHit.v1 = platform::kPositiveNaN;
    surfaceHit.hitKind = 0;
    const moho::math::Vector3f surfacePoint = mSim->mMapData->SurfaceIntersection(surfaceLine, &surfaceHit);

    if (IsValidVector3f(surfacePoint) && outHelper->mBeamLength > surfaceHit.distance) {
      // Surface hit is closer than any entity hit: unbind the entity and adopt
      // the surface contact point + impact type.
      outHelper->mBeamLength = surfaceHit.distance;
      outHelper->mEntity.UnlinkFromOwnerChain();
      outHelper->mPos = surfacePoint;

      if (surfaceHit.hitKind == 3) {
        outHelper->mImpactType = IMPACT_Water;
        return;
      }
      if (surfaceHit.hitKind == 1) {
        outHelper->mImpactType = IMPACT_Terrain;
        return;
      }
    }

    // No closer surface: classify the resolved impact point if still unset.
    if (outHelper->mImpactType == IMPACT_Invalid) {
      if (IsValidVector3f(outHelper->mPos)) {
        Entity* const boundEntity = outHelper->mEntity.GetObjectPtr();
        outHelper->mImpactType = ENT_GetImpactType(mSim, boundEntity, outHelper->mPos);
      } else {
        outHelper->mPos = sweepEnd;
        outHelper->mImpactType = IMPACT_Air;
      }
    }
  }

  /**
   * Lazily resolves and caches reflected RTTI for `UnitWeapon`.
   */
  scfa::RType* UnitWeapon::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(UnitWeapon));
    }

    return sType;
  }

  namespace
  {
    /**
     * Constructs the static `RPointerType<UnitWeapon>` descriptor on first use and pre-registers it under the
     * `UnitWeapon*` type-info key so subsequent `LookupRType` queries from the lazy `GetPointerType` lane resolve to.
     */
    void PreregisterUnitWeaponPointerType()
    {
      static scfa::RPointerType<moho::UnitWeapon> sDescriptor;
      scfa::PreRegisterRType(typeid(moho::UnitWeapon*), &sDescriptor);
    }
  } // namespace

  /**
   * On first call, constructs and pre-registers the static `RPointerType<UnitWeapon>` descriptor. After that, lazily
   * caches the `LookupRType(typeid(UnitWeapon*))` result in `sPointerType` and returns it.
   */
  scfa::RType* UnitWeapon::GetPointerType()
  {
    static const bool sOnceInit = []() {
      PreregisterUnitWeaponPointerType();
      return true;
    }();
    (void)sOnceInit;

    scfa::RType* cached = sPointerType;
    if (!cached) {
      cached = scfa::LookupRType(typeid(UnitWeapon*));
      sPointerType = cached;
    }

    return cached;
  }

  UnitWeapon* UnitWeapon::SetFiringRandomness(
    const float value
  )
  {
    mFiringRandomness = value;
    return this;
  }

  UnitWeapon* UnitWeapon::SetFireTargetLayerCaps(
    const ELayer layerMask
  )
  {
    mFireTargetLayerCaps = layerMask;
    if (mUnit != nullptr) {
      mUnit->NeedSyncGameData = true;
    }
    return this;
  }

  void UnitWeapon::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};

    archive->Read(CScriptEvent::StaticGetClass(), static_cast<CScriptEvent*>(this), ownerRef);
    mSim = ReadTrackedPointer<Sim>(*archive, ownerRef);
    mWeaponBlueprint = ReadTrackedPointer<RUnitBlueprintWeapon>(*archive, ownerRef);
    mProjectileBlueprint = ReadTrackedPointer<RProjectileBlueprint>(*archive, ownerRef);
    mAttacker = ReadTrackedPointer<IAiAttacker>(*archive, ownerRef);
    archive->Read(scfa::RTypeOf<CWeaponAttributes>(), &mAttributes, ownerRef);
    mUnit = ReadTrackedPointer<Unit>(*archive, ownerRef);
    archive->ReadInt(&mWeaponIndex);
    archive->ReadInt(&mBone);

    bool enabled = (mEnabled != 0u);
    archive->ReadBool(&enabled);
    mEnabled = enabled ? 1u : 0u;

    archive->ReadString(&mLabel);
    archive->Read(scfa::RTypeOf<CAiTarget>(), &mTarget, ownerRef);

    CFireWeaponTask* loadedTask = nullptr;
    archive->ReadPointerOwned(&loadedTask, &ownerRef);
    CFireWeaponTask* const oldTask = mFireWeaponTask;
    mFireWeaponTask = loadedTask;
    if (oldTask) {
      delete oldTask;
    }

    bool canFire = (mCanFire != 0u);
    archive->ReadBool(&canFire);
    mCanFire = canFire ? 1u : 0u;

    archive->Read(scfa::RTypeOf<EntityCategorySet>(), &mCat1, ownerRef);
    archive->Read(scfa::RTypeOf<EntityCategorySet>(), &mCat2, ownerRef);
    archive->Read(scfa::RTypeOf<ELayer>(), &mFireTargetLayerCaps, ownerRef);
    archive->ReadFloat(&mFiringRandomness);
    archive->Read(scfa::RTypeOf<fa::vector<EntityCategorySet>>(), &mTargetPriorities, ownerRef);
    archive->Read(scfa::RTypeOf<fa::vector<SBlackListInfo>>(), &mBlacklist, ownerRef);
    archive->ReadInt(&mRetargetProbeCount);

    bool aimReachable = (mAimReachable != 0u);
    archive->ReadBool(&aimReachable);
    mAimReachable = aimReachable ? 1u : 0u;

    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mAimingAt, ownerRef);
    archive->ReadInt(&mShotsAtTarget);

    // Added in our engine implementation (keyframes): the weapon's fire lock, which a save game leaves out.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      bool weaponBusy = (mWeaponBusy != 0u);
      archive->ReadBool(&weaponBusy);
      mWeaponBusy = weaponBusy ? 1u : 0u;
    }
  }

  void UnitWeapon::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef ownerRef{};

    archive->Write(CScriptEvent::StaticGetClass(), static_cast<const CScriptEvent*>(this), ownerRef);
    WriteTrackedPointer(*archive, mSim, scfa::TrackedPointerState::Unowned, ownerRef);
    WriteTrackedPointer(*archive, mWeaponBlueprint, scfa::TrackedPointerState::Unowned, ownerRef);
    WriteTrackedPointer(*archive, mProjectileBlueprint, scfa::TrackedPointerState::Unowned, ownerRef);
    WriteTrackedPointer(*archive, mAttacker, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->Write(scfa::RTypeOf<CWeaponAttributes>(), &mAttributes, ownerRef);
    WriteTrackedPointer(*archive, mUnit, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->WriteInt(mWeaponIndex);
    archive->WriteInt(mBone);
    archive->WriteBool(mEnabled != 0u);
    archive->WriteString(const_cast<fa::string*>(&mLabel));
    archive->Write(scfa::RTypeOf<CAiTarget>(), &mTarget, ownerRef);
    WriteTrackedPointer(*archive, mFireWeaponTask, scfa::TrackedPointerState::Owned, ownerRef);
    archive->WriteBool(mCanFire != 0u);
    archive->Write(scfa::RTypeOf<EntityCategorySet>(), &mCat1, ownerRef);
    archive->Write(scfa::RTypeOf<EntityCategorySet>(), &mCat2, ownerRef);
    archive->Write(scfa::RTypeOf<ELayer>(), &mFireTargetLayerCaps, ownerRef);
    archive->WriteFloat(mFiringRandomness);
    archive->Write(scfa::RTypeOf<fa::vector<EntityCategorySet>>(), &mTargetPriorities, ownerRef);
    archive->Write(scfa::RTypeOf<fa::vector<SBlackListInfo>>(), &mBlacklist, ownerRef);
    archive->WriteInt(mRetargetProbeCount);
    archive->WriteBool(mAimReachable != 0u);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mAimingAt, ownerRef);
    archive->WriteInt(mShotsAtTarget);
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->WriteBool(mWeaponBusy != 0u);
    }
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  PreregisterUnitWeaponPointerType_2b5e7d,
  moho::PreregisterUnitWeaponPointerType
)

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
  struct UnitWeaponLuaFuncDefBootstrap
  {
    UnitWeaponLuaFuncDefBootstrap()
    {
      (void)::moho::func_UnitWeaponPlaySound_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetEnabled_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetWeaponBusy_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetTargetEntity_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetTargetGround_LuaFuncDef();
      (void)::moho::func_UnitWeaponResetTarget_LuaFuncDef();
      (void)::moho::func_UnitWeaponCreateProjectile_LuaFuncDef();
      (void)::moho::func_UnitWeaponDoInstaHit_LuaFuncDef();
      (void)::moho::func_UnitWeaponGetProjectileBlueprint_LuaFuncDef();
      (void)::moho::func_UnitWeaponHasTarget_LuaFuncDef();
      (void)::moho::func_UnitWeaponFireWeapon_LuaFuncDef();
      (void)::moho::func_UnitWeaponIsFireControl_LuaFuncDef();
      (void)::moho::func_UnitWeaponGetCurrentTarget_LuaFuncDef();
      (void)::moho::func_UnitWeaponGetCurrentTargetPos_LuaFuncDef();
      (void)::moho::func_UnitWeaponCanFire_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetTargetingPriorities_LuaFuncDef();
      (void)::moho::func_UnitWeaponGetFiringRandomness_LuaFuncDef();
      (void)::moho::func_UnitWeaponGetFireClockPct_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeProjectileBlueprint_LuaFuncDef();
      (void)::moho::func_UnitWeaponTransferTarget_LuaFuncDef();
      (void)::moho::func_UnitWeaponBeenDestroyed_LuaFuncDef();
      (void)::moho::func_UnitWeaponGetBlueprint_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetFireControl_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeFiringTolerance_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeRateOfFire_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeMinRadius_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeMaxRadius_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeMaxHeightDiff_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeDamageType_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeDamageRadius_LuaFuncDef();
      (void)::moho::func_UnitWeaponChangeDamage_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetFiringRandomness_LuaFuncDef();
      (void)::moho::func_UnitWeaponSetFireTargetLayerCaps_LuaFuncDef();
    }
  };

  const UnitWeaponLuaFuncDefBootstrap gUnitWeaponLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  void UnitWeapon::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new UnitWeapon()), 0u);
  }

  struct UnitWeaponConstruct : scfa::SerConstructHelper<UnitWeapon>
  {};

  struct UnitWeaponSerializer : scfa::SerSaveLoadHelper<UnitWeapon>
  {};
} // namespace moho

namespace
{
  moho::UnitWeaponConstruct gUnitWeaponConstruct;

  moho::UnitWeaponSerializer gUnitWeaponSerializer;
} // namespace
