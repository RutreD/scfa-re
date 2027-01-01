// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CCollisionManipulator.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <cstddef>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Global.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/entity/Entity.h"
#include "moho/math/QuaternionMath.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/script/CScriptObject.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/Sim.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/core/Unit.h"
#include "moho/math/Quaternion.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  constexpr const char* kCollisionManipulatorLuaClassName = "CCollisionManipulator";
  constexpr const char* kCollisionManipulatorCreateCollisionDetectorHelpText =
    "CreateCollisionDetector(unit) -- create a collision detection manipulator";
  constexpr const char* kCollisionManipulatorEnableTerrainCheckHelpText =
    "Make manipulator check for terrain height intersection";
  constexpr const char* kCollisionManipulatorEnableHelpText =
    "Fixme: this should just use base manipulator enable/disable";
  constexpr const char* kCollisionManipulatorDisableHelpText =
    "Fixme: this should just use base manipulator enable/disable";
  constexpr const char* kCollisionManipulatorWatchBoneHelpText =
    "CollisionDetector:WatchBone(bone) -- add the given bone to those watched by this manipulator";
  constexpr std::uint32_t kWatchBoneActiveMask = 0x8000u;
  constexpr std::uint32_t kAnimCollisionNotifiedMask = 0x00010000u;
  constexpr std::uint32_t kTerrainCollisionNotifiedMask = 0x00020000u;
  constexpr float kAnimCollisionLocalHeight = 0.1f;
  constexpr int kCollisionManipulatorPrecedence = 99;

  /**
   * See the Doxygen comment on the declaration (CCollisionManipulator.h) for
   * the full per-instantiation address list.
   */
  moho::CCollisionManipulatorSerializer gCCollisionManipulatorSerializer;

  [[nodiscard]] moho::CScrLuaInitFormSet& SimLuaInitSet()
  {
    if (moho::CScrLuaInitFormSet* const set = moho::SCR_FindLuaInitFormSet("Sim"); set != nullptr) {
      return *set;
    }

    static moho::CScrLuaInitFormSet fallbackSet("Sim");
    return fallbackSet;
  }

  [[nodiscard]] moho::CCollisionManipulatorTypeInfo& AcquireCCollisionManipulatorTypeInfo()
  {
    static moho::CCollisionManipulatorTypeInfo sInstance;
    return sInstance;
  }

  [[nodiscard]] scfa::RType* CachedCCollisionManipulatorType()
  {
    return scfa::CachedLookup<moho::CCollisionManipulator>(moho::CCollisionManipulator::sType);
  }

  void AddIAniManipulatorBase(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::IAniManipulator>(typeInfo);
  }

  [[nodiscard]] scfa::RRef MakeIUnitRef(
    const moho::Unit* unit
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = scfa::RTypeOf<moho::IUnit>();
    if (!unit) {
      return out;
    }

    auto* const iunit = const_cast<moho::IUnit*>(static_cast<const moho::IUnit*>(unit));
    scfa::RType* dynamicType = scfa::RTypeOf<moho::IUnit>();
    try {
      dynamicType = scfa::LookupRType(typeid(*iunit));
    } catch (...) {
      dynamicType = scfa::RTypeOf<moho::IUnit>();
    }

    std::int32_t baseOffset = 0;
    const bool derived = dynamicType->IsDerivedFrom(scfa::RTypeOf<moho::IUnit>(), &baseOffset);
    SCFA_ASSERT(derived);
    if (!derived) {
      out.mObj = iunit;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = scfa::CompleteObject(iunit, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  [[nodiscard]] moho::Unit* ReadUnitPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::TrackedPointerInfo tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<moho::IUnit>());
    if (!upcast.mObj) {
      const char* const expected = scfa::RTypeOf<moho::IUnit>()->GetName();
      const char* const actual = source.GetTypeName();
      const fa::string message = scfa::STR_Printf(
        "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
        "instead",
        expected ? expected : "IUnit",
        actual ? actual : "unknown"
      );
      throw std::runtime_error(message.c_str());
    }

    auto* const iunit = static_cast<moho::IUnit*>(upcast.mObj);
    return iunit ? iunit->IsUnit() : nullptr;
  }

  void WriteUnitPointer(
    scfa::WriteArchive* archive,
    moho::Unit* unit,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::RRef objectRef = MakeIUnitRef(unit);
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  /**
   * Fires one collision callback on the owner unit as `(self, boneName, x, y, z)` through `RunScript_StrNum3`, the call
   * all three sites in `ManipulatorUpdate` make on `ownerUnit + 8`.
   */
  void DispatchOwnerScriptCallback(
    moho::Unit* const ownerUnit,
    const char* const callbackName,
    const char* const boneName,
    const moho::math::Vector3f& pos
  )
  {
    auto* const ownerEntity = static_cast<moho::Entity*>(ownerUnit);
    auto* const scriptObject = static_cast<moho::CScriptObject*>(ownerEntity);
    scriptObject->RunScriptStringNum3(callbackName, boneName, pos.x, pos.y, pos.z);
  }

  [[nodiscard]] float SampleTerrainSurfaceY(
    const moho::Sim* sim,
    const moho::math::Vector3f& pos
  )
  {
    if (!sim || !sim->mMapData) {
      return pos.y;
    }
    return sim->mMapData->GetSurface(pos);
  }

  [[nodiscard]] scfa::RRef CreateCollisionManipulatorRefOwned()
  {
    return scfa::MakeTypedRef(new moho::CCollisionManipulator(), CachedCCollisionManipulatorType());
  }

  void DeleteCollisionManipulatorOwned(
    void* object
  )
  {
    delete static_cast<moho::CCollisionManipulator*>(object);
  }

  [[nodiscard]] scfa::RRef ConstructCollisionManipulatorRefInPlace(
    void* objectStorage
  )
  {
    auto* const object = static_cast<moho::CCollisionManipulator*>(objectStorage);
    if (object) {
      new (object) moho::CCollisionManipulator();
    }
    return scfa::MakeTypedRef(object, CachedCCollisionManipulatorType());
  }

  void DestroyCollisionManipulatorInPlace(
    void* object
  )
  {
    auto* const collisionManipulator = static_cast<moho::CCollisionManipulator*>(object);
    if (collisionManipulator) {
      collisionManipulator->~CCollisionManipulator();
    }
  }
} // namespace

namespace moho
{
  scfa::RType* CCollisionManipulator::sType = nullptr;

  /**
   * Returns cached `CCollisionManipulator` metatable object from Lua
   * object-factory storage.
   */
  LuaPlus::LuaObject* func_CreateCollisionManipulatorObject(
    LuaPlus::LuaObject* const object,
    LuaPlus::LuaState* const state
  )
  {
    return SCR_WriteMetatable<CCollisionManipulator>(object, state);
  }

  CCollisionManipulator::CCollisionManipulator()
    : mOwnerUnit(nullptr)
    , mCollisionCallbacksEnabled(false)
    , mTerrainCollisionCheckEnabled(false)
  {}

  CCollisionManipulator::CCollisionManipulator(
    Unit* const ownerUnit,
    Sim* const sim
  )
    : IAniManipulator(sim, ownerUnit ? ownerUnit->AniActor : nullptr, kCollisionManipulatorPrecedence)
    , mOwnerUnit(ownerUnit)
    , mCollisionCallbacksEnabled(false)
    , mTerrainCollisionCheckEnabled(false)
  {
    if (sim != nullptr && sim->mLuaState != nullptr) {
      LuaPlus::LuaObject arg3{};
      LuaPlus::LuaObject arg2{};
      LuaPlus::LuaObject arg1{};
      LuaPlus::LuaObject scriptFactory{};
      (void)func_CreateCollisionManipulatorObject(&scriptFactory, sim->mLuaState);
      CreateLuaObject(scriptFactory, arg1, arg2, arg3);
    }
  }

  CCollisionManipulator::~CCollisionManipulator() = default;

  /**
   * Loads `IAniManipulator` base state, then the owner-unit pointer and the two
   * collision mode booleans.
   */
  void CCollisionManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef owner{};
    archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<IAniManipulator*>(this), owner);
    mOwnerUnit = ReadUnitPointer(archive, owner);
    archive->ReadBool(&mCollisionCallbacksEnabled);
    archive->ReadBool(&mTerrainCollisionCheckEnabled);
  }

  /**
   * Saves `IAniManipulator` base state, then the owner-unit pointer and the two collision mode booleans, mirroring
   * `MemberDeserialize` -- fresh zeroed owner `RRef`, not the caller's.
   */
  void CCollisionManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef owner{};
    archive->Write(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<const IAniManipulator*>(this), owner);
    WriteUnitPointer(archive, mOwnerUnit, owner);
    archive->WriteBool(mCollisionCallbacksEnabled);
    archive->WriteBool(mTerrainCollisionCheckEnabled);
  }

  scfa::RType* CCollisionManipulator::GetClass() const
  {
    return CachedCCollisionManipulatorType();
  }

  scfa::RRef CCollisionManipulator::GetDerivedObjectRef()
  {
    return scfa::MakeTypedRef(this, CachedCCollisionManipulatorType());
  }

  CCollisionManipulator* CCollisionManipulator::CreateCollisionDetector(
    Unit* const ownerUnit
  )
  {
    if (!ownerUnit) {
      return nullptr;
    }

    auto* const ownerEntity = static_cast<Entity*>(ownerUnit);
    Sim* const sim = ownerEntity ? ownerEntity->SimulationRef : nullptr;
    return new CCollisionManipulator(ownerUnit, sim);
  }

  /**
   * Reads one unit argument, allocates a collision manipulator, and pushes its
   * Lua userdata back to the stack.
   */
  int cfunc_CreateCollisionDetector(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kCollisionManipulatorCreateCollisionDetectorHelpText);

    LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
    Unit* const ownerUnit = SCR_FromLua_Unit(unitObject);
    CCollisionManipulator* const manipulator = CCollisionManipulator::CreateCollisionDetector(ownerUnit);
    if (manipulator != nullptr) {
      manipulator->mLuaObj.PushStack(state);
      return 1;
    }

    return 0;
  }

  /**
   * Publishes the global `CreateCollisionDetector(unit)` Lua binder.
   */
  CScrLuaInitForm* func_CreateCollisionDetector_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      SimLuaInitSet(),
      "CreateCollisionDetector",
      &moho::cfunc_CreateCollisionDetector,
      nullptr,
      "<global>",
      kCollisionManipulatorCreateCollisionDetectorHelpText
    );
    return &binder;
  }

  void CCollisionManipulator::SetTerrainCollisionCheckEnabled(
    const bool enabled
  ) noexcept
  {
    mTerrainCollisionCheckEnabled = enabled;
  }

  /**
   * Reads `(manipulator, enabled)` and toggles terrain collision checks.
   */
  int cfunc_CCollisionManipulatorEnableTerrainCheck(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kCollisionManipulatorEnableTerrainCheckHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    CCollisionManipulator* const manipulator = SCR_FromLua_CCollisionManipulator(manipulatorObject, state);

    LuaPlus::LuaStackObject enabledArg(state, 2);
    manipulator->SetTerrainCollisionCheckEnabled(enabledArg.GetBoolean());
    return 0;
  }

  /**
   * Publishes the `CCollisionManipulator:EnableTerrainCheck(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorEnableTerrainCheck_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      SimLuaInitSet(),
      "EnableTerrainCheck",
      &moho::cfunc_CCollisionManipulatorEnableTerrainCheck,
      &CScrLuaMetatableFactory<CCollisionManipulator>::Instance(),
      kCollisionManipulatorLuaClassName,
      kCollisionManipulatorEnableTerrainCheckHelpText
    );
    return &binder;
  }

  /**
   * Reads one manipulator argument and enables collision callback checks.
   */
  int cfunc_CCollisionManipulatorEnable(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kCollisionManipulatorEnableHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    CCollisionManipulator* const manipulator = SCR_FromLua_CCollisionManipulator(manipulatorObject, state);
    manipulator->EnableCollisionCallbacks();
    return 0;
  }

  /**
   * Publishes the `CCollisionManipulator:Enable()` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorEnable_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      SimLuaInitSet(),
      "Enable",
      &moho::cfunc_CCollisionManipulatorEnable,
      &CScrLuaMetatableFactory<CCollisionManipulator>::Instance(),
      kCollisionManipulatorLuaClassName,
      kCollisionManipulatorEnableHelpText
    );
    return &binder;
  }

  /**
   * Reads one manipulator argument and disables collision callback checks.
   */
  int cfunc_CCollisionManipulatorDisable(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kCollisionManipulatorDisableHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    CCollisionManipulator* const manipulator = SCR_FromLua_CCollisionManipulator(manipulatorObject, state);
    manipulator->DisableCollisionCallbacks();
    return 0;
  }

  /**
   * Publishes the `CCollisionManipulator:Disable()` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorDisable_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      SimLuaInitSet(),
      "Disable",
      &moho::cfunc_CCollisionManipulatorDisable,
      &CScrLuaMetatableFactory<CCollisionManipulator>::Instance(),
      kCollisionManipulatorLuaClassName,
      kCollisionManipulatorDisableHelpText
    );
    return &binder;
  }

  /**
   * Reads `(manipulator, bone)` and adds the resolved bone to the watch list.
   */
  int cfunc_CCollisionManipulatorWatchBone(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kCollisionManipulatorWatchBoneHelpText);

    LuaPlus::LuaObject manipulatorObject(LuaPlus::LuaStackObject(state, 1));
    CCollisionManipulator* const manipulator = SCR_FromLua_CCollisionManipulator(manipulatorObject, state);

    LuaPlus::LuaStackObject boneArg(state, 2);
    CAniActor* const aniActor = static_cast<CAniActor*>(manipulator->mOwnerActor);
    const int boneIndex = aniActor ? aniActor->ResolveBoneIndex(boneArg) : -1;
    if (boneIndex < 0) {
      LuaPlus::LuaState::Error(boneArg.m_state, "A legal bone is required");
    }

    (void)manipulator->WatchBone(boneIndex);
    return 0;
  }

  /**
   * Publishes the `CCollisionManipulator:WatchBone(bone)` Lua binder.
   */
  CScrLuaInitForm* func_CCollisionManipulatorWatchBone_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      SimLuaInitSet(),
      "WatchBone",
      &moho::cfunc_CCollisionManipulatorWatchBone,
      &CScrLuaMetatableFactory<CCollisionManipulator>::Instance(),
      kCollisionManipulatorLuaClassName,
      kCollisionManipulatorWatchBoneHelpText
    );
    return &binder;
  }

  void CCollisionManipulator::EnableCollisionCallbacks() noexcept
  {
    mCollisionCallbacksEnabled = true;
  }

  void CCollisionManipulator::DisableCollisionCallbacks() noexcept
  {
    mCollisionCallbacksEnabled = false;
    for (auto* watchBone = mWatchBones.begin(); watchBone != mWatchBones.end(); ++watchBone) {
      watchBone->mFlags &= ~static_cast<int>(kAnimCollisionNotifiedMask);
    }
  }

  int CCollisionManipulator::WatchBone(
    const int boneIndex
  )
  {
    if (boneIndex < 0) {
      return -1;
    }
    return AddWatchBone(boneIndex);
  }

  namespace
  {
    /**
     * Its own function (engine refactor) so that `EvaluatePoseStep` tests the same instructions.
     */
    [[nodiscard]] bool IsBelowTerrainSurface(
      const Sim* const sim,
      const moho::math::Vector3f& bonePos
    )
    {
      const float surfaceY = SampleTerrainSurfaceY(sim, bonePos);
      return surfaceY > bonePos.y;
    }

    /**
     * Its own function (engine refactor), shared with `EvaluatePoseStep`.
     */
    [[nodiscard]] moho::math::Vector3f OwnerLocalBonePosition(
      Unit* const ownerUnit,
      const moho::math::Vector3f& bonePos
    )
    {
      const VTransform& ownerTransform = ownerUnit->GetTransform();
      const moho::math::Vector3f offset{
        bonePos.x - ownerTransform.pos_.x,
        bonePos.y - ownerTransform.pos_.y,
        bonePos.z - ownerTransform.pos_.z,
      };
      const moho::math::Quaternionf inverseOrient = ConjugateQuat(ownerTransform.orient_);
      moho::math::Vector3f localPos{};
      MultQuadVec(&localPos, &offset, &inverseOrient);
      return localPos;
    }
  } // namespace

  /**
   * The update writes no bone; it reads each active watch bone's composite position and changes that bone's notified
   * flag, with a script call, when the bone crosses the surface (terrain check) or the 0.1 line in the owner's frame.
   */
  std::uint8_t CCollisionManipulator::EvaluatePoseStep(
    bool& outSteady
  ) const
  {
    outSteady = false;
    if (!mCollisionCallbacksEnabled || !mOwnerUnit) {
      outSteady = true;
      return kPoseWriteNone;
    }
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
    const auto watchCount = static_cast<std::uint32_t>(mWatchBones.end() - mWatchBones.begin());
    if (!mSteadyValid || watchCount != mSteadyWatchCount) {
      return kPoseWriteNone;
    }
    const CAniPose* const pose = mOwnerActor->mPose.get();
    std::uint32_t slot = 0u;
    for (const auto* watchBone = mWatchBones.begin(); watchBone != mWatchBones.end(); ++watchBone, ++slot) {
      const auto flags = static_cast<std::uint32_t>(watchBone->mFlags);
      if (
        (flags & kWatchBoneActiveMask) == 0u || static_cast<std::uint32_t>(watchBone->mBoneIndex) >= pose->mBones.size()
      ) {
        continue;
      }
      if ((mSteadyBoneMask & (1u << slot)) == 0u) {
        return kPoseWriteNone; // the last update did not test this bone
      }
      const moho::math::Vector3f& bonePos = mSteadyBonePos[slot];
      if (mTerrainCollisionCheckEnabled) {
        const bool below = IsBelowTerrainSurface(mOwnerSim, bonePos);
        if (below != ((flags & kTerrainCollisionNotifiedMask) != 0u)) {
          return kPoseWriteNone;
        }
        continue;
      }
      const moho::math::Vector3f localPos = OwnerLocalBonePosition(mOwnerUnit, bonePos);
      if ((kAnimCollisionLocalHeight > localPos.y) != ((flags & kAnimCollisionNotifiedMask) != 0u)) {
        return kPoseWriteNone;
      }
    }
    outSteady = true;
#endif
    return kPoseWriteNone;
  }

  /**
   * For each active watched pose bone, either tracks the bone's world position against the terrain/water surface
   * (`OnAnimTerrainCollision` / `OnNotAnimTerrainCollision`) or, without the terrain check.
   */
  bool CCollisionManipulator::ManipulatorUpdate()
  {
#if SCFA_ARCH_64BIT
    mSteadyValid = false; // Added in our engine implementation (sim_PoseSteadySkip)
#endif
    if (!mCollisionCallbacksEnabled || !mOwnerUnit) {
      return false;
    }

    // Watched bones are read from the owner actor's pose
    // (`mOwnerActor->mPose->mBones[idx]`, stride 0x4C), and the bone name for
    // every callback comes from the actor's skeleton.
    CAniPose* const pose = mOwnerActor->mPose.get();
    const auto lookupBoneName = [this](const int boneIndex) -> const char* {
      const std::shared_ptr<const CAniSkel> skeleton = mOwnerActor->GetSkeleton();
      return skeleton->GetBone(static_cast<std::uint32_t>(boneIndex))->mBoneName;
    };

#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_PoseSteadySkip): the positions tested, by watch slot (a
    // counter, not the cursor's offset: a script may grow the watch list), and whether a script ran.
    const auto watchCount = static_cast<std::uint32_t>(mWatchBones.end() - mWatchBones.begin());
    std::uint32_t steadySlot = 0u;
    std::uint32_t steadyMask = 0u;
    bool steadyRecordable = watchCount <= kSteadyBoneSlots;
#endif
    for (auto* watchBone = mWatchBones.begin(); watchBone != mWatchBones.end(); ++watchBone) {
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
      const std::uint32_t slot = steadySlot++;
#endif
      if ((static_cast<std::uint32_t>(watchBone->mFlags) & kWatchBoneActiveMask) == 0u) {
        continue;
      }

      const int boneIndex = watchBone->mBoneIndex;
      if (static_cast<std::uint32_t>(boneIndex) >= pose->mBones.size()) {
        continue;
      }
      const CAniPoseBone& poseBone = pose->mBones[static_cast<std::size_t>(boneIndex)];
      const moho::math::Vector3f bonePos = poseBone.GetCompositeTransform().pos_;
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
      if (slot < kSteadyBoneSlots) {
        mSteadyBonePos[slot] = bonePos;
        steadyMask |= 1u << slot;
      }
#endif

      if (mTerrainCollisionCheckEnabled) {
        // World bone position against max(terrain, water) at its x/z; `below`
        // is `surface > bone.y`.
        const bool below = IsBelowTerrainSurface(mOwnerSim, bonePos);

        const std::uint32_t flags = static_cast<std::uint32_t>(watchBone->mFlags);
        if ((flags & kTerrainCollisionNotifiedMask) != 0u) {
          if (below) {
            continue;
          }
          // Clear first, then fire with the world position.
          watchBone->mFlags = static_cast<int>(flags & ~kTerrainCollisionNotifiedMask);
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
          steadyRecordable = false;
#endif
          DispatchOwnerScriptCallback(mOwnerUnit, "OnNotAnimTerrainCollision", lookupBoneName(boneIndex), bonePos);
        } else if (below) {
          // Set first, then fire with the world position.
          watchBone->mFlags = static_cast<int>(flags | kTerrainCollisionNotifiedMask);
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
          steadyRecordable = false;
#endif
          DispatchOwnerScriptCallback(mOwnerUnit, "OnAnimTerrainCollision", lookupBoneName(boneIndex), bonePos);
        }
        continue;
      }

      // Bone position in the unit's local frame.
      const moho::math::Vector3f localPos = OwnerLocalBonePosition(mOwnerUnit, bonePos);

      if (kAnimCollisionLocalHeight > localPos.y) {
        if ((static_cast<std::uint32_t>(watchBone->mFlags) & kAnimCollisionNotifiedMask) == 0u) {
#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
          steadyRecordable = false;
#endif
          // Fire with the local position, then set the bit.
          DispatchOwnerScriptCallback(mOwnerUnit, "OnAnimCollision", lookupBoneName(boneIndex), localPos);
          watchBone->mFlags =
            static_cast<int>(static_cast<std::uint32_t>(watchBone->mFlags) | kAnimCollisionNotifiedMask);
        }
      } else {
        watchBone->mFlags =
          static_cast<int>(static_cast<std::uint32_t>(watchBone->mFlags) & ~kAnimCollisionNotifiedMask);
      }
    }

#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
    mSteadyBoneMask = steadyMask;
    mSteadyWatchCount = watchCount;
    mSteadyValid = steadyRecordable;
#endif

    return false;
  }

  /**
   * Stores one factory-table slot index used by CScrLuaObjectFactory::Get.
   */
  CScrLuaMetatableFactory<CCollisionManipulator>& CScrLuaMetatableFactory<CCollisionManipulator>::Instance()
  {
    static CScrLuaMetatableFactory<CCollisionManipulator> instance(CScrLuaObjectFactory::AllocateFactoryObjectIndex());
    return instance;
  }

  /**
   * Stores one factory-table slot index used by CScrLuaObjectFactory::Get.
   */
  CScrLuaMetatableFactory<CCollisionManipulator>::CScrLuaMetatableFactory(
    const std::int32_t factoryObjectIndex
  )
    : CScrLuaObjectFactory(factoryObjectIndex)
  {}

  LuaPlus::LuaObject CScrLuaMetatableFactory<CCollisionManipulator>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  CCollisionManipulatorTypeInfo::~CCollisionManipulatorTypeInfo() = default;

  const char* CCollisionManipulatorTypeInfo::GetName() const
  {
    return "CCollisionManipulator";
  }

  void CCollisionManipulatorTypeInfo::Init()
  {
    size_ = sizeof(CCollisionManipulator);
    (void)scfa::BindRTypeLifecycleCallbacks(
      this,
      &CreateCollisionManipulatorRefOwned,
      &ConstructCollisionManipulatorRefInPlace,
      &DeleteCollisionManipulatorOwned,
      &DestroyCollisionManipulatorInPlace
    );
    scfa::RType::Init();
    AddIAniManipulatorBase(this);
    Finish();
  }

  /**
   * Constructs/preregisters startup RTTI metadata for `CCollisionManipulator`.
   */
  scfa::RType* preregister_CCollisionManipulatorTypeInfo()
  {
    CCollisionManipulatorTypeInfo& typeInfo = AcquireCCollisionManipulatorTypeInfo();
    scfa::PreRegisterRType(typeid(CCollisionManipulator), &typeInfo);
    return &typeInfo;
  }

  /**
   * Forces this translation unit's global `CCollisionManipulatorSerializer` instance to link into the reflection
   * bootstrap sequence.
   */
  void register_CCollisionManipulatorSerializer()
  {
    (void)gCCollisionManipulatorSerializer;
  }

  /**
   * Preregisters `CCollisionManipulator` RTTI and installs process-exit cleanup.
   */
  void register_CCollisionManipulatorTypeInfo()
  {
    (void)preregister_CCollisionManipulatorTypeInfo();
  }
} // namespace moho

namespace scfa
{

} // namespace scfa

namespace
{
  struct CCollisionManipulatorTypeInfoBootstrap
  {
    CCollisionManipulatorTypeInfoBootstrap()
    {
      (void)moho::register_CCollisionManipulatorTypeInfo();
      moho::register_CCollisionManipulatorSerializer();
    }
  };

  [[maybe_unused]] CCollisionManipulatorTypeInfoBootstrap gCCollisionManipulatorTypeInfoBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_CCollisionManipulatorTypeInfo_fb0e04,
  moho::preregister_CCollisionManipulatorTypeInfo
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
  struct CCollisionManipulatorLuaFuncDefBootstrap
  {
    CCollisionManipulatorLuaFuncDefBootstrap()
    {
      (void)::moho::func_CreateCollisionDetector_LuaFuncDef();
      (void)::moho::func_CCollisionManipulatorEnableTerrainCheck_LuaFuncDef();
      (void)::moho::func_CCollisionManipulatorEnable_LuaFuncDef();
      (void)::moho::func_CCollisionManipulatorDisable_LuaFuncDef();
      (void)::moho::func_CCollisionManipulatorWatchBone_LuaFuncDef();
    }
  };

  const CCollisionManipulatorLuaFuncDefBootstrap gCCollisionManipulatorLuaFuncDefBootstrap{};
} // namespace
