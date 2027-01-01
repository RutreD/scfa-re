// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CAnimationManipulator.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <new>
#include <typeinfo>
#include <vector>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/String.h"
#include "legacy/containers/Vector.h"
#include "legacy/math/X87Math.h"
#include "moho/animation/AnimKernel.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniSkel.h"
#include "moho/animation/CAnimTexture.h"
#include "moho/animation/PoseJobs.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/WeakPtr.h"
#include "moho/resource/RScaResource.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "moho/animation/CAniPose.h"
#include "moho/math/QuaternionMath.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "platform/NanSign.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/console/CConCommand.h"

namespace moho
{
  bool sim_AnimRestCache = true;
  TConVar<bool> gTConVar_sim_AnimRestCache(
    "sim_AnimRestCache",
    "64-bit: an animation's bone update takes each bone's inverted rest transform from its skeleton's table, made "
    "once, instead of copying the skeleton handle and inverting the transform for every bone on every tick (same "
    "values).",
    &sim_AnimRestCache
  );
  bool sim_AnimRestCacheCheck = false;
  TConVar<bool> gTConVar_sim_AnimRestCacheCheck(
    "sim_AnimRestCacheCheck",
    "With sim_AnimRestCache: also invert the rest transform as before and log ANIMRESTCACHE mismatch lines when the "
    "two differ.",
    &sim_AnimRestCacheCheck
  );

  bool sim_AnimKernel = true;
  TConVar<bool> gTConVar_sim_AnimKernel(
    "sim_AnimKernel",
    "x86/x64, with sim_AnimRestCache: an animation with at least four bone tracks blends its keys and composes them "
    "with the rest inverses and the bones four tracks at a time with SSE, each lane in the scalar order (same values); "
    "fewer tracks, a bone named twice or a bone without a cached inverse take the scalar path.",
    &sim_AnimKernel
  );
  bool sim_AnimKernelCheck = false;
  TConVar<bool> gTConVar_sim_AnimKernelCheck(
    "sim_AnimKernelCheck",
    "With sim_AnimKernel: also compute every kernel bone on the scalar path and log ANIMKERNEL mismatch lines when "
    "the two differ (the scalar value is used).",
    &sim_AnimKernelCheck
  );
} // namespace moho

namespace
{
  constexpr const char* kLuaExpectedRangeWarning = "%s\n  accepts %d to %d arguments, but received %d";
  constexpr const char* kCreateAnimatorName = "CreateAnimator";
  constexpr const char* kCreateAnimatorClassName = "<global>";
  constexpr const char* kCreateAnimatorHelpText = "CreateAnimator(unit) -- create a manipulator for playing animations";
  constexpr const char* kPlayAnimName = "PlayAnim";
  constexpr const char* kSetRateName = "SetRate";
  constexpr const char* kGetRateName = "GetRate";
  constexpr const char* kGetAnimationFractionName = "GetAnimationFraction";
  constexpr const char* kSetAnimationFractionName = "SetAnimationFraction";
  constexpr const char* kGetAnimationTimeName = "GetAnimationTime";
  constexpr const char* kSetAnimationTimeName = "SetAnimationTime";
  constexpr const char* kGetAnimationDurationName = "GetAnimationDuration";
  constexpr const char* kSetBoneEnabledName = "SetBoneEnabled";
  constexpr const char* kSetOverwriteModeName = "SetOverwriteMode";
  constexpr const char* kSetDisableOnSignalName = "SetDisableOnSignal";
  constexpr const char* kSetDirectionalAnimName = "SetDirectionalAnim";
  constexpr const char* kAnimationLuaClassName = "CAnimationManipulator";
  constexpr const char* kSetRateHelpText = "AnimationManipulator:SetRate(rate)\n"
                                           "Set the relative rate at which this anim plays; 1.0 is normal speed.\n"
                                           "Rate can be negative to play backwards or 0 to pause.";
  constexpr const char* kGetRateHelpText = "rate = AnimationManipulator:GetRate()";
  constexpr const char* kGetAnimationFractionHelpText = "fraction = AnimationManipulator:GetAnimationFraction()";
  constexpr const char* kSetAnimationFractionHelpText = "AnimationManipulator:SetAnimationFraction(fraction)";
  constexpr const char* kGetAnimationTimeHelpText = "time = AnimationManipulator:GetAnimationTime()";
  constexpr const char* kSetAnimationTimeHelpText = "AnimationManipulator:SetAnimationTime(fraction)";
  constexpr const char* kGetAnimationDurationHelpText = "duration = AnimationManipulator:GetAnimationDuration()";
  constexpr const char* kSetBoneEnabledHelpText =
    "AnimationManipulator:SetBoneEnabled(bone, value, include_decscendants=true)";
  constexpr const char* kSetOverwriteModeHelpText = "AnimationManipulator:SetOverwriteMode(bool)";
  constexpr const char* kSetDisableOnSignalHelpText = "AnimationManipulator:SetDisableOnSignal(bool)";
  constexpr const char* kSetDirectionalAnimHelpText = "AnimationManipulator:SetDirectionalAnim(bool)";
  constexpr const char* kPlayAnimHelpText = "AnimManipulator:PlayAnim(entity, animName, looping=false)";

  /**
   * The SCA file header record, read in place from the loaded file bytes
   * (pointer-free on-disk data, so the same layout on every architecture).
   * `moho::SScaHeader` (RScaResource.h) describes the same record, but its
   * +0x08/+0x10 names (boneCount/keysPerBone) are really the frame count and
   * the bone-track count, as the frame stride shows.
   */
  struct AnimationClipHeader
  {
    char mMagic[4]; // "ANIM"
    std::uint32_t mVersion;
    std::uint32_t mFrameCount;
    float mDurationSeconds;
    std::uint32_t mBoneTrackCount;
    std::uint32_t mBoneNameTableOffset; // from the header start; NUL-separated names
  };

  /**
   * The loaded SCA image: `RScaResource::mStart` is the file header, `RScaResource::mEnd` the animation
   * section (a 28-byte root transform, then the frames).
   */
  [[nodiscard]] const AnimationClipHeader* ScaClipHeader(
    const moho::RScaResource& resource
  ) noexcept
  {
    return reinterpret_cast<const AnimationClipHeader*>(resource.mStart);
  }

  /**
   * Frame `index` of a clip: the animation section starts with a 28-byte root transform.
   */
  [[nodiscard]] const moho::SScaAnimKey* AnimationFrameKeys(
    const moho::RScaResource& resource,
    const std::uint32_t boneTrackCount,
    const std::int32_t index
  )
  {
    const std::size_t frameStride = sizeof(moho::SScaAnimKey) * static_cast<std::size_t>(boneTrackCount) + 8u;
    const char* const frame =
      resource.mEnd + sizeof(moho::SScaAnimDataHeader) + static_cast<std::size_t>(index) * frameStride;
    return reinterpret_cast<const moho::SScaAnimKey*>(frame + 8);
  }

  /**
   * Returns the skeleton bone a pose bone was built from (`skel->mBones[bone.mIdx]`),
   * or null when the pose's skeleton has no such index.
   */
  [[nodiscard]] const moho::SAniSkelBone* SkeletonBoneForPoseBone(
    const moho::CAniPoseBone& bone
  )
  {
    const std::shared_ptr<const moho::CAniSkel> skeleton = bone.mPose->GetSkeleton();
    return skeleton->GetBone(static_cast<std::uint32_t>(bone.mIdx));
  }

  [[nodiscard]] const AnimationClipHeader* GetAnimationClipHeader(
    const std::shared_ptr<moho::RScaResource>& ref
  )
  {
    if (!ref) {
      return nullptr;
    }

    return ScaClipHeader(*ref);
  }

  [[noreturn]] void RaiseLuaErrorWithMessage(
    lua_State* const rawState,
    const char* const message
  )
  {
    lua_pushstring(rawState, message);
    (void)lua_gettop(rawState);
    lua_error(rawState);
    std::abort();
  }

  /**
   * Resolves one Lua bone selector (name/index) for the manipulator owner
   * actor skeleton and raises Lua errors for unknown/invalid selectors.
   */
  [[nodiscard]] int ResolveAnimationBoneIndex(
    LuaPlus::LuaStackObject& boneArg,
    const moho::CAnimationManipulator& manipulator,
    lua_State* const rawState
  )
  {
    if (lua_isstring(rawState, boneArg.m_stackIndex) != 0) {
      const char* boneName = lua_tostring(rawState, boneArg.m_stackIndex);
      if (boneName == nullptr) {
        boneArg.TypeError("string");
        boneName = "";
      }

      const moho::CAniActor* const ownerActor = manipulator.mOwnerActor;
      SCFA_ASSERT(ownerActor != nullptr);
      const std::shared_ptr<const moho::CAniSkel> skeleton =
        ownerActor ? ownerActor->GetSkeleton() : std::shared_ptr<const moho::CAniSkel>{};
      const int boneIndex = skeleton ? skeleton->FindBoneIndex(boneName) : -1;
      if (boneIndex < 0) {
        const fa::string msg = scfa::STR_Printf("Bone %s missing", boneName);
        RaiseLuaErrorWithMessage(rawState, msg.c_str());
      }
      return boneIndex;
    }

    if (lua_type(rawState, boneArg.m_stackIndex) != LUA_TNUMBER) {
      RaiseLuaErrorWithMessage(rawState, "Unable to resolve bone from lua object. Must be string or int.");
    }

    const int boneIndex = boneArg.GetInteger();
    const moho::CAniActor* const ownerActor = manipulator.mOwnerActor;
    SCFA_ASSERT(ownerActor != nullptr);
    const std::shared_ptr<const moho::CAniSkel> skeleton =
      ownerActor ? ownerActor->GetSkeleton() : std::shared_ptr<const moho::CAniSkel>{};
    const moho::SAniSkelBone* const bone =
      (skeleton != nullptr && boneIndex >= 0) ? skeleton->GetBone(static_cast<std::uint32_t>(boneIndex)) : nullptr;
    if (bone == nullptr) {
      const fa::string msg = scfa::STR_Printf("Bone %i missing", boneIndex);
      RaiseLuaErrorWithMessage(rawState, msg.c_str());
    }

    return boneIndex;
  }

  /**
   * Registers `IAniManipulator` as the zero-offset base of the animation manipulator type, caching the descriptor in
   * `IAniManipulator::sType` on first lookup - that static is what the other manipulator reflection paths read.
   */
  void AddIAniManipulatorBase(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBaseViaSlot<moho::IAniManipulator>(typeInfo);
  }

  using TypeInfo = moho::CAnimationManipulatorTypeInfo;

  [[nodiscard]] TypeInfo& GetCAnimationManipulatorTypeInfo() noexcept
  {
    static TypeInfo sInstance;
    return sInstance;
  }

} // namespace

namespace moho
{
  /**
   * Materializes the `CAnimationManipulator` Lua userdata factory object.
   */
  [[nodiscard]] LuaPlus::LuaObject func_CreateCAnimationManipulatorObject(
    LuaPlus::LuaState* const state
  )
  {
    return CScrLuaMetatableFactory<CAnimationManipulator>::Instance().Get(state);
  }

  int cfunc_CreateAnimator(lua_State* luaContext);
  int cfunc_CAnimationManipulatorPlayAnim(lua_State* luaContext);
  int cfunc_CAnimationManipulatorPlayAnimL(LuaPlus::LuaState* state);

  scfa::RType* CAnimationManipulator::sType = nullptr;
  CScrLuaMetatableFactory<CAnimationManipulator> CScrLuaMetatableFactory<CAnimationManipulator>::sInstance{};

  /**
   * Stores one metatable-factory index used by `CScrLuaObjectFactory::Get`.
   */
  CScrLuaMetatableFactory<CAnimationManipulator>::CScrLuaMetatableFactory()
    : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
  {}

  CScrLuaMetatableFactory<CAnimationManipulator>& CScrLuaMetatableFactory<CAnimationManipulator>::Instance()
  {
    return sInstance;
  }

  /**
   * Creates the default metatable used by `CAnimationManipulator` Lua userdata.
   */
  LuaPlus::LuaObject CScrLuaMetatableFactory<CAnimationManipulator>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CreateAnimatorL`.
   */
  int cfunc_CreateAnimator(
    lua_State* const luaContext
  )
  {
    return cfunc_CreateAnimatorL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global `CreateAnimator(unit, [bindGoalUnit])` Lua binder.
   */
  CScrLuaInitForm* func_CreateAnimator_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCreateAnimatorName,
      &moho::cfunc_CreateAnimator,
      nullptr,
      kCreateAnimatorClassName,
      kCreateAnimatorHelpText
    );
    return &binder;
  }

  /**
   * Reads `(unit, [bool])`, creates one animation manipulator bound to that
   * unit's actor/sim lane, and returns the Lua userdata.
   */
  int cfunc_CreateAnimatorL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(state, kLuaExpectedRangeWarning, kCreateAnimatorHelpText, 1, 2, argumentCount);
    }

    const LuaPlus::LuaObject unitObject(LuaPlus::LuaStackObject(state, 1));
    Unit* const unit = SCR_FromLua_Unit(unitObject);
    const bool bindGoalUnit = argumentCount > 1 ? LuaPlus::LuaStackObject(state, 2).GetBoolean() : false;

    CAnimationManipulator* const manipulator =
      [&] { // Added in our engine implementation: made in the unit's part block (sim_UnitParts)
      const SUnitPartScope partScope(unit);
      return new CAnimationManipulator(unit->SimulationRef, unit->AniActor, bindGoalUnit ? unit : nullptr);
    }();
    manipulator->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorPlayAnimL`.
   */
  int cfunc_CAnimationManipulatorPlayAnim(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorPlayAnimL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Reads `(animManipulator, filename, [looping])`, validates filename, loads
   * one animation resource by path, and applies it as current clip state.
   */
  int cfunc_CAnimationManipulatorPlayAnimL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 3) {
      LuaPlus::LuaState::Error(state, kLuaExpectedRangeWarning, kPlayAnimHelpText, 2, 3, argumentCount);
    }

    if (lua_type(rawState, 2) == LUA_TNIL) {
      return 0;
    }

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    LuaPlus::LuaStackObject filenameArg(state, 2);
    const char* const filename = lua_tostring(rawState, 2);
    if (filename == nullptr) {
      filenameArg.TypeError("string");
      lua_pushstring(rawState, "PlayAnim: file name is empty");
      (void)lua_gettop(rawState);
      lua_error(rawState);
    }
    if (filename[0] == '\0') {
      lua_pushstring(rawState, "PlayAnim: file name is empty");
      (void)lua_gettop(rawState);
      lua_error(rawState);
    }

    bool looping = false;
    if (lua_gettop(rawState) >= 3) {
      LuaPlus::LuaStackObject loopingArg(state, 3);
      looping = loopingArg.GetBoolean();
    }

    manipulator->SetAnimationResource(looping, moho::GetScaResource(filename));
    lua_settop(rawState, 1);
    return 1;
  }

  /**
   * Publishes the `CAnimationManipulator:PlayAnim(...)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorPlayAnim_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kPlayAnimName,
      &moho::cfunc_CAnimationManipulatorPlayAnim,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kPlayAnimHelpText
    );
    return &binder;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetRateL`.
   */
  int cfunc_CAnimationManipulatorSetRate(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorSetRateL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:SetRate(rate)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetRate_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetRateName,
      &moho::cfunc_CAnimationManipulatorSetRate,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kSetRateHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator object and applies a new playback rate.
   */
  int cfunc_CAnimationManipulatorSetRateL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetRateHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    const LuaPlus::LuaStackObject rateArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      rateArg.TypeError("number");
    }

    const float rate = static_cast<float>(lua_tonumber(rawState, 2));
    manipulator->SetRate(rate);
    lua_settop(rawState, 1);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetRateL`.
   */
  int cfunc_CAnimationManipulatorGetRate(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorGetRateL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:GetRate()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetRate_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetRateName,
      &moho::cfunc_CAnimationManipulatorGetRate,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kGetRateHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and returns current playback
   * rate.
   */
  int cfunc_CAnimationManipulatorGetRateL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetRateHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);
    lua_pushnumber(rawState, manipulator->GetRate());
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetAnimationFractionL`.
   */
  int cfunc_CAnimationManipulatorGetAnimationFraction(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorGetAnimationFractionL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:GetAnimationFraction()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationFraction_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetAnimationFractionName,
      &moho::cfunc_CAnimationManipulatorGetAnimationFraction,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kGetAnimationFractionHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and returns normalized
   * animation progress.
   */
  int cfunc_CAnimationManipulatorGetAnimationFractionL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetAnimationFractionHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);
    lua_pushnumber(rawState, manipulator->GetAnimationFraction());
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetAnimationFractionL`.
   */
  int cfunc_CAnimationManipulatorSetAnimationFraction(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorSetAnimationFractionL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:SetAnimationFraction(fraction)` Lua
   * binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetAnimationFraction_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetAnimationFractionName,
      &moho::cfunc_CAnimationManipulatorSetAnimationFraction,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kSetAnimationFractionHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua, clamps fraction into `[0, 1]`
   * and applies the new playback position.
   */
  int cfunc_CAnimationManipulatorSetAnimationFractionL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetAnimationFractionHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    const LuaPlus::LuaStackObject fractionArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      fractionArg.TypeError("number");
    }

    float fraction = static_cast<float>(lua_tonumber(rawState, 2));
    // `f > 1 ? 1 : f`, then `f > 0 ? f : 0` (NaN -> 0).
    fraction = (fraction > 1.0f) ? 1.0f : fraction;
    fraction = (fraction > 0.0f) ? fraction : 0.0f;
    manipulator->SetAnimationFraction(fraction);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetAnimationTimeL`.
   */
  int cfunc_CAnimationManipulatorGetAnimationTime(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorGetAnimationTimeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:GetAnimationTime()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationTime_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetAnimationTimeName,
      &moho::cfunc_CAnimationManipulatorGetAnimationTime,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kGetAnimationTimeHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and returns current animation
   * time in seconds.
   */
  int cfunc_CAnimationManipulatorGetAnimationTimeL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetAnimationTimeHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);
    lua_pushnumber(rawState, manipulator->GetAnimationTime());
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetAnimationTimeL`.
   */
  int cfunc_CAnimationManipulatorSetAnimationTime(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorSetAnimationTimeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:SetAnimationTime(fraction)` Lua
   * binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetAnimationTime_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetAnimationTimeName,
      &moho::cfunc_CAnimationManipulatorSetAnimationTime,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kSetAnimationTimeHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and applies the requested
   * absolute animation time.
   */
  int cfunc_CAnimationManipulatorSetAnimationTimeL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetAnimationTimeHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    const LuaPlus::LuaStackObject timeArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      timeArg.TypeError("number");
    }

    const float timeSeconds = static_cast<float>(lua_tonumber(rawState, 2));
    manipulator->SetAnimationTime(timeSeconds);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetAnimationDurationL`.
   */
  int cfunc_CAnimationManipulatorGetAnimationDuration(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorGetAnimationDurationL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:GetAnimationDuration()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationDuration_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetAnimationDurationName,
      &moho::cfunc_CAnimationManipulatorGetAnimationDuration,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kGetAnimationDurationHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and returns clip duration in
   * seconds.
   */
  int cfunc_CAnimationManipulatorGetAnimationDurationL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetAnimationDurationHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);
    lua_pushnumber(rawState, manipulator->GetAnimationDuration());
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetBoneEnabledL`.
   */
  int cfunc_CAnimationManipulatorSetBoneEnabled(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorSetBoneEnabledL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:SetBoneEnabled(bone, value, include_decscendants=true)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetBoneEnabled_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetBoneEnabledName,
      &moho::cfunc_CAnimationManipulatorSetBoneEnabled,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kSetBoneEnabledHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator, one bone selector (name/index), and
   * enable flags from Lua, then toggles the bone lane.
   */
  int cfunc_CAnimationManipulatorSetBoneEnabledL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 3 || argumentCount > 4) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kSetBoneEnabledHelpText, 3, 4, argumentCount
      );
    }

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    LuaPlus::LuaStackObject boneArg(state, 2);
    const int boneIndex = ResolveAnimationBoneIndex(boneArg, *manipulator, rawState);

    LuaPlus::LuaStackObject enabledArg(state, 3);
    const bool enabled = enabledArg.GetBoolean();

    // Without it the descendants are included; with it, `GetBoolean` true
    // clears the flag and false sets it. So
    // `SetBoneEnabled(bone, value, false)` also switches the bone's
    // descendants, and `true` switches the bone alone, against what the help
    // text says.
    bool includeDescendants = true;
    if (lua_gettop(rawState) >= 4) {
      LuaPlus::LuaStackObject includeArg(state, 4);
      includeDescendants = !includeArg.GetBoolean();
    }

    manipulator->SetBoneEnabled(boneIndex, includeDescendants, enabled);
    lua_settop(rawState, 1);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetOverwriteModeL`.
   */
  int cfunc_CAnimationManipulatorSetOverwriteMode(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorSetOverwriteModeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:SetOverwriteMode(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetOverwriteMode_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetOverwriteModeName,
      &moho::cfunc_CAnimationManipulatorSetOverwriteMode,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kSetOverwriteModeHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and updates overwrite-mode
   * behavior.
   */
  int cfunc_CAnimationManipulatorSetOverwriteModeL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kSetOverwriteModeHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    manipulator->SetOverwriteMode(valueArg.GetBoolean());
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetDisableOnSignalL`.
   */
  int cfunc_CAnimationManipulatorSetDisableOnSignal(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorSetDisableOnSignalL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:SetDisableOnSignal(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetDisableOnSignal_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetDisableOnSignalName,
      &moho::cfunc_CAnimationManipulatorSetDisableOnSignal,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kSetDisableOnSignalHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and updates disable-on-signal
   * behavior.
   */
  int cfunc_CAnimationManipulatorSetDisableOnSignalL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kSetDisableOnSignalHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    manipulator->SetDisableOnSignal(valueArg.GetBoolean());
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetDirectionalAnimL`.
   */
  int cfunc_CAnimationManipulatorSetDirectionalAnim(
    lua_State* const luaContext
  )
  {
    return cfunc_CAnimationManipulatorSetDirectionalAnimL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `CAnimationManipulator:SetDirectionalAnim(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetDirectionalAnim_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetDirectionalAnimName,
      &moho::cfunc_CAnimationManipulatorSetDirectionalAnim,
      &CScrLuaMetatableFactory<CAnimationManipulator>::Instance(),
      kAnimationLuaClassName,
      kSetDirectionalAnimHelpText
    );
    return &binder;
  }

  /**
   * Resolves one animation manipulator from Lua and updates directional
   * animation behavior.
   */
  int cfunc_CAnimationManipulatorSetDirectionalAnimL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kSetDirectionalAnimHelpText);

    const LuaPlus::LuaObject manipObject(LuaPlus::LuaStackObject(state, 1));
    CAnimationManipulator* const manipulator = SCR_FromLua_CAnimationManipulator(manipObject, state);

    const LuaPlus::LuaStackObject valueArg(state, 2);
    manipulator->SetDirectionalAnim(valueArg.GetBoolean());
    return 0;
  }

  /**
   * Constructs an animation manipulator owned by `sim`/`ownerActor`, head-inserts an intrusive goal weak link into
   * `goalMotionScaleUnit`'s weak chain, queries the owner actor skeleton to size the bone mask.
   */
  CAnimationManipulator::CAnimationManipulator(
    Sim* const sim,
    CAniActor* const ownerActor,
    Unit* const goalMotionScaleUnit
  )
    : IAniManipulator(sim, ownerActor, 0)
    , mGoal(goalMotionScaleUnit)
    , mBoneMask{}
    , mAnimationRef{}
    , mRate(1.0f)
    , mAnimationTime(0.0f)
    , mLastFramePosition(-1.0f)
    , mLooping(false)
    , mFrameChanged(false)
    , mIgnoreMotionScaling(false)
    , mOverwriteMode(false)
    , mDisableOnSignal(false)
    , mDirectionalAnim(false)
  {
    const std::shared_ptr<const CAniSkel> skeleton = ownerActor->GetSkeleton();
    InitializeBoneMask(static_cast<std::uint32_t>(skeleton->mBones.size()));
    // Size the bone mask to the owner skeleton and set every bit; Resize is
    // that same operation.
    //
    // The previous stand-in only fetched the skeleton and dropped it, so the
    // mask was left at its default size regardless of the skeleton.
    if (CAniActor* const actor = ownerActor) {
      const std::shared_ptr<const CAniSkel> skeleton = actor->GetSkeleton();
      if (skeleton) {
        mBoneMask.Resize(static_cast<std::uint32_t>(skeleton->mBones.size()), true);
      }
    }

    // Materialize the Lua userdata + script binding for this manipulator. The
    // binary unconditionally invokes the factory using `sim->mLuaState`; mirror
    // that contract here (callers are required to pass a live Sim/LuaState).
    if (sim != nullptr && sim->mLuaState != nullptr) {
      LuaPlus::LuaObject arg3{};
      LuaPlus::LuaObject arg2{};
      LuaPlus::LuaObject arg1{};
      LuaPlus::LuaObject scriptFactory = func_CreateCAnimationManipulatorObject(sim->mLuaState);
      CreateLuaObject(scriptFactory, arg1, arg2, arg3);
    }
  }

  CAnimationManipulator::CAnimationManipulator()
    : mGoal()
    , mBoneMask{}
    , mAnimationRef{}
    , mRate(1.0f)
    , mAnimationTime(0.0f)
    , mLastFramePosition(-1.0f)
    , mLooping(false)
    , mFrameChanged(false)
    , mIgnoreMotionScaling(false)
    , mOverwriteMode(false)
    , mDisableOnSignal(false)
    , mDirectionalAnim(false)
  {}

  CAnimationManipulator::~CAnimationManipulator()
  {
    mAnimationRef.reset();
    mBoneMask.Reset();
    mGoal.UnlinkFromOwnerChain();
  }

  scfa::RType* CAnimationManipulator::GetClass() const
  {
    return scfa::CachedLookup<moho::CAnimationManipulator>(moho::CAnimationManipulator::sType);
  }

  scfa::RRef CAnimationManipulator::GetDerivedObjectRef()
  {
    return scfa::MakeTypedRef(
      this, scfa::CachedLookup<moho::CAnimationManipulator>(moho::CAnimationManipulator::sType)
    );
  }

  namespace
  {
    /**
     * Its own function (engine refactor) so that `IsPoseSteady` predicts it with the same instructions.
     */
    [[nodiscard]] float AdvancedAnimationTime(
      const CAnimationManipulator& manipulator,
      const AnimationClipHeader& clip
    )
    {
      float animationTime = manipulator.mAnimationTime;

      // A directional animation runs backwards while the goal unit moves
      // against its own facing.
      float rate = manipulator.mRate;
      if (
        Unit* const unit = manipulator.mDirectionalAnim ? manipulator.mGoal.GetObjectPtr() : nullptr; unit != nullptr
      ) {
        // Added in our engine implementation (sim_ParallelPose): inside a queued pose job, the inputs
        // copied at queue time.
        const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
        const moho::math::Quaternionf& q =
          jobInputs != nullptr ? jobInputs->mTransformOrient : unit->GetTransform().orient_;
        const moho::math::Vector3f velocity = jobInputs != nullptr ? jobInputs->mVelocity : unit->GetVelocity();
        const float forwardX = 2.0f * (q.x * q.z + q.w * q.y);
        const float forwardY = 2.0f * (q.y * q.z - q.w * q.x);
        const float forwardZ = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
        if (0.0f > (((velocity.y * forwardY) + (velocity.z * forwardZ)) + (velocity.x * forwardX))) {
          rate = platform::Minus(manipulator.mRate);
        }
      }

      // Advance by rate * 0.1 per tick; with a goal unit attached the step is
      // scaled by its speed over the blueprint's MaxSpeed (times ten), floored
      // at 0.25 while the unit is turning.
      if (!manipulator.mIgnoreMotionScaling) {
        Unit* const unit = manipulator.mGoal.GetObjectPtr();
        if (unit == nullptr) {
          animationTime += rate * 0.1f;
        } else {
          // Added in our engine implementation (sim_ParallelPose): inside a queued pose job, the inputs
          // copied at queue time.
          const SPoseJobInputs* const jobInputs = POSE_JobInputsFor(unit);
          const moho::math::Vector3f velocity = jobInputs != nullptr ? jobInputs->mVelocity : unit->GetVelocity();
          const float speed = std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z);
          const float speedFraction = speed / unit->GetBlueprint()->Physics.MaxSpeed;
          const moho::math::Quaternionf& orientation =
            jobInputs != nullptr ? jobInputs->mCurOrient : unit->mVarDat.mCurTransform.orient_;
          const moho::math::Quaternionf& prevOrientation =
            jobInputs != nullptr ? jobInputs->mLastOrient : unit->mVarDat.mLastTransform.orient_;
          const bool turning = !(orientation == prevOrientation);
          float motionScale = speedFraction * 10.0f;
          if (turning && !(motionScale > 0.25f)) {
            motionScale = 0.25f;
          }
          animationTime += (motionScale * rate) * 0.1f;
        }
      }

      const float duration = clip.mDurationSeconds;
      if (manipulator.mLooping) {
        animationTime = duration != 0.0f ? WrapPositiveModulo(animationTime, duration) : 0.0f;
      } else {
        // Added in our engine implementation: a rate worked out for a number of ticks ends the clip on the last of
        // them, though the steps add up to a hair less.
        constexpr float kRoundingShare = 1.0e-5f;
        if (
          rate > 0.0f && duration - animationTime < duration * kRoundingShare &&
          SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes)
        ) {
          animationTime = duration;
        }
        float clamped = std::min(duration, animationTime);
        if (clamped < 0.0f) {
          clamped = 0.0f;
        }
        animationTime = clamped;
      }
      return animationTime;
    }

    /**
     * `UpdateTriggeredState` without the signal: whether the clip is done at
     * `animationTime`.
     */
    [[nodiscard]] bool ShouldSignalAt(
      const CAnimationManipulator& manipulator,
      const float animationTime
    )
    {
      const float duration = manipulator.GetAnimationDuration();
      const bool missingAnimation = !manipulator.mAnimationRef;
      const bool zeroRate = (manipulator.mRate == 0.0f);
      const bool reachedStart = (manipulator.mRate < 0.0f) && (animationTime == 0.0f);
      const bool reachedEnd = (manipulator.mRate > 0.0f) && (animationTime == duration);
      return missingAnimation || zeroRate || (!manipulator.mLooping && (reachedStart || reachedEnd));
    }

    /**
     * The clip position, in frames, of `animationTime`.
     */
    [[nodiscard]] float FramePositionAt(
      const AnimationClipHeader& clip,
      const float animationTime
    )
    {
      return (static_cast<float>(clip.mFrameCount - 1u) / clip.mDurationSeconds) * animationTime;
    }

#if SCFA_ARCH_64BIT // sim_PoseSteadySkip
    [[nodiscard]] bool SameFloatBits(
      const float lhs,
      const float rhs
    ) noexcept
    {
      return std::bit_cast<std::uint32_t>(lhs) == std::bit_cast<std::uint32_t>(rhs);
    }
#endif
  } // namespace

  std::uint8_t CAnimationManipulator::PoseWriteKindOfLastUpdate() const
  {
    // The update returns before the bone loop without a clip and when it has
    // just signalled with DisableOnSignal set; mTriggered holds what it
    // signalled.
    const RScaResource* const resource = mAnimationRef.get();
    if (resource == nullptr || ScaClipHeader(*resource)->mFrameCount == 0u || (mTriggered && mDisableOnSignal)) {
      return kPoseWriteNone;
    }
    return kPoseWriteKeys;
  }

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_PoseSteadySkip).
   */
  bool CAnimationManipulator::IsPoseSteady() const
  {
    const std::uint8_t lastKind = mPoseWriteKind;
    if (lastKind == kPoseWriteUnknown) {
      return false;
    }
    const RScaResource* const resource = mAnimationRef.get();
    if (resource == nullptr) {
      return lastKind == kPoseWriteNone;
    }
    const AnimationClipHeader* const clip = ScaClipHeader(*resource);
    if (clip->mFrameCount == 0u) {
      return lastKind == kPoseWriteNone;
    }

    const float animationTime = AdvancedAnimationTime(*this, *clip);
    if (!SameFloatBits(animationTime, mAnimationTime)) {
      return false;
    }
    const bool signal = ShouldSignalAt(*this, animationTime);
    if (signal != mTriggered || (signal && mWaitLinks.mNext != &mWaitLinks)) {
      return false;
    }
    if (signal && mDisableOnSignal) {
      return lastKind == kPoseWriteNone;
    }
    if (lastKind != kPoseWriteKeys) {
      return false;
    }
    const float framePosition = FramePositionAt(*clip, animationTime);
    const bool frameChanged = framePosition != mLastFramePosition;
    return frameChanged == mFrameChanged && SameFloatBits(framePosition, mLastFramePosition);
  }
#endif

  bool CAnimationManipulator::ManipulatorUpdate()
  {
    const RScaResource* const resource = mAnimationRef.get();
    if (resource == nullptr) {
      return false;
    }
    const AnimationClipHeader* const clip = ScaClipHeader(*resource);
    if (clip->mFrameCount == 0u) {
      return false;
    }

    mAnimationTime = AdvancedAnimationTime(*this, *clip);
    const float duration = clip->mDurationSeconds;

    bool result = UpdateTriggeredState();
    if (result && mDisableOnSignal) {
      return result;
    }

    // Pick the two frames around the current time and blend every watched,
    // unmasked bone into the owner's pose.
    const std::uint32_t frameCount = clip->mFrameCount;
    const float framePosition = FramePositionAt(*clip, mAnimationTime);
    std::int32_t frameIndex = 0;
    if (duration != 0.0f) {
      const float rounded = std::nearbyint(framePosition);
      frameIndex = static_cast<std::int32_t>(rounded) + (framePosition < rounded ? -1 : 0);
    }
    std::int32_t nextFrameIndex = frameIndex + 1;
    if (mLooping) {
      nextFrameIndex = nextFrameIndex % static_cast<std::int32_t>(frameCount);
    } else if (nextFrameIndex >= static_cast<std::int32_t>(frameCount) - 1) {
      nextFrameIndex = static_cast<std::int32_t>(frameCount) - 1;
    }
    const std::uint32_t boneTrackCount = clip->mBoneTrackCount;
    const SScaAnimKey* const keys0 = AnimationFrameKeys(*resource, boneTrackCount, frameIndex);
    const SScaAnimKey* const keys1 = AnimationFrameKeys(*resource, boneTrackCount, nextFrameIndex);

    CAniPose* const pose = mOwnerActor->mPose.get();
    const float poseScale = pose->mScale;
    CAniPoseBone* const poseBones = pose->mBones.begin();
    const std::uint32_t poseBoneCount = static_cast<std::uint32_t>(pose->mBones.end() - poseBones);
    const float frac = framePosition - static_cast<float>(frameIndex);
    const float invFrac = 1.0f - frac;
#if SCFA_ARCH_64BIT
    // Added in our engine implementation (sim_AnimRestCache): the pose's skeleton is read once, not copied per
    // bone, and a bone's rest inverse comes from the skeleton's table (the same value). A bone owned by another
    // pose takes the old path.
    const CAniSkel* const restSkeleton = (sim_AnimRestCache && !mOverwriteMode) ? pose->mSkeleton.get() : nullptr;
#endif

    // It writes nothing; the caller stores the result into `outBone`.
    const auto computeTrack = [&](const std::uint32_t track, CAniPoseBone*& outBone, VTransform& outLocal) -> bool {
      const std::uint32_t boneIndex = static_cast<std::uint32_t>(mWatchBones[track].mBoneIndex);
      if (boneIndex >= poseBoneCount || poseBones == nullptr) {
        return false;
      }
      if (!mBoneMask.TestBit(boneIndex)) {
        return false;
      }
      const SScaAnimKey& key0 = keys0[track];
      const SScaAnimKey& key1 = keys1[track];
      VTransform keyTransform{};
      // `0.001 > 1 - frac` takes key 1; anything else (NaN included) lerps.
      if (!(0.001f > frac)) {
        if (!(0.001f > invFrac)) {
          keyTransform.pos_.x = key0.position[0] + (key1.position[0] - key0.position[0]) * frac;
          keyTransform.pos_.y = key0.position[1] + (key1.position[1] - key0.position[1]) * frac;
          keyTransform.pos_.z = key0.position[2] + (key1.position[2] - key0.position[2]) * frac;
          moho::math::Quaternionf blended{};
          (void)QuatLERP(&key1.rotation, &key0.rotation, &blended, frac);
          keyTransform.orient_ = blended;
        } else {
          // Raw SCA key floats (on-disk float arrays) loaded into the math types.
          std::memcpy(static_cast<void*>(&keyTransform.pos_), &key1.position, sizeof(keyTransform.pos_));
          // Raw SCA key floats (on-disk float arrays) loaded into the math types.
          std::memcpy(static_cast<void*>(&keyTransform.orient_), &key1.rotation, sizeof(keyTransform.orient_));
        }
      } else {
        // Raw SCA key floats (on-disk float arrays) loaded into the math types.
        std::memcpy(static_cast<void*>(&keyTransform.pos_), &key0.position, sizeof(keyTransform.pos_));
        // Raw SCA key floats (on-disk float arrays) loaded into the math types.
        std::memcpy(static_cast<void*>(&keyTransform.orient_), &key0.rotation, sizeof(keyTransform.orient_));
      }

      CAniPoseBone& bone = poseBones[boneIndex];
      outBone = &bone;
      if (!mOverwriteMode) {
        // Relative mode: the key is expressed against the skeleton's rest
        // transform, so strip that first and layer the result over the bone's
        // current local transform.
#if SCFA_ARCH_64BIT
        const VTransform* const cachedInverse = (restSkeleton != nullptr && bone.mPose == pose)
          ? restSkeleton->RestInverse(static_cast<std::uint32_t>(bone.mIdx))
          : nullptr;
        VTransform restInverse{};
        if (cachedInverse != nullptr) {
          restInverse = *cachedInverse;
          if (sim_AnimRestCacheCheck) {
            const VTransform fresh = SkeletonBoneForPoseBone(bone)->mLocalTransform.Inverse();
            if (std::memcmp(&fresh, cachedInverse, sizeof(VTransform)) != 0) {
              static std::uint32_t sMismatches = 0u;
              if (++sMismatches <= 50u) {
                scfa::Warnf("ANIMRESTCACHE mismatch: bone %d", static_cast<int>(bone.mIdx));
              }
              restInverse = fresh;
            }
          }
        } else {
          restInverse = SkeletonBoneForPoseBone(bone)->mLocalTransform.Inverse();
        }
#else
        const SAniSkelBone* const skeletonBone = SkeletonBoneForPoseBone(bone);
        const VTransform restInverse = skeletonBone->mLocalTransform.Inverse();
#endif
        VTransform relative = VTransform::Compose(keyTransform, restInverse);
        relative.pos_.x *= poseScale;
        relative.pos_.y *= poseScale;
        relative.pos_.z *= poseScale;
        outLocal = VTransform::Compose(relative, bone.mLocalTransform);
      } else {
        keyTransform.pos_.x *= poseScale;
        keyTransform.pos_.y *= poseScale;
        keyTransform.pos_.z *= poseScale;
        outLocal = keyTransform;
      }
      return true;
    };

#if SCFA_ARCH_X64
    // Added in our engine implementation (sim_AnimKernel): four tracks at a time. Each track reads its keys, its bone's
    // rest inverse and its bone and writes only its bone, so with no bone named twice the tracks are independent and
    // the writes go out in track order afterwards. Fewer than kAnimKernelMinTracks tracks run the scalar loop
    // (deterministic switch-over; both give the same values, sim_AnimKernelCheck compares them).
    constexpr std::uint32_t kAnimKernelMinTracks = 4u;
    bool kernelDone = false;
    if (
      sim_AnimKernel && restSkeleton != nullptr && boneTrackCount >= kAnimKernelMinTracks && poseBones != nullptr &&
      poseBoneCount <= 256u
    ) {
      std::uint32_t active[256];
      std::uint32_t activeCount = 0u;
      std::uint64_t seen[4] = {};
      bool eligible = true;
      for (std::uint32_t track = 0u; track < boneTrackCount; ++track) {
        const std::uint32_t boneIndex = static_cast<std::uint32_t>(mWatchBones[track].mBoneIndex);
        if (boneIndex >= poseBoneCount || !mBoneMask.TestBit(boneIndex)) {
          continue;
        }
        const CAniPoseBone& bone = poseBones[boneIndex];
        const std::uint64_t bit = std::uint64_t{1} << (boneIndex & 63u);
        if (
          bone.mPose != pose || restSkeleton->RestInverse(static_cast<std::uint32_t>(bone.mIdx)) == nullptr ||
          (seen[boneIndex >> 6] & bit) != 0u
        ) {
          eligible = false;
          break;
        }
        seen[boneIndex >> 6] |= bit;
        active[activeCount++] = track;
      }
      if (eligible && activeCount >= kAnimKernelMinTracks) {
        const bool takeKey0 = 0.001f > frac;
        const bool takeKey1 = !takeKey0 && 0.001f > invFrac;
        // QuatLERP's clamp of the amount, the same for every lane
        float amount = frac;
        if (!(amount < 1.0f)) {
          amount = 1.0f;
        }
        if (amount < 0.0f) {
          amount = 0.0f;
        }
        const __m128 lerpFrac = _mm_set1_ps(frac);
        const __m128 scale = _mm_set1_ps(poseScale);
        for (std::uint32_t group = 0u; group < activeCount; group += 4u) {
          const std::uint32_t lanes = (activeCount - group) < 4u ? (activeCount - group) : 4u;
          float k0[7][4];
          float k1[7][4];
          float rest[7][4];
          float local[7][4];
          CAniPoseBone* bones[4];
          for (std::uint32_t lane = 0u; lane < 4u; ++lane) {
            const std::uint32_t track = active[group + (lane < lanes ? lane : 0u)];
            const SScaAnimKey& key0 = keys0[track];
            const SScaAnimKey& key1 = keys1[track];
            CAniPoseBone& bone = poseBones[static_cast<std::uint32_t>(mWatchBones[track].mBoneIndex)];
            bones[lane] = &bone;
            const VTransform& inverse = *restSkeleton->RestInverse(static_cast<std::uint32_t>(bone.mIdx));
            const float k0o[4] = {key0.rotation.w, key0.rotation.x, key0.rotation.y, key0.rotation.z};
            const float k1o[4] = {key1.rotation.w, key1.rotation.x, key1.rotation.y, key1.rotation.z};
            const float k0p[3] = {key0.position[0], key0.position[1], key0.position[2]};
            const float k1p[3] = {key1.position[0], key1.position[1], key1.position[2]};
            const float ro[4] = {inverse.orient_.w, inverse.orient_.x, inverse.orient_.y, inverse.orient_.z};
            const float rp[3] = {inverse.pos_.x, inverse.pos_.y, inverse.pos_.z};
            const VTransform& boneLocal = bone.mLocalTransform;
            const float lo[4] = {boneLocal.orient_.w, boneLocal.orient_.x, boneLocal.orient_.y, boneLocal.orient_.z};
            const float lp[3] = {boneLocal.pos_.x, boneLocal.pos_.y, boneLocal.pos_.z};
            anim_kernel::SetLane(k0, static_cast<int>(lane), k0o, k0p);
            anim_kernel::SetLane(k1, static_cast<int>(lane), k1o, k1p);
            anim_kernel::SetLane(rest, static_cast<int>(lane), ro, rp);
            anim_kernel::SetLane(local, static_cast<int>(lane), lo, lp);
          }
          const anim_kernel::STransform4 key0v = anim_kernel::Load4(k0);
          const anim_kernel::STransform4 key1v = anim_kernel::Load4(k1);
          anim_kernel::STransform4 key;
          if (takeKey0) {
            key = key0v;
          } else if (takeKey1) {
            key = key1v;
          } else {
            key.px = _mm_add_ps(key0v.px, _mm_mul_ps(_mm_sub_ps(key1v.px, key0v.px), lerpFrac));
            key.py = _mm_add_ps(key0v.py, _mm_mul_ps(_mm_sub_ps(key1v.py, key0v.py), lerpFrac));
            key.pz = _mm_add_ps(key0v.pz, _mm_mul_ps(_mm_sub_ps(key1v.pz, key0v.pz), lerpFrac));
            anim_kernel::Lerp4(key1v, key0v, amount, key); // QuatLERP(&key1.rotation, &key0.rotation, ...)
          }
          anim_kernel::STransform4 relative = anim_kernel::Compose4(key, anim_kernel::Load4(rest));
          relative.px = _mm_mul_ps(relative.px, scale);
          relative.py = _mm_mul_ps(relative.py, scale);
          relative.pz = _mm_mul_ps(relative.pz, scale);
          float out[7][4];
          anim_kernel::Store4(anim_kernel::Compose4(relative, anim_kernel::Load4(local)), out);
          for (std::uint32_t lane = 0u; lane < lanes; ++lane) {
            VTransform result{};
            result.orient_.w = out[0][lane];
            result.orient_.x = out[1][lane];
            result.orient_.y = out[2][lane];
            result.orient_.z = out[3][lane];
            result.pos_.x = out[4][lane];
            result.pos_.y = out[5][lane];
            result.pos_.z = out[6][lane];
            if (sim_AnimKernelCheck) {
              CAniPoseBone* referenceBone = nullptr;
              VTransform reference{};
              if (
                computeTrack(active[group + lane], referenceBone, reference) &&
                (referenceBone != bones[lane] || std::memcmp(&reference, &result, sizeof(VTransform)) != 0)
              ) {
                static std::uint32_t sMismatches = 0u;
                if (++sMismatches <= 50u) {
                  scfa::Warnf(
                    "ANIMKERNEL mismatch: track %u bone %d", active[group + lane], static_cast<int>(bones[lane]->mIdx)
                  );
                }
                result = reference;
              }
            }
            bones[lane]->SetLocalTransform(result);
          }
        }
        kernelDone = true;
      }
    }
    if (!kernelDone)
#endif
      for (std::uint32_t track = 0u; track < boneTrackCount; ++track) {
        CAniPoseBone* bone = nullptr;
        VTransform local{};
        if (computeTrack(track, bone, local)) {
          bone->SetLocalTransform(local);
        }
      }

    result = framePosition != mLastFramePosition;
    mFrameChanged = result;
    mLastFramePosition = framePosition;
    return result;
  }

  void CAnimationManipulator::SetAnimationFraction(
    const float fraction
  )
  {
    const AnimationClipHeader* const clip = GetAnimationClipHeader(mAnimationRef);
    if (!clip) {
      return;
    }

    float normalized = fraction;
    if (mLooping) {
      normalized = normalized - std::floor(normalized);
    } else {
      // `1 > f ? f : 1`, then `0 > f ? 0 : f`.
      normalized = (1.0f > normalized) ? normalized : 1.0f;
      normalized = (0.0f > normalized) ? 0.0f : normalized;
    }

    mAnimationTime = clip->mDurationSeconds * normalized;
    ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)
    // Seeking changes playback position only. The original publishes the
    // completion event on a subsequent update, not from this setter.
  }

  void CAnimationManipulator::SetAnimationTime(
    const float timeSeconds
  )
  {
    const AnimationClipHeader* const clip = GetAnimationClipHeader(mAnimationRef);
    if (!clip) {
      return;
    }

    const float duration = clip->mDurationSeconds;
    if (mLooping) {
      // A zero duration skips the wrap and stores 0.
      mAnimationTime = duration != 0.0f ? WrapPositiveModulo(timeSeconds, duration) : 0.0f;
    } else {
      // `0 > t ? 0 : t`.
      const float capped = (duration > timeSeconds) ? timeSeconds : duration;
      mAnimationTime = (0.0f > capped) ? 0.0f : capped;
    }
    ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)

    // Preserve the pending event until the next animation update.
  }

  bool CAnimationManipulator::UpdateTriggeredState()
  {
    const bool shouldSignal = ShouldSignalAt(*this, mAnimationTime);

    // Publish through the task-event, and that is what drains `mWaitLinks` and
    // unstages the threads parked on this manipulator. Setting the flag alone
    // left every `WaitFor(animator)` in the sim suspended for good - which is
    // why a factory's roll-off thread never reached its `DetachAll`, and the
    // unit it had just finished stayed attached to it.
    EventSetSignaled(shouldSignal);
    return shouldSignal;
  }

  void CAnimationManipulator::SetAnimationResource(
    const bool looping,
    std::shared_ptr<RScaResource> resource
  )
  {
    if (resource) {
      // Rebuild the watch-bone bindings from the clip's bone-name table,
      // resolving each name against the owner's skeleton.
      const std::shared_ptr<const CAniSkel> skeleton = mOwnerActor->GetSkeleton();
      const AnimationClipHeader* const clip = ScaClipHeader(*resource);
      const std::uint32_t boneTrackCount = clip->mBoneTrackCount;
      const char* boneName = reinterpret_cast<const char*>(clip) + clip->mBoneNameTableOffset;
      ResetWatchBoneStorage();
      for (std::uint32_t track = 0u; track < boneTrackCount; ++track) {
        const std::int32_t resolved = skeleton->FindBoneIndex(boneName);
        (void)AddWatchBone(resolved);
        boneName += std::strlen(boneName) + 1u;
      }
    } else {
      ResetWatchBoneStorage();
      resource.reset();
    }
    mAnimationRef = resource;
    mAnimationTime = 0.0f;
    mLastFramePosition = -1.0f;
    mLooping = looping;
    ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)
    UpdateTriggeredState();
  }

  /**
   * Sets one bone's animation-mask bit and, when `includeDescendants` is set, recurses into that bone's children. The
   * skeleton stores only the upward parent link, recursing with the same two flags.
   */
  void CAnimationManipulator::SetBoneEnabled(
    const std::int32_t boneIndex,
    const bool includeDescendants,
    const bool enabled
  )
  {
    if (boneIndex < 0) {
      return;
    }

    mBoneMask.SetBit(static_cast<std::uint32_t>(boneIndex), enabled);
    ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)

    if (!includeDescendants) {
      return;
    }

    const std::shared_ptr<const CAniSkel> skeleton = mOwnerActor->GetSkeleton();
    if (!skeleton) {
      return;
    }

    fa::vector<std::int32_t> childBoneIndices;
    skeleton->CollectChildBoneIndices(boneIndex, childBoneIndices);

    const std::int32_t* const childBegin = childBoneIndices.begin();
    const std::int32_t* const childEnd = childBoneIndices.end();
    for (const std::int32_t* child = childBegin; child != childEnd; ++child) {
      SetBoneEnabled(*child, includeDescendants, enabled);
    }
  }

  float CAnimationManipulator::GetRate() const noexcept
  {
    return mRate;
  }

  void CAnimationManipulator::SetRate(
    const float rate
  )
  {
    mRate = rate;
    UpdateTriggeredState();
  }

  float CAnimationManipulator::GetAnimationFraction() const
  {
    const float duration = GetAnimationDuration();
    if (!(duration > 0.0f)) {
      return 0.0f;
    }
    return mAnimationTime / duration;
  }

  float CAnimationManipulator::GetAnimationTime() const noexcept
  {
    return mAnimationTime;
  }

  float CAnimationManipulator::GetAnimationDuration() const
  {
    const AnimationClipHeader* const clip = GetAnimationClipHeader(mAnimationRef);
    if (!clip) {
      return 0.0f;
    }
    return clip->mDurationSeconds;
  }

  /**
   * Sets overwrite-mode flag lane controlling pose overwrite behavior.
   */
  void CAnimationManipulator::SetOverwriteMode(
    const bool enabled
  ) noexcept
  {
    mOverwriteMode = enabled;
    ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)
  }

  /**
   * Sets disable-on-signal behavior flag lane.
   */
  void CAnimationManipulator::SetDisableOnSignal(
    const bool enabled
  ) noexcept
  {
    mDisableOnSignal = enabled;
    ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)
  }

  /**
   * Sets directional-animation playback flag lane.
   */
  void CAnimationManipulator::SetDirectionalAnim(
    const bool enabled
  ) noexcept
  {
    mDirectionalAnim = enabled;
  }

  void CAnimationManipulator::InitializeBoneMask(
    const std::uint32_t boneCount
  )
  {
    mBoneMask.Resize(boneCount, true);
    ForgetPoseWrites(); // Added in our engine implementation (sim_PoseSteadySkip)
  }

  CAnimationManipulatorTypeInfo::CAnimationManipulatorTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CAnimationManipulator), this);
  }

  CAnimationManipulatorTypeInfo::~CAnimationManipulatorTypeInfo() = default;

  const char* CAnimationManipulatorTypeInfo::GetName() const
  {
    return "CAnimationManipulator";
  }

  void CAnimationManipulatorTypeInfo::Init()
  {
    size_ = sizeof(CAnimationManipulator);
    scfa::RType::Init();
    AddIAniManipulatorBase(this);
    Finish();
  }

  /**
   * Forces startup construction/preregistration for `CAnimationManipulator` RTTI.
   */
  void register_CAnimationManipulatorTypeInfo()
  {
    (void)GetCAnimationManipulatorTypeInfo();
  }
} // namespace moho

namespace
{
  struct CAnimationManipulatorStartupBootstrap
  {
    CAnimationManipulatorStartupBootstrap()
    {
      moho::register_CAnimationManipulatorTypeInfo();
    }
  };

  [[maybe_unused]] CAnimationManipulatorStartupBootstrap gCAnimationManipulatorStartupBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_CAnimationManipulatorTypeInfo_344280,
  moho::register_CAnimationManipulatorTypeInfo
)

SCFA_PREREGISTER_INIT(
  GetCAnimationManipulatorTypeInfo_344280,
  GetCAnimationManipulatorTypeInfo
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
  struct CAnimationManipulatorLuaFuncDefBootstrap
  {
    CAnimationManipulatorLuaFuncDefBootstrap()
    {
      (void)::moho::func_CreateAnimator_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorPlayAnim_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorSetRate_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorGetRate_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorGetAnimationFraction_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorSetAnimationFraction_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorGetAnimationTime_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorSetAnimationTime_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorGetAnimationDuration_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorSetBoneEnabled_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorSetOverwriteMode_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorSetDisableOnSignal_LuaFuncDef();
      (void)::moho::func_CAnimationManipulatorSetDirectionalAnim_LuaFuncDef();
    }
  };

  const CAnimationManipulatorLuaFuncDefBootstrap gCAnimationManipulatorLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  void CAnimationManipulator::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CAnimationManipulator()), 0u);
  }

  struct CAnimationManipulatorConstruct : scfa::SerConstructHelper<CAnimationManipulator>
  {};
} // namespace moho

namespace
{
  moho::CAnimationManipulatorConstruct gCAnimationManipulatorConstruct;
} // namespace

namespace moho
{
  /**
   * Loads CAnimationManipulator-specific serialization fields after
   * IAniManipulator base payload.
   */
  void CAnimationManipulator::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Read(scfa::RTypeOf<moho::IAniManipulator>(), static_cast<moho::IAniManipulator*>(this), nullOwner);
    archive->Read(scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &mGoal, nullOwner);
    archive->Read(scfa::RTypeOf<std::vector<bool>>(), &mBoneMask, nullOwner);
    archive->ReadPointerShared(&mAnimationRef, &nullOwner);
    archive->ReadFloat(&mRate);
    archive->ReadFloat(&mAnimationTime);
    archive->ReadFloat(&mLastFramePosition);
    archive->ReadBool(&mLooping);
    archive->ReadBool(&mFrameChanged);
    archive->ReadBool(&mIgnoreMotionScaling);
    archive->ReadBool(&mOverwriteMode);
    archive->ReadBool(&mDisableOnSignal);
    archive->ReadBool(&mDirectionalAnim);
  }

  /**
   * Saves CAnimationManipulator-specific serialization fields after
   * IAniManipulator base payload.
   */
  void CAnimationManipulator::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    if (!archive) {
      return;
    }

    const scfa::RRef nullOwner{};
    archive->Write(
      scfa::RTypeOf<moho::IAniManipulator>(),
      const_cast<moho::IAniManipulator*>(static_cast<const moho::IAniManipulator*>(this)),
      nullOwner
    );
    archive->Write(
      scfa::RTypeOf<moho::WeakPtr<moho::Unit>>(), &const_cast<moho::CAnimationManipulator*>(this)->mGoal, nullOwner
    );
    archive->Write(scfa::RTypeOf<std::vector<bool>>(), const_cast<moho::SAniManipBitStorage*>(&mBoneMask), nullOwner);
    archive->WritePointer(mAnimationRef.get(), scfa::TrackedPointerState::Shared, nullOwner);
    archive->WriteFloat(mRate);
    archive->WriteFloat(mAnimationTime);
    archive->WriteFloat(mLastFramePosition);
    archive->WriteBool(mLooping);
    archive->WriteBool(mFrameChanged);
    archive->WriteBool(mIgnoreMotionScaling);
    archive->WriteBool(mOverwriteMode);
    archive->WriteBool(mDisableOnSignal);
    archive->WriteBool(mDirectionalAnim);
  }
} // namespace moho

namespace moho
{
  struct CAnimationManipulatorSerializer : scfa::SerSaveLoadHelper<CAnimationManipulator>
  {};
} // namespace moho

namespace
{
  moho::CAnimationManipulatorSerializer gCAnimationManipulatorSerializer;
} // namespace

namespace moho
{
  /**
   * Computes `value mod range` with the same positive-wrap behavior used by animation frame sampling paths. No
   * zero-range guard: the callers test the range first (and a non-empty frame list in GetFrameAt).
   */
  float WrapPositiveModulo(
    const float value,
    const float range
  ) noexcept
  {
    float wrapped = static_cast<float>(fa::fmod(value, range));
    if ((0.0f > wrapped) != (0.0f > range)) {
      wrapped += range;
    }
    return wrapped;
  }

} // namespace moho
