// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/projectile/Projectile.h"
#include "moho/sim/SimArchiveMode.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "legacy/exceptions/StdExcept.h"
#include "legacy/math/X87Math.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/EntityId.h"
#include "moho/math/GridPos.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/math/Segment3.h"
#include "moho/math/GeomQueries.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/misc/WeakObject.h"
#include "moho/projectile/CProjectileAttributes.h"
#include "moho/projectile/ProjectileStartupRegistrations.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CArmyStats.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CDebugCanvas.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/EImpactTypeTypeInfo.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SPhysConstants.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTask.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/core/Unit.h"
#include "platform/NanSign.h"
#include "moho/math/Segment3.h"
#include "moho/misc/DiagnosticBudget.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/sim/SimWaterEvents.h"

namespace moho
{
  /**
   * `dbg_Projectile` is the `TConVar<bool>` debug toggle registered by
   * ProjectileStartupRegistrations.cpp (`gTConVar_dbg_Projectile`).
   */
  extern bool dbg_Projectile;
} // namespace moho

namespace
{
  constexpr std::uint32_t kProjectileCollisionBucketFlags = 0x400u;
  constexpr float kProjectileUnsetValue = -1.0f;
  constexpr float kProjectileBounceVelocityDampingDefault = 0.5f;

  /**
   * Pops the top task off the entity's own CTask-subobject owner thread, deleting it only when the thread owns it.
   * Mirrors the inline teardown the projectile ctor performs after each immediate Entity::Destroy().
   */
  void PopOwnedTaskThreadTop(
    moho::Entity* const entity
  ) noexcept
  {
    moho::CTaskThread* const thread = static_cast<moho::CTask*>(entity)->mOwnerThread;
    if (thread == nullptr) {
      return;
    }

    moho::CTask* const task = thread->mTaskTop;
    if (task == nullptr) {
      return;
    }

    thread->mTaskTop = task->mSubtask;
    const bool autoDelete = task->mAutoDelete;
    task->mSubtask = nullptr;
    task->mOwnerThread = nullptr;
    if (autoDelete) {
      // Binary calls the task's scalar-deleting destructor lane (`dtr(this, 1)`).
      delete task;
    }
  }

  constexpr float kProjectileTickSeconds = 0.1f;
  /**
   * Blend fraction for the 0.05f half-tick position advance.
   */
  constexpr float kProjectileHalfTickBlend = 0.05f;
  /**
   * Turn rate (degrees/second) -> radians per 0.1s tick.
   */
  constexpr float kProjectileTurnDegToRadPerTick = 0.0017453292f;
  /**
   * Terrain-bounce velocity retention on each ground hit.
   */
  constexpr float kProjectileBounceInterpDamp = 0.94999999f;

  /**
   * MotionTick's max-speed cap.
   */
  void ClampVectorToMaxLength(
    moho::math::Vector3f& vec,
    const float maxLength
  ) noexcept
  {
    (void)moho::VecLimitLengthTo(&vec, maxLength);
  }

  /**
   * Returns the component of `vector` along `axis` (axis * dot(vector,axis)/|axis|^2); zero when `axis` is degenerate.
   * Used by UpdateTracking's velocity-align to snap velocity onto the new forward axis.
   */
  [[nodiscard]] moho::math::Vector3f ProjectVectorOntoAxisLocal(
    const moho::math::Vector3f& axis,
    const moho::math::Vector3f& vector
  ) noexcept
  {
    const float axisLengthSq = (axis.x * axis.x) + (axis.y * axis.y) + (axis.z * axis.z);
    if (!(axisLengthSq > 0.0f)) {
      return {};
    }
    const float scale = (((vector.y * axis.y) + (vector.z * axis.z)) + (vector.x * axis.x)) / axisLengthSq;
    return moho::math::Vector3f{axis.x * scale, axis.y * scale, axis.z * scale};
  }

  /**
   * Faithful transcription of the entity-side `OnCollisionCheck(self, other)` Lua hook: installs an intrusive weak-link
   * guard on the collided entity, resolves its `OnCollisionCheck` script.
   */
  [[nodiscard]] bool RunProjectileOnCollisionCheckScript(
    moho::Entity* const collidedEntity,
    moho::Entity* const projectile
  )
  {
    if (collidedEntity == nullptr) {
      return false;
    }

    // Intrusive weak-link guard on the collided entity for the duration of the
    // script call.
    const moho::WeakPtr<moho::Entity> weakGuard(collidedEntity);

    LuaPlus::LuaObject script;
    collidedEntity->FindScript(&script, "OnCollisionCheck");
    if (!script) {
      return false;
    }

    // A script error is reported and counts as "no collision" (runtime_error).
    try {
      LuaPlus::LuaFunction<bool> callback(script);
      return callback(collidedEntity->mLuaObj, projectile);
    } catch (const fa::runtime_error& error) {
      moho::CScriptObject::LogScriptWarning(weakGuard.GetObjectPtr(), "OnCollisionCheck", error.what());
    }
    return false;
  }

} // namespace

namespace moho
{
  /**
   * Constructs one archive-owned projectile shell from simulation owner
   * context and initializes runtime lanes.
   */
  Projectile::Projectile(
    Sim* const sim
  )
    : Entity(sim, kProjectileCollisionBucketFlags)
  {
    mVelocity = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mLocalAngularVelocity = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mScaleVelocity = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mImpactInterpolation = kProjectileUnsetValue;
    mCollideSurface = false;
    mDoCollision = false;
    mTrackTarget = false;
    mVelocityAlign = false;
    mStayUpright = false;
    mLeadTarget = false;
    mStayUnderwater = false;
    mDestroyOnWater = false;
    mTurnRateDegrees = 0.0f;
    mMaxSpeed = 0.0f;
    mAcceleration = 0.0f;
    mBallisticAcceleration = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mDamage = 0.0f;
    mDamageRadius = 0.0f;

    mTargetPosData.targetType = EAiTargetType::AITARGET_Entity;
    mTargetPosData.targetPoint = -1;
    mTargetPosData.targetIsMobile = false;
    mTargetPosData.PickTargetPoint();

    mCachedAimPoint = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mKeepLastAimLatch = false;
    mImpactPosition = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mLifetimeEnd = 0u;
    mBelowWater = false;
    mBounceLimit = 0;
    mGroundTick = 0;
    mDirectAwayFromGround = false;
    mGroundDirection = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mBounceVelocityDamping = kProjectileBounceVelocityDampingDefault;
    mZigZagNextTick = 0;
    mZigZagRandomOffset = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mImpactType = IMPACT_Air;
    mAttributes = CProjectileAttributes();
    mIsChildProjectile = false;
  }

  namespace
  {
    /**
     * Randomized physics scalar: base + symmetric random in [-range, +range]. The twister word is never rounded to
     * float on its own (the blueprint GetRandom* helpers are not called).
     */
    [[nodiscard]] float RandomSymmetricAround(
      CRandomStream* const rng,
      const float base,
      const float range
    ) noexcept
    {
      return rng->FRand(platform::Minus(range), range) + base;
    }
  } // namespace

  /**
   * Constructs one live projectile from runtime launch parameters: reserves a projectile-family entity id in the owning
   * army's source-index lane, runs the base Entity ctor.
   */
  Projectile::Projectile(
    const RProjectileBlueprint* const blueprint,
    Sim* const sim,
    CArmyImpl* const army,
    Entity* const sourceEntity,
    const VTransform& launchTransform,
    const float damage,
    const float damageRadius,
    const fa::string& damageTypeName,
    const CAiTarget& target,
    const bool isChildProjectile
  )
    // Reserve a projectile-family id in this army's source-index lane (index 255
    // when unowned); the base ctor installs it and the projectile collision bucket.
    : Entity(
        const_cast<RProjectileBlueprint*>(blueprint),
        sim,
        static_cast<EntId>(sim->mEntityDB->DoReserveId(
          ((static_cast<std::uint32_t>(army == nullptr ? 255 : army->mConstDat.mArmyIndex) | 0x100u)
           << kEntityIdSourceShift)
        )),
        kProjectileCollisionBucketFlags
      )
    // The launcher link starts on `sourceEntity`'s chain and is re-`Set` to the resolved launcher further
    // below; the target block is the caller's target, copied in place.
    , mLauncherWeak(sourceEntity)
    , mTargetPosData(target)
  {

    CRandomStream* const rng = sim->mRngState;

    mVelocity = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mLocalAngularVelocity = blueprint->GetAngularVelocity(rng);

    mImpactInterpolation = kProjectileUnsetValue;

    mCollideSurface = blueprint->Physics.CollideSurface != 0;
    mDoCollision = blueprint->Physics.CollideEntity != 0;
    mTrackTarget = blueprint->Physics.TrackTarget != 0;
    mVelocityAlign = blueprint->Physics.VelocityAlign != 0;
    mStayUpright = blueprint->Physics.StayUpright != 0;
    mLeadTarget = blueprint->Physics.LeadTarget != 0;
    mStayUnderwater = blueprint->Physics.StayUnderwater != 0;
    mDestroyOnWater = blueprint->Physics.DestroyOnWater != 0;

    mTurnRateDegrees = RandomSymmetricAround(rng, blueprint->Physics.TurnRate, blueprint->Physics.TurnRateRange);
    mMaxSpeed = RandomSymmetricAround(rng, blueprint->Physics.MaxSpeed, blueprint->Physics.MaxSpeedRange);
    mAcceleration = RandomSymmetricAround(rng, blueprint->Physics.Acceleration, blueprint->Physics.AccelerationRange);

    // Ballistic acceleration = UseGravity(0/1) * sim gravity vector.
    {
      const moho::math::Vector3f& gravity = sim->mPhysConstants->mGravity;
      const float useGravity = static_cast<float>(blueprint->Physics.UseGravity);
      mBallisticAcceleration =
        moho::math::Vector3f{useGravity * gravity.x, useGravity * gravity.y, useGravity * gravity.z};
    }

    mDamage = damage;
    mDamageRadius = damageRadius;
    mDamageTypeName = damageTypeName;

    // Runtime-lane defaults.
    mCachedAimPoint = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mKeepLastAimLatch = false;
    mImpactPosition = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mBounceLimit = 0;
    mGroundTick = 0;
    mBelowWater = false;
    mDirectAwayFromGround = false;
    mGroundDirection = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mBounceVelocityDamping = blueprint->Physics.BounceVelDamp;
    mZigZagNextTick = 0;
    mZigZagRandomOffset = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    mImpactType = IMPACT_Air;

    mAttributes.mBlueprint = const_cast<RProjectileBlueprint*>(blueprint);
    mAttributes.mMaxZigZag = kProjectileUnsetValue;
    mAttributes.mZigZagFrequency = kProjectileUnsetValue;
    mAttributes.mDetonateAboveHeight = kProjectileUnsetValue;
    mAttributes.mDetonateBelowHeight = kProjectileUnsetValue;

    mIsChildProjectile = isChildProjectile;

    {
      const float lifetimeSeconds =
        RandomSymmetricAround(rng, blueprint->Physics.Lifetime, blueprint->Physics.LifetimeRange);
      const std::uint32_t curTick = SimulationRef->mCurTick;
      mLifetimeEnd = curTick + static_cast<std::uint32_t>(std::lrintf(lifetimeSeconds * 10.0f));
    }

    // Resolve the launcher: chase through a projectile source to its own launcher.
    Entity* resolvedLauncher = sourceEntity;
    if (sourceEntity != nullptr && sourceEntity->IsProjectile() != nullptr) {
      resolvedLauncher = sourceEntity->IsProjectile()->GetLauncherEntity();
    }
    mLauncherWeak.Set(resolvedLauncher);

    mQueueRelinkBlocked = 1;       // v3a
    mVarDat.mVisibilityHidden = 1; // mVarDat.mNotVisibility
    this->RunScript("OnPreCreate");

    // Bounce count uniform pick in [MinBounceCount, MaxBounceCount).
    {
      const std::int32_t minBounce = blueprint->Physics.MinBounceCount;
      const std::int32_t maxBounce = blueprint->Physics.MaxBounceCount;
      const std::uint32_t randomBits = rng->twister.NextUInt32();
      const std::uint32_t scaled = static_cast<std::uint32_t>(
        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(maxBounce - minBounce)) *
         static_cast<std::uint64_t>(randomBits)) >>
        32
      );
      mBounceLimit = minBounce + static_cast<std::int32_t>(scaled);
    }

    // Launch velocity.
    Entity* const launcherEntity = mLauncherWeak.GetObjectPtr();
    if (blueprint->Physics.RealisticOrdinance != 0 && launcherEntity != nullptr) {
      // Inherit the launcher's velocity (scaled to per-tick units).
      const moho::math::Vector3f launcherVelocity = launcherEntity->GetVelocity();
      mVelocity = moho::math::Vector3f{
        launcherVelocity.x * 10.0f,
        launcherVelocity.y * 10.0f,
        launcherVelocity.z * 10.0f,
      };

      if (mTargetPosData.HasTarget() && launcherEntity->IsUnit() != nullptr) {
        moho::math::Vector3f aimPoint = mTargetPosData.GetTargetPosGun(false);

        Unit* const launcherUnit = launcherEntity->IsUnit();
        // Calls CAiTarget::IsMobile on the caller's target -- raw weak entity
        // non-null && targetIsMobile.
        if (launcherUnit->GetBlueprint()->Air.PredictAheadForBombDrop > 0.0f && target.IsMobile()) {
          Unit* const predictUnit = launcherEntity->IsUnit();
          const float precision = predictUnit->GetBlueprint()->Air.PredictAheadForBombDrop;
          Entity* const targetEntity = mTargetPosData.GetEntity();
          moho::math::Vector3f predicted{};
          (void)targetEntity->IsUnit()->PredictAheadBomb(&predicted, precision);
          aimPoint = predicted;
        }

        // Steer the inherited horizontal velocity toward the aim point relative
        // to the launcher, preserving the inherited speed. The Y lane is left
        // untouched (steer vector's Y is forced to 0 before VecSetLength).
        moho::math::Vector3f steerHorizontal{
          aimPoint.x - launcherEntity->mVarDat.mCurTransform.pos_.x,
          0.0f,
          aimPoint.z - launcherEntity->mVarDat.mCurTransform.pos_.z,
        };
        const float inheritedSpeed =
          std::sqrt((mVelocity.x * mVelocity.x) + (mVelocity.y * mVelocity.y) + (mVelocity.z * mVelocity.z));
        (void)moho::VecSetLength(&steerHorizontal, inheritedSpeed);

        mVelocity.x += (steerHorizontal.x - mVelocity.x);
        mVelocity.y += (steerHorizontal.y - mVelocity.y);
        mVelocity.z += (steerHorizontal.z - mVelocity.z);
      }

      // The lateral jitter reads the blueprint, not this projectile: it is
      // Physics.RotationalVelocityRange, the same field GetAngularVelocity
      // samples. Positive: jitter X then Z.
      const float jitter = blueprint->Physics.RotationalVelocityRange;
      if (jitter > 0.0f) {
        mVelocity.x += rng->FRand(-jitter, jitter);
        mVelocity.z += rng->FRand(-jitter, jitter);
      }
    } else {
      // Ballistic launch direction: the orientation's forward (local Z) axis,
      // scaled by a random initial speed.
      //
      // A prior revision read the result as column 0 instead, which forced a
      // permuted lane binding to make the algebra close. The natural in-order
      // binding needs no permutation and agrees with every other forward
      // extraction in the engine.
      const float qx = launchTransform.orient_.x;
      const float qy = launchTransform.orient_.y;
      const float qz = launchTransform.orient_.z;
      const float qw = launchTransform.orient_.w;

      const float forwardX = ((qx * qz) + (qw * qy)) * 2.0f;
      const float forwardY = ((qy * qz) - (qw * qx)) * 2.0f;
      const float forwardZ = 1.0f - (((qx * qx) + (qy * qy)) * 2.0f);

      const float initialSpeed = blueprint->GetRandomInitialSpeed(rng);
      mVelocity = moho::math::Vector3f{forwardX * initialSpeed, forwardY * initialSpeed, forwardZ * initialSpeed};
    }

    // Draw scale = Display.UniformScale + rand(±Display.MeshScaleRange).
    {
      const float scale =
        RandomSymmetricAround(rng, blueprint->Display.UniformScale, blueprint->Display.MeshScaleRange);
      mVarDat.mScale.x = scale;
      mVarDat.mScale.y = scale;
      mVarDat.mScale.z = scale;
    }

    LinkDirty(*sim);

    // Scale velocity = Display.MeshScaleVelocity + rand(±Display.MeshScaleVelocityRange).
    {
      const float scaleVelocity =
        RandomSymmetricAround(rng, blueprint->Display.MeshScaleVelocity, blueprint->Display.MeshScaleVelocityRange);
      mScaleVelocity = moho::math::Vector3f{scaleVelocity, scaleVelocity, scaleVelocity};
    }

    // Write current / previous / pending transforms verbatim from the launch transform.
    // Every orientation lane is a `moho::math::Quaternionf` now.
    const moho::math::Quaternionf& launchOrientation = launchTransform.orient_;
    mPendingTransform.orient_ = launchOrientation;
    mPendingTransform.pos_ = launchTransform.pos_;
    mVarDat.mCurTransform.orient_ = launchOrientation;
    mVarDat.mCurTransform.pos_ = launchTransform.pos_;
    mVarDat.mLastTransform.orient_ = launchOrientation;
    mVarDat.mLastTransform.pos_ = launchTransform.pos_;

    bool skipLayerAndMesh = false;
    if (mTrackTarget) {
      if (mTargetPosData.HasTarget()) {
        // mKeepLastAimLatch := 1 unless the target's current layer is
        // Air (0x10) or Sub (0x04).
        Entity* const trackedEntity = mTargetPosData.targetEntity.GetObjectPtr();
        if (trackedEntity != nullptr) {
          const ELayer trackedLayer = trackedEntity->mVarDat.mLayerMask;
          if (trackedLayer != LAYER_Air && trackedLayer != LAYER_Sub) {
            mKeepLastAimLatch = true;
          }
        }
        const moho::math::Vector3f gunPos = mTargetPosData.GetTargetPosGun(false);
        mCachedAimPoint = moho::math::Vector3f{gunPos.x, gunPos.y, gunPos.z};
      } else {
        // Tracking with no live target: destroy immediately and skip layer/mesh.
        this->Destroy();
        PopOwnedTaskThreadTop(this);
        skipLayerAndMesh = true;
      }
    }

    if (!skipLayerAndMesh) {
      // Initial layer selection from map water level vs launch height (pos.y).
      const float currentHeight = launchTransform.pos_.y;
      STIMap* const mapData = SimulationRef->mMapData;
      // Added in our engine implementation (water bodies): the level at the
      // launch point.
      const float waterElevation = mapData->GetWaterElevationAt(launchTransform.pos_.x, launchTransform.pos_.z);
      const ELayer previousLayer = mVarDat.mLayerMask;

      if (!(waterElevation > currentHeight)) {
        mVarDat.mLayerMask = LAYER_Air;
        if (previousLayer != LAYER_Air) {
          const char* newLayerName = Entity::LayerToString(LAYER_Air);
          const char* oldLayerName = Entity::LayerToString(previousLayer);
          this->CallbackStr("OnLayerChange", &newLayerName, &oldLayerName);
        }
      } else {
        mBelowWater = true;
        mVarDat.mLayerMask = LAYER_Water;
        if (previousLayer != LAYER_Water) {
          const char* newLayerName = Entity::LayerToString(LAYER_Water);
          const char* oldLayerName = Entity::LayerToString(previousLayer);
          this->CallbackStr("OnLayerChange", &newLayerName, &oldLayerName);
        }
      }

      this->SetMesh(blueprint->Display.MeshBlueprint, nullptr, true);

      if (mBelowWater && mDestroyOnWater) {
        this->Destroy();
        PopOwnedTaskThreadTop(this);
      } else {
        this->RunScriptWithBool("OnCreate", mBelowWater);
      }

      // Camera-follow sync-vector push. When the blueprint marks this
      // projectile as camera-followed, queue one follow-transition record:
      // {previously-followed source entity id, this projectile's own id, follow
      // timeout}. Element type resolved as `moho::SCamFollowParams`
      // (`CameraImpl.h`) -- `moho::CWldSession::DoBeat` already
      // replays `SSyncData::mFollowCameras` through `CameraImpl::CameraFollow`,
      // which reads exactly these three fields in this same order
      // (`mCurrentEntityId`, `mTargetEntityId`, `mTargetTimeLeft`) and gates on
      // `mCurrentEntityId` still matching the client's live camera target
      // before switching to `mTargetEntityId`.
      //
      // Kept as is: every shipped blueprint that sets
      // `CameraFollowsProjectile` is a unit-fired special weapon, so a null
      // `sourceEntity` with this flag set never occurs in practice.
      if (blueprint->Display.CameraFollowsProjectile != 0) {
        SimulationRef->mSyncSerializeGroup0.push_back(
          SCamFollowParams{
            sourceEntity->id_,                      // mCurrentEntityId
            id_,                                    // mTargetEntityId
            blueprint->Display.CameraFollowTimeout, // mTargetTimeLeft
          }
        );
      }
    }
  }

#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
  void* Projectile::operator new(
    const std::size_t size
  )
  {
    void* const block = SimBlockLane::AllocateObject(size);
    SimBlockLane::SetNumber(block, SimBlockLane::Take());
    return block;
  }

  void Projectile::operator delete(
    void* const block,
    const std::size_t
  ) noexcept
  {
    if (block != nullptr) {
      SimBlockLane::Return(SimBlockLane::NumberOf(block));
      SimBlockLane::FreeObject(block);
    }
  }
#else
  void* Projectile::operator new(
    const std::size_t size
  )
  {
    return ::operator new(size);
  }

  void Projectile::operator delete(
    void* const block,
    const std::size_t
  ) noexcept
  {
    ::operator delete(block);
  }
#endif

  /**
   * Unlinks intrusive weak/broadcaster lanes owned by this projectile before member and base destructors run
   * (`InstanceCounter<Projectile>`'s -1 among them).
   */
  Projectile::~Projectile()
  {
    // Unlink the collided-entity weak ref. WeakPtr's destructor is trivial, so nothing unlinks it
    // automatically -- without this it dangles in the collided entity's weak-ref
    // chain and faults when that entity later traverses/destroys the chain. It is
    // unlinked first (reverse-declaration order), before the CAiTarget ref.
    mCollidedEntityWeak.UnlinkFromOwnerChain();
    mTargetPosData.targetEntity.UnlinkFromOwnerChain();
    mLauncherWeak.UnlinkFromOwnerChain();

    // `mImpactEventBroadcaster` detaches itself: it is a `WeakPtr` node now, so
    // MSVC emits its unlink after this body. The hand-written
    // `UnlinkImpactBroadcaster` call that used to close this body restated that
    // glue as source, over a `reinterpret_cast<WeakPtr<void>&>` reach-in into
    // the broadcaster's raw link pair.
  }

  /**
   * Returns this projectile pointer through the RTTI/downcast lane.
   */
  Projectile* Projectile::IsProjectile()
  {
    return this;
  }

  /**
   * Returns this projectile's owning army pointer lane.
   */
  CArmyImpl* Projectile::GetArmyOwner() const
  {
    return ArmyRef;
  }

  /**
   * Returns the resolved launcher entity from this projectile weak-launcher
   * lane.
   */
  Entity* Projectile::GetLauncherEntity() const
  {
    return mLauncherWeak.GetObjectPtr();
  }

  /**
   * Sets the projectile expiration tick to `mCurTick + round(seconds * 10.0f)`, not truncation.
   */
  void Projectile::SetLifetime(
    const float lifetimeSeconds
  )
  {
    const std::uint32_t lifetimeTicks = static_cast<std::uint32_t>(fa::RoundToInt(lifetimeSeconds * 10.0f));
    mLifetimeEnd = SimulationRef->mCurTick + lifetimeTicks;
  }

  /**
   * Added in our engine implementation: whether the unit, shield or projectile this one hit last tick no longer exists
   * or no longer collides. False for a hit on terrain or water.
   */
  bool Projectile::HitTargetIsGone()
  {
    switch (mImpactType) {
    case IMPACT_Invalid:
    case IMPACT_Terrain:
    case IMPACT_Water:
    case IMPACT_Air:
    case IMPACT_Underwater:
      return false;
    default:
      break;
    }
    Entity* const hit = mCollidedEntityWeak.GetObjectPtr();
    // The collision scripts aren't asked again: some of them act on the shot.
    return hit == nullptr || hit->mVarDat.mIsDead != 0u || hit->DestroyQueuedFlag != 0u ||
      hit->CollisionExtents == nullptr;
  }

  /**
   * Per-frame projectile update. If an impact is already pending (mImpactInterpolation >= 0) it detonates immediately
   * via Impact() and returns.
   */
  int Projectile::MotionTick()
  {
    // FAF FA-Binary-Patches #154 (Fix projectiles falling below zero): a
    // projectile whose current position is below height 0 -- off the map, where
    // there is no terrain to hit -- impacts now.
    if (
      SCFA_IsSimFixActive(EScfaSimFix::ProjectileImpactBelowZero) &&
      !SCFA_IsSimFixActive(EScfaSimFix::ProjectileMapEdgeCollision) && !(mVarDat.mCurTransform.pos_.y >= 0.0f)
    ) {
      this->Impact();
      return 1;
    }

    // Already impacting: detonate this tick and continue.
    if (mImpactInterpolation >= 0.0f) {
      if (!SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes) || !HitTargetIsGone()) {
        this->Impact();
        return 1;
      }
      // Added in our engine implementation: what it hit has gone since, so it flies on.
      mImpactInterpolation = -1.0f;
      mCollidedEntityWeak.Set(nullptr);
    }

    // A ground bounce queued last tick installs its reflected velocity now.
    if (mDirectAwayFromGround) {
      mVelocity = mGroundDirection;
      mDirectAwayFromGround = false;
    }

    // Snapshot the current world transform into a working VTransform, word for
    // word. The orientation used to be rebuilt through a four-argument `Quatf`
    // init because the lane was spelled `moho::Vector4f` -- (x,y,z,w) names
    // over the quaternion's (w,x,y,z) words -- and only that init kept the
    // scalar in lane 0.
    VTransform tran;
    tran.orient_ = mVarDat.mCurTransform.orient_;
    tran.pos_ = mVarDat.mCurTransform.pos_;

    // Advance mesh draw-scale by scale velocity (per-tick).
    const moho::math::Vector3f startVelocity = mVelocity;
    mVarDat.mScale.x += mScaleVelocity.x * kProjectileTickSeconds;
    mVarDat.mScale.y += mScaleVelocity.y * kProjectileTickSeconds;
    mVarDat.mScale.z += mScaleVelocity.z * kProjectileTickSeconds;

    LinkDirty(*SimulationRef);

    if (!mTrackTarget) {
      // --- Ballistic integration ---
      // Gravity acceleration (per-tick).
      mVelocity.x += mBallisticAcceleration.x * kProjectileTickSeconds;
      mVelocity.y += mBallisticAcceleration.y * kProjectileTickSeconds;
      mVelocity.z += mBallisticAcceleration.z * kProjectileTickSeconds;

      // Forward thrust: mAcceleration along the transform's forward axis
      // (derived from the orientation quaternion).
      const float qx = tran.orient_.x;
      const float qy = tran.orient_.y;
      const float qz = tran.orient_.z;
      const float qw = tran.orient_.w;
      const float accel = mAcceleration * kProjectileTickSeconds;
      const float forwardX = ((qz * qx) + (qw * qy)) * 2.0f;
      const float forwardY = ((qy * qz) - (qw * qx)) * 2.0f;
      const float forwardZ = 1.0f - (((qx * qx) + (qy * qy)) * 2.0f);
      mVelocity.x += forwardX * accel;
      mVelocity.y += forwardY * accel;
      mVelocity.z += forwardZ * accel;

      if (mVelocityAlign) {
        // Scaled by 0.0017453292 (deg -> rad per tick).
        moho::QuatFromVecRot(&tran.orient_, &mVelocity, mTurnRateDegrees * kProjectileTurnDegToRadPerTick);
      }
    } else {
      // --- Homing steering ---
      this->UpdateTracking(tran);

      const float qx = tran.orient_.x;
      const float qy = tran.orient_.y;
      const float qz = tran.orient_.z;
      const float qw = tran.orient_.w;
      const float accel = mAcceleration * kProjectileTickSeconds;
      mVelocity.x += (((qz * qx) + (qw * qy)) * 2.0f) * accel;
      mVelocity.y += (((qy * qz) - (qw * qx)) * 2.0f) * accel;
      mVelocity.z += (1.0f - (((qx * qx) + (qy * qy)) * 2.0f)) * accel;
    }

    if (mMaxSpeed != 0.0f) {
      ClampVectorToMaxLength(mVelocity, mMaxSpeed);
    }

    if (mStayUpright) {
      // Rebuild orientation to face the transform's forward vector while keeping
      // the world up-axis.
      const float qx = tran.orient_.x;
      const float qy = tran.orient_.y;
      const float qz = tran.orient_.z;
      const float qw = tran.orient_.w;
      const moho::math::Vector3f forward{
        ((qz * qx) + (qw * qy)) * 2.0f,
        ((qy * qz) - (qw * qx)) * 2.0f,
        1.0f - (((qx * qx) + (qy * qy)) * 2.0f),
      };
      tran.orient_ = moho::COORDS_Orient(forward);
    }

    // Advance position by the average of pre/post velocity over a half tick.
    tran.pos_.x += ((mVelocity.x + startVelocity.x) * kProjectileHalfTickBlend);
    tran.pos_.y += ((mVelocity.y + startVelocity.y) * kProjectileHalfTickBlend);
    tran.pos_.z += ((mVelocity.z + startVelocity.z) * kProjectileHalfTickBlend);

    // Local angular velocity spin.
    const float angX = mLocalAngularVelocity.x;
    const float angY = mLocalAngularVelocity.y;
    const float angZ = mLocalAngularVelocity.z;
    if (((angX * angX) + (angY * angY) + (angZ * angZ)) > 0.0f) {
      // For velocity-aligned / tracking / upright ordnance the spin axis is
      // reprojected onto a fixed local axis (forward for align/track, up for
      // upright) while keeping the original spin magnitude, then written back
      // into mLocalAngularVelocity (VecSetLengthTo scales `spinAxis` to the
      // length of the current mLocalAngularVelocity).
      const bool reproject = mVelocityAlign || mTrackTarget || mStayUpright;
      if (reproject) {
        moho::math::Vector3f spinAxis;
        if (mVelocityAlign || mTrackTarget) {
          spinAxis = moho::math::Vector3f{0.0f, 0.0f, 1.0f}; // local forward
        } else {
          spinAxis = moho::math::Vector3f{0.0f, 1.0f, 0.0f}; // local up (stay-upright)
        }
        moho::math::Vector3f rescaled{};
        (void)moho::VecSetLengthTo(&rescaled, &mLocalAngularVelocity, &spinAxis);
        mLocalAngularVelocity = rescaled;
      }

      // Build the per-tick spin quaternion from the (scaled) angular velocity
      // treated as an axis-angle vector.
      const moho::math::Vector3f spinAxisAngle{
        mLocalAngularVelocity.x * kProjectileTickSeconds,
        mLocalAngularVelocity.y * kProjectileTickSeconds,
        mLocalAngularVelocity.z * kProjectileTickSeconds,
      };
      moho::math::Quaternionf spin;
      moho::QuatFromAxisAngleVector(&spin, spinAxisAngle);

      // The new orientation is orientation * spin, the spin applied in the
      // projectile's own frame. Lane 0 is the scalar, which a sim checksum
      // needs.
      const moho::math::Quaternionf& o = tran.orient_;
      const float w = ((spin.w * o.w) - (spin.x * o.x) - (spin.y * o.y)) - (spin.z * o.z);
      const float x = ((spin.x * o.w) + (spin.z * o.y) + (o.x * spin.w)) - (spin.y * o.z);
      const float y = ((spin.y * o.w) + (spin.x * o.z) + (o.y * spin.w)) - (spin.z * o.x);
      const float z = ((spin.z * o.w) + (spin.y * o.x) + (o.z * spin.w)) - (spin.x * o.y);
      tran.orient_ = moho::math::Quaternionf{w, x, y, z};
    }

    // Underwater clamp: keep the projectile just below the surface.
    if (mStayUnderwater && mBelowWater) {
      STIMap* const mapData = SimulationRef->mMapData;
      const float waterElevation =
        mapData->GetWaterElevationAt(tran.pos_.x, tran.pos_.z); // Added in our engine implementation
      const float clampY = waterElevation - 0.0099999998f;
      if (!(clampY > tran.pos_.y)) {
        tran.pos_.y = clampY;
      }
    }

    this->SetPendingTransform(tran, 1.0f);
    this->CheckCollision();

    // Lifetime expiry: fuze in mid-air after the projectile outlives its timer.
    if (SimulationRef->mCurTick >= mLifetimeEnd && mImpactInterpolation < 0.0f) {
      mImpactInterpolation = 1.0f;
      mImpactPosition = mPendingTransform.pos_;
      mImpactType = static_cast<EImpactType>((mBelowWater ? 1 : 0) + 3);
    }

    if (dbg_Projectile) {
      CDebugCanvas* const canvas = SimulationRef->GetDebugCanvas();
      const moho::math::Quaternionf drawOrient{tran.orient_.x, tran.orient_.y, tran.orient_.z, tran.orient_.w};
      canvas->AddWireCoords(tran.pos_, drawOrient, 1.0f);
      if (mImpactInterpolation >= 0.0f) {
        canvas->AddLine(mImpactPosition, mVarDat.mCurTransform.pos_, 0xFF00FF00u);
        canvas->AddLine(mPendingTransform.pos_, mImpactPosition, 0xFFFF0000u);
        const moho::math::Quaternionf kIdentity{1.0f, 0.0f, 0.0f, 0.0f};
        canvas->AddWireCoords(mImpactPosition, kIdentity, 1.0f);
      } else {
        canvas->AddLine(mPendingTransform.pos_, mVarDat.mCurTransform.pos_, 0xFF00FF00u);
      }
    }

    // Terrain-bounce impact interpolation.
    if (mImpactInterpolation >= 0.0f) {
      float interp = mImpactInterpolation;
      if (mImpactType == IMPACT_Terrain) {
        const int groundTick = mGroundTick;
        const bool canBounce = groundTick < mBounceLimit;
        mGroundTick = groundTick + 1;
        if (canBounce) {
          // Reflect the velocity about the terrain normal and store the bounce
          // direction for next tick's mDirectAwayFromGround install.
          const moho::math::Vector3f normal =
            SimulationRef->mMapData->GetTerrainNormal(mImpactPosition.x, mImpactPosition.z);
          const float damp = mBounceVelocityDamping;
          const moho::math::Vector3f damped{
            mVelocity.x * damp,
            mVelocity.y * damp,
            mVelocity.z * damp,
          };
          const float twoDot = (((normal.y * damped.y) + (normal.z * damped.z)) + (normal.x * damped.x)) * 2.0f;
          mGroundDirection.x = damped.x - (normal.x * twoDot);
          mGroundDirection.y = damped.y - (normal.y * twoDot);
          mGroundDirection.z = damped.z - (normal.z * twoDot);

          // Nudge the impact position along the reflected (negated) velocity.
          // Minus, as the vector is multiplied by its inverse length next: an endless velocity gives a NaN there, and
          // `-` would let the compiler turn its sign.
          const moho::math::Vector3f awayDir{
            platform::Minus(mVelocity.x), platform::Minus(mVelocity.y), platform::Minus(mVelocity.z)
          };
          moho::math::Vector3f awayNorm{};
          (void)moho::NormalizeVectorInto(&awayNorm, awayDir);
          mImpactPosition.x += awayNorm.x * kProjectileHalfTickBlend;
          mImpactPosition.y += awayNorm.y * kProjectileHalfTickBlend;
          mImpactPosition.z += awayNorm.z * kProjectileHalfTickBlend;

          interp = interp * kProjectileBounceInterpDamp;
          mImpactInterpolation = -1.0f;
          mDirectAwayFromGround = true;
        }
      }

      const float pendingScale = (interp > 0.001f) ? (1.0f / interp) : 1000.0f;
      moho::math::Quaternionf lerped;
      // Both lanes are `moho::math::Quaternionf`; these used to be rebuilt lane by lane
      // against the old `moho::Vector4f` spelling of the same words.
      const moho::math::Quaternionf& currentOrient = mVarDat.mCurTransform.orient_;
      const moho::math::Quaternionf& pendingOrient = mPendingTransform.orient_;
      moho::QuatLERP(&pendingOrient, &currentOrient, &lerped, mImpactInterpolation);
      // `QuatLERP` blends all four lanes symmetrically, so its result carries
      // the same convention as the two inputs and is stored as it is. Rebuilding
      // it as `Quatf{lerped.x, lerped.y, lerped.z, lerped.w}` rotated the
      // quaternion by one lane; that predates the variable-data fold, since both
      // sides of that init were already `moho::math::Quaternionf`.
      tran.orient_ = lerped;
      tran.pos_ = mImpactPosition;
      this->SetPendingTransform(tran, pendingScale);
    }

    return 1;
  }

  /**
   * Impact/detonation handler. Fires the `OnImpact` script with the impact-type label, updates the launcher army's
   * shots-hit / shots-missed realtime stats.
   */
  void Projectile::Impact()
  {
    // The sea feels a shell, a bomb or a torpedo landing on or under the water (render only: the water simulation reads
    // it, nothing feeds back).
    // (Only where a renderer takes the events: headless and the server read nothing here, not even the damage.)
    if (
      SimWaterEventsEnabled() &&
      (mImpactType == IMPACT_Water || mImpactType == IMPACT_Underwater || mImpactType == IMPACT_ProjectileUnderwater ||
       mImpactType == IMPACT_UnitUnderwater)
    ) {
      float damage = mDamage;
      if (!(damage >= 1.0f)) {
        // (a type error outside a pcall if the projectile's object is not a table: asked only of a table)
        const LuaPlus::LuaObject damageData =
          mLuaObj.IsTable() ? mLuaObj.GetByName("DamageData") : LuaPlus::LuaObject();
        if (damageData.IsTable()) {
          const LuaPlus::LuaObject amount = damageData.GetByName("DamageAmount");
          if (amount.IsNumber()) {
            damage = static_cast<float>(amount.GetNumber());
          }
        }
      }
      const bool below = mImpactType != IMPACT_Water;
      // debris and sparks (a dying ship throws dozens, none with damage) are not shells
      if (damage >= 12.0f) {
        // a shell of the player's own side or an ally's is shown where it lands; an enemy's only where the player sees
        const Entity* const waterLauncher = mLauncherWeak.GetObjectPtr();
        SimWaterImpact(
          mImpactPosition.x,
          mImpactPosition.z,
          damage,
          below ? 0.5f : 1.0f,
          waterLauncher != nullptr ? waterLauncher->GetArmyIndex() : -1
        );
      }
    }

    // Resolve the launcher entity.
    Entity* const launcherEntity = mLauncherWeak.GetObjectPtr();

    // The collided-entity weak link.
    Entity* const collidedEntity = mCollidedEntityWeak.GetObjectPtr();

    // FIXME: this call is the wrong shape and every impact fails on it.
    // `LuaPCall` pushes that argument, and a default-constructed LuaObject has
    // no state to validate against, so `PushStack` throws
    // `state->l_G == m_state->m_state->l_G`: 10,960 "Error running OnImpact
    // script" warnings in a seventy-second run once units actually started
    // shooting.
    //
    // The obvious fix -- pass `collidedEntity->mLuaObj`, else a LuaObject built
    // on `mLuaObj.GetActiveState()` -- does silence all 10,960 of them, but it
    // must not land alone. Letting OnImpact scripts finally execute exposes a
    // weak-pointer lifetime bug underneath: `Projectile::~Projectile` ->
    // `CAiTarget::~CAiTarget` -> `CAiTarget::UnlinkEntityTargetRef` ->
    // `WeakPtr<Entity>::UnlinkFromOwnerChain` faulted reading a garbage chain
    // pointer (before `~WeakPtr` unlinked dying nodes), the sim stalls
    // back to `Game time 00:00:00`, and a clean 49-minute run becomes two
    // crashes. Fix the weak-pointer chain first, then restore the call shape.
    const char* impactTypeString = ENT_GetImpactTypeString(mImpactType);
    const char* impactArgs[] = {impactTypeString};

    // The third argument is the collided entity's own `CScriptObject::mLuaObj`.
    // When nothing was hit it
    // constructs a temporary `LuaObject` on this projectile's Lua state rather
    // than passing an unbound one, because `LuaPCall` pushes this argument and a
    // default-constructed LuaObject has no state to validate against --
    // `PushStack` then throws `state->l_G == m_state->m_state->l_G` and the
    // script never runs.
    LuaPlus::LuaObject impactObject;
    if (collidedEntity != nullptr) {
      impactObject = collidedEntity->mLuaObj;
    } else if (LuaPlus::LuaState* const scriptState = mLuaObj.GetActiveState(); scriptState != nullptr) {
      impactObject = LuaPlus::LuaObject(scriptState);
    }

    this->LuaPCall("OnImpact", impactArgs, &impactObject);

    // Target/army accounting: only when the projectile had a real target entity.
    // The gate reads the raw weak slot, not GetEntity(), so a
    // recon-blip target counts even without a source unit.
    Entity* const targetEntity = mTargetPosData.targetEntity.GetObjectPtr();
    if (targetEntity != nullptr) {
      // Launcher shots-hit / shots-missed realtime-stat accounting.
      if (launcherEntity != nullptr && launcherEntity->RealtimeStatsEnabled) {
        CArmyImpl* const launcherArmy = launcherEntity->ArmyRef;
        if (launcherArmy != nullptr) {
          CArmyStats* const stats = launcherArmy->GetArmyStats();
          fa::string statPath = fa::string("RealTimeStats_") + launcherEntity->GetUniqueName();
          const bool didHit = mTargetPosData.ImpactDidHitEntity(collidedEntity, mImpactType);
          statPath = statPath + (didHit ? "_Shots_Hit" : "_Shots_Missed");
          const std::int32_t delta = 1;
          (void)stats->UpdateUnitStat(statPath.c_str(), &delta);
        }
      }

      // Impact-event broadcaster dispatch by category.
      const bool didHit = mTargetPosData.ImpactDidHitEntity(collidedEntity, mImpactType);
      int eventCode;
      if (didHit) {
        eventCode = 0;
      } else if (
        mImpactType == IMPACT_Projectile || mImpactType == IMPACT_ProjectileUnderwater ||
        (collidedEntity != nullptr && (static_cast<std::uint32_t>(collidedEntity->id_) & 0xF0000000u) == 0x40000000u)
      ) {
        eventCode = 2;
      } else {
        eventCode = 1;
      }
      // Impact-event broadcaster fire: notify the single chained listener via
      // its slot-0 OnEvent with the selected code. The intrusive link->owner
      // downcast lives in GetListener().
      if (auto* const listener = mImpactEventBroadcaster.GetListener()) {
        listener->OnEvent(static_cast<EProjectileImpactEvent>(eventCode));
      }
    }

    // Reset impact state.
    mImpactPosition = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    // Unlink the collided-entity weak link from its owner chain.
    mCollidedEntityWeak.UnlinkFromOwnerChain();
    mImpactType = IMPACT_Invalid;
    mImpactInterpolation = kProjectileUnsetValue;
  }

  /**
   * Homing/tracking steering update. Resolves the aim point (live gun position, optionally lead-predicted; fires
   * `OnLostTarget` and disables tracking when the target is gone).
   */
  void Projectile::UpdateTracking(
    VTransform& trn
  )
  {

    if (mTargetPosData.HasTarget()) {
      // Live target: cache the current gun-aim world position.
      mCachedAimPoint = mTargetPosData.GetTargetPosGun(false);
    } else {
      // Target lost: fire OnLostTarget once, then continue steering toward the last
      // cached aim only if the "keep last aim" latch is set; otherwise abort this
      // tick.
      if (mTrackTarget) {
        this->CallbackStr("OnLostTarget");
        mTrackTarget = false;
      }
      if (!mKeepLastAimLatch) {
        return;
      }
    }

    STIMap* const mapData = SimulationRef->mMapData;
    moho::math::Vector3f aim = mCachedAimPoint;

    // Lead-target prediction. Only when lead-target is enabled and the projectile
    // has positive top speed. One Newton refinement of the intercept lead-time:
    // both lead terms project from the ORIGINAL aim; only the time-of-flight
    // estimate is refined (t1 -> t2).
    if (mLeadTarget && mMaxSpeed > 0.0f && mTargetPosData.HasTarget()) {
      // The raw weak slot, not GetEntity(), is the object whose
      // GetVelocity is read.
      Entity* const targetEntity = mTargetPosData.targetEntity.GetObjectPtr();
      if (targetEntity != nullptr) {
        const moho::math::Vector3f targetVelocity = targetEntity->GetVelocity(); // vtable slot 15
        // The reciprocal of the per-tick speed is formed once and multiplied
        // in; there is no separate positive-speed guard.
        const float inversePerTickSpeed = 1.0f / (mMaxSpeed * kProjectileTickSeconds);
        const moho::math::Vector3f aim0 = aim;
        const moho::math::Vector3f& projectilePos = trn.pos_;

        const auto leadAt = [&](const moho::math::Vector3f& fromPoint) {
          const float dx = projectilePos.x - fromPoint.x;
          const float dy = projectilePos.y - fromPoint.y;
          const float dz = projectilePos.z - fromPoint.z;
          // (dx² + dz²) + dy².
          const float t = std::sqrt(((dx * dx) + (dz * dz)) + (dy * dy)) * inversePerTickSpeed;
          return moho::math::Vector3f{
            aim0.x + targetVelocity.x * t,
            aim0.y + targetVelocity.y * t,
            aim0.z + targetVelocity.z * t,
          };
        };

        const moho::math::Vector3f predicted = leadAt(aim0); // t1 = |P - aim0| / speed
        aim = leadAt(predicted);                      // t2 = |P - predicted| / speed
      }
    }

    // Underwater aim clamp: keep the aim point just below the surface.
    if (mStayUnderwater) {
      const float waterElevation = mapData->GetWaterElevationAt(aim.x, aim.z); // Added in our engine implementation
      const float clampY = waterElevation - 0.25f;
      if (!(clampY > aim.y)) {
        aim.y = clampY;
      }
    }

    // Steering direction from current position (trn.pos_) to the aim point.
    moho::math::Vector3f steer{
      aim.x - trn.pos_.x,
      aim.y - trn.pos_.y,
      aim.z - trn.pos_.z,
    };

    // While held underwater, a steer pointing behind the current forward axis
    // loses its vertical component.
    if (mStayUnderwater && mBelowWater) {
      const moho::math::Quaternionf& q = trn.orient_;
      const float forwardX = ((q.w * q.y) + (q.z * q.x)) * 2.0f;
      const float forwardY = ((q.z * q.y) - (q.w * q.x)) * 2.0f;
      const float forwardZ = 1.0f - (((q.y * q.y) + (q.x * q.x)) * 2.0f);
      const float facing = ((forwardX * steer.x) + (forwardZ * steer.z)) + (forwardY * steer.y);
      if (0.0f > facing) {
        steer.y = 0.0f;
      }
    }

    // Zig-zag jitter: only when attributes enable it. A negative attribute
    // value means "inherit from the blueprint".
    float maxZigZag = mAttributes.mMaxZigZag;
    if (maxZigZag < 0.0f) {
      maxZigZag = mAttributes.mBlueprint->Physics.MaxZigZag;
    }
    if (maxZigZag > 0.0f) {
      float zigZagFrequency = mAttributes.mZigZagFrequency;
      if (zigZagFrequency < 0.0f) {
        zigZagFrequency = mAttributes.mBlueprint->Physics.ZigZagFrequency;
      }
      if (zigZagFrequency > 0.0f) {
        // Re-roll the random offset every FloorSecondsToTicks(frequency) ticks.
        const std::uint32_t curTick = SimulationRef->mCurTick;
        if (mZigZagNextTick <= static_cast<std::int32_t>(curTick)) {
          CRandomStream* const rng = SimulationRef->mRngState;
          mZigZagRandomOffset.x = rng->FRand(-maxZigZag, maxZigZag);
          mZigZagRandomOffset.y = rng->FRand(-maxZigZag, maxZigZag);
          mZigZagRandomOffset.z = rng->FRand(-maxZigZag, maxZigZag);
          mZigZagNextTick = static_cast<std::int32_t>(curTick) + FloorSecondsToTicks(zigZagFrequency);
        }

        // Blend factor from the distance still to travel. |aim - pos| is
        // recomputed from the aim point (not from `steer`, whose Y the
        // underwater block above may have zeroed), summed (dx² + dz²) + dy².
        const float aimDx = aim.x - trn.pos_.x;
        const float aimDy = aim.y - trn.pos_.y;
        const float aimDz = aim.z - trn.pos_.z;
        const float distToAim = std::sqrt(((aimDx * aimDx) + (aimDz * aimDz)) + (aimDy * aimDy));
        float blend = distToAim / maxZigZag;
        if (blend >= 1.0f) {
          blend = 1.0f;
        }

        // Jittered aim point = pos + normalize(steer)*mMaxSpeed + rndOffset*blend,
        // with the vertical clamped above terrain (+0.5) and, unless underwater,
        // above the water surface (+0.5).
        moho::math::Vector3f steerDir{};
        (void)moho::NormalizeVectorInto(&steerDir, steer);

        const float jitteredX = (trn.pos_.x + steerDir.x * mMaxSpeed) + mZigZagRandomOffset.x * blend;
        const float jitteredZ = (trn.pos_.z + steerDir.z * mMaxSpeed) + mZigZagRandomOffset.z * blend;
        const float baseY = trn.pos_.y + steerDir.y * mMaxSpeed;
        float jitteredY = baseY + mZigZagRandomOffset.y * blend;

        CHeightField* const heightField = mapData->mHeightField.get();
        const float groundLimit = heightField->GetElevation(jitteredX, jitteredZ) + 0.5f;
        // `fcompi baseY, groundLimit; jbe -> baseY`, so the floor is min(baseY,
        // groundLimit) (NaN keeps baseY): the jitter may not push below the
        // ground unless the base already is.
        const float groundClampedBase = (baseY > groundLimit) ? groundLimit : baseY;
        if (jitteredY < groundClampedBase) {
          jitteredY = groundClampedBase;
        }
        if (!mStayUnderwater) {
          const float waterLine =
            mapData->GetWaterElevationAt(jitteredX, jitteredZ); // Added in our engine implementation
          const float waterLimit = waterLine + 0.5f;
          const float waterClampedBase = (baseY > waterLimit) ? waterLimit : baseY;
          if (jitteredY < waterClampedBase) {
            jitteredY = waterClampedBase;
          }
        }

        steer.x = jitteredX - trn.pos_.x;
        steer.y = jitteredY - trn.pos_.y;
        steer.z = jitteredZ - trn.pos_.z;
      }
    }

    // Turn the transform orientation toward the steering direction, at most
    // mTurnRateDegrees per tick.
    moho::QuatFromVecRot(&trn.orient_, &steer, mTurnRateDegrees * kProjectileTurnDegToRadPerTick);

    // Underwater orientation flatten: when ascending toward the surface, clip the
    // forward vector so it only rises up to the water plane, then rebuild the
    // orientation from the clipped forward. Only runs while underwater; the base
    // QuatFromVecRot steering above is applied unconditionally.
    if (mStayUnderwater && mBelowWater) {
      // Forward vector = R(orient) * (0,0,1).
      const float qw = trn.orient_.w;
      const float qx = trn.orient_.x;
      const float qy = trn.orient_.y;
      const float qz = trn.orient_.z;
      const float forwardX = ((qw * qy) + (qz * qx)) * 2.0f;
      const float forwardY = ((qz * qy) - (qw * qx)) * 2.0f;
      const float forwardZ = 1.0f - (((qy * qy) + (qx * qx)) * 2.0f);

      // Only flatten while pointing upward.
      if (forwardY > 0.0f) {
        const float waterLine =
          mapData->GetWaterElevationAt(trn.pos_.x, trn.pos_.z); // Added in our engine implementation
        const float t = (waterLine - trn.pos_.y) / forwardY;
        // Only when the surface is reached within one forward unit.
        if (t < 1.0f) {
          moho::math::Vector3f clippedForward{forwardX, forwardY * t, forwardZ};
          const float lenSq = ((clippedForward.z * clippedForward.z) + (clippedForward.y * clippedForward.y)) +
            (clippedForward.x * clippedForward.x);
          if (!(1.0e-6f > lenSq)) {
            // Normalize the clipped forward in place
            // (moho::math::Vector3f::Normalize) and orient along it.
            (void)clippedForward.Normalize();
            trn.orient_ = moho::COORDS_Orient(clippedForward);
          } else {
            // Degenerate clipped forward -- orient along the current
            // orientation's up axis (rotation column 1).
            const float upX = ((qy * qx) - (qz * qw)) * 2.0f;
            const float upY = 1.0f - (((qz * qz) + (qx * qx)) * 2.0f);
            const float upZ = ((qy * qz) + (qw * qx)) * 2.0f;
            trn.orient_ = moho::COORDS_Orient(moho::math::Vector3f{upX, upY, upZ});
          }
        }
      }
    }

    if (mVelocityAlign) {
      const float qx = trn.orient_.x;
      const float qy = trn.orient_.y;
      const float qz = trn.orient_.z;
      const float qw = trn.orient_.w;
      const moho::math::Vector3f forward{
        ((qz * qx) + (qw * qy)) * 2.0f,
        ((qy * qz) - (qw * qx)) * 2.0f,
        1.0f - (((qx * qx) + (qy * qy)) * 2.0f),
      };
      mVelocity = ProjectVectorOntoAxisLocal(forward, mVelocity);
    }
  }

  /**
   * Per-tick collision pass over the segment swept from the current world position (Position) to the pending position
   * (mPendingTransform.pos_).
   */
  void Projectile::CheckCollision()
  {

    // Swept segment this tick: current world position -> pending position.
    const moho::math::Vector3f& curPos = mVarDat.mCurTransform.pos_;
    const moho::math::Vector3f& nextPos = mPendingTransform.pos_;

    const moho::math::Segment3f segment = moho::math::MakeSegment3fFromEndpoints(curPos, nextPos);
    // Distance travelled this tick = segment half-extent * 2.0.
    const float distMoved = segment.Extent * 2.0f;

    STIMap* const mapData = SimulationRef->mMapData;
    float waterElevation = -10000.0f;

    // --- Surface pass: water crossing, terrain hit, then the layer change ---
    // A projectile with CollideSurface=false never reaches it, which keeps the
    // scripted build/nuke-effect dummy projectiles (UEFBuild01,
    // UEFNukeFlavorPlume01, ...) alive while they skim or lift off the ground.
    if (mCollideSurface) {
      enum class EWaterCrossing : std::uint8_t
      {
        None,
        Enter,
        Exit,
      };
      EWaterCrossing crossing = EWaterCrossing::None;
      // Along-line distance to the water crossing; stays 0 when the plane test
      // misses, and is what a terrain hit must beat to cancel the layer change.
      float waterCrossingDistance = 0.0f;

      // Added in our engine implementation (water bodies): the level where the
      // step ends.
      if (mapData->mWaterEnabled || mapData->HasWaterBodies()) {
        waterElevation = mapData->GetWaterElevationAt(nextPos.x, nextPos.z);
        if (mBelowWater) {
          if (nextPos.y > waterElevation) {
            crossing = EWaterCrossing::Exit;
          }
        } else if (waterElevation > nextPos.y) {
          crossing = EWaterCrossing::Enter;
        }
      }

      if (crossing != EWaterCrossing::None) {
        // An unbounded line from curPos along the normalized step against the y
        // == waterElevation plane.
        moho::math::Vector3f stepDirection{};
        const moho::math::Vector3f step{nextPos.x - curPos.x, nextPos.y - curPos.y, nextPos.z - curPos.z};
        (void)NormalizeVectorInto(&stepDirection, step);
        const GeomLine3 waterLine{
          moho::math::Vector3f(curPos.x, curPos.y, curPos.z),
          moho::math::Vector3f(stepDirection.x, stepDirection.y, stepDirection.z),
          scfa::nInf,
          scfa::pInf,
        };
        const VecDist waterPlane{moho::math::Vector3f(0.0f, 1.0f, 0.0f), waterElevation};
        CGeomHitResult waterHit{scfa::NaN, 0.0f};
        const moho::math::Vector3f planeHit = PlaneIntersection(waterLine, waterPlane, &waterHit);
        if (IsValidVector3f(moho::math::Vector3f{planeHit.x, planeHit.y, planeHit.z})) {
          waterCrossingDistance = waterHit.distance;
          if (mDestroyOnWater) {
            mImpactPosition = moho::math::Vector3f{planeHit.x, planeHit.y, planeHit.z};
            mImpactInterpolation = waterHit.distance / (segment.Extent * 2.0f);
            mImpactType = IMPACT_Water;
          }
        } else if (mDestroyOnWater) {
          mImpactPosition = curPos;
          mImpactInterpolation = 0.0f;
          mImpactType = IMPACT_Water;
        }
      }

      // The terrain line starts at the segment's own first endpoint, Origin -
      // Direction*Extent, rebuilt from the midpoint form -- not at curPos,
      // which differs from it in the low bits.
      const GeomLine3 terrainLine{
        moho::math::Vector3f(
          segment.Origin.x - (segment.Direction.x * segment.Extent),
          segment.Origin.y - (segment.Direction.y * segment.Extent),
          segment.Origin.z - (segment.Direction.z * segment.Extent)
        ),
        moho::math::Vector3f(segment.Direction.x, segment.Direction.y, segment.Direction.z),
        0.0f,
        distMoved,
      };
      CGeomHitResult terrainHit{scfa::NaN, scfa::NaN};
      CHeightField* const heightField = mapData->mHeightField.get();
      const moho::math::Vector3f hitPoint = heightField->Intersection(terrainLine, &terrainHit);

      bool terrainBeforeWater = false;
      if (IsValidVector3f(moho::math::Vector3f{hitPoint.x, hitPoint.y, hitPoint.z})) {
        // Record when there is no hit yet or this one is closer than the stored
        // one.
        if (mImpactInterpolation < 0.0f || (mImpactInterpolation * distMoved) > terrainHit.distance) {
          mImpactInterpolation = terrainHit.distance / distMoved;
          mImpactPosition = moho::math::Vector3f{hitPoint.x, hitPoint.y, hitPoint.z};
          mImpactType = IMPACT_Terrain;
          // (an unordered compare also counts).
          terrainBeforeWater = !(terrainHit.distance > waterCrossingDistance);
        }
      } else if (SCFA_IsSimFixActive(EScfaSimFix::ProjectileMapEdgeCollision)) {
        // FAF FA-Binary-Patches #180 (section/Fixes/ProjectileMapEdgeCollision.cpp,
        // entered from FixCollisions' terrain miss): Intersection finds no
        // terrain outside the map, so the terrain counts as extending outwards
        // from the map edge. GetElevation clamps its samples to the grid, so
        // outside the map it returns the height of the nearest edge point.
        // A NaN x or z counts as outside (`comiss; jb`).
        const float maxX = static_cast<float>(heightField->width - 1);
        const float maxZ = static_cast<float>(heightField->height - 1);
        if (!(nextPos.x >= 0.0f) || !(nextPos.z >= 0.0f) || nextPos.x > maxX || nextPos.z > maxZ) {
          const float edgeElevation = heightField->GetElevation(nextPos.x, nextPos.z);
          if (edgeElevation > nextPos.y) {
            // Fraction of the segment where it crosses the edge height; 0 when
            // it started at or below it.
            float fraction = 0.0f;
            if (curPos.y > edgeElevation) {
              fraction = (curPos.y - edgeElevation) / (curPos.y - nextPos.y);
            }
            // Only replaces a queued impact that comes later along the segment
            // (a NaN interpolation is kept).
            if (mImpactInterpolation < 0.0f || mImpactInterpolation > fraction) {
              mImpactInterpolation = fraction;
              mImpactPosition = moho::math::Vector3f{
                (nextPos.x - curPos.x) * fraction + curPos.x,
                edgeElevation,
                (nextPos.z - curPos.z) * fraction + curPos.z,
              };
              // Joins the terrain hit at SPLICE: IMPACT_Terrain, then the hit
              // distance against the water crossing.
              mImpactType = IMPACT_Terrain;
              terrainBeforeWater = !((fraction * distMoved) > waterCrossingDistance);
            }
          }
        }
      }

      // The layer change runs last, and not at all when the projectile struck
      // the ground before reaching the water.
      if (crossing != EWaterCrossing::None && !terrainBeforeWater) {
        if (crossing == EWaterCrossing::Enter) {
          this->SetCurrentLayer(LAYER_Water);
          mBelowWater = true;
          this->CallbackStr("OnEnterWater");
        } else {
          this->SetCurrentLayer(LAYER_Air);
          mBelowWater = false;
          this->CallbackStr("OnExitWater");
        }
      }
    }

    // --- Branch C: explicit homing-target collision ---
    // Only for a target entity that is itself a projectile (vtable slot 6 /
    // == IsProjectile) and carries no collision extents (CollisionExtents
    // == null).
    if (mDoCollision) {
      Entity* const target = mTargetPosData.GetEntity();
      if (target != nullptr && target->IsProjectile() != nullptr && target->CollisionExtents == nullptr) {
        moho::math::Vector3f closestOnSegment;
        const float distSq =
          moho::math::SquaredDistanceVector3Segment3(target->mVarDat.mCurTransform.pos_, segment, closestOnSegment);

        const moho::math::Vector3f targetVelocity = target->GetVelocity();
        const float hitRadiusSq = (targetVelocity.x * targetVelocity.x) + (targetVelocity.y * targetVelocity.y) +
          (targetVelocity.z * targetVelocity.z) + 0.5f;

        if (distSq <= hitRadiusSq && RunProjectileOnCollisionCheckScript(target, this)) {
          // The query's closest point on the segment (GetClosestPoint1), read
          // once the script agrees. Fraction of the segment consumed at the
          // closest point: |closest - curPos| / |nextPos - curPos|, clamped to
          // [0, 1].
          const float toClosestSq = ((closestOnSegment.x - curPos.x) * (closestOnSegment.x - curPos.x)) +
            ((closestOnSegment.y - curPos.y) * (closestOnSegment.y - curPos.y)) +
            ((closestOnSegment.z - curPos.z) * (closestOnSegment.z - curPos.z));
          const float spanSq = ((nextPos.x - curPos.x) * (nextPos.x - curPos.x)) +
            ((nextPos.y - curPos.y) * (nextPos.y - curPos.y)) + ((nextPos.z - curPos.z) * (nextPos.z - curPos.z));
          float fraction = std::sqrt(toClosestSq / spanSq);
          // `fld1; fcomip; jbe -> 1.0`, so NaN -> 1.0.
          fraction = (1.0f > fraction) ? fraction : 1.0f;
          if (fraction < 0.0f) {
            fraction = 0.0f;
          }

          // The impact position is the pending position; the closest point only
          // feeds the fraction.
          mImpactPosition = nextPos;
          mCollidedEntityWeak.Set(target);
          mImpactInterpolation = fraction;
          mImpactType = IMPACT_Projectile;
        }

        // Every exit of the homing-target test (miss, script veto, hit) leaves
        // CheckCollision; neither the entity sweep nor the detonate-height band
        // runs.
        return;
      }
    }

    // --- Branch D: swept-entity collision ---
    // The entity gather goes through the sim's occupation grid (Sim::mOGrid).
    // Query flags 0x0D00 = Unit | Entity | Projectile.
    if (mDoCollision) {
      COGrid* const oGrid = SimulationRef->mOGrid;
      constexpr auto kProjectileCollisionMask =
        static_cast<EEntityType>(ENTITYTYPE_Unit | ENTITYTYPE_Entity | ENTITYTYPE_Projectile);
      Entity* const launcherEntity = mLauncherWeak.GetObjectPtr();

      if (distMoved < 0.01f) {
        // Short move: sphere gather at the current position, radius 1.0. First
        // confirmed hit wins and the pass ends immediately.
        moho::math::Sphere3f querySphere{};
        querySphere.Center = moho::math::Vector3f(curPos.x, curPos.y, curPos.z);
        querySphere.Radius = 1.0f;

        scfa::core::FastVectorN<CollisionResult, 10> results{};
        oGrid->ForAllEntitiesIterator(results, kProjectileCollisionMask, querySphere);

        for (const CollisionResult& result : results) {
          Entity* const candidate = result.sourceEntity;

          Entity* const candidateIfUnit = (candidate->IsUnit() != nullptr) ? candidate : nullptr;
          if (candidateIfUnit == launcherEntity) {
            continue;
          }
          // Skip self.
          if (candidate == this) {
            continue;
          }
          // Skip once an earlier hit has already been recorded this pass (so a
          // NaN interpolation also skips).
          if (!(0.0f > mImpactInterpolation)) {
            continue;
          }
          if (RunProjectileOnCollisionCheckScript(candidate, this)) {
            mImpactInterpolation = 0.0f;
            mImpactPosition = curPos;
            mCollidedEntityWeak.Set(candidate);
            mImpactType = ENT_GetImpactType(SimulationRef, candidate, curPos);
            return;
          }
        }
      } else {
        // Long move: line sweep over the segment extended 1% at each end (FAF's
        // patch). Records the earliest confirmed hit across all results (no
        // early-out). The collided-entity weak link is unlinked and zeroed
        // before the sweep.
        mCollidedEntityWeak.UnlinkFromOwnerChain();
        // 0x3C23D70B, one ulp above the float nearest 0.01.
        constexpr float kLineSweepExtension = 0x1.47ae16p-7f;
        const moho::math::Vector3f delta{nextPos.x - curPos.x, nextPos.y - curPos.y, nextPos.z - curPos.z};
        const moho::math::Vector3f lineStart(
          curPos.x - delta.x * kLineSweepExtension,
          curPos.y - delta.y * kLineSweepExtension,
          curPos.z - delta.z * kLineSweepExtension
        );
        const moho::math::Vector3f lineEnd(
          nextPos.x + delta.x * kLineSweepExtension,
          nextPos.y + delta.y * kLineSweepExtension,
          nextPos.z + delta.z * kLineSweepExtension
        );

        Entity* const homingTarget = mTargetPosData.GetEntity();
        CArmyImpl* const projectileArmy = ArmyRef;

        scfa::core::FastVectorN<EntityLineCollision, 10> results{};
        oGrid->GetEntityCollisionsInLine(results, lineStart, lineEnd);

        for (const EntityLineCollision& result : results) {
          Entity* const candidate = result.entity;

          // The homing target goes straight to the earliest-hit test. FAF's
          // patch jumps over the stock filter that, once something had been
          // hit, let only the collided unit's own shield through.
          if (candidate != homingTarget) {
            // Filter C: skip the launcher unit.
            if (launcherEntity != nullptr && candidate->IsUnit() != nullptr && candidate == launcherEntity) {
              continue;
            }
            // Filter D: skip self.
            if (candidate == this) {
              continue;
            }
            // Filter E: a child projectile only collides with ENEMY air-layer
            // candidates (skips friendly air units).
            if (mIsChildProjectile && projectileArmy != nullptr && candidate->mVarDat.mLayerMask == LAYER_Air) {
              if (!projectileArmy->IsEnemy(static_cast<std::uint32_t>(candidate->GetArmyIndex()))) {
                continue;
              }
            }
          }

          // Earliest-hit guard: proceed when there is no hit yet, or this
          // candidate is closer along the swept line. Both compares are
          // `ja`-style, so a NaN interpolation skips.
          if (!(0.0f > mImpactInterpolation) && !((mImpactInterpolation * distMoved) > result.distanceFromLineStart)) {
            continue;
          }

          if (RunProjectileOnCollisionCheckScript(candidate, this)) {
            mImpactInterpolation = (distMoved != 0.0f) ? (result.distanceFromLineStart / distMoved) : 0.0f;
            mImpactPosition = moho::math::Vector3f{result.position.x, result.position.y, result.position.z};
            mCollidedEntityWeak.Set(candidate);
            mImpactType = ENT_GetImpactType(SimulationRef, candidate, curPos);
          }
        }
      }
    }

    // --- Branch E: terrain height-field elevation / detonate-height ---
    // Detonates the projectile when the swept segment crosses a proximity band
    // above/below the effective surface (the higher of terrain elevation and water
    // level). Above-band fires while ascending, the below-band while descending.
    // The detonate distances come from the projectile attributes, falling back to
    // the blueprint's Physics.DetonateAboveHeight / DetonateBelowHeight when the
    // attribute is the -1 sentinel.
    {
      CHeightField* const heightField = mapData->mHeightField.get();
      const float groundElevation = heightField->GetElevation(nextPos.x, nextPos.z);

      // Effective surface = max(terrain, water).
      const float surfaceY = (waterElevation > groundElevation) ? waterElevation : groundElevation;
      const float heightAboveSurface = nextPos.y - surfaceY;

      // Resolve detonate distances with the -1 sentinel -> blueprint fallback.
      float detonateAbove = mAttributes.mDetonateAboveHeight;
      if (detonateAbove < 0.0f) {
        detonateAbove = mAttributes.mBlueprint->Physics.DetonateAboveHeight;
      }
      float detonateBelow = mAttributes.mDetonateBelowHeight;
      if (detonateBelow < 0.0f) {
        detonateBelow = mAttributes.mBlueprint->Physics.DetonateBelowHeight;
      }

      const float dy = nextPos.y - curPos.y;
      bool detonated = false;
      float fraction = 0.0f;

      // Below band: active while descending and within detonateBelow of the
      // surface. Crossing fraction solved against ground.
      if (detonateBelow > 0.0f && detonateBelow > heightAboveSurface && dy < 0.0f) {
        fraction = (detonateBelow + groundElevation - curPos.y) / dy;
        detonated = true;
      } else if (detonateAbove > 0.0f && heightAboveSurface > detonateAbove && dy > 0.0f) {
        // Above band: active while ascending once the projectile has risen past
        // detonateAbove of the surface.
        fraction = (detonateAbove + groundElevation - curPos.y) / dy;
        detonated = true;
      }

      if (detonated) {
        // `comiss 1.0, fraction` keeps the fraction only when ordered and below
        // 1.0, so NaN -> 1.0.
        fraction = (1.0f > fraction) ? fraction : 1.0f;
        if (fraction < kProjectileTickSeconds) {
          fraction = kProjectileTickSeconds;
        }
        mImpactInterpolation = fraction;
        mImpactPosition = moho::math::Vector3f{
          curPos.x + (nextPos.x - curPos.x) * fraction,
          curPos.y + dy * fraction,
          curPos.z + (nextPos.z - curPos.z) * fraction,
        };
        mImpactType = IMPACT_Air;
      }
    }
  }

  /**
   * Reads owner `Sim` pointer from archive payload, allocates one projectile object through the archive ctor lane, and
   * publishes it as unowned construct output.
   */
  void Projectile::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    Sim* sim = nullptr;
    const scfa::RRef owner{};
    archive.ReadPointer(&sim, &owner);
    result.SetUnowned(scfa::MakeRRef(new Projectile(sim)), 0u);
  }

  /**
   * Restores projectile runtime state from archive payload, including base
   * entity lanes, physics vectors, impact state, weak links, and attributes.
   */
  void Projectile::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    archive->Read(scfa::RTypeOf<moho::Entity>(), this, ownerRef);
    archive->Read(
      scfa::RTypeOf<moho::ManyToOneBroadcaster_EProjectileImpactEvent>(), &mImpactEventBroadcaster, ownerRef
    );
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mLauncherWeak, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mVelocity, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mLocalAngularVelocity, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mScaleVelocity, ownerRef);

    archive->ReadFloat(&mImpactInterpolation);
    archive->ReadBool(&mCollideSurface);
    archive->ReadBool(&mDoCollision);
    archive->ReadBool(&mTrackTarget);
    archive->ReadBool(&mVelocityAlign);
    archive->ReadBool(&mStayUpright);
    archive->ReadBool(&mLeadTarget);
    archive->ReadBool(&mStayUnderwater);
    archive->ReadBool(&mDestroyOnWater);

    archive->ReadFloat(&mTurnRateDegrees);
    archive->ReadFloat(&mMaxSpeed);
    archive->ReadFloat(&mAcceleration);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mBallisticAcceleration, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mCachedAimPoint, ownerRef);
    archive->ReadBool(&mKeepLastAimLatch);

    archive->ReadFloat(&mDamage);
    archive->ReadFloat(&mDamageRadius);
    archive->ReadString(&mDamageTypeName);

    archive->Read(scfa::RTypeOf<moho::CAiTarget>(), &mTargetPosData, ownerRef);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mImpactPosition, ownerRef);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mCollidedEntityWeak, ownerRef);

    archive->ReadUInt(&mLifetimeEnd);
    archive->ReadBool(&mBelowWater);
    archive->ReadInt(&mBounceLimit);
    archive->ReadInt(&mGroundTick);
    archive->ReadBool(&mDirectAwayFromGround);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mGroundDirection, ownerRef);
    archive->ReadFloat(&mBounceVelocityDamping);
    archive->ReadInt(&mZigZagNextTick);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mZigZagRandomOffset, ownerRef);
    archive->Read(scfa::RTypeOf<moho::CProjectileAttributes>(), &mAttributes, ownerRef);
    archive->ReadBool(&mIsChildProjectile);

    // Added in our engine implementation (replay keyframes): not in a saved game, whose
    // projectile that was about to impact (mImpactInterpolation) tells OnImpact the default type
    // instead of what it hit.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      int impactType = 0;
      archive->ReadInt(&impactType);
      mImpactType = static_cast<EImpactType>(impactType);

      std::uint64_t saved = 0;
      archive->ReadUInt64(&saved);
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      SimBlockLane::SetNumber(this, saved);
      SimBlockLane::NoteUsed(saved);
#else
      SIM_NoteKeyframeBlock(saved, this);
#endif
    }
  }

  /**
   * Serializes projectile runtime state to archive payload, including base
   * entity lanes, physics vectors, impact state, weak links, and attributes.
   */
  void Projectile::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SCFA_ASSERT(archive != nullptr);
    if (!archive) {
      return;
    }

    const scfa::RRef ownerRef{};

    archive->Write(scfa::RTypeOf<moho::Entity>(), this, ownerRef);
    archive->Write(
      scfa::RTypeOf<moho::ManyToOneBroadcaster_EProjectileImpactEvent>(), &mImpactEventBroadcaster, ownerRef
    );
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mLauncherWeak, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mVelocity, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mLocalAngularVelocity, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mScaleVelocity, ownerRef);

    archive->WriteFloat(mImpactInterpolation);
    archive->WriteBool(mCollideSurface);
    archive->WriteBool(mDoCollision);
    archive->WriteBool(mTrackTarget);
    archive->WriteBool(mVelocityAlign);
    archive->WriteBool(mStayUpright);
    archive->WriteBool(mLeadTarget);
    archive->WriteBool(mStayUnderwater);
    archive->WriteBool(mDestroyOnWater);

    archive->WriteFloat(mTurnRateDegrees);
    archive->WriteFloat(mMaxSpeed);
    archive->WriteFloat(mAcceleration);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mBallisticAcceleration, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mCachedAimPoint, ownerRef);
    archive->WriteBool(mKeepLastAimLatch);

    archive->WriteFloat(mDamage);
    archive->WriteFloat(mDamageRadius);
    archive->WriteString(const_cast<fa::string*>(&mDamageTypeName));

    archive->Write(scfa::RTypeOf<moho::CAiTarget>(), &mTargetPosData, ownerRef);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mImpactPosition, ownerRef);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mCollidedEntityWeak, ownerRef);

    archive->WriteUInt(mLifetimeEnd);
    archive->WriteBool(mBelowWater);
    archive->WriteInt(mBounceLimit);
    archive->WriteInt(mGroundTick);
    archive->WriteBool(mDirectAwayFromGround);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mGroundDirection, ownerRef);
    archive->WriteFloat(mBounceVelocityDamping);
    archive->WriteInt(mZigZagNextTick);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mZigZagRandomOffset, ownerRef);
    archive->Write(scfa::RTypeOf<moho::CProjectileAttributes>(), &mAttributes, ownerRef);
    archive->WriteBool(mIsChildProjectile);

    // Added in our engine implementation (replay keyframes): see
    // MemberDeserialize.
    if (gSimExactArchive.load(std::memory_order_relaxed)) {
      archive->WriteInt(static_cast<int>(mImpactType));
#if SCFA_ARCH_64BIT // order/threads-and-memory#memory-that-comes-back
      archive->WriteUInt64(SimBlockLane::NumberOf(this));
#else
      archive->WriteUInt64(reinterpret_cast<std::uintptr_t>(this)); // see SIM_NoteKeyframeBlock
#endif
    }
  }

  // `ProjectileSerializer::Serialize` (ProjectileSerHelpers.cpp, wired via that
  // class's ctor) already calls `Projectile::MemberSerialize` directly.

} // namespace moho

namespace moho
{
  struct ProjectileConstruct : scfa::SerConstructHelper<Projectile>
  {};

  struct ProjectileSaveConstruct : scfa::SerSaveConstructHelper<Projectile>
  {};

  struct ProjectileSerializer : scfa::SerSaveLoadHelper<Projectile>
  {};
} // namespace moho

namespace
{
  moho::ProjectileConstruct gProjectileConstruct;

  moho::ProjectileSaveConstruct gProjectileSaveConstruct;

  moho::ProjectileSerializer gProjectileSerializer;
} // namespace
