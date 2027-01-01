// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/animation/CStorageManipulator.h"
#include "moho/core/PartSlab.h"

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "moho/ai/EEconResourceTypeInfo.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/animation/PoseJobs.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CScriptEvent.h"
#include "moho/script/CScriptObject.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CEconomy.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskEvent.h"
#include "moho/unit/core/Unit.h"
#include "lua/LuaObject.h"
#include "moho/math/Vector3.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <typeinfo>

namespace moho
{
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);
}

namespace
{
  constexpr std::uint32_t kWatchBoneActiveFlag = 0x00008000u;
  constexpr float kStorageBlendFactor = 0.1f;
  constexpr float kStoragePreserveFactor = 0.9f;

  [[nodiscard]] moho::CAniPoseBone* ResolveWatchedBoneForStorageManipulator(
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

  void ApplyStorageOffsetToWatchedBone(
    moho::CAniPoseBone* const watchedBone,
    const moho::math::Vector3f& localOffset
  )
  {
    if (watchedBone == nullptr) {
      return;
    }

    moho::math::Vector3f rotatedOffset{};
    (void)moho::MultQuadVec(&rotatedOffset, &localOffset, &watchedBone->mLocalTransform.orient_);

    moho::VTransform updatedLocal = watchedBone->mLocalTransform;
    updatedLocal.pos_.x += rotatedOffset.x;
    updatedLocal.pos_.y += rotatedOffset.y;
    updatedLocal.pos_.z += rotatedOffset.z;
    watchedBone->SetLocalTransform(updatedLocal);
  }

} // namespace

namespace moho
{
  scfa::RType* CStorageManipulator::sType = nullptr;

  /**
   * This template instantiation fixes both defects.
   */
  struct CStorageManipulatorSerializer : scfa::SerSaveLoadHelper<CStorageManipulator>
  {};

  LuaPlus::LuaObject* func_CreateLuaCStorageManipulator(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Reads the cached reflected `CStorageManipulator` descriptor, resolving it through `LookupRType` on first use.
   */
  scfa::RType* CStorageManipulator::StaticGetClass()
  {
    return scfa::RTypeOf<moho::CStorageManipulator>();
  }

  scfa::RType* CStorageManipulator::GetClass() const
  {
    return scfa::RTypeOf<moho::CStorageManipulator>();
  }

  /**
   * Chains to `IAniManipulator`, publishes both vftables, and clears the bound
   * unit, all three offsets and the resource type.
   */
  CStorageManipulator::CStorageManipulator()
    : IAniManipulator()
    , mUnit(nullptr)
    , mMax(0.0f, 0.0f, 0.0f)
    , mMin(0.0f, 0.0f, 0.0f)
    , mCur(0.0f, 0.0f, 0.0f)
    , mResourceType(ECON_ENERGY)
  {}

  /**
   * Builds one storage manipulator bound to `{unit, watchedBoneIndex}`, initializes min/max/current resource offsets,
   * creates the Lua object lane, and applies the initial current offset to the watched local bone transform.
   */
  CStorageManipulator::CStorageManipulator(
    Unit* const unit,
    const int watchedBoneIndex,
    const moho::math::Vector3f& minOffset,
    const moho::math::Vector3f& maxOffset,
    const EEconResource resourceType
  )
    : IAniManipulator(unit->SimulationRef, unit->AniActor, 0)
    , mUnit(unit)
    , mMax(maxOffset)
    , mMin(minOffset)
    , mCur(maxOffset)
    , mResourceType(resourceType)
  {
    LuaPlus::LuaObject arg3;
    LuaPlus::LuaObject arg2;
    LuaPlus::LuaObject arg1;
    LuaPlus::LuaObject object;
    (void)func_CreateLuaCStorageManipulator(&object, unit->SimulationRef ? unit->SimulationRef->mLuaState : nullptr);

    CreateLuaObject(object, arg1, arg2, arg3);

    (void)AddWatchBone(watchedBoneIndex);
    mTriggered = false;

    if (CAniPoseBone* const watchedBone = ResolveWatchedBoneForStorageManipulator(this); watchedBone != nullptr) {
      ApplyStorageOffsetToWatchedBone(watchedBone, mCur);
    }
  }

  /**
   * Reads `(unit, bone, resourceName, minX, minY, minZ, maxX, maxY, maxZ)`, forces the unit skeleton to load, resolves
   * the watched bone, parses the resource enum, allocates and constructs one storage manipulator bound to the unit.
   */
  int cfunc_CreateStorageManipL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 9) {
      LuaPlus::LuaState::Error(
        state,
        "%s\n  accepts %d to %d arguments, but received %d",
        "CreateStorageManip(unit, bone, resouceName, minX, minY, minZ, maxX, maxY, maxZ)",
        2,
        9,
        argumentCount
      );
    }

    const LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
    Unit* const unit = SCR_FromLua_Unit(unitObject);

    CAniActor* const actor = unit->AniActor;
    // Force the skeleton to load (fetched then released).
    (void)actor->GetSkeleton();

    LuaPlus::LuaStackObject boneArg(state, 2);
    const int boneIndex = actor->ResolveBoneIndex(boneArg);
    if (boneIndex < 0) {
      LuaPlus::LuaState::Error(state, "A legal bone is required");
    }

    moho::EEconResource resourceType{};
    scfa::RRef resourceRef;
    resourceRef = scfa::MakeRRef<moho::EEconResource>(&resourceType);
    const char* const resourceName = lua_tostring(rawState, 3);
    if (resourceName == nullptr) {
      LuaPlus::LuaStackObject resourceArg(state, 3);
      resourceArg.TypeError("string");
    }
    SCR_GetEnum(state, resourceName, resourceRef);

    // Storage is acquired here and the object built from it further down, at
    // the bottom of this function. Writing it as one
    // `new CStorageManipulator(...)` expression would move the allocation past
    // those reads and silently drop the leak the original has on a bad
    // argument.
    auto* const storage = [&] { // Added in our engine implementation: made in the unit's part block (sim_UnitParts)
      const SUnitPartScope partScope(unit);
      return static_cast<CStorageManipulator*>(SCFA_PART_SLAB_RAW_NEW(CStorageManipulator));
    }();

    const auto readNumberArg = [&](const int stackIndex) -> float {
      LuaPlus::LuaStackObject numberArg(state, stackIndex);
      if (lua_type(rawState, stackIndex) != LUA_TNUMBER) {
        numberArg.TypeError("number");
      }
      return static_cast<float>(lua_tonumber(rawState, stackIndex));
    };

    // Validation/error precedence is stack 9 -> 4.
    const float coord9 = readNumberArg(9);
    const float coord8 = readNumberArg(8);
    const float coord7 = readNumberArg(7);
    const float coord6 = readNumberArg(6);
    const float coord5 = readNumberArg(5);
    const float coord4 = readNumberArg(4);

    const moho::math::Vector3f minOffset{coord7, coord8, coord9};
    const moho::math::Vector3f maxOffset{coord4, coord5, coord6};
    CStorageManipulator* const manipulator =
      std::construct_at(storage, unit, boneIndex, minOffset, maxOffset, resourceType);

    manipulator->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps the raw Lua callback context and forwards to `cfunc_CreateStorageManipL`. See the note on
   * `cfunc_CreateThrustController`: a top-level `const` on this pointer parameter changes the decorated name to
   * `QAUlua_State@@`, which the declaration in `ManipulatorLuaFunctionThunks.cpp` cannot resolve.
   */
  int cfunc_CreateStorageManip(
    lua_State* luaContext
  )
  {
    return cfunc_CreateStorageManipL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Updates current storage-offset smoothing from army economy ratio (unless the unit is still being built), applies
   * the rotated offset to the watched bone local transform, and signals the manipulator event lane.
   */
  bool CStorageManipulator::ManipulatorUpdate()
  {
    if (mWatchBones.begin() == mWatchBones.end() || (mWatchBones.begin()->mFlags & kWatchBoneActiveFlag) == 0u) {
      return false;
    }

    CAniPoseBone* const watchedBone = ResolveWatchedBoneForStorageManipulator(this);
    if (watchedBone == nullptr) {
      return false;
    }

    // Added in our engine implementation (sim_ParallelPose): inside a queued pose job, the inputs
    // copied at queue time.
    const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(mUnit);
    if (mUnit == nullptr || (jobInputs != nullptr ? jobInputs->mBeingBuilt : mUnit->IsBeingBuilt())) {
      ApplyStorageOffsetToWatchedBone(watchedBone, mCur);
      EventSetSignaled(true);
      return true;
    }

    mCur = BlendedOffset(jobInputs);

    ApplyStorageOffsetToWatchedBone(watchedBone, mCur);
    EventSetSignaled(true);
    return true;
  }

  /**
   * The blend of `ManipulatorUpdate` without its store: `mCur` moved a tenth of the way to the offset the army's
   * storage ratio asks for.
   */
  moho::math::Vector3f CStorageManipulator::BlendedOffset(
    const SPoseJobInputs* const jobInputs
  ) const
  {
    float storageRatio = 0.0f;
    if (jobInputs != nullptr) {
      if (jobInputs->mHasEconomy) {
        const double maxStorage =
          (mResourceType == ECON_MASS) ? jobInputs->mMaxStorageMass : jobInputs->mMaxStorageEnergy;
        if (maxStorage > 0.0) {
          const float storedValue = (mResourceType == ECON_MASS) ? jobInputs->mStoredMass : jobInputs->mStoredEnergy;
          storageRatio = storedValue / static_cast<float>(maxStorage);
        }
      }
    } else if (CArmyImpl* const army = mUnit->ArmyRef; army != nullptr) {
      if (CEconomy* const economyInfo = army->GetEconomy(); economyInfo != nullptr) {
        const double maxStorage = economyInfo->mTotals.MaxStorageOf(mResourceType);
        if (maxStorage > 0.0) {
          const float storedValue =
            (mResourceType == ECON_MASS) ? economyInfo->mTotals.mStored.MASS : economyInfo->mTotals.mStored.ENERGY;
          storageRatio = storedValue / static_cast<float>(maxStorage);
        }
      }
    }

    const float inverseRatio = 1.0f - storageRatio;
    const float targetX = (mMax.x * inverseRatio) + (mMin.x * storageRatio);
    const float targetY = (mMax.y * inverseRatio) + (mMin.y * storageRatio);
    const float targetZ = (mMax.z * inverseRatio) + (mMin.z * storageRatio);

    moho::math::Vector3f blended{};
    blended.x = (mCur.x * kStoragePreserveFactor) + (targetX * kStorageBlendFactor);
    blended.y = (mCur.y * kStoragePreserveFactor) + (targetY * kStorageBlendFactor);
    blended.z = (mCur.z * kStoragePreserveFactor) + (targetZ * kStorageBlendFactor);
    return blended;
  }

  /**
   * Added in our engine implementation (sim_PoseSteadySkip).
   */
  std::uint8_t CStorageManipulator::EvaluatePoseStep(
    bool& outSteady
  ) const
  {
    outSteady = false;
    if (mWatchBones.begin() == mWatchBones.end() || (mWatchBones.begin()->mFlags & kWatchBoneActiveFlag) == 0u) {
      outSteady = true;
      return kPoseWriteNone;
    }
    if (ResolveWatchedBoneForStorageManipulator(const_cast<CStorageManipulator*>(this)) == nullptr) {
      outSteady = true;
      return kPoseWriteNone;
    }

    const bool signalled = mTriggered && mWaitLinks.mNext == &mWaitLinks;
    const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(mUnit);
    if (mUnit == nullptr || (jobInputs != nullptr ? jobInputs->mBeingBuilt : mUnit->IsBeingBuilt())) {
      outSteady = signalled;
      return kPoseWriteOffset;
    }

    const moho::math::Vector3f blended = BlendedOffset(jobInputs);
    outSteady = signalled && std::memcmp(&blended, &mCur, sizeof(moho::math::Vector3f)) == 0;
    return kPoseWriteOffset;
  }

  /**
   * Adds `IAniManipulator` as a zero-offset base record on one
   * `CStorageManipulator` type descriptor.
   */
  void AddBaseIAniManipulatorToCStorageManipulatorTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    scfa::RType* const baseType = IAniManipulator::StaticGetClass();
    if (!baseType) {
      return;
    }

    scfa::AddReflectedBaseType(typeInfo, baseType);
  }

  /**
   * Owns reflected metadata for `CStorageManipulator`.
   */
  class CStorageManipulatorTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters the `CStorageManipulator` RTTI descriptor during startup.
     */
    CStorageManipulatorTypeInfo();

    /**
     * Defaulted in source: the compiler-generated `~RType()` reproduces this
     * behavior, matching every other manipulator TypeInfo dtor in this family.
     */
    ~CStorageManipulatorTypeInfo() override = default;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets the reflected object size, binds the four lifecycle callbacks, registers `IAniManipulator` as the reflected
     * base, then runs the base `RType::Init` and finalizes field/base metadata.
     */
    void Init() override;

    /**
     * `new CStorageManipulator()`, handed to the reflected-reference builder. None of it is source, so the `unique_ptr`
     * and release that used to stand in for the funclet are gone.
     */
    [[nodiscard]] static scfa::RRef NewRef();

    /**
     * Placement-constructs one `CStorageManipulator` into caller storage and
     * returns the resulting reflected reference.
     */
    [[nodiscard]] static scfa::RRef CtrRef(void* objectStorage);

    /**
     * `delete` through the slot-0 deleting destructor.
     */
    static void Delete(void* objectStorage);

    /**
     * Destroys in place without freeing. `p->~T()` on a virtual destructor is
     * a slot-0 dispatch with the free bit clear, which is this whole function.
     */
    static void Destruct(void* objectStorage);
  };

  CStorageManipulatorTypeInfo::CStorageManipulatorTypeInfo()
  {
    scfa::PreRegisterRType(typeid(CStorageManipulator), this);
  }

  const char* CStorageManipulatorTypeInfo::GetName() const
  {
    return "CStorageManipulator";
  }

  scfa::RRef CStorageManipulatorTypeInfo::NewRef()
  {
    scfa::RRef reflected{};
    (void)scfa::RRef_CStorageManipulator(&reflected, new CStorageManipulator());
    return reflected;
  }

  scfa::RRef CStorageManipulatorTypeInfo::CtrRef(
    void* const objectStorage
  )
  {
    // MSVC8 compiles `new (p) T` to `if (p) T::T(p)`, yielding null otherwise.
    // Current compilers do not emit that test, so it is written out to keep the
    // original's tolerance of a null destination.
    CStorageManipulator* const manipulator =
      objectStorage ? std::construct_at(static_cast<CStorageManipulator*>(objectStorage)) : nullptr;

    scfa::RRef reflected{};
    (void)scfa::RRef_CStorageManipulator(&reflected, manipulator);
    return reflected;
  }

  void CStorageManipulatorTypeInfo::Delete(
    void* const objectStorage
  )
  {
    delete static_cast<CStorageManipulator*>(objectStorage);
  }

  void CStorageManipulatorTypeInfo::Destruct(
    void* const objectStorage
  )
  {
    static_cast<CStorageManipulator*>(objectStorage)->~CStorageManipulator();
  }

  // This file's prior `InstallCStorageManipulatorTypeLifecycleCallbacksRuntime`
  // was an unwired [[maybe_unused]] duplicate of that same mechanic; removed in
  // favor of the `BindRTypeLifecycleCallbacks` call below, which is the single
  // canonical, actually-called citation.

  void CStorageManipulatorTypeInfo::Init()
  {
    size_ = sizeof(CStorageManipulator);
    (void)scfa::BindRTypeLifecycleCallbacks(this, &NewRef, &CtrRef, &Delete, &Destruct);
    AddBaseIAniManipulatorToCStorageManipulatorTypeInfo(this);
    scfa::RType::Init();
    Finish();
  }
} // namespace moho

namespace
{
  [[nodiscard]] moho::CStorageManipulatorTypeInfo* AcquireCStorageManipulatorTypeInfo()
  {
    static moho::CStorageManipulatorTypeInfo sInstance;
    return &sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Constructs the startup-owned `CStorageManipulatorTypeInfo` singleton and installs process-exit cleanup. Dispatched
   * from `.CRT$XCL` (`__xc_a`), matching the guarded-singleton idiom used throughout this manipulator family.
   */
  void register_CStorageManipulatorTypeInfo()
  {
    (void)AcquireCStorageManipulatorTypeInfo();
  }

  /**
   * Serializes this manipulator into a binary write archive: 1) writes the base `IAniManipulator` subobject payload; 2)
   * writes the owning `moho::Unit` as an unowned raw-pointer RRef; 3) writes `mMax`, `mMin`.
   */
  void CStorageManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (archive == nullptr) {
      return;
    }

    const scfa::RRef ownerRef{};

    archive->Write(IAniManipulator::StaticGetClass(), this, ownerRef);

    archive->WritePointer<moho::Unit>(mUnit, scfa::TrackedPointerState::Unowned, ownerRef);

    scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>();
    archive->Write(vector3Type, &mMax, ownerRef);
    archive->Write(vector3Type, &mMin, ownerRef);
    archive->Write(vector3Type, &mCur, ownerRef);

    archive->Write(scfa::RTypeOf<moho::EEconResource>(), &mResourceType, ownerRef);
  }

  /**
   * Exact mirror of `MemberSerialize`: base payload, the owning unit as a tracked pointer, the three offsets, then the
   * resource type. Each read passes a fresh zeroed owner `RRef`.
   */
  void CStorageManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (archive == nullptr) {
      return;
    }

    scfa::RRef ownerRef{};

    archive->Read(IAniManipulator::StaticGetClass(), this, ownerRef);

    archive->ReadPointer(&mUnit, &ownerRef);

    scfa::RType* const vector3Type = scfa::RTypeOf<moho::math::Vector3f>();
    archive->Read(vector3Type, &mMax, ownerRef);
    archive->Read(vector3Type, &mMin, ownerRef);
    archive->Read(vector3Type, &mCur, ownerRef);

    archive->Read(scfa::RTypeOf<moho::EEconResource>(), &mResourceType, ownerRef);
  }

  /**
   * Writes the `CStorageManipulator` metatable Lua object into `object` and
   * returns the same destination pointer.
   */
  LuaPlus::LuaObject* func_CreateLuaCStorageManipulator(
    LuaPlus::LuaObject* const object,
    LuaPlus::LuaState* const state
  )
  {
    *object = CScrLuaMetatableFactory<CStorageManipulator>::Instance().Get(state);
    return object;
  }

} // namespace moho

namespace
{
  /**
   * See the Doxygen comment on the alias above for the full per-instantiation
   * address list.
   */
  moho::CStorageManipulatorSerializer gCStorageManipulatorSerializer;

  struct CStorageManipulatorTypeInfoStartupBootstrap
  {
    CStorageManipulatorTypeInfoStartupBootstrap()
    {
      moho::register_CStorageManipulatorTypeInfo();
    }
  };

  CStorageManipulatorTypeInfoStartupBootstrap gCStorageManipulatorTypeInfoStartupBootstrap;
} // namespace

// Phase-1 pre-registration: run this descriptor registration ahead of every
// consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CStorageManipulatorTypeInfo_7d3a2f,
  moho::register_CStorageManipulatorTypeInfo
)
