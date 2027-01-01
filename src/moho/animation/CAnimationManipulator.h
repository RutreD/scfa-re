// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "moho/animation/IAniManipulator.h"
#include "moho/containers/BitStorage32.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/WeakPtr.h"

namespace scfa
{
  class SerConstructResult;
}

namespace LuaPlus
{
  class LuaObject;
}

namespace moho
{
  class CScrLuaInitForm;
  class RScaResource;
  class Unit;

  using SAniManipBitStorage = SBitStorage32;

  class CAnimationManipulator : public IAniManipulator
  {
  public:
    /**
     * Saves this object's members.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Loads this object's members.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Builds IAniManipulator base state and initializes goal weak link,
     * bone-mask, animation-resource, playback-rate, and runtime flags.
     */
    CAnimationManipulator();

    /**
     * Builds an animation manipulator bound to one sim/actor owner pair, head-inserts an intrusive goal weak link into
     * the optional motion-scale unit's chain, sizes the bone mask from the actor skeleton.
     */
    CAnimationManipulator(Sim* sim, CAniActor* ownerActor, Unit* goalMotionScaleUnit);

    /**
     * Builds a new `CAnimationManipulator` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    ~CAnimationManipulator() override;

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    bool ManipulatorUpdate() override;

    /**
     * Changes playback fraction without publishing completion to waiters.
     */
    void SetAnimationFraction(float fraction);

    /**
     * Changes playback time without publishing completion to waiters.
     */
    void SetAnimationTime(float timeSeconds);

    bool UpdateTriggeredState();

    /**
     * Starts `resource` from its first frame: rebinds the watched bones to the clip's bone names (or clears them when
     * there is no clip), adopts the clip, and resets the playback time.
     */
    void SetAnimationResource(bool looping, std::shared_ptr<RScaResource> resource);

    void SetBoneEnabled(std::int32_t boneIndex, bool includeDescendants, bool enabled);

    [[nodiscard]] float GetRate() const noexcept;
    void SetRate(float rate);
    [[nodiscard]] float GetAnimationFraction() const;
    [[nodiscard]] float GetAnimationTime() const noexcept;
    [[nodiscard]] float GetAnimationDuration() const;

    /**
     * Sets overwrite-mode flag lane controlling pose overwrite behavior.
     */
    void SetOverwriteMode(bool enabled) noexcept;

    /**
     * Sets disable-on-signal behavior flag lane.
     */
    void SetDisableOnSignal(bool enabled) noexcept;

    /**
     * Sets directional-animation playback flag lane.
     */
    void SetDirectionalAnim(bool enabled) noexcept;

    void InitializeBoneMask(std::uint32_t boneCount);

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind`
     * codes of this type.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteKeys = 1u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): whether the update that just ran blended
     * keys into the pose.
     */
    [[nodiscard]] std::uint8_t PoseWriteKindOfLastUpdate() const;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_PoseSteadySkip): this tick's update would change nothing and blend
     * the keys of the last one (see the definition). Writes nothing.
     */
    [[nodiscard]] bool IsPoseSteady() const;
#endif

  public:
    static scfa::RType* sType;

    WeakPtr<Unit> mGoal; // intrusive weak link into goalMotionScaleUnit chain
    SAniManipBitStorage mBoneMask;
    std::shared_ptr<RScaResource> mAnimationRef;
    float mRate;
    float mAnimationTime;
    float mLastFramePosition;
    bool mLooping;
    bool mFrameChanged;
    bool mIgnoreMotionScaling;
    bool mOverwriteMode;
    bool mDisableOnSignal;
    bool mDirectionalAnim;
  };

  using CAnimationManipulatorPlayAnim_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorGetRate_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorSetRate_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorGetAnimationFraction_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorSetAnimationFraction_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorGetAnimationTime_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorSetAnimationTime_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorGetAnimationDuration_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorSetBoneEnabled_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorSetOverwriteMode_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorSetDisableOnSignal_LuaFuncDef = ::moho::CScrLuaBinder;
  using CAnimationManipulatorSetDirectionalAnim_LuaFuncDef = ::moho::CScrLuaBinder;

  template <>
  class CScrLuaMetatableFactory<CAnimationManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    /**
     * Builds the metatable object used for `CAnimationManipulator` Lua userdata.
     */
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };

  /**
   * Materializes the `CAnimationManipulator` Lua userdata factory object.
   */
  [[nodiscard]] LuaPlus::LuaObject func_CreateCAnimationManipulatorObject(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CreateAnimatorL`.
   */
  int cfunc_CreateAnimator(lua_State* luaContext);

  /**
   * Publishes the global `CreateAnimator(unit, [bindGoalUnit])` Lua binder.
   */
  CScrLuaInitForm* func_CreateAnimator_LuaFuncDef();

  /**
   * Reads `(unit, [bool])`, creates one animation manipulator, and returns it
   * as Lua userdata.
   */
  int cfunc_CreateAnimatorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetRateL`.
   */
  int cfunc_CAnimationManipulatorSetRate(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:SetRate(rate)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetRate_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and updates its playback rate.
   */
  int cfunc_CAnimationManipulatorSetRateL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetRateL`.
   */
  int cfunc_CAnimationManipulatorGetRate(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:GetRate()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetRate_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and returns current playback
   * rate.
   */
  int cfunc_CAnimationManipulatorGetRateL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetAnimationFractionL`.
   */
  int cfunc_CAnimationManipulatorGetAnimationFraction(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:GetAnimationFraction()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationFraction_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and returns normalized
   * animation progress.
   */
  int cfunc_CAnimationManipulatorGetAnimationFractionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetAnimationFractionL`.
   */
  int cfunc_CAnimationManipulatorSetAnimationFraction(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:SetAnimationFraction(fraction)` Lua
   * binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetAnimationFraction_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua, clamps fraction into `[0, 1]`
   * and applies the new playback position.
   */
  int cfunc_CAnimationManipulatorSetAnimationFractionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetAnimationTimeL`.
   */
  int cfunc_CAnimationManipulatorGetAnimationTime(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:GetAnimationTime()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationTime_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and returns current animation
   * time in seconds.
   */
  int cfunc_CAnimationManipulatorGetAnimationTimeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetAnimationTimeL`.
   */
  int cfunc_CAnimationManipulatorSetAnimationTime(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:SetAnimationTime(fraction)` Lua
   * binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetAnimationTime_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and applies the requested
   * absolute animation time.
   */
  int cfunc_CAnimationManipulatorSetAnimationTimeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorGetAnimationDurationL`.
   */
  int cfunc_CAnimationManipulatorGetAnimationDuration(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:GetAnimationDuration()` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorGetAnimationDuration_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and returns clip duration in
   * seconds.
   */
  int cfunc_CAnimationManipulatorGetAnimationDurationL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetBoneEnabledL`.
   */
  int cfunc_CAnimationManipulatorSetBoneEnabled(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:SetBoneEnabled(bone, value, include_decscendants=true)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetBoneEnabled_LuaFuncDef();

  /**
   * Resolves one animation manipulator, one bone selector (name/index), and
   * enable flags from Lua, then toggles the bone lane.
   */
  int cfunc_CAnimationManipulatorSetBoneEnabledL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetOverwriteModeL`.
   */
  int cfunc_CAnimationManipulatorSetOverwriteMode(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:SetOverwriteMode(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetOverwriteMode_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and updates overwrite-mode
   * behavior.
   */
  int cfunc_CAnimationManipulatorSetOverwriteModeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetDisableOnSignalL`.
   */
  int cfunc_CAnimationManipulatorSetDisableOnSignal(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:SetDisableOnSignal(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetDisableOnSignal_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and updates disable-on-signal
   * behavior.
   */
  int cfunc_CAnimationManipulatorSetDisableOnSignalL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CAnimationManipulatorSetDirectionalAnimL`.
   */
  int cfunc_CAnimationManipulatorSetDirectionalAnim(lua_State* luaContext);

  /**
   * Publishes the `CAnimationManipulator:SetDirectionalAnim(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CAnimationManipulatorSetDirectionalAnim_LuaFuncDef();

  /**
   * Resolves one animation manipulator from Lua and updates directional
   * animation behavior.
   */
  int cfunc_CAnimationManipulatorSetDirectionalAnimL(LuaPlus::LuaState* state);

  class CAnimationManipulatorTypeInfo : public scfa::RType
  {
  public:
    /**
     * Initializes the base `scfa::RType` lane and pre-registers this type
     * against `typeid(CAnimationManipulator)` into the scfa pre-RType map.
     */
    CAnimationManipulatorTypeInfo();

    ~CAnimationManipulatorTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    /**
     * Initializes reflection metadata for `CAnimationManipulator`
     * (`sizeof = 0xB8`) and registers `IAniManipulator` as base metadata.
     */
    void Init() override;
  };
} // namespace moho
