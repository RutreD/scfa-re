// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/CollisionBeamEntity.h"
#include "moho/effects/rendering/EffectOps.h"

#include <cstdint>
#include <string>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/effects/rendering/IEffect.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"
#include "moho/effects/rendering/IEffectManager.h"
#include "moho/effects/rendering/IEffectWeakPtrReflection.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/CollisionBeamStartupRegistrations.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/WeakObject.h"
#include "moho/misc/Stats.h"
#include "moho/ai/CAiTarget.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CDebugCanvas.h"
#include "moho/sim/EImpactTypeTypeInfo.h"
#include "moho/sim/Sim.h"
#include "moho/ui/SDebugLine.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/tasks/CAcquireTargetTask.h"
#include "moho/math/Box3.h"
#include "scfa/core/reflection/Reflection.h"

namespace
{
  constexpr std::uint32_t kCollisionBeamCollisionBucketFlags = 0x800u;
  constexpr std::int32_t kCollisionBeamFamilySourceBaseWord = 0x500;
  constexpr std::uint32_t kEntityIdFamilySourceShift = 20u;
  constexpr std::uint32_t kCollisionBeamDebugColorDisabled = 0xFF00FF00u;
  constexpr std::uint32_t kCollisionBeamDebugColorEnabled = 0xFFFF0000u;
  scfa::RType* gCollisionBeamEntityBaseTypeCache = nullptr;

  template <typename T>
  [[nodiscard]] scfa::RType* ResolveSerializerType(
    scfa::RType*& cache
  )
  {
    if (cache == nullptr) {
      cache = scfa::LookupRType(typeid(T));
    }
    SCFA_ASSERT(cache != nullptr);
    return cache;
  }

  [[nodiscard]] std::uint32_t ResolveCollisionBeamDebugColor(
    const bool enabled
  ) noexcept
  {
    return enabled ? kCollisionBeamDebugColorEnabled : kCollisionBeamDebugColorDisabled;
  }

  /**
   * The entity's orientation is the quaternion this rotates by, used as it is stored. It used to be spelled out as a
   * four-argument `Quaternion` init.
   */
  [[nodiscard]] moho::math::Box3f BuildCollisionBeamDebugBox(
    const moho::CollisionBeamEntity& entity
  )
  {
    const moho::math::Quaternionf& orientation = entity.mVarDat.mCurTransform.orient_;

    const moho::math::Vector3f axisX = orientation.Rotate(moho::math::Vector3f{1.0f, 0.0f, 0.0f});
    const moho::math::Vector3f axisY = orientation.Rotate(moho::math::Vector3f{0.0f, 1.0f, 0.0f});
    const moho::math::Vector3f axisZ = orientation.Rotate(moho::math::Vector3f{0.0f, 0.0f, 1.0f});
    const moho::math::Vector3f extents{1.0f, 1.0f, 1.0f};
    return moho::math::Box3f(entity.mVarDat.mCurTransform.pos_, axisX, axisY, axisZ, extents);
  }

  [[nodiscard]] std::uint32_t BuildCollisionBeamFamilySourceBits(
    const moho::UnitWeapon* const launcherWeapon
  ) noexcept
  {
    std::int32_t sourceWord = -1;
    if (launcherWeapon != nullptr && launcherWeapon->mUnit != nullptr && launcherWeapon->mUnit->ArmyRef != nullptr) {
      sourceWord = launcherWeapon->mUnit->ArmyRef->mConstDat.mArmyIndex;
    }

    const std::uint32_t packedFamilySourceWord =
      static_cast<std::uint32_t>(sourceWord | kCollisionBeamFamilySourceBaseWord);
    return packedFamilySourceWord << kEntityIdFamilySourceShift;
  }

  [[nodiscard]] moho::EntId ReserveCollisionBeamEntityId(
    const moho::UnitWeapon* const launcherWeapon
  ) noexcept
  {
    moho::Sim* const ownerSim = launcherWeapon != nullptr ? launcherWeapon->mSim : nullptr;
    if (ownerSim != nullptr && ownerSim->mEntityDB != nullptr) {
      return static_cast<moho::EntId>(
        ownerSim->mEntityDB->DoReserveId(BuildCollisionBeamFamilySourceBits(launcherWeapon))
      );
    }

    return static_cast<moho::EntId>(BuildCollisionBeamFamilySourceBits(nullptr) | 1u);
  }

} // namespace

namespace moho
{
  scfa::RType* CollisionBeamEntity::sType = nullptr;

  /**
   * Returns cached reflected type metadata for `CollisionBeamEntity`,
   * resolving it through RTTI lookup on first use.
   */
  scfa::RType* CollisionBeamEntity::StaticGetClass()
  {
    scfa::RType* type = sType;
    if (!type) {
      type = scfa::LookupRType(typeid(CollisionBeamEntity));
      sType = type;
    }

    return type;
  }

  // `ManyToOneBroadcaster<TEvent>::SetListener` - used to be hand-written here
  // over the broadcaster's raw `{ownerLinkSlot, nextInOwner}` pair. It is
  // `WeakPtr<T>::ResetFromOwnerLinkSlot` instruction for instruction, so it now
  // lives on the template in moho/misc/ManyToOneBroadcaster.h, which cites the
  // address.

  CollisionBeamEntity::CollisionBeamEntity(
    const LuaPlus::LuaObject& specObject,
    UnitWeapon* const launcherWeapon
  )
    : Entity(launcherWeapon != nullptr ? launcherWeapon->mSim : nullptr, kCollisionBeamCollisionBucketFlags)
    , mListener{}
    , mSerializedBeamState(0.0f)
    , mCollisionCheckInterval(1)
    , mLastBeamLength(0.0f)
    , mEffect{}
    , mLauncher{}
    , mEnabled(1u)
    , mCollisionListenerBound(0u)
    , mCollisionCheckTickCounter(0)
  {
    UnlinkDirty();
    StandardInit(
      launcherWeapon != nullptr ? launcherWeapon->mSim : nullptr, ReserveCollisionBeamEntityId(launcherWeapon)
    );

    mLauncher.ResetFromObject(launcherWeapon);

    SetLuaObject(specObject);
    LuaCall("OnCreate", const_cast<LuaPlus::LuaObject*>(&specObject));
  }

  CollisionBeamEntity::CollisionBeamEntity(
    Sim* const ownerSim
  )
    : Entity(ownerSim, kCollisionBeamCollisionBucketFlags)
    , mListener{}
    , mSerializedBeamState(0.0f)
    , mCollisionCheckInterval(0)
    , mLastBeamLength(0.0f)
    , mEffect{}
    , mLauncher{}
    , mEnabled(0u)
    , mCollisionListenerBound(0u)
    , mCollisionCheckTickCounter(0)
  {}

  CollisionBeamEntity::~CollisionBeamEntity()
  {
    mLauncher.UnlinkFromOwnerChain();
    mEffect.UnlinkFromOwnerChain();
    // `mListener` detaches itself: it is a `WeakPtr` node now, so MSVC emits
    // its unlink after this body, last in reverse declaration order. The
    // hand-written call that used to close this body restated that glue as
    // source.
  }

  scfa::RRef CollisionBeamEntity::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  CollisionBeamEntity* CollisionBeamEntity::IsCollisionBeam()
  {
    return this;
  }

  int CollisionBeamEntity::GetBoneCount() const
  {
    return 3;
  }

  /**
   * Returns the current entity world transform and, for non-zero bone indices,
   * offsets translation by `mLastBeamLength` along the transform's local +Z axis.
   */
  VTransform CollisionBeamEntity::GetBoneWorldTransform(
    const int boneIndex
  ) const
  {
    // The whole transform, word for word. The orientation used to be copied
    // lane by lane against `moho::Vector4f`'s (x,y,z,w) names over the
    // quaternion's (w,x,y,z) words; both sides are `moho::math::Quaternionf` now.
    VTransform result = mVarDat.mCurTransform;

    if (boneIndex != 0) {
      const float orientationW = result.orient_.w;
      const float orientationX = result.orient_.x;
      const float orientationY = result.orient_.y;
      const float orientationZ = result.orient_.z;

      const float rotatedXTerm = (orientationW * orientationY) + (orientationZ * orientationX);
      const float rotatedYTerm = (orientationZ * orientationY) - (orientationW * orientationX);
      const float rotatedZTerm = 1.0f - ((orientationY * orientationY + orientationX * orientationX) * 2.0f);

      result.pos_.x += (rotatedXTerm * 2.0f) * mLastBeamLength;
      result.pos_.y += (rotatedYTerm * 2.0f) * mLastBeamLength;
      result.pos_.z += rotatedZTerm * mLastBeamLength;
    }

    return result;
  }

  VTransform CollisionBeamEntity::GetBoneLocalTransform(
    const int boneIndex
  ) const
  {
    VTransform result{};
    result.orient_.w = 1.0f;
    result.orient_.x = 0.0f;
    result.orient_.y = 0.0f;
    result.orient_.z = 0.0f;
    result.pos_.x = 0.0f;
    result.pos_.y = 0.0f;
    result.pos_.z = 0.0f;

    if (boneIndex == 1) {
      result.pos_.z += mLastBeamLength;
    }

    return result;
  }

  void CollisionBeamEntity::EnableCollisionCheck(
    const bool enabled
  )
  {
    mEnabled = static_cast<std::uint8_t>(enabled ? 1u : 0u);
    if (!enabled) {
      return;
    }

    mCollisionCheckTickCounter = mCollisionCheckInterval;
    if (mCollisionListenerBound != 0u) {
      return;
    }

    UnitWeapon* const launcherWeapon = mLauncher.GetObjectPtr();
    if (launcherWeapon == nullptr) {
      return;
    }

    Unit* const launcherUnit = launcherWeapon->mUnit;
    if (launcherUnit == nullptr) {
      return;
    }

    CAiAttackerImpl* const attacker = launcherUnit->AiAttacker;
    if (attacker == nullptr) {
      return;
    }

    attacker->TransmitBeamImpactEvent(launcherWeapon, this);
    mCollisionListenerBound = 1u;
  }

  /**
   * Runs one beam collision pass: resolves the launcher weapon's beam-impact result for the attach bone, broadcasts the
   * corresponding hit/miss/irrelevant event to the bound listener, optionally draws a debug line.
   */
  void CollisionBeamEntity::CheckCollision()
  {
    UnitWeapon* const launcherWeapon = mLauncher.GetObjectPtr();

    CollisionBeamHelper beam;
    if (launcherWeapon != nullptr) {
      launcherWeapon->CreateCollisionBeamHelper(&beam, mAttachInfo.mParentBoneIndex);
    }

    // Notify the bound listener of the collision outcome. `mListener` stores the
    // address of the listener node's weak-link field, so the listener itself is
    // that slot minus 0x04; the bare offset value is the empty-chain sentinel and
    // decays to null under the same subtraction.
    if (ManyToOneListener_ECollisionBeamEvent* const listener = mListener.GetListener(); listener != nullptr) {
      Entity* const hitEntity = beam.mEntity.GetObjectPtr();
      ECollisionBeamEvent eventCode;
      if (beam.mTarget.ImpactDidHitEntity(hitEntity, beam.mImpactType)) {
        eventCode = CollisionBeamEvent_HitTarget;
      } else if (hitEntity != nullptr && (static_cast<std::uint32_t>(hitEntity->id_) & 0xF0000000u) == 0x40000000u) {
        eventCode = CollisionBeamEvent_Irrelavent;
      } else {
        eventCode = CollisionBeamEvent_MissTarget;
      }
      listener->OnEvent(eventCode);
    }

    if (dbg_CollisionBeam) {
      const moho::math::Vector3f forwardOffset{
        beam.mLine.Direction.x * beam.mLineScale,
        beam.mLine.Direction.y * beam.mLineScale,
        beam.mLine.Direction.z * beam.mLineScale,
      };
      SDebugLine line{};
      line.p0 = moho::math::Vector3f{
        beam.mLine.Origin.x - forwardOffset.x,
        beam.mLine.Origin.y - forwardOffset.y,
        beam.mLine.Origin.z - forwardOffset.z,
      };
      line.p1 = moho::math::Vector3f{
        beam.mLine.Origin.x + forwardOffset.x,
        beam.mLine.Origin.y + forwardOffset.y,
        beam.mLine.Origin.z + forwardOffset.z,
      };
      line.depth0 = static_cast<std::int32_t>(0xFF00FF00u);
      line.depth1 = static_cast<std::int32_t>(0xFF00FF00u);
      SimulationRef->GetDebugCanvas()->DebugDrawLine(line);
    }

    mLastBeamLength = beam.mBeamLength;

    if (IEffect* const beamEffect = mEffect.GetObjectPtr(); beamEffect != nullptr) {
      constexpr std::int32_t kBeamLengthParam = 6;
      moho::EFFECT_Op(
        moho::EEffectOp::SetFloat,
        {.effect = beamEffect, .param = kBeamLengthParam, .values = &beam.mBeamLength, .valueCount = 1}
      ); // plan WP9.1
      beamEffect->SetFloatParam(kBeamLengthParam, beam.mBeamLength);
    }

    if (beam.mImpactType != IMPACT_Invalid) {
      // The target argument is the hit entity's own script object, or a nil
      // LuaObject built on this beam's Lua state when nothing was hit.
      LuaPlus::LuaObject targetObject;
      if (Entity* const hitEntity = beam.mEntity.GetObjectPtr(); hitEntity != nullptr) {
        targetObject = hitEntity->mLuaObj;
      } else if (LuaPlus::LuaState* const scriptState = mLuaObj.GetActiveState(); scriptState != nullptr) {
        targetObject = LuaPlus::LuaObject(scriptState);
      }

      // `LuaPCall("OnImpact", {typeString}, &target)` so the script receives
      // (self, impactType, target).
      const char* impactArgs[] = {ENT_GetImpactTypeString(beam.mImpactType)};
      this->LuaPCall("OnImpact", impactArgs, &targetObject);
    }
  }

  int CollisionBeamEntity::MotionTick()
  {
    if (mLauncher.GetObjectPtr() == nullptr) {
      return -1;
    }

    if (mAttachInfo.GetAttachTargetEntity() == nullptr) {
      return -1;
    }

    if (mEnabled != 0u) {
      const std::int32_t previousTick = mCollisionCheckTickCounter;
      const bool belowInterval = previousTick < mCollisionCheckInterval;
      mCollisionCheckTickCounter = previousTick + 1;
      if (!belowInterval) {
        CheckCollision();
        mCollisionCheckTickCounter = 0;
      }
    }

    if (dbg_CollisionBeam) {
      const moho::math::Box3f debugBox = BuildCollisionBeamDebugBox(*this);
      const std::uint32_t debugColor = ResolveCollisionBeamDebugColor(mEnabled != 0u);
      CDebugCanvas* const debugCanvas = SimulationRef->GetDebugCanvas();
      debugCanvas->AddWireBox(debugBox, debugColor);
    }

    return 1;
  }

  /**
   * Forwards base destroy flow, tears down active beam effect ownership, and
   * unlinks the effect weak-pointer lane from its owner chain.
   */
  void CollisionBeamEntity::OnDestroy()
  {
    Entity::OnDestroy();

    if (IEffect* const activeEffect = mEffect.GetObjectPtr(); activeEffect != nullptr) {
      SimulationRef->mEffectManager->DestroyEffect(activeEffect);
      mEffect.UnlinkFromOwnerChain();
    }
  }

  void CollisionBeamEntity::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    Sim* sim = nullptr;
    const scfa::RRef owner{};
    archive.ReadPointer(&sim, &owner);
    result.SetUnowned(scfa::MakeRRef(new CollisionBeamEntity(sim)), 0u);
  }

  void CollisionBeamEntity::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};

    scfa::RType* const entityType = ResolveSerializerType<moho::Entity>(gCollisionBeamEntityBaseTypeCache);
    archive->Read(entityType, this, ownerRef);

    scfa::RType* const listenerType =
      ResolveSerializerType<ManyToOneBroadcaster_ECollisionBeamEvent>(ManyToOneBroadcaster_ECollisionBeamEvent::sType);
    archive->Read(listenerType, &mListener, ownerRef);

    archive->ReadFloat(&mSerializedBeamState);
    archive->ReadInt(&mCollisionCheckInterval);
    archive->ReadFloat(&mLastBeamLength);

    scfa::RType* const effectWeakType = ResolveSerializerType<WeakPtr<IEffect>>(WeakPtr<IEffect>::sType);
    archive->Read(effectWeakType, &mEffect, ownerRef);

    scfa::RType* const launcherWeakType = ResolveSerializerType<WeakPtr<UnitWeapon>>(WeakPtr<UnitWeapon>::sType);
    archive->Read(launcherWeakType, &mLauncher, ownerRef);

    bool enabled = false;
    archive->ReadBool(&enabled);
    mEnabled = static_cast<std::uint8_t>(enabled ? 1u : 0u);

    bool listenerBound = false;
    archive->ReadBool(&listenerBound);
    mCollisionListenerBound = static_cast<std::uint8_t>(listenerBound ? 1u : 0u);

    archive->ReadInt(&mCollisionCheckTickCounter);
  }

  void CollisionBeamEntity::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef ownerRef{};

    scfa::RType* const entityType = ResolveSerializerType<moho::Entity>(gCollisionBeamEntityBaseTypeCache);
    archive->Write(entityType, this, ownerRef);

    scfa::RType* const listenerType =
      ResolveSerializerType<ManyToOneBroadcaster_ECollisionBeamEvent>(ManyToOneBroadcaster_ECollisionBeamEvent::sType);
    archive->Write(listenerType, &mListener, ownerRef);

    archive->WriteFloat(mSerializedBeamState);
    archive->WriteInt(mCollisionCheckInterval);
    archive->WriteFloat(mLastBeamLength);

    scfa::RType* const effectWeakType = ResolveSerializerType<WeakPtr<IEffect>>(WeakPtr<IEffect>::sType);
    archive->Write(effectWeakType, &mEffect, ownerRef);

    scfa::RType* const launcherWeakType = ResolveSerializerType<WeakPtr<UnitWeapon>>(WeakPtr<UnitWeapon>::sType);
    archive->Write(launcherWeakType, &mLauncher, ownerRef);

    archive->WriteBool(mEnabled != 0u);
    archive->WriteBool(mCollisionListenerBound != 0u);
    archive->WriteInt(mCollisionCheckTickCounter);
  }
} // namespace moho

namespace moho
{
  struct CollisionBeamEntityConstruct : scfa::SerConstructHelper<CollisionBeamEntity>
  {};

  struct CollisionBeamEntitySaveConstruct : scfa::SerSaveConstructHelper<CollisionBeamEntity>
  {};
} // namespace moho

namespace
{
  moho::CollisionBeamEntityConstruct gCollisionBeamEntityConstruct;

  moho::CollisionBeamEntitySaveConstruct gCollisionBeamEntitySaveConstruct;
} // namespace

namespace moho
{
  struct CollisionBeamEntitySerializer : scfa::SerSaveLoadHelper<CollisionBeamEntity>
  {};
} // namespace moho

namespace
{
  moho::CollisionBeamEntitySerializer gCollisionBeamEntitySerializer;
} // namespace
