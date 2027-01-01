// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <typeinfo>

#include "moho/math/Quaternion.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/Vector3.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "legacy/containers/String.h"
#include "lua/LuaObject.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CThrustManipulator.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/WeakPtr.h"
#include "moho/render/camera/VTransform.h"
#include "moho/script/CScriptEvent.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/ManipulatorLuaFunctionThunks.h"
#include "moho/sim/Sim.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"

namespace
{
  /**
   * The four constructor defaults.
   */
  constexpr float kThrustCapMin = -100.0f;
  constexpr float kThrustCapMax = 100.0f;
  constexpr float kThrustDefaultTurnForceMult = 1.0f;
  constexpr float kThrustDefaultTurnSpeed = 0.30000001f;

  /**
   * World up, the reference `targetNormal` the rest orientation is measured
   * against.
   */
  constexpr moho::math::Vector3f kWorldUp{0.0f, 1.0f, 0.0f};

  /**
   * Fraction of the way the thrust direction eases toward its target each
   * tick is not a constant here -- see `mTurnSpeed`, which bounds the step in
   * radians rather than blending.
   *
   * Every reflected descriptor below is one process-global filled on first
   * use, no guard variable.
   */

  /**
   * The watched-bone lookup both the constructor and `ManipulatorUpdate` inline: take the first watched binding's bone
   * index and resolve it against the owner actor's pose. The null returns here stop short of that read.
   */
  [[nodiscard]] moho::CAniPoseBone* ResolveWatchedThrustBone(
    moho::IAniManipulator* const manipulator
  ) noexcept
  {
    if (
      manipulator == nullptr || manipulator->mOwnerActor == nullptr ||
      manipulator->mWatchBones.begin() == manipulator->mWatchBones.end()
    ) {
      return nullptr;
    }

    moho::CAniPose* const pose = manipulator->mOwnerActor->mPose.get();
    if (pose == nullptr || pose->mBones.begin() == nullptr || pose->mBones.end() == nullptr) {
      return nullptr;
    }

    const std::int32_t boneIndex = manipulator->mWatchBones.begin()->mBoneIndex;
    const std::ptrdiff_t boneCount = pose->mBones.end() - pose->mBones.begin();
    if (boneIndex < 0 || static_cast<std::ptrdiff_t>(boneIndex) >= boneCount) {
      return nullptr;
    }

    return &pose->mBones.begin()[boneIndex];
  }

} // namespace

namespace moho
{
  scfa::RType* CThrustManipulator::sType = nullptr;

  CThrustManipulator::CThrustManipulator()
    : mUnit()
    , mLabel()
    , mThrusting(false)
    , mCapMin{kThrustCapMin, kThrustCapMin, kThrustCapMin}
    , mCapMax{kThrustCapMax, kThrustCapMax, kThrustCapMax}
    , mTurnForceMult(kThrustDefaultTurnForceMult)
    , mTurnSpeed(kThrustDefaultTurnSpeed)
  {
    // Reflection only ever builds an instance through this path, to
    // deserialize into it.
  }

  CThrustManipulator::CThrustManipulator(
    const char* const label,
    Unit* const unit,
    const int thrustBoneIndex
  )
    : IAniManipulator(unit->SimulationRef, unit->AniActor, 0)
    , mUnit(unit)
    , mLabel(label)
    , mThrusting(false)
    , mCapMin{kThrustCapMin, kThrustCapMin, kThrustCapMin}
    , mCapMax{kThrustCapMax, kThrustCapMax, kThrustCapMax}
    , mTurnForceMult(kThrustDefaultTurnForceMult)
    , mTurnSpeed(kThrustDefaultTurnSpeed)
  {
    LuaPlus::LuaObject arg3;
    LuaPlus::LuaObject arg2;
    LuaPlus::LuaObject arg1;
    LuaPlus::LuaObject object;
    (void)func_CreateLuaCThrustManipulator(&object, unit->SimulationRef ? unit->SimulationRef->mLuaState : nullptr);
    CreateLuaObject(object, arg1, arg2, arg3);

    mThrustBoneIndex = thrustBoneIndex;
    (void)AddWatchBone(thrustBoneIndex);

    const CAniPoseBone* const watchedBone = ResolveWatchedThrustBone(this);
    if (watchedBone == nullptr) {
      return;
    }

    mRestDirection = moho::QuatForwardAxis(watchedBone->mLocalTransform.orient_);
    (void)BuildTiltShortestArcDelta(kWorldUp, &mOrientation, mRestDirection);
  }

  scfa::RType* CThrustManipulator::GetClass() const
  {
    return scfa::RTypeOf<moho::CThrustManipulator>();
  }

  scfa::RRef CThrustManipulator::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  /**
   * This was a free `UpdateCThrustManipulatorRuntime` over the runtime view, carrying `[[maybe_unused]]` because
   * nothing could call it -- it is the class's only overridden virtual.
   */
  bool CThrustManipulator::ManipulatorUpdate()
  {
#if SCFA_ARCH_64BIT
    mSteadyValid = false; // Added in our engine implementation (sim_PoseSteadySkip)
#endif
    // The only early-out is `IsDead`, not `IsBeingBuilt`.
    Unit* const unit = mUnit.GetObjectPtr();
    if (unit == nullptr || unit->IsDead()) {
      return false;
    }

    CAniPoseBone* const watchedBone = ResolveWatchedThrustBone(this);
    if (watchedBone == nullptr || unit->UnitMotion == nullptr) {
      return false;
    }

    // The two reads of the pose: the thrust bone's world transform (its composite, Unit vtable
    // GetBoneWorldTransform) and the watched bone's composite orientation, which `NextThrustOrientation`
    // takes as they are. Nothing is written between them and the turn.
    const VTransform boneWorldTransform = unit->GetBoneWorldTransform(mThrustBoneIndex);
    const VTransform& compositeTransform = watchedBone->GetCompositeTransform();
    const moho::math::Quaternionf blendedOrientation =
      NextThrustOrientation(*unit, boneWorldTransform.pos_, compositeTransform.orient_);
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSteadySkip): what this update
    // read from the pose.
    mSteadyBoneWorldPos = boneWorldTransform.pos_;
    mSteadyCompositeOrient = compositeTransform.orient_;
    mSteadyValid = true;
#endif

    watchedBone->Rotate(blendedOrientation);
    mOrientation = blendedOrientation;
    return true;
  }

  /**
   * Its own function (engine refactor) so that `EvaluatePoseStep` predicts the turn with the same
   * instructions. `unit.UnitMotion` is set.
   */
  moho::math::Quaternionf CThrustManipulator::NextThrustOrientation(
    const Unit& unit,
    const moho::math::Vector3f& boneWorldPos,
    const moho::math::Quaternionf& compositeOrient
  ) const
  {
    moho::math::Vector3f desiredDirection = unit.UnitMotion->mForce;

    // The unit's yaw swings the nozzle bone through an arc; the thrust has to
    // account for where the bone is being swung to, scaled by mTurnForceMult.
    // `mTorque.y` is the body-local yaw lane `ComputeAirControl` stashes
    // before inertia scaling -- see the field's comment in CUnitMotion.h, the
    // frame it carries depends on who wrote it last.
    moho::math::Quaternionf yawRotation{};
    (void)EulerRollToQuat(&kWorldUp, &yawRotation, unit.UnitMotion->mTorque.y);

    const VTransform& unitTransform = unit.GetTransform();
    moho::math::Vector3f boneOffset{
      boneWorldPos.x - unitTransform.pos_.x,
      boneWorldPos.y - unitTransform.pos_.y,
      boneWorldPos.z - unitTransform.pos_.z,
    };

    moho::math::Vector3f swungOffset{};
    (void)MultQuadVec(&swungOffset, &boneOffset, &yawRotation);
    desiredDirection.x += (swungOffset.x - boneOffset.x) * mTurnForceMult;
    desiredDirection.y += (swungOffset.y - boneOffset.y) * mTurnForceMult;
    desiredDirection.z += (swungOffset.z - boneOffset.z) * mTurnForceMult;

    // Into bone-local space, where the caps are expressed.
    moho::math::Vector3f localDesired{};
    const moho::math::Quaternionf inverseComposite = ConjugateQuat(compositeOrient);
    (void)MultQuadVec(&localDesired, &desiredDirection, &inverseComposite);

    // `std::clamp` with `lo > hi` is undefined. Not `std::max` either: the
    // raise is `min > v ? min: v`, so a NaN or a `-0` lane equal to a `+0` cap
    // keeps its own value.
    const auto capLane = [](const float value, const float capMin, const float capMax) noexcept {
      const float raised = (capMin > value) ? capMin : value;
      return (capMax > raised) ? raised : capMax;
    };
    localDesired.x = capLane(localDesired.x, mCapMin.x, mCapMax.x);
    localDesired.y = capLane(localDesired.y, mCapMin.y, mCapMax.y);
    localDesired.z = capLane(localDesired.z, mCapMin.z, mCapMax.z);
    (void)moho::math::Vector3f::Normalize(&localDesired);

    moho::math::Quaternionf targetOrientation{};
    (void)BuildTiltShortestArcDelta(localDesired, &targetOrientation, mRestDirection);

    moho::math::Quaternionf blendedOrientation{};
    bool noStep = false;
    (void)BlendOrientationDeltaByMaxAngle(targetOrientation, mOrientation, mTurnSpeed, &noStep, &blendedOrientation);
    return blendedOrientation;
  }

  /**
   * Without a live unit, the watched bone or the unit's motion the update returns before any write. Otherwise it turns
   * the watched bone by the orientation it stores: only the update.
   */
  std::uint8_t CThrustManipulator::EvaluatePoseStep(
    bool& outSteady
  ) const
  {
    outSteady = false;
    const Unit* const unit = mUnit.GetObjectPtr();
    if (
      unit == nullptr || unit->IsDead() || unit->UnitMotion == nullptr ||
      ResolveWatchedThrustBone(const_cast<CThrustManipulator*>(this)) == nullptr
    ) {
      outSteady = true;
      return kPoseWriteNone;
    }
    if (mWatchBones.begin()->mBoneIndex != mThrustBoneIndex) {
      return kPoseWriteUnknown;
    }
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
    if (mSteadyValid) {
      const moho::math::Quaternionf blended = NextThrustOrientation(*unit, mSteadyBoneWorldPos, mSteadyCompositeOrient);
      outSteady = std::memcmp(&blended, &mOrientation, sizeof(moho::math::Quaternionf)) == 0;
    }
#endif
    return kPoseWriteTurn;
  }

  void CThrustManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef owner{};
    archive->Read(IAniManipulator::StaticGetClass(), this, owner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mUnit, owner);
    archive->ReadString(&mLabel);
    archive->ReadInt(&mThrustBoneIndex);
    archive->ReadBool(&mThrusting);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mCapMin, owner);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mCapMax, owner);
    archive->ReadFloat(&mTurnForceMult);
    archive->ReadFloat(&mTurnSpeed);
    archive->Read(scfa::RTypeOf<moho::math::Vector3f>(), &mRestDirection, owner);
    archive->Read(scfa::RTypeOf<moho::math::Quaternionf>(), &mOrientation, owner);
  }

  void CThrustManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef owner{};
    archive->Write(IAniManipulator::StaticGetClass(), this, owner);
    archive->Write(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mUnit, owner);
    archive->WriteString(const_cast<fa::string*>(&mLabel));
    archive->WriteInt(mThrustBoneIndex);
    archive->WriteBool(mThrusting);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mCapMin, owner);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mCapMax, owner);
    archive->WriteFloat(mTurnForceMult);
    archive->WriteFloat(mTurnSpeed);
    archive->Write(scfa::RTypeOf<moho::math::Vector3f>(), &mRestDirection, owner);
    archive->Write(scfa::RTypeOf<moho::math::Quaternionf>(), &mOrientation, owner);
  }

  /**
   * - While the class was an empty stub it had no `sType` of its own, so `T::sType`
   *   resolved to the inherited `IAniManipulator::sType` and the template bound
   *   this class's load/save callbacks onto the base's reflected type, where
   *   `IAniManipulator`'s own serializer had already put its own.
   */
  struct CThrustManipulatorSerializer : scfa::SerSaveLoadHelper<CThrustManipulator>
  {};

  /**
   * Registers `IAniManipulator` as a zero-offset base of the thrust-manipulator type, resolving the base descriptor
   * through the cached RTTI lookup on first use. Called from `CThrustManipulatorTypeInfo::Init`.
   */
  void AddBaseIAniManipulatorToCThrustManipulatorTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = IAniManipulator::StaticGetClass();
    if (baseType == nullptr) {
      return;
    }

    scfa::AddReflectedBaseType(typeInfo, baseType);
  }

  /**
   * Reads `(unit, label, thrustBone)`, requires the unit to have a skeleton, resolves the thrust bone via
   * `CAniActor::ResolveBoneIndex`, constructs one thrust manipulator bound to that unit.
   */
  int cfunc_CreateThrustControllerL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, "CreateThrustController(unit, label, thrustBone)");

    const LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
    Unit* const unit = SCR_FromLua_Unit(unitObject);

    LuaPlus::LuaStackObject labelArg(state, 2);
    const char* const label = lua_tostring(rawState, 2);
    if (label == nullptr) {
      labelArg.TypeError("string");
    }

    CAniActor* const actor = unit->AniActor;
    if (actor == nullptr) {
      LuaPlus::LuaState::Error(state, "Unit lacks a skeleton");
    }

    LuaPlus::LuaStackObject boneArg(state, 3);
    const int boneIndex = actor->ResolveBoneIndex(boneArg);

    // Plain `new`: the allocation and the constructor call are twenty bytes
    // apart with only MSVC8's own null test between them, so unlike
    // `CStorageManipulator` there is no argument evaluation to sequence in the
    // gap.
    CThrustManipulator* const manipulator =
      [&] { // Added in our engine implementation: made in the unit's part block (sim_UnitParts)
      const SUnitPartScope partScope(unit);
      return new CThrustManipulator(label, unit, boneIndex);
    }();
    manipulator->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps the raw Lua callback context and forwards to `cfunc_CreateThrustControllerL`. The parameter is deliberately
   * NOT `lua_State* const`: MSVC encodes a top-level pointer-parameter const in the decorated name (`QAUlua_State@@`
   * instead of `PAUlua_State@@`), and no header declares this thunk.
   */
  int cfunc_CreateThrustController(
    lua_State* luaContext
  )
  {
    return cfunc_CreateThrustControllerL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Owns reflected metadata for `CThrustManipulator`.
   */
  class CThrustManipulatorTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters the `CThrustManipulator` RTTI descriptor during startup.
     */
    CThrustManipulatorTypeInfo();

    /**
     * Defaulted in source: the compiler-generated `~RType()` reproduces this
     * behavior, matching every other manipulator TypeInfo dtor in this family.
     */
    ~CThrustManipulatorTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets `size_` to 0xE8, binds the four lifecycle callbacks below, registers
     * `IAniManipulator` as the reflected base, then finalizes the descriptor.
     */
    void Init() override;

    /**
     * Builds one default-constructed thrust manipulator on the heap and wraps
     * it in a reflected reference.
     */
    [[nodiscard]] static scfa::RRef NewRef();

    /**
     * Default-constructs one thrust manipulator into caller-owned storage and wraps it in a reflected reference. Null
     * storage yields a null reference: MSVC8 compiles `new (p) T` as `if (p) T::T(p)`.
     */
    [[nodiscard]] static scfa::RRef CtrRef(void* objectStorage);

    /**
     * `delete` on the reflected object.
     */
    static void Delete(void* objectStorage);

    /**
     * Destroys in place without freeing, i.e. `p->~T()`.
     */
    static void Destruct(void* objectStorage);
  };

  CThrustManipulatorTypeInfo::CThrustManipulatorTypeInfo()
  {
    scfa::PreRegisterRType(typeid(CThrustManipulator), this);
  }

  const char* CThrustManipulatorTypeInfo::GetName() const
  {
    return "CThrustManipulator";
  }

  scfa::RRef CThrustManipulatorTypeInfo::NewRef()
  {
    scfa::RRef reflected{};
    (void)scfa::RRef_CThrustManipulator(&reflected, new CThrustManipulator());
    return reflected;
  }

  scfa::RRef CThrustManipulatorTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    CThrustManipulator* const manipulator =
      objectStorage ? std::construct_at(static_cast<CThrustManipulator*>(objectStorage)) : nullptr;

    scfa::RRef reflected{};
    (void)scfa::RRef_CThrustManipulator(&reflected, manipulator);
    return reflected;
  }

  void CThrustManipulatorTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CThrustManipulator*>(objectStorage);
  }

  void CThrustManipulatorTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    static_cast<CThrustManipulator*>(objectStorage)->~CThrustManipulator();
  }

  void CThrustManipulatorTypeInfo::Init()
  {
    size_ = sizeof(CThrustManipulator);
    (void)scfa::BindRTypeLifecycleCallbacks(this, &NewRef, &CtrRef, &Delete, &Destruct);
    AddBaseIAniManipulatorToCThrustManipulatorTypeInfo(this);
    scfa::RType::Init();
    Finish();
  }
} // namespace moho

namespace
{
  /**
   * See the Doxygen comment on the alias above for the full per-instantiation
   * address list.
   */
  moho::CThrustManipulatorSerializer gCThrustManipulatorSerializer;

  [[nodiscard]] moho::CThrustManipulatorTypeInfo* AcquireCThrustManipulatorTypeInfo()
  {
    static moho::CThrustManipulatorTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Constructs the startup-owned `CThrustManipulatorTypeInfo` singleton and installs process-exit cleanup. Dispatched
   * from `.CRT$XCL` (`__xc_a`), matching the guarded-singleton idiom used throughout this manipulator family.
   */
  void register_CThrustManipulatorTypeInfo()
  {
    (void)AcquireCThrustManipulatorTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run this descriptor registration ahead of every
// consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CThrustManipulatorTypeInfo_9f14be,
  moho::register_CThrustManipulatorTypeInfo
)
