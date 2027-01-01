// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/ai/CAiTarget.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/misc/WeakPtr.h"
#include "moho/script/CScriptEvent.h"
#include "moho/serialization/SBlackListInfo.h"
#include "moho/sim/EImpactTypeTypeInfo.h"
#include "moho/unit/core/CWeaponAttributes.h"
#include "moho/math/Vector3.h"
#include "moho/math/Quaternion.h"
#include <memory>

struct lua_State;
namespace LuaPlus
{
  class LuaState;
}

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class CAiAttackerImpl;
  class CFireWeaponTask;
  class Entity;
  class IAiAttacker;
  class Projectile;
  class RD3DTextureResource;
  struct RProjectileBlueprint;
  struct RUnitBlueprintWeapon;
  class Sim;
  class Unit;
  class UnitWeapon;

  struct EntityLineCollision; // moho/sim/COGrid.h

  enum class ESolutionStatus : std::int32_t
  {
    TRS_Available = 0,
    TRS_InsideMinRange = 1,
    TRS_NoSolution = 2,
    TRS_OutsideMaxRange = 3,
  };

  /**
   * One-segment world-space beam ray (origin + unit direction) carried inside a
   * `CollisionBeamHelper`. Distinct from `moho::GeomLine3` (which adds
   * `closest`/`farthest` clip bounds); this is just the placed beam center line.
   */
  struct WeaponBeamLine
  {
    moho::math::Vector3f Origin;
    moho::math::Vector3f Direction;
  };

  /**
   * Transient beam-impact resolution payload built by
   * `UnitWeapon::CreateCollisionBeamHelper` and consumed by
   * `CollisionBeamEntity::CheckCollision` / `UnitWeapon::DoInstaHit`. Carries the
   * resolved impact entity/target, contact point, beam length, impact type, and
   * the placed beam center line. Holds two intrusive weak-entity links
   * (`mTarget.targetEntity` and `mEntity`) that the destructor unlinks.
   *
   * Address evidence:
   * - ctor body inside `CreateCollisionBeamHelper` writes these offsets
   *   directly; destructor.
   */
  struct CollisionBeamHelper
  {
    /**
     * Zero-initializes the impact lane, copy-binds the source target, and resets
     * the resolved-impact weak-entity link.
     */
    CollisionBeamHelper();

    /**
     * Unlinks the resolved-impact and bound-target weak-entity links from their
     * owner chains before teardown.
     */
    ~CollisionBeamHelper();

    CollisionBeamHelper(const CollisionBeamHelper&) = delete;
    CollisionBeamHelper& operator=(const CollisionBeamHelper&) = delete;

    EImpactType mImpactType;
    CAiTarget mTarget;
    WeakPtr<Entity> mEntity;
    moho::math::Vector3f mPos;
    float mBeamLength;
    WeaponBeamLine mLine;
    float mLineScale;
  };

  class UnitWeapon : public CScriptEvent
  {
  public:
    /**
     * Added in our engine implementation (sim_UnitParts, 64-bit): one made for a unit while its part scope is
     * open sits in the block behind the unit (moho/core/PartSlab.h).
     */
    SCFA_PART_SLAB_ALLOCATED
    static scfa::RType* sType;
    static scfa::RType* sPointerType;

    /**
     * Initializes UnitWeapon runtime lanes, category filters, and default target
     * state for weapon task dispatch.
     */
    UnitWeapon();

    /**
     * Binds this weapon to one attacker/blueprint lane, allocates its fire task thread, creates Lua script instance
     * state, and applies parsed target-restriction category filters.
     */
    UnitWeapon(CAiAttackerImpl* attackerImpl, RUnitBlueprintWeapon* weaponBlueprint, int weaponIndex);

    /**
     * Releases the owned fire-task lane before member/base teardown.
     */
    ~UnitWeapon() override;

    /**
     * Copies this weapon label text into caller-provided output storage.
     */
    fa::string* GetLabel(fa::string* outLabel) const;

    /**
     * Copies this weapon primary target category set into caller-provided
     * output storage.
     */
    EntityCategorySet* GetCat1(EntityCategorySet* outCategory) const;

    /**
     * Copies secondary category filter payload into caller-provided storage.
     */
    EntityCategorySet* GetCat2(EntityCategorySet* outCategory) const;

    /**
     * Returns the configured muzzle/bone index lane.
     */
    [[nodiscard]] std::int32_t GetBone() const;

    /**
     * Lazily resolves and caches reflected RTTI for `UnitWeapon`.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Lazily resolves and caches reflected RTTI for `UnitWeapon*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    /**
     * Sets weapon firing-randomness lane.
     */
    UnitWeapon* SetFiringRandomness(float value);

    /**
     * Sets fire-target-layer caps and marks owner unit sync-data lane dirty.
     */
    UnitWeapon* SetFireTargetLayerCaps(ELayer layerMask);

    /**
     * Builds a new `UnitWeapon` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads the serialized `UnitWeapon` payload from archive storage.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the serialized `UnitWeapon` payload into archive storage.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Logs and checksums current target lanes, then picks one target-point
     * according to weapon above/below-water targeting rules.
     */
    void PickNewTargetAimSpot();

    // -----------------------------------------------------------------------
    // Four inline setters whose out-of-line copies the linker kept with zero
    // references, next to `CAimManipulator`'s own -- because `CAimManipulator`
    // is where every call site is, and every one of them inlined. See the
    // matching note on `CAimManipulator`'s accessors for why the register
    // contract means these cannot be read as free functions.
    // -----------------------------------------------------------------------

    /**
     * Rebinds the weapon to a skeleton bone. Inlined into the muzzle-bone
     * override in `ManipulatorLuaFunctionThunks.cpp`.
     */
    void SetBone(
      const std::int32_t boneIndex
    ) noexcept
    {
      mBone = boneIndex;
    }

    /**
     * Raises or drops the can-fire latch the firing task gates on. Inlined three times into `CAimManipulator` --
     * cleared on construction, raised on destruction, and set from the on-target flag each update.
     */
    void SetCanFire(
      const bool canFire
    ) noexcept
    {
      mCanFire = canFire ? 1u : 0u;
    }

    /**
     * Marks whether the current target still has a usable firing solution. `CAimManipulator::ManipulatorUpdate` raises
     * it at the top of every tick and drops it only when `Aim` fails to produce a valid direction.
     */
    void SetAimReachable(
      const bool reachable
    ) noexcept
    {
      mAimReachable = reachable ? 1u : 0u;
    }

    /**
     * Publishes the direction this weapon is currently aiming along, for the
     * firing and targeting paths to read back.
     */
    void SetAimingAt(
      const moho::math::Vector3f& direction
    ) noexcept
    {
      mAimingAt = direction;
    }

    /**
     * Spawns one projectile from the requested muzzle bone and returns the
     * script projectile wrapper when creation succeeds.
     */
    Projectile* CreateProjectile(std::int32_t muzzleBoneIndex);

    /**
     * Fires one instant-hit beam from `bone`: applies impact damage / shot-tracking and spawns a one-shot white beam
     * effect.
     */
    void DoInstaHit(
      const moho::math::Quaternionf& colorAndGlow,
      std::int32_t bone,
      float thickness,
      float lifetime,
      std::shared_ptr<RD3DTextureResource> textureSheet
    );

    /**
     * Replaces this weapon's active AI target: fires lost/got-target scripts, maintains the old/new target entities'
     * shooter sets, updates the owning unit's focus/target-blip lanes, re-aims, and restages the fire task.
     */
    void SetTarget(CAiTarget* target);

    /**
     * Performs one weapon fire: when the owner is unstunned, accounts realtime shot/fire-range statistics (if enabled),
     * runs the `OnFire` script, and increments the shots-at-target counter.
     */
    void Fire();

    /**
     * Resolves one instant-beam collision result for the given muzzle bone: places the beam center line, queries
     * entity/terrain/water intersections, and fills `outHelper` with the resolved contact entity, point, beam length.
     */
    void CreateCollisionBeamHelper(CollisionBeamHelper* outHelper, std::int32_t bone);

    /**
     * Resolves weapon script class from blueprint label/index and binds one Lua
     * script instance for this weapon object.
     */
    void CreateInstance();

    /**
     * Resolves one projectile blueprint id text into a projectile blueprint
     * resource and updates this weapon's silo-dependent projectile lane.
     */
    void ChangeProjectileBlueprint(const fa::string& blueprint);

    /**
     * Dispatches the weapon script callback lane `OnGotTarget`.
     */
    void NotifyOnGotTarget();

    /**
     * Writes this weapon world position into caller-provided output storage,
     * using muzzle-bone transform when a valid muzzle bone is configured.
     */
    moho::math::Vector3f* GetTransform(moho::math::Vector3f* outPosition) const;

    /**
     * Validates whether `weapon` can currently attack `target`, including
     * entity layer/category gates and ground water-surface layer gates.
     */
    [[nodiscard]] static bool CanAttackTarget(CAiTarget* target, UnitWeapon* weapon);

    /**
     * Evaluates one weapon-owner fire gate lane (state, movement, water level,
     * bomb-drop release timing, and heading constraints) for one target payload.
     */
    [[nodiscard]] static bool CanFire(UnitWeapon* weapon, CAiTarget* targetData);

    /**
     * Validates counted-projectile silo storage availability for this weapon.
     */
    [[nodiscard]] bool CheckSilo();

    /**
     * Evaluates melee-only collision/footprint reachability against one target
     * entity and returns one target-solution status lane.
     */
    [[nodiscard]] ESolutionStatus TargetIsTooCloseMelee(Entity* targetEntity);

    /**
     * Evaluates one gun-target point against radius/height/heading constraints
     * and returns one target-solution status lane.
     */
    [[nodiscard]] ESolutionStatus
    TargetSolutionStatusGun(const moho::math::Vector3f* targetPosition, float* inOutDistanceSq);

    /**
     * Resolves one target entity into melee/gun solution-status logic for this
     * weapon.
     */
    [[nodiscard]] ESolutionStatus GetSolutionStatus(Entity* targetEntity);

    /**
     * Returns the current target-solution status for one AI target payload,
     * dispatching to melee or gun status lanes.
     */
    [[nodiscard]] ESolutionStatus TargetIsTooClose(CAiTarget* targetData);

    /**
     * Scans collision candidates, applies script and ally filters, and returns
     * the nearest surviving collision lane.
     */
    [[nodiscard]] static EntityLineCollision* GetClosestCollision(
      scfa::fastvector_n<EntityLineCollision, 10>* collisions,
      UnitWeapon* weapon,
      Unit* ownerUnit,
      bool ignoreAlly
    );

    /**
     * Computes this weapon forward vector from either owner transform or muzzle
     * bone world transform quaternion lanes.
     */
    [[nodiscard]] static moho::math::Vector3f GetForwardVector(const UnitWeapon* weapon);

    /**
     * Returns whether `entity` is present in weapon blacklist rows.
     */
    [[nodiscard]] static bool IsEntityBlacklisted(const UnitWeapon* weapon, const Entity* entity);

  private:
    /**
     * Ages the per-weapon target blacklist: decrements each row's remaining-tick counter and erases rows whose entity
     * is gone, has moved, or whose counter has expired. Invoked by `SetTarget` whenever the active target changes.
     */
    void AgeBlacklist();

  public:
    RUnitBlueprintWeapon* mWeaponBlueprint;
    CWeaponAttributes mAttributes;
    Unit* mUnit;
    std::uint8_t mEnabled;
    fa::string mLabel;
    CAiTarget mTarget;
    EntityCategorySet mCat1;
    ELayer mFireTargetLayerCaps;
    float mFiringRandomness;
    Sim* mSim;
    RProjectileBlueprint* mProjectileBlueprint;
    IAiAttacker* mAttacker;
    std::int32_t mWeaponIndex;
    std::int32_t mBone;
    CFireWeaponTask* mFireWeaponTask;
    std::uint8_t mCanFire;
    std::uint8_t mWeaponBusy; // FAF: per-weapon fire lock (`UnitWeapon:SetWeaponBusy`, FA-Binary-Patches#179)
    EntityCategorySet mCat2;
    fa::vector<EntityCategorySet> mTargetPriorities;
    fa::vector<SBlackListInfo> mBlacklist;
    std::int32_t mRetargetProbeCount;
    std::uint8_t mAimReachable;
    moho::math::Vector3f mAimingAt;
    std::int32_t mShotsAtTarget;
  };

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponPlaySoundL`.
   */
  int cfunc_UnitWeaponPlaySound(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:PlaySound(weapon,ParamTable)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponPlaySound_LuaFuncDef();

  /**
   * Resolves `(weapon, soundParams)` and queues one weapon-owner sound request.
   */
  int cfunc_UnitWeaponPlaySoundL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetEnabledL`.
   */
  int cfunc_UnitWeaponSetEnabled(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:SetEnabled(enabled)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetEnabled_LuaFuncDef();

  /**
   * Updates enabled state and unstages the fire task thread when re-enabled.
   */
  int cfunc_UnitWeaponSetEnabledL(LuaPlus::LuaState* state);

  /**
   * FAF addition (FA-Binary-Patches#179): `UnitWeapon:SetWeaponBusy(busy)` sets the
   * per-weapon fire lock that `UnitWeapon::CanFire` checks instead of the unit busy state.
   */
  int cfunc_UnitWeaponSetWeaponBusy(lua_State* luaContext);
  int cfunc_UnitWeaponSetWeaponBusyL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_UnitWeaponSetWeaponBusy_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:SetTargetEntity(entity)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetTargetEntity_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:SetTargetGround(location)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetTargetGround_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:ResetTarget()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponResetTarget_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponCreateProjectileL`.
   */
  int cfunc_UnitWeaponCreateProjectile(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:CreateProjectile(muzzlebone)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponCreateProjectile_LuaFuncDef();

  /**
   * Resolves `(weapon, muzzlebone)`, spawns one projectile, and returns that
   * projectile Lua object when creation succeeds.
   */
  int cfunc_UnitWeaponCreateProjectileL(LuaPlus::LuaState* state);

  /**
   * Publishes `UnitWeapon:DoInstaHit(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponDoInstaHit_LuaFuncDef();

  /**
   * Publishes `blueprint = UnitWeapon:GetProjectileBlueprint()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetProjectileBlueprint_LuaFuncDef();

  /**
   * Publishes `bool = UnitWeapon:HasTarget()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponHasTarget_LuaFuncDef();

  /**
   * Publishes `bool = UnitWeapon:FireWeapon()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponFireWeapon_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:IsFireControl(label)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponIsFireControl_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponIsFireControlL`.
   */
  int cfunc_UnitWeaponIsFireControl(lua_State* luaContext);

  /**
   * Compares one label string against `UnitWeapon::mLabel` (case-insensitive)
   * and pushes one boolean result.
   */
  int cfunc_UnitWeaponIsFireControlL(LuaPlus::LuaState* state);

  /**
   * Publishes `UnitWeapon:GetCurrentTarget()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetCurrentTarget_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:GetCurrentTargetPos()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetCurrentTargetPos_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:CanFire()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponCanFire_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:SetTargetingPriorities(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetTargetingPriorities_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:GetFiringRandomness()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetFiringRandomness_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:GetFireClockPct()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetFireClockPct_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:ChangeProjectileBlueprint(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeProjectileBlueprint_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:TransferTarget(...)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponTransferTarget_LuaFuncDef();

  /**
   * Publishes `UnitWeapon:BeenDestroyed()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponBeenDestroyed_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetProjectileBlueprintL`.
   */
  int cfunc_UnitWeaponGetProjectileBlueprint(lua_State* luaContext);

  /**
   * Pushes the current projectile blueprint Lua table for this weapon.
   */
  int cfunc_UnitWeaponGetProjectileBlueprintL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponHasTargetL`.
   */
  int cfunc_UnitWeaponHasTarget(lua_State* luaContext);

  /**
   * Pushes whether this weapon currently has any non-none target payload.
   */
  int cfunc_UnitWeaponHasTargetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetCurrentTargetL`.
   */
  int cfunc_UnitWeaponGetCurrentTarget(lua_State* luaContext);

  /**
   * Pushes the current target entity Lua object, or `nil` when target is empty.
   */
  int cfunc_UnitWeaponGetCurrentTargetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetCurrentTargetPosL`.
   */
  int cfunc_UnitWeaponGetCurrentTargetPos(lua_State* luaContext);

  /**
   * Pushes current weapon target position or `nil` when target position is invalid.
   */
  int cfunc_UnitWeaponGetCurrentTargetPosL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponCanFireL`.
   */
  int cfunc_UnitWeaponCanFire(lua_State* luaContext);

  /**
   * Evaluates target/silo/range gates and pushes one fire-availability boolean.
   */
  int cfunc_UnitWeaponCanFireL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetTargetingPrioritiesL`.
   */
  int cfunc_UnitWeaponSetTargetingPriorities(lua_State* luaContext);

  /**
   * Rebuilds `mTargetPriorities` from a Lua table of `EntityCategory` values.
   */
  int cfunc_UnitWeaponSetTargetingPrioritiesL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetFiringRandomnessL`.
   */
  int cfunc_UnitWeaponGetFiringRandomness(lua_State* luaContext);

  /**
   * Pushes the current weapon firing-randomness scalar.
   */
  int cfunc_UnitWeaponGetFiringRandomnessL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetFireClockPctL`.
   */
  int cfunc_UnitWeaponGetFireClockPct(lua_State* luaContext);

  /**
   * Pushes normalized fire cooldown progress in `[0, 1]`.
   */
  int cfunc_UnitWeaponGetFireClockPctL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeProjectileBlueprintL`.
   */
  int cfunc_UnitWeaponChangeProjectileBlueprint(lua_State* luaContext);

  /**
   * Resolves a projectile blueprint id from Lua text and updates this weapon.
   */
  int cfunc_UnitWeaponChangeProjectileBlueprintL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponTransferTargetL`.
   */
  int cfunc_UnitWeaponTransferTarget(lua_State* luaContext);

  /**
   * Copies one weapon target payload onto another weapon.
   */
  int cfunc_UnitWeaponTransferTargetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponBeenDestroyedL`.
   */
  int cfunc_UnitWeaponBeenDestroyed(lua_State* luaContext);

  /**
   * Pushes true when the passed weapon handle resolves to no live object.
   */
  int cfunc_UnitWeaponBeenDestroyedL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponGetBlueprintL`.
   */
  int cfunc_UnitWeaponGetBlueprint(lua_State* luaContext);

  /**
   * Publishes `blueprint = UnitWeapon:GetBlueprint()` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponGetBlueprint_LuaFuncDef();

  /**
   * Resolves a weapon from arg#1 and pushes the per-weapon blueprint entry.
   */
  int cfunc_UnitWeaponGetBlueprintL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetFireControlL`.
   */
  int cfunc_UnitWeaponSetFireControl(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:SetFireControl(label)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetFireControl_LuaFuncDef();

  /**
   * Resolves `(weapon, label)` and rewrites `UnitWeapon::mLabel`.
   */
  int cfunc_UnitWeaponSetFireControlL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeFiringToleranceL`.
   */
  int cfunc_UnitWeaponChangeFiringTolerance(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeFiringTolerance(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeFiringTolerance_LuaFuncDef();

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mFiringTolerance`.
   */
  int cfunc_UnitWeaponChangeFiringToleranceL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeRateOfFireL`.
   */
  int cfunc_UnitWeaponChangeRateOfFire(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeRateOfFire(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeRateOfFire_LuaFuncDef();

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mRateOfFire`.
   */
  int cfunc_UnitWeaponChangeRateOfFireL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeMinRadiusL`.
   */
  int cfunc_UnitWeaponChangeMinRadius(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeMinRadius(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeMinRadius_LuaFuncDef();

  /**
   * Writes min radius and cached squared radius, then marks unit focus dirty.
   */
  int cfunc_UnitWeaponChangeMinRadiusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeMaxRadiusL`.
   */
  int cfunc_UnitWeaponChangeMaxRadius(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeMaxRadius(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeMaxRadius_LuaFuncDef();

  /**
   * Writes max radius and cached squared radius, then marks unit focus dirty.
   */
  int cfunc_UnitWeaponChangeMaxRadiusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeMaxHeightDiffL`.
   */
  int cfunc_UnitWeaponChangeMaxHeightDiff(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeMaxHeightDiff(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeMaxHeightDiff_LuaFuncDef();

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mMaxHeightDiff`.
   */
  int cfunc_UnitWeaponChangeMaxHeightDiffL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeDamageTypeL`.
   */
  int cfunc_UnitWeaponChangeDamageType(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeDamageType(typeName)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeDamageType_LuaFuncDef();

  /**
   * Resolves a weapon from arg#1 and rewrites its damage type string from arg#2.
   */
  int cfunc_UnitWeaponChangeDamageTypeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponChangeDamageRadiusL`.
   */
  int cfunc_UnitWeaponChangeDamageRadius(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeDamageRadius(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeDamageRadius_LuaFuncDef();

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mDamageRadius`.
   */
  int cfunc_UnitWeaponChangeDamageRadiusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UnitWeaponChangeDamageL`.
   */
  int cfunc_UnitWeaponChangeDamage(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:ChangeDamage(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponChangeDamage_LuaFuncDef();

  /**
   * Resolves `(weapon, value)` and writes `CWeaponAttributes::mDamage`.
   */
  int cfunc_UnitWeaponChangeDamageL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetFiringRandomnessL`.
   */
  int cfunc_UnitWeaponSetFiringRandomness(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:SetFiringRandomness(value)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetFiringRandomness_LuaFuncDef();

  /**
   * Resolves `(weapon, value)` and writes `UnitWeapon::mFiringRandomness`.
   */
  int cfunc_UnitWeaponSetFiringRandomnessL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UnitWeaponSetFireTargetLayerCapsL`.
   */
  int cfunc_UnitWeaponSetFireTargetLayerCaps(lua_State* luaContext);

  /**
   * Publishes `UnitWeapon:SetFireTargetLayerCaps(mask)` Lua binder definition.
   */
  CScrLuaInitForm* func_UnitWeaponSetFireTargetLayerCaps_LuaFuncDef();

  /**
   * Resolves `(weapon, layerName)` and updates one weapon fire-target layer mask.
   */
  int cfunc_UnitWeaponSetFireTargetLayerCapsL(LuaPlus::LuaState* state);

  /**
   * Validates one entity target against a weapon's layer/category constraints and resolves above/below-water aim-point
   * requirements, returning true when the weapon may target the entity.
   */
  [[nodiscard]] bool WeaponCanAttackEntityTarget(Entity* targetEntity, UnitWeapon* weapon);

  /**
   * Clears a weapon's target blacklist: unlinks every blacklist entry's weak entity reference and rewinds the vector to
   * empty without releasing capacity.
   */
  void WeaponResetBlacklist(UnitWeapon& weapon);
} // namespace moho
