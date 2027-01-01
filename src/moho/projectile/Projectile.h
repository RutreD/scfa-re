// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/String.h"
#include "moho/ai/CAiTarget.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/WeakPtr.h"
#include "moho/projectile/CProjectileAttributes.h"
#include "moho/projectile/ProjectileStartupRegistrations.h"
#include "moho/sim/EImpactTypeTypeInfo.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  class CArmyImpl;
  struct RProjectileBlueprint;
  class Sim;
  class VTransform;

  /**
   * Primary projectile runtime entity. Current layout keeps RTTI and
   * serializer-visible lanes while preserving full binary size.
   */
  class Projectile final : public Entity, public InstanceCounter<Projectile>
  {
  private:
    /**
     * Constructs one archive-owned projectile shell from simulation owner
     * context and writes default runtime lanes.
     */
    explicit Projectile(Sim* sim);

    /**
     * Per-tick collision pass over the segment swept from the previous to the pending position: handles water-surface
     * crossing / layer change, tests the water plane, samples terrain surface intersection.
     */
    void CheckCollision();

    /**
     * Homing/tracking steering update: resolves the aim point (optionally lead- predicted), applies underwater clamps
     * and zig-zag jitter, and steers `trn` toward the aim direction by up to the projectile turn rate.
     */
    void UpdateTracking(VTransform& trn);

  public:
    inline static scfa::RType* sType = nullptr;

    /**
     * Constructs one live projectile from runtime launch parameters: reserves a projectile-family entity id, seeds
     * randomized physics lanes from blueprint spread ranges, splices launcher/target weak links.
     */
    Projectile(
      const RProjectileBlueprint* blueprint,
      Sim* sim,
      CArmyImpl* army,
      Entity* sourceEntity,
      const VTransform& launchTransform,
      float damage,
      float damageRadius,
      const fa::string& damageTypeName,
      const CAiTarget& target,
      bool isChildProjectile
    );

    /**
     * Unlinks intrusive weak/broadcaster lanes owned by this projectile before
     * member and base teardown (`InstanceCounter<Projectile>`'s -1 among it).
     */
    ~Projectile() override;

    /**
     * On x64 a projectile takes a number from the list formations take theirs from (see SimBlockLane); x86 takes its
     * memory from the engine allocator's 896-byte class, which formations use too.
     */
    [[nodiscard]] static void* operator new(std::size_t size);
    [[nodiscard]] static void* operator new(
      std::size_t,
      void* const place
    ) noexcept
    {
      return place;
    }
    static void operator delete(void* block, std::size_t size) noexcept;
    static void operator delete(
      void*,
      void*
    ) noexcept
    {}

    /**
     * Returns this projectile pointer through the RTTI/downcast lane.
     */
    Projectile* IsProjectile() override;

    /**
     * Returns this projectile's owning army pointer lane.
     */
    [[nodiscard]] CArmyImpl* GetArmyOwner() const;

    /**
     * Returns the resolved launcher entity from this projectile weak-launcher lane.
     */
    [[nodiscard]] Entity* GetLauncherEntity() const;

    /**
     * Sets the projectile expiration tick to `mCurTick + int(seconds * 10.0f)`.
     */
    void SetLifetime(float lifetimeSeconds);

    /**
     * Overrides Entity::MotionTick (primary vtable slot 20). Per-frame projectile update: advances mesh-scale
     * animation, relinks into the Sim coord tail, integrates velocity (ballistic or homing via UpdateTracking).
     */
    int MotionTick() override;

    /**
     * Added in our engine implementation: whether what this projectile hit last tick is gone or no longer collides.
     */
    [[nodiscard]] bool HitTargetIsGone();

    /**
     * Impact/detonation handler: fires the `OnImpact` script, updates launcher army shots-hit/missed realtime stats,
     * dispatches the target/self collision detonation callback by impact category.
     */
    void Impact();

    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    void MemberDeserialize(scfa::ReadArchive* archive);

    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    /**
     * Single-listener impact-event notifier: one intrusive weak node aimed at
     * the `CAcquireTargetTask` that fired this projectile, bound by
     * `CAiAttackerImpl::TransmitProjectileImpactEvent` and read back by
     * `Impact()`, which dispatches the chained listener's OnEvent
     * with the per-category event code.
     *
     * RTTI declares this a *base* rather than a member, followed by the empty
     * `InstanceCounter<Projectile>` base. Modelling it as the first member is
     * layout-identical; `InstanceCounter<Projectile>` is a base (declared after
     * `Entity`) and takes no bytes.
     */
    WeakPtr<Entity> mLauncherWeak;
    /**
     * World-space velocity in units per tick; integrated every `MotionTick`.
     */
    moho::math::Vector3f mVelocity;
    moho::math::Vector3f mLocalAngularVelocity;
    moho::math::Vector3f mScaleVelocity;
    /**
     * Fraction of the current tick's swept segment at which the earliest hit
     * found by `CheckCollision` occurred; 1.0 means "no hit this tick".
     */
    float mImpactInterpolation;
    /**
     * The eight blueprint physics flags, one byte each, in blueprint order.
     */
    bool mCollideSurface;
    bool mDoCollision;
    bool mTrackTarget;
    bool mVelocityAlign;
    bool mStayUpright;
    bool mLeadTarget;
    bool mStayUnderwater;
    bool mDestroyOnWater;
    float mTurnRateDegrees;
    float mMaxSpeed;
    float mAcceleration;
    moho::math::Vector3f mBallisticAcceleration;
    CAiTarget mTargetPosData;
    WeakPtr<Entity> mCollidedEntityWeak;
    std::uint32_t mLifetimeEnd;
    bool mBelowWater;
    bool mDirectAwayFromGround;
    moho::math::Vector3f mGroundDirection;
    CProjectileAttributes mAttributes;
    ManyToOneBroadcaster<EProjectileImpactEvent> mImpactEventBroadcaster;

    float mDamage;
    float mDamageRadius;
    fa::string mDamageTypeName;

    /**
     * Cached homing aim point, written by `GetTargetPosGun` while a live target
     * exists. `mKeepLastAimLatch` is set in the launch constructor for ground
     * targets (non-Air/Sub layer); while it is set, `UpdateTracking` keeps
     * steering toward this point after the live target is lost rather than
     * giving up.
     */
    moho::math::Vector3f mCachedAimPoint;
    bool mKeepLastAimLatch;

    /**
     * Earliest hit found this tick, and what it hit; both reset by `Impact()`.
     */
    moho::math::Vector3f mImpactPosition;

    std::int32_t mBounceLimit;

    /**
     * Terrain-bounce state: the tick the projectile met the ground, and the bounce normal.
     */
    std::int32_t mGroundTick;
    float mBounceVelocityDamping;

    /**
     * Zig-zag jitter applied by `UpdateTracking`, re-rolled when the tick is reached.
     */
    std::int32_t mZigZagNextTick;
    moho::math::Vector3f mZigZagRandomOffset;

    EImpactType mImpactType;
    bool mIsChildProjectile;
  };

  /**
   * Allocates one projectile and forwards launch parameters into the
   * projectile constructor path.
   */
  Projectile* PROJ_Create(
    Sim* sim,
    const RProjectileBlueprint* blueprint,
    CArmyImpl* army,
    Entity* sourceEntity,
    const VTransform& launchTransform,
    float damage,
    float damageRadius,
    const fa::string& damageTypeName,
    const CAiTarget& target,
    bool isChildProjectile
  );

  template <>
  class CScrLuaMetatableFactory<Projectile> final : public CScrLuaObjectFactory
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
   * Returns cached `Projectile` metatable object from Lua object-factory
   * storage.
   */
  LuaPlus::LuaObject* func_GetProjectileFactory(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Assigns startup factory-object index for `CScrLuaMetatableFactory<Projectile>::sInstance`.
   */
  int register_CScrLuaMetatableFactory_Projectile_Index();
} // namespace moho
