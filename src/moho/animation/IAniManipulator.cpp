// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "IAniManipulator.h"

#include <algorithm>
#include <cstdlib>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <limits>
#include <new>
#include <typeinfo>

#include "legacy/math/X87Math.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/math/Vector3.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/MathReflection.h"
#include "moho/math/Angle.h"
#include "moho/render/camera/VTransform.h"
#include "moho/sim/ManipulatorLuaFunctionThunks.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "platform/NanSign.h"

namespace
{
  constexpr std::uint16_t kWatchBoneActiveFlag = 0x8000;
  constexpr const char* kIAniManipulatorLuaClassName = "IAniManipulator";
  constexpr const char* kIAniManipulatorSetPrecedenceName = "SetPrecedence";
  constexpr const char* kIAniManipulatorEnableName = "Enable";
  constexpr const char* kIAniManipulatorDisableName = "Disable";
  constexpr const char* kIAniManipulatorDestroyName = "Destroy";
  constexpr const char* kIAniManipulatorSetPrecedenceHelpText =
    "Manipulator:SetPrecedence(integer) -- change the precedence of this manipulator. "
    "Manipulators with higher precedence run first.";
  constexpr const char* kIAniManipulatorEnableHelpText =
    "Manipulator:Enable() -- enable a manipulator. Manipulators start out enabled so you only need this after "
    "calling Disable().";
  constexpr const char* kIAniManipulatorDisableHelpText =
    "Manipulator:Disable() -- disable a manipulator. This immediately removes it from the bone computation, which "
    "may result in the bone's position snapping.";
  constexpr const char* kIAniManipulatorDestroyHelpText = "Manipulator:Destroy() -- destroy a manipulator.";

  /**
   * Cubic arccos approximation shared by the foot-plant leg solve. Coefficients:
   * 1.5707288, 0.21211439, 0.074261002 and -0.018729299.
   */
  [[nodiscard]] float ApproximateFootPlantAcos(
    const float value
  ) noexcept
  {
    const float polynomial = value * (((value * -0.018729299f) + 0.074261002f) * value - 0.21211439f) + 1.5707288f;
    return std::sqrt(1.0f - value) * polynomial;
  }

  /**
   * Evaluates the foot-plant solve's fast arcsine: half pi minus the
   * polynomial arccos approximation of one normalized input scalar.
   */
  [[nodiscard]] float ApproximateFootPlantAcosLane(
    const float value
  ) noexcept
  {
    return moho::kHalfPi - ApproximateFootPlantAcos(value);
  }

  moho::IAniManipulator*
  ManipulatorFromActorOrderLinkSlot(moho::TDatListItem<moho::IAniManipulator, void>* const* linkSlot) noexcept;

  /**
   * Converts one actor-order link slot to owning `IAniManipulator*`.
   */
  moho::IAniManipulator* ManipulatorFromActorOrderLinkSlot(
    moho::TDatListItem<moho::IAniManipulator, void>* const* const linkSlot
  ) noexcept
  {
    auto* const link = (linkSlot != nullptr) ? *linkSlot : nullptr;
    if (link == nullptr) {
      return nullptr;
    }

    return moho::TDatListItem<moho::IAniManipulator, void>::
      owner_from_member_node<moho::IAniManipulator, &moho::IAniManipulator::mActorOrderLink>(link);
  }

  [[nodiscard]] scfa::RRef BuildFootPlantManipulatorRef(
    moho::CFootPlantManipulator* const object
  )
  {
    scfa::RRef out{};
    scfa::RRef_CFootPlantManipulator(&out, object);
    return out;
  }

  /**
   * Builds one reflected reference for a `CBoneEntityManipulator` instance, preserving derived runtime type and
   * base-adjusted object lane when the actual RTTI type descriptor differs from `CBoneEntityManipulator::sType`.
   */
  [[nodiscard]] scfa::RRef BuildBoneEntityManipulatorRef(
    moho::CBoneEntityManipulator* const object
  )
  {
    static scfa::RType* sStaticType = nullptr;
    if (sStaticType == nullptr) {
      sStaticType = scfa::LookupRType(typeid(moho::CBoneEntityManipulator));
    }

    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = sStaticType;
    if (object == nullptr) {
      return out;
    }

    scfa::RType* runtimeType = sStaticType;
    try {
      runtimeType = scfa::LookupRType(typeid(*object));
    } catch (...) {
      runtimeType = sStaticType;
    }

    int baseOffset = 0;
    if (runtimeType != nullptr && sStaticType != nullptr && runtimeType->IsDerivedFrom(sStaticType, &baseOffset)) {
      out.mObj = scfa::CompleteObject(object, baseOffset);
      out.mType = runtimeType;
      return out;
    }

    out.mObj = object;
    out.mType = runtimeType != nullptr ? runtimeType : sStaticType;
    return out;
  }

  /**
   * Allocates and constructs one `CBoneEntityManipulator`, then returns it as
   * a typed `RRef` for RTTI allocation callbacks.
   */
  [[nodiscard]] scfa::RRef CreateBoneEntityManipulatorRefCallback()
  {
    return BuildBoneEntityManipulatorRef(new moho::CBoneEntityManipulator());
  }

  /**
   * Placement-constructs one `CBoneEntityManipulator` in caller storage and
   * returns the typed reflected reference.
   */
  [[nodiscard]] scfa::RRef ConstructBoneEntityManipulatorRefCallback(
    void* const storage
  )
  {
    moho::CBoneEntityManipulator* object = nullptr;
    if (storage != nullptr) {
      object = new (storage) moho::CBoneEntityManipulator();
    }
    return BuildBoneEntityManipulatorRef(object);
  }

  /**
   * Deletes a heap-allocated `CBoneEntityManipulator` through the reflected
   * delete callback slot; wired via `typeInfo->deleteFunc_` below.
   */
  void DeleteBoneEntityManipulatorCallback(
    void* const object
  )
  {
    if (object != nullptr) {
      delete static_cast<moho::CBoneEntityManipulator*>(object);
    }
  }

  /**
   * In-place destructs a `CBoneEntityManipulator` through the reflected destruct callback slot, without freeing
   * storage; wired via `typeInfo->dtrFunc_` below.
   */
  void DestructBoneEntityManipulatorCallback(
    void* const object
  )
  {
    if (object != nullptr) {
      static_cast<moho::CBoneEntityManipulator*>(object)->~CBoneEntityManipulator();
    }
  }

  /**
   * Registers `IAniManipulator` as one reflected base lane.
   */
  void AddIAniManipulatorBase(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseType(typeInfo, moho::IAniManipulator::StaticGetClass());
  }

  [[nodiscard]] scfa::RRef CreateFootPlantManipulatorRefCallback();
  [[nodiscard]] scfa::RRef ConstructFootPlantManipulatorRefCallback(void* storage);
  void DeleteFootPlantManipulatorCallback(void* object);
  void DestructFootPlantManipulatorCallback(void* object);

  /**
   * Initializes reflected lifecycle callbacks for `CBoneEntityManipulator`,
   * adds `IAniManipulator` as base RTTI, then finalizes the type descriptor.
   */
  scfa::RType* InitBoneEntityManipulatorTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    if (typeInfo == nullptr) {
      return nullptr;
    }

    typeInfo->size_ = sizeof(moho::CBoneEntityManipulator);
    typeInfo->newRefFunc_ = &CreateBoneEntityManipulatorRefCallback;
    typeInfo->ctorRefFunc_ = &ConstructBoneEntityManipulatorRefCallback;
    typeInfo->deleteFunc_ = &DeleteBoneEntityManipulatorCallback;
    typeInfo->dtrFunc_ = &DestructBoneEntityManipulatorCallback;
    AddIAniManipulatorBase(typeInfo);
    typeInfo->scfa::RType::Init();
    typeInfo->Finish();
    return typeInfo;
  }

  /**
   * Initializes reflected lifecycle callbacks for `CFootPlantManipulator`,
   * adds `IAniManipulator` as base RTTI, then finalizes the type descriptor.
   */
  scfa::RType* InitFootPlantManipulatorTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    if (typeInfo == nullptr) {
      return nullptr;
    }

    typeInfo->size_ = sizeof(moho::CFootPlantManipulator);
    typeInfo->newRefFunc_ = &CreateFootPlantManipulatorRefCallback;
    typeInfo->ctorRefFunc_ = &ConstructFootPlantManipulatorRefCallback;
    typeInfo->deleteFunc_ = &DeleteFootPlantManipulatorCallback;
    typeInfo->dtrFunc_ = &DestructFootPlantManipulatorCallback;
    AddIAniManipulatorBase(typeInfo);
    typeInfo->scfa::RType::Init();
    typeInfo->Finish();
    return typeInfo;
  }

  /**
   * Allocates and constructs one `CFootPlantManipulator`, then returns it as a
   * typed `RRef` for RTTI allocation callbacks.
   */
  [[nodiscard]] scfa::RRef CreateFootPlantManipulatorRefCallback()
  {
    return BuildFootPlantManipulatorRef(new moho::CFootPlantManipulator());
  }

  /**
   * Placement-constructs one `CFootPlantManipulator` in caller storage and
   * returns the typed reflected reference.
   */
  [[nodiscard]] scfa::RRef ConstructFootPlantManipulatorRefCallback(
    void* const storage
  )
  {
    moho::CFootPlantManipulator* object = nullptr;
    if (storage != nullptr) {
      object = new (storage) moho::CFootPlantManipulator();
    }
    return BuildFootPlantManipulatorRef(object);
  }

  /**
   * Deletes a heap-allocated `CFootPlantManipulator` through the reflected
   * delete callback slot; wired via `typeInfo->deleteFunc_` below.
   */
  void DeleteFootPlantManipulatorCallback(
    void* const object
  )
  {
    if (object != nullptr) {
      delete static_cast<moho::CFootPlantManipulator*>(object);
    }
  }

  /**
   * In-place destructs a `CFootPlantManipulator` through the reflected destruct callback slot, without freeing storage;
   * wired via `typeInfo->dtrFunc_` below.
   */
  void DestructFootPlantManipulatorCallback(
    void* const object
  )
  {
    if (object != nullptr) {
      static_cast<moho::CFootPlantManipulator*>(object)->~CFootPlantManipulator();
    }
  }

  [[nodiscard]] moho::CBoneEntityManipulatorTypeInfo* AcquireCBoneEntityManipulatorTypeInfo()
  {
    static moho::CBoneEntityManipulatorTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] moho::CFootPlantManipulatorTypeInfo* AcquireCFootPlantManipulatorTypeInfo()
  {
    static moho::CFootPlantManipulatorTypeInfo sInstance;
    return &sInstance;
  }

  /**
   * Inserts `manipulator` into CAniActor's intrusive order list sorted by
   * ascending `mPrecedence`.
   */
  void RegisterWithOwnerActorOrderList(
    moho::CAniActor* const ownerActor,
    moho::IAniManipulator* const manipulator
  )
  {
    auto* const listHead =
      static_cast<moho::TDatListItem<moho::IAniManipulator, void>*>(&ownerActor->mManipulatorsByPrecedence);
    auto* insertBefore = ownerActor->mManipulatorsByPrecedence.mNext;
    while (insertBefore != listHead) {
      auto* const current = ManipulatorFromActorOrderLinkSlot(&insertBefore);
      if (manipulator->mPrecedence < current->mPrecedence) {
        break;
      }
      insertBefore = insertBefore->mNext;
    }

    manipulator->mActorOrderLink.ListLinkBefore(insertBefore);
  }

  /**
   * Unlinks one manipulator from actor-order lanes, updates precedence, then
   * reinserts it through `CAniActor::AddManipulator`.
   */
  moho::TDatListItem<moho::IAniManipulator, void>* ReinsertManipulatorAtPrecedence(
    moho::IAniManipulator* const manipulator,
    const int precedence
  )
  {
    manipulator->mActorOrderLink.ListUnlink();
    manipulator->mPrecedence = precedence;
    if (manipulator->mOwnerActor != nullptr) {
      RegisterWithOwnerActorOrderList(manipulator->mOwnerActor, manipulator);
    }
    return &manipulator->mActorOrderLink;
  }

  /**
   * Registers `CScriptEvent` as a zero-offset base of the manipulator type. The descriptor lookup populates
   * `CScriptEvent::sType` on first use - that static is the cache every other `CScriptEvent` reflection path reads.
   */
  void AddCScriptEventBase(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<moho::CScriptEvent>(typeInfo);
  }

  scfa::RType* gSimType = nullptr;
  scfa::RType* gWeakPtrUnitType = nullptr;

  /**
   * See the Doxygen comment on the declaration (IAniManipulator.h) for the full
   * per-instantiation address list.
   */
  moho::IAniManipulatorSerializer gIAniManipulatorSerializer;

  /**
   * This global's own static initialization fixes that.
   */
  moho::CBoneEntityManipulatorSerializer gCBoneEntityManipulatorSerializer;

  /**
   * See the Doxygen comment on the declaration (IAniManipulator.h) for the full
   * per-instantiation address list.
   */
  moho::CFootPlantManipulatorSerializer gCFootPlantManipulatorSerializer;

  [[nodiscard]] scfa::RType* CachedSimType()
  {
    if (!gSimType) {
      gSimType = scfa::LookupRType(typeid(moho::Sim));
      moho::Sim::sType = gSimType;
    }
    return gSimType;
  }

  [[nodiscard]] scfa::RType* CachedWeakPtrUnitType()
  {
    if (!gWeakPtrUnitType) {
      gWeakPtrUnitType = scfa::LookupRType(typeid(moho::WeakPtr<moho::Unit>));
      moho::WeakPtr<moho::Unit>::sType = gWeakPtrUnitType;
    }
    return gWeakPtrUnitType;
  }

  [[nodiscard]] moho::IAniManipulatorTypeInfo* AcquireIAniManipulatorTypeInfo()
  {
    static moho::IAniManipulatorTypeInfo sInstance;
    return &sInstance;
  }

  template <typename TObject>
  [[nodiscard]] TObject* ReadUnownedPointer(
    scfa::ReadArchive* const archive,
    scfa::RType* const expectedType
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, scfa::RRef{});
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    return static_cast<TObject*>(upcast.mObj);
  }

  template <typename TObject>
  void WriteUnownedPointer(
    scfa::WriteArchive* const archive,
    TObject* const object,
    scfa::RType* const expectedType
  )
  {
    scfa::RRef objectRef{};
    objectRef.mObj = object;
    objectRef.mType = expectedType;
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, scfa::RRef{});
  }

  /**
   * Loads IAniManipulator base serialization fields into an existing object.
   */
  void DeserializeIAniManipulatorState(
    moho::IAniManipulator* const object,
    scfa::ReadArchive* const archive
  )
  {
    if (!archive || !object) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Read(scfa::RTypeOf<moho::CScriptEvent>(), object, nullOwner);
    archive->ReadBool(&object->mEnabled);
    object->mOwnerActor = ReadUnownedPointer<moho::CAniActor>(archive, scfa::RTypeOf<moho::CAniActor>());
    object->mOwnerSim = ReadUnownedPointer<moho::Sim>(archive, CachedSimType());
    archive->ReadInt(&object->mPrecedence);
    archive->Read(scfa::RTypeOf<scfa::fastvector<moho::SAniManipBinding>>(), &object->mWatchBones, nullOwner);
  }

  /**
   * Saves IAniManipulator base serialization fields from an existing object.
   */
  void SerializeIAniManipulatorState(
    const moho::IAniManipulator* const object,
    scfa::WriteArchive* const archive
  )
  {
    if (!archive || !object) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Write(scfa::RTypeOf<moho::CScriptEvent>(), const_cast<moho::IAniManipulator*>(object), nullOwner);
    archive->WriteBool(object->mEnabled);
    WriteUnownedPointer(archive, object->mOwnerActor, scfa::RTypeOf<moho::CAniActor>());
    WriteUnownedPointer(archive, object->mOwnerSim, CachedSimType());
    archive->WriteInt(object->mPrecedence);
    archive->Write(
      scfa::RTypeOf<scfa::fastvector<moho::SAniManipBinding>>(),
      const_cast<scfa::fastvector_n<moho::SAniManipBinding, 2>*>(&object->mWatchBones),
      nullOwner
    );
  }

  /**
   * Loads CFootPlantManipulator payload lanes: IAniManipulator base state, goal-unit weak pointer, foot/knee/hip bones,
   * straight-leg flag, and foot-fall tuning floats.
   */
  void DeserializeCFootPlantManipulatorState(
    moho::CFootPlantManipulator* const object,
    scfa::ReadArchive* const archive
  )
  {
    if (!archive || !object) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<moho::IAniManipulator*>(object), nullOwner);
    archive->Read(CachedWeakPtrUnitType(), &object->mGoalUnit, nullOwner);
    archive->ReadInt(&object->mFootBoneIndex);
    archive->ReadInt(&object->mKneeBoneIndex);
    archive->ReadInt(&object->mHipBoneIndex);
    archive->ReadBool(&object->mStraightLegs);
    archive->ReadFloat(&object->mMaxFootFall);
    archive->ReadFloat(&object->mHalfLegSpan);
  }

  /**
   * Saves CFootPlantManipulator payload lanes: IAniManipulator base state, goal-unit weak pointer, foot/knee/hip bones,
   * straight-leg flag, and foot-fall tuning floats.
   */
  void SerializeCFootPlantManipulatorState(
    const moho::CFootPlantManipulator* const object,
    scfa::WriteArchive* const archive
  )
  {
    const scfa::RRef nullOwner{};
    archive->Write(
      scfa::RTypeOf<moho::IAniManipulator>(),
      const_cast<moho::IAniManipulator*>(static_cast<const moho::IAniManipulator*>(object)),
      nullOwner
    );
    archive->Write(CachedWeakPtrUnitType(), const_cast<moho::WeakPtr<moho::Unit>*>(&object->mGoalUnit), nullOwner);
    archive->WriteInt(object->mFootBoneIndex);
    archive->WriteInt(object->mKneeBoneIndex);
    archive->WriteInt(object->mHipBoneIndex);
    archive->WriteBool(object->mStraightLegs);
    archive->WriteFloat(object->mMaxFootFall);
    archive->WriteFloat(object->mHalfLegSpan);
  }

  // The real, wired bodies are `CFootPlantManipulator::MemberSerialize` /
  // `IAniManipulator::MemberSerialize` below, which already forward directly into
  // `SerializeCFootPlantManipulatorState` / `SerializeIAniManipulatorState` above.
} // namespace

namespace moho
{
  scfa::RType* IAniManipulator::sType = nullptr;
  scfa::RType* IAniManipulator::sPointerType = nullptr;

  namespace
  {
    void PreregisterIAniManipulatorPointerType()
    {
      static scfa::RPointerType<moho::IAniManipulator> sDescriptor;
      scfa::PreRegisterRType(typeid(moho::IAniManipulator*), &sDescriptor);
    }
  } // namespace

  /**
   * On first call, pre-registers the static `RPointerType<IAniManipulator>` descriptor. After that, lazily caches the
   * `LookupRType(typeid(IAniManipulator*))` result in `sPointerType` and returns it.
   */
  scfa::RType* IAniManipulator::GetPointerType()
  {
    static const bool sOnceInit = (PreregisterIAniManipulatorPointerType(), true);
    (void)sOnceInit;

    if (!sPointerType) {
      sPointerType = scfa::LookupRType(typeid(IAniManipulator*));
    }
    return sPointerType;
  }

  IAniManipulator::IAniManipulator()
    : mOwnerActor(nullptr)
    , mOwnerSim(nullptr)
    , mPrecedence(0)
  {
    // mWatchBones arms its own inline window in its constructor.
  }

  IAniManipulator::IAniManipulator(
    Sim* const sim,
    CAniActor* const ownerActor,
    const int precedence
  )
    : mOwnerActor(ownerActor)
    , mOwnerSim(sim)
    , mPrecedence(precedence)
  {
    mEnabled = true;
    RegisterWithOwnerActorOrderList(ownerActor, this);
#if SCFA_ARCH_64BIT
    POSE_WakeActor(
      ownerActor
    ); // Added in our engine implementation (sim_PoseSleep): a new manipulator runs at the next update
#endif
  }

  bool IAniManipulator::ManipulatorUpdate()
  {
    return false;
  }

  void IAniManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    DeserializeIAniManipulatorState(this, archive);
  }

  void IAniManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SerializeIAniManipulatorState(this, archive);
  }

  CFootPlantManipulator::CFootPlantManipulator()
    : IAniManipulator()
    , mGoalUnit()
    , mFootBoneIndex(0)
    , mKneeBoneIndex(0)
    , mHipBoneIndex(0)
    , mStraightLegs(false)
    , mMaxFootFall(0.0f)
    , mHalfLegSpan(0.0f)
  {}

  /**
   * Constructs one foot-plant manipulator owned by `unit`'s sim/actor pair, head-inserts an intrusive goal weak link
   * into the unit's weak chain, stores foot/knee/hip bone indices plus stance tuning fields.
   */
  CFootPlantManipulator::CFootPlantManipulator(
    Unit* const unit,
    const int footBoneIndex,
    const int kneeBoneIndex,
    const int hipBoneIndex,
    const bool straightLegs,
    const float maxFootFall
  )
    : IAniManipulator(unit->SimulationRef, unit->AniActor, 0)
    , mGoalUnit(unit)
    , mFootBoneIndex(footBoneIndex)
    , mKneeBoneIndex(kneeBoneIndex)
    , mHipBoneIndex(hipBoneIndex)
    , mStraightLegs(straightLegs)
    , mMaxFootFall(maxFootFall)
    , mHalfLegSpan(0.0f)
  {
    // Materialize the Lua userdata + script binding for this manipulator.
    // Mirror that contract here.
    if (Sim* const sim = mOwnerSim; sim != nullptr && sim->mLuaState != nullptr) {
      LuaPlus::LuaObject arg3{};
      LuaPlus::LuaObject arg2{};
      LuaPlus::LuaObject arg1{};
      LuaPlus::LuaObject scriptFactory{};
      (void)func_CreateLuaFootPlantManipulatorObject(&scriptFactory, sim->mLuaState);
      CreateLuaObject(scriptFactory, arg1, arg2, arg3);
    }
    // Register foot/knee/hip bones as watched bindings in IAniManipulator base
    // lane.
    (void)AddWatchBone(mFootBoneIndex);
    (void)AddWatchBone(mKneeBoneIndex);
    (void)AddWatchBone(mHipBoneIndex);

    // Half-leg span = |foot.composite.y - hip.composite.y| * 0.5.
    if (CAniActor* const actor = mOwnerActor; actor != nullptr && actor->mPose.get() != nullptr) {
      CAniPose* const pose = actor->mPose.get();
      const std::size_t boneCount = pose->mBones.end() - pose->mBones.begin();
      const SAniManipBinding* const watchBegin = mWatchBones.begin();
      const std::uint32_t footIndex = watchBegin != nullptr ? static_cast<std::uint32_t>(watchBegin[0].mBoneIndex)
                                                            : std::numeric_limits<std::uint32_t>::max();
      const std::uint32_t hipIndex = watchBegin != nullptr ? static_cast<std::uint32_t>(watchBegin[2].mBoneIndex)
                                                           : std::numeric_limits<std::uint32_t>::max();

      const CAniPoseBone* const footBone = footIndex < boneCount ? &pose->mBones.begin()[footIndex] : nullptr;
      const CAniPoseBone* const hipBone = hipIndex < boneCount ? &pose->mBones.begin()[hipIndex] : nullptr;

      if (footBone != nullptr && hipBone != nullptr) {
        const float footY = footBone->GetCompositeTransform().pos_.y;
        const float hipY = hipBone->GetCompositeTransform().pos_.y;
        mHalfLegSpan = platform::Abs(footY - hipY) * 0.5f;
      }
    }
  }

  void CFootPlantManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    DeserializeCFootPlantManipulatorState(this, archive);
  }

  void CFootPlantManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    SerializeCFootPlantManipulatorState(this, archive);
  }

  /**
   * File-local forward declaration of the quaternion-rotate-vector helper shared across the manipulator family
   * (canonical moho::MultQuadVec, defined in QuaternionMath.cpp) — matches the sibling manipulator translation units.
   */
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);

  namespace
  {
    /**
     * Resolves the pose bone at `boneIndex` within `pose`, returning nullptr
     * when the index is past the packed bone array.
     */
    [[nodiscard]] CAniPoseBone* ResolvePoseBoneByIndex(
      CAniPose* const pose,
      const std::int32_t boneIndex
    ) noexcept
    {
      if (pose == nullptr) {
        return nullptr;
      }
      CAniPoseBone* const first = pose->mBones.begin();
      CAniPoseBone* const last = pose->mBones.end();
      if (first == nullptr) {
        return nullptr;
      }
      const std::ptrdiff_t boneCount = last - first;
      if (boneIndex < 0 || static_cast<std::ptrdiff_t>(boneIndex) >= boneCount) {
        return nullptr;
      }
      return &first[boneIndex];
    }

    /**
     * Projects `delta` onto `forwardAxis` while deliberately zeroing the vertical contribution. The vertical term is
     * multiplied by a materialized zero rather than dropped.
     */
    [[nodiscard]] float ForwardDotIgnoringVertical(
      const moho::math::Vector3f& forwardAxis,
      const moho::math::Vector3f& delta
    ) noexcept
    {
      return ((forwardAxis.z * delta.z) + (forwardAxis.x * delta.x)) + (delta.y * 0.0f);
    }

    /**
     * The ground height the foot-plant solve aims for under `footPos`, before its two clamps: the height field's
     * elevation at the foot's x/z, plus the raised platform's occupied-rect distance when the goal unit stands on one.
     */
    [[nodiscard]] float SampleFootPlantGround(
      Unit& goalUnit,
      const moho::math::Vector3f& footPos
    )
    {
      Unit* const raisedPlatform =
        goalUnit.UnitMotion != nullptr ? goalUnit.UnitMotion->mRaisedPlatformUnit.GetObjectPtr() : nullptr;

      float targetGroundY = goalUnit.SimulationRef->mMapData->mHeightField->GetElevation(footPos.x, footPos.z);
      if (raisedPlatform != nullptr) {
        targetGroundY = raisedPlatform->DistanceToOccupiedRect(&footPos) + targetGroundY;
      }
      return targetGroundY;
    }
  } // namespace

  CBoneEntityManipulator::CBoneEntityManipulator()
    : IAniManipulator()
    , mGoalUnit()
    , mTargetEntity()
    , mReferenceBoneIndex(0)
    , mPivot(0.0f, 0.0f, 0.0f)
  {}

  /**
   * Builds one bone-attach manipulator owned by `goalUnit`'s sim/actor pair, head-inserts the goal-unit and
   * target-entity intrusive weak links, binds a fresh Lua object, registers the watched unit bone.
   */
  CBoneEntityManipulator::CBoneEntityManipulator(
    Entity* const targetEntity,
    Unit* const goalUnit,
    const int watchedBoneIndex,
    const int referenceBoneIndex,
    const bool markSkipInterp
  )
    : IAniManipulator(goalUnit->SimulationRef, goalUnit->AniActor, 0)
    , mGoalUnit(goalUnit)
    , mTargetEntity(targetEntity)
    , mReferenceBoneIndex(referenceBoneIndex)
    , mPivot(0.0f, 0.0f, 0.0f)
  {
    // Materialize the Lua userdata + script binding.
    if (Sim* const sim = mOwnerSim; sim != nullptr && sim->mLuaState != nullptr) {
      LuaPlus::LuaObject arg3{};
      LuaPlus::LuaObject arg2{};
      LuaPlus::LuaObject arg1{};
      LuaPlus::LuaObject scriptFactory{};
      (void)func_CreateLuaBoneEntityManipulatorObject(&scriptFactory, sim->mLuaState);
      CreateLuaObject(scriptFactory, arg1, arg2, arg3);
    }

    (void)AddWatchBone(watchedBoneIndex);
    InitPivotFromBoneBounds();
    // The ctor's own initial solve, a direct (non-virtual) call to the body
    // that also occupies vtable slot 1.
    (void)ManipulatorUpdate();

    if (markSkipInterp) {
      if (
        CAniPoseBone* const watchedBone =
          ResolvePoseBoneByIndex(mOwnerActor->mPose.get(), mWatchBones.begin()->mBoneIndex);
        watchedBone != nullptr
      ) {
        watchedBone->mSkipNextInterp = 1;
        mOwnerActor->mPose->NoteBoneWritten();
      }
    }
  }

  CBoneEntityManipulator::~CBoneEntityManipulator()
  {
    mTargetEntity.UnlinkFromOwnerChain();

    mGoalUnit.UnlinkFromOwnerChain();

    mTargetEntity.UnlinkFromOwnerChain();
    mGoalUnit.UnlinkFromOwnerChain();
  }

  /**
   * that slot and discards the result; the body reports `false` for the dead-goal early-out and `true` once a solve
   * ran, matching every sibling manipulator in this family. Plants the watched foot bone on the ground.
   */
  bool CFootPlantManipulator::ManipulatorUpdate()
  {
    // The goal weak link is decoded and dispatched unconditionally.
    Unit* const goalUnit = mGoalUnit.GetObjectPtr();
#if SCFA_ARCH_64BIT
    mSteadyValid = false; // Added in our engine implementation (sim_PoseSteadySkip)
#endif
    if (goalUnit->IsDead()) {
      return false;
    }

    CAniPose* const pose = mOwnerActor->mPose.get();
    const SAniManipBinding* const watchBones = mWatchBones.begin();
    CAniPoseBone* const footBone = ResolvePoseBoneByIndex(pose, watchBones[0].mBoneIndex);
    CAniPoseBone* const kneeBone = ResolvePoseBoneByIndex(pose, watchBones[1].mBoneIndex);
    CAniPoseBone* const hipBone = ResolvePoseBoneByIndex(pose, watchBones[2].mBoneIndex);
    if (footBone == nullptr || kneeBone == nullptr || hipBone == nullptr) {
      return false; // a script may name no bone (nil, -1 or -2): there is no leg to plant
    }

    const VTransform& hipTransform = hipBone->GetCompositeTransform();
    const moho::math::Quaternionf hipOrientation = hipTransform.orient_;
    const moho::math::Vector3f hipPos = hipTransform.pos_;
    const moho::math::Vector3f kneePos = kneeBone->GetCompositeTransform().pos_;
    const moho::math::Vector3f footPos = footBone->GetCompositeTransform().pos_;

    // Hip basis, used later to decide which way the knee is allowed to fold.
    const VAxes3 hipAxes{hipOrientation};

    // When the goal unit rides a raised platform, that platform unit's
    // occupied-rect distance is added to the sampled terrain.
    float targetGroundY = SampleFootPlantGround(*goalUnit, footPos);
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSteadySkip): what the rest of the solve reads
    // from outside the pose.
    mSteadyFootPos = footPos;
    mSteadyGround = targetGroundY;
    mSteadyValid = true;
#endif

    if (const float spanLimitedY = mHalfLegSpan + targetGroundY; !(spanLimitedY > targetGroundY)) {
      targetGroundY = spanLimitedY;
    }
    if (const float fallLimitedY = mMaxFootFall + footPos.y; fallLimitedY > targetGroundY) {
      targetGroundY = fallLimitedY;
    }

    // Half of the vertical correction still owed to the foot; both leg segments
    // absorb one half each.
    const float halfFootCorrection = (targetGroundY - footPos.y) * 0.5f;

    // ---- hip/knee swing ---------------------------------------------------
    const moho::math::Vector3f hipToKnee{kneePos.x - hipPos.x, kneePos.y - hipPos.y, kneePos.z - hipPos.z};
    const float hipToKneeLength =
      std::sqrt(((hipToKnee.z * hipToKnee.z) + (hipToKnee.y * hipToKnee.y)) + (hipToKnee.x * hipToKnee.x));
    const float hipToKneeDrop = platform::Abs(hipPos.y - kneePos.y);
    const float invHipToKneeLength = 1.0f / hipToKneeLength;

    const float currentThighPitch = ApproximateFootPlantAcos(invHipToKneeLength * hipToKneeDrop);
    const float desiredThighPitch =
      ApproximateFootPlantAcos(invHipToKneeLength * std::min(hipToKneeLength, hipToKneeDrop - halfFootCorrection));
    const float thighRoll = desiredThighPitch - currentThighPitch;

    const moho::math::Vector3f rollAxis{1.0f, 0.0f, 0.0f};
    moho::math::Quaternionf hipRotation{};
    (void)EulerRollToQuat(&rollAxis, &hipRotation, -thighRoll);
    moho::math::Quaternionf kneeRotation{};
    (void)EulerRollToQuat(&rollAxis, &kneeRotation, thighRoll);

    hipBone->Rotate(hipRotation);
    kneeBone->Rotate(kneeRotation);

    // ---- shin correction, measured on the already-swung pose ---------------
    const moho::math::Vector3f swungKneePos = kneeBone->GetCompositeTransform().pos_;
    const moho::math::Vector3f swungFootPos = footBone->GetCompositeTransform().pos_;
    const moho::math::Vector3f kneeToFoot{
      swungFootPos.x - swungKneePos.x,
      swungFootPos.y - swungKneePos.y,
      swungFootPos.z - swungKneePos.z,
    };

    // Fold the knee forward only when the foot leads the hip forward axis and
    // the manipulator was not built with straight legs.
    const bool foldKneeForward = ForwardDotIgnoringVertical(hipAxes.vZ, kneeToFoot) > 0.0f && !mStraightLegs;

    const float kneeToFootLength =
      std::sqrt(((kneeToFoot.z * kneeToFoot.z) + (kneeToFoot.y * kneeToFoot.y)) + (kneeToFoot.x * kneeToFoot.x));
    const float kneeToFootDrop = platform::Abs(swungKneePos.y - swungFootPos.y);
    const float invKneeToFootLength = 1.0f / kneeToFootLength;

    const float currentShinInput = invKneeToFootLength * kneeToFootDrop;
    const float desiredShinInput =
      invKneeToFootLength * std::min(kneeToFootLength, kneeToFootDrop - halfFootCorrection);

    const float currentShinPitch =
      foldKneeForward ? ApproximateFootPlantAcos(currentShinInput) : ApproximateFootPlantAcosLane(currentShinInput);
    const float desiredShinPitch =
      foldKneeForward ? ApproximateFootPlantAcos(desiredShinInput) : ApproximateFootPlantAcosLane(desiredShinInput);

    moho::math::Quaternionf shinRotation{};
    (void)EulerRollToQuat(&rollAxis, &shinRotation, platform::Minus(desiredShinPitch - currentShinPitch));
    kneeBone->Rotate(shinRotation);

    return true;
  }

  /**
   * The update keeps no state of its own. With the goal unit dead it returns before any write. Otherwise it turns the
   * hip and the knee from the composites of the foot, knee and hip bones.
   */
  std::uint8_t CFootPlantManipulator::EvaluatePoseStep(
    bool& outSteady
  ) const
  {
    outSteady = false;
    const std::uint8_t kind = PoseWriteKind();
    if (kind == kPoseWriteNone) {
      outSteady = true;
    }
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
    if (kind == kPoseWriteLegs && mSteadyValid) {
      const float ground = SampleFootPlantGround(*mGoalUnit.GetObjectPtr(), mSteadyFootPos);
      outSteady = std::memcmp(&ground, &mSteadyGround, sizeof(float)) == 0;
    }
#endif
    return kind;
  }

  std::uint8_t CFootPlantManipulator::PoseWriteKind() const
  {
    const Unit* const goalUnit = mGoalUnit.GetObjectPtr();
    if (goalUnit == nullptr) {
      return kPoseWriteUnknown;
    }
    return goalUnit->IsDead() ? kPoseWriteNone : kPoseWriteLegs;
  }

  /**
   * Solves the watched pose bone toward the target entity bone. With a live target: fetches the target bone's world
   * transform, offsets its position by the pivot rotated into that bone's frame.
   */
  bool CBoneEntityManipulator::ManipulatorUpdate()
  {
    CAniPose* const pose = mOwnerActor->mPose.get();
    Entity* const targetEntity = mTargetEntity.GetObjectPtr();

    if (targetEntity != nullptr) {
      const VTransform targetBoneWorld = targetEntity->GetBoneWorldTransform(mReferenceBoneIndex);

      moho::math::Vector3f rotatedPivot{};
      (void)MultQuadVec(&rotatedPivot, &mPivot, &targetBoneWorld.orient_);

      const moho::math::Vector3f desiredPos{
        targetBoneWorld.pos_.x - rotatedPivot.x,
        targetBoneWorld.pos_.y - rotatedPivot.y,
        targetBoneWorld.pos_.z - rotatedPivot.z,
      };

      const moho::math::Vector3f& goalPos = mGoalUnit.GetObjectPtr()->GetPosition();
      const float displacement = std::sqrt(
        ((goalPos.x - desiredPos.x) * (goalPos.x - desiredPos.x)) +
        ((goalPos.y - desiredPos.y) * (goalPos.y - desiredPos.y)) +
        ((goalPos.z - desiredPos.z) * (goalPos.z - desiredPos.z))
      );
      if (displacement > pose->mMaxOffset) {
        pose->mMaxOffset = displacement;
      }

      if (CAniPoseBone* const bone = ResolvePoseBoneByIndex(pose, mWatchBones.begin()->mBoneIndex); bone != nullptr) {
        bone->mCompositeIsLocal = 1;
        bone->mPose->MarkBoneDirty(bone->mIdx);

        bone->mLocalTransform.orient_ = targetBoneWorld.orient_;
        bone->mLocalTransform.pos_ = desiredPos;
        bone->mPose->MarkBoneDirty(bone->mIdx);
      }
    } else {
      if (CAniPoseBone* const bone = ResolvePoseBoneByIndex(pose, mWatchBones.begin()->mBoneIndex); bone != nullptr) {
        bone->mLocalTransform.orient_ = moho::math::Quaternionf(1.0f, 0.0f, 0.0f, 0.0f);
        bone->mLocalTransform.pos_ = moho::math::Vector3f(0.0f, -10000.0f, 0.0f);
        bone->mPose->MarkBoneDirty(bone->mIdx);
      }
      pose->mMaxOffset = scfa::nInf;
    }

    return true;
  }

  /**
   * Seeds `mPivot` with the per-component midpoint of the watched bone's
   * skeleton-space bounding box (center of the SAniSkelBone min/max bounds).
   */
  void CBoneEntityManipulator::InitPivotFromBoneBounds()
  {
    const std::shared_ptr<const CAniSkel> skeleton = mOwnerActor->GetSkeleton();
    const CAniSkel* const skel = skeleton.get();
    if (skel == nullptr) {
      return;
    }

    const SAniSkelBone* const bone = skel->GetBone(static_cast<std::uint32_t>(mWatchBones.begin()->mBoneIndex));
    if (bone == nullptr) {
      return;
    }

    mPivot.x = (bone->mBoundsMinX + bone->mBoundsMaxX) * 0.5f;
    mPivot.y = (bone->mBoundsMinY + bone->mBoundsMaxY) * 0.5f;
    mPivot.z = (bone->mBoundsMinZ + bone->mBoundsMaxZ) * 0.5f;
  }

  /**
   * Loads `IAniManipulator` base state, goal/target weak-pointer lanes,
   * reference-bone index, and pivot vector.
   */
  void CBoneEntityManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<moho::IAniManipulator*>(this), owner);
    archive->Read(CachedWeakPtrUnitType(), &mGoalUnit, owner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), &mTargetEntity, owner);
    archive->ReadInt(&mReferenceBoneIndex);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mPivot, owner);
  }

  /**
   * Saves `IAniManipulator` base state, goal/target weak-pointer lanes,
   * reference-bone index, and pivot vector.
   */
  void CBoneEntityManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef owner{};
    archive->Write(
      scfa::RTypeOf<moho::IAniManipulator>(),
      const_cast<moho::IAniManipulator*>(static_cast<const moho::IAniManipulator*>(this)),
      owner
    );
    archive->Write(CachedWeakPtrUnitType(), const_cast<moho::WeakPtr<moho::Unit>*>(&mGoalUnit), owner);
    archive->Write(
      scfa::RTypeOf<moho::WeakPtr<moho::Entity>>(), const_cast<moho::WeakPtr<moho::Entity>*>(&mTargetEntity), owner
    );
    archive->WriteInt(mReferenceBoneIndex);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), const_cast<moho::math::Vector3f*>(&mPivot), owner);
  }

  IAniManipulator::~IAniManipulator()
  {
    ResetWatchBoneStorage();
  }

  scfa::RType* IAniManipulator::StaticGetClass()
  {
    return scfa::RTypeOf<moho::IAniManipulator>();
  }

  scfa::RType* IAniManipulator::GetClass() const
  {
    return scfa::RTypeOf<moho::IAniManipulator>();
  }

  scfa::RRef IAniManipulator::GetDerivedObjectRef()
  {
    return scfa::MakeTypedRef(this, scfa::RTypeOf<moho::IAniManipulator>());
  }

  int IAniManipulator::AddWatchBone(
    const int boneIndex
  )
  {
    SAniManipBinding watchBone{};
    watchBone.mBoneIndex = boneIndex;
    watchBone.mFlags = kWatchBoneActiveFlag;
    mWatchBones.PushBack(watchBone);
    return static_cast<int>(mWatchBones.Size()) - 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorSetPrecedenceL`.
   */
  int cfunc_IAniManipulatorSetPrecedence(
    lua_State* const luaContext
  )
  {
    return cfunc_IAniManipulatorSetPrecedenceL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `IAniManipulator:SetPrecedence(integer)` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorSetPrecedence_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIAniManipulatorSetPrecedenceName,
      &moho::cfunc_IAniManipulatorSetPrecedence,
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      kIAniManipulatorLuaClassName,
      kIAniManipulatorSetPrecedenceHelpText
    );
    return &binder;
  }

  /**
   * Reads `(manipulator, precedence)`, updates manipulator precedence, and
   * reinserts it into the owning actor precedence list.
   */
  int cfunc_IAniManipulatorSetPrecedenceL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kIAniManipulatorSetPrecedenceHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    IAniManipulator* const manipulator = SCR_FromLua_IAniManipulator(manipulatorObject, state);

    LuaPlus::LuaStackObject precedenceArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      precedenceArg.TypeError("integer");
    }

    const int precedence = fa::TruncateToInt(lua_tonumber(rawState, 2));

    (void)ReinsertManipulatorAtPrecedence(manipulator, precedence);

    lua_settop(rawState, 1);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorEnableL`.
   */
  int cfunc_IAniManipulatorEnable(
    lua_State* const luaContext
  )
  {
    return cfunc_IAniManipulatorEnableL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `IAniManipulator:Enable()` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorEnable_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIAniManipulatorEnableName,
      &moho::cfunc_IAniManipulatorEnable,
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      kIAniManipulatorLuaClassName,
      kIAniManipulatorEnableHelpText
    );
    return &binder;
  }

  /**
   * Validates `IAniManipulator:Enable()`, resolves one manipulator, and marks
   * it enabled.
   */
  int cfunc_IAniManipulatorEnableL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kIAniManipulatorEnableHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    IAniManipulator* const manipulator = SCR_FromLua_IAniManipulator(manipulatorObject, state);
    if (manipulator) {
      manipulator->mEnabled = true;
    }

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorDisableL`.
   */
  int cfunc_IAniManipulatorDisable(
    lua_State* const luaContext
  )
  {
    return cfunc_IAniManipulatorDisableL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `IAniManipulator:Disable()` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorDisable_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIAniManipulatorDisableName,
      &moho::cfunc_IAniManipulatorDisable,
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      kIAniManipulatorLuaClassName,
      kIAniManipulatorDisableHelpText
    );
    return &binder;
  }

  /**
   * Validates `IAniManipulator:Disable()`, resolves one manipulator, and marks
   * it disabled.
   */
  int cfunc_IAniManipulatorDisableL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kIAniManipulatorDisableHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    IAniManipulator* const manipulator = SCR_FromLua_IAniManipulator(manipulatorObject, state);
    if (manipulator) {
      manipulator->mEnabled = false;
    }

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IAniManipulatorDestroyL`.
   */
  int cfunc_IAniManipulatorDestroy(
    lua_State* const luaContext
  )
  {
    return cfunc_IAniManipulatorDestroyL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `IAniManipulator:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_IAniManipulatorDestroy_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kIAniManipulatorDestroyName,
      &moho::cfunc_IAniManipulatorDestroy,
      &CScrLuaMetatableFactory<IAniManipulator>::Instance(),
      kIAniManipulatorLuaClassName,
      kIAniManipulatorDestroyHelpText
    );
    return &binder;
  }

  /**
   * Validates `IAniManipulator:Destroy()`, resolves one optional manipulator
   * pointer, and destroys the object when still alive.
   */
  int cfunc_IAniManipulatorDestroyL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kIAniManipulatorDestroyHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    IAniManipulator* const manipulator = SCR_FromLua_IAniManipulatorOpt(manipulatorObject, state);
    if (manipulator) {
      delete manipulator;
    }

    return 0;
  }

  void IAniManipulator::ResetWatchBoneStorage()
  {
    mWatchBones.ResetStorageToInline();
  }

  IAniManipulatorTypeInfo::~IAniManipulatorTypeInfo() = default;

  const char* IAniManipulatorTypeInfo::GetName() const
  {
    return "IAniManipulator";
  }

  void IAniManipulatorTypeInfo::Init()
  {
    size_ = sizeof(IAniManipulator);
    scfa::RType::Init();
    AddCScriptEventBase(this);
    Finish();
  }

  /**
   * Constructs/preregisters startup RTTI storage for IAniManipulator.
   */
  scfa::RType* register_IAniManipulatorTypeInfo_00()
  {
    IAniManipulatorTypeInfo* const typeInfo = AcquireIAniManipulatorTypeInfo();
    scfa::PreRegisterRType(typeid(IAniManipulator), typeInfo);
    return typeInfo;
  }

  /**
   * Registers IAniManipulator RTTI startup ownership.
   */
  void register_IAniManipulatorTypeInfo()
  {
    (void)register_IAniManipulatorTypeInfo_00();
  }

  /**
   * Forces this translation unit's global `IAniManipulatorSerializer` instance to link into the reflection bootstrap
   * sequence.
   */
  void register_IAniManipulatorSerializer()
  {
    (void)gIAniManipulatorSerializer;
  }

  /**
   * Forces this translation unit's global `CFootPlantManipulatorSerializer` instance to link into the reflection
   * bootstrap sequence.
   */
  void register_CFootPlantManipulatorSerializer()
  {
    (void)gCFootPlantManipulatorSerializer;
  }

  scfa::RType* CBoneEntityManipulator::sType = nullptr;
  scfa::RType* CFootPlantManipulator::sType = nullptr;

  CBoneEntityManipulatorTypeInfo::CBoneEntityManipulatorTypeInfo()
  {
    scfa::PreRegisterRType(typeid(CBoneEntityManipulator), this);
  }

  const char* CBoneEntityManipulatorTypeInfo::GetName() const
  {
    return "CBoneEntityManipulator";
  }

  void CBoneEntityManipulatorTypeInfo::Init()
  {
    (void)InitBoneEntityManipulatorTypeInfo(this);
  }

  /**
   * Constructs the startup-owned `CBoneEntityManipulatorTypeInfo` singleton and installs process-exit cleanup.
   * Dispatched from `.CRT$XCL` (`__xc_a`).
   */
  void register_CBoneEntityManipulatorTypeInfo()
  {
    (void)AcquireCBoneEntityManipulatorTypeInfo();
  }

  CFootPlantManipulatorTypeInfo::CFootPlantManipulatorTypeInfo()
  {
    scfa::PreRegisterRType(typeid(CFootPlantManipulator), this);
  }

  const char* CFootPlantManipulatorTypeInfo::GetName() const
  {
    return "CFootPlantManipulator";
  }

  void CFootPlantManipulatorTypeInfo::Init()
  {
    (void)InitFootPlantManipulatorTypeInfo(this);
  }

  /**
   * Constructs the startup-owned `CFootPlantManipulatorTypeInfo` singleton and installs process-exit cleanup.
   * Dispatched from `.CRT$XCL` (`__xc_a`).
   */
  void register_CFootPlantManipulatorTypeInfo()
  {
    (void)AcquireCFootPlantManipulatorTypeInfo();
  }
} // namespace moho

namespace
{
  struct IAniManipulatorStartupBootstrap
  {
    IAniManipulatorStartupBootstrap()
    {
      moho::register_IAniManipulatorTypeInfo();
      moho::register_IAniManipulatorSerializer();
      moho::register_CFootPlantManipulatorSerializer();
      moho::register_CBoneEntityManipulatorTypeInfo();
      moho::register_CFootPlantManipulatorTypeInfo();
    }
  };

  [[maybe_unused]] IAniManipulatorStartupBootstrap gIAniManipulatorStartupBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_IAniManipulatorTypeInfo_00_80a9e7,
  moho::register_IAniManipulatorTypeInfo_00
)
SCFA_PREREGISTER_INIT(
  PreregisterIAniManipulatorPointerType_80a9e7,
  moho::PreregisterIAniManipulatorPointerType
)
SCFA_PREREGISTER_INIT(
  register_CBoneEntityManipulatorTypeInfo_5c2e91,
  moho::register_CBoneEntityManipulatorTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_CFootPlantManipulatorTypeInfo_5c2e91,
  moho::register_CFootPlantManipulatorTypeInfo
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
  struct IAniManipulatorLuaFuncDefBootstrap
  {
    IAniManipulatorLuaFuncDefBootstrap()
    {
      (void)::moho::func_IAniManipulatorSetPrecedence_LuaFuncDef();
      (void)::moho::func_IAniManipulatorEnable_LuaFuncDef();
      (void)::moho::func_IAniManipulatorDisable_LuaFuncDef();
      (void)::moho::func_IAniManipulatorDestroy_LuaFuncDef();
    }
  };

  const IAniManipulatorLuaFuncDefBootstrap gIAniManipulatorLuaFuncDefBootstrap{};
} // namespace
