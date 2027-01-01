// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/animation/IAniManipulator.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/Vector3.h"

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CScrLuaInitForm;

  class CSlideManipulator : public IAniManipulator
  {
  public:
    /**
     * Builds detached/default slide-manipulator state for reflection
     * construction paths.
     */
    CSlideManipulator();

    /**
     * Builds the slide manipulator, binds Lua userdata, and arms the initial
     * watched bone state.
     */
    CSlideManipulator(Sim* sim, CAniActor* ownerActor, int boneIndex);

    /**
     * `CSlideManipulator` adds no data members needing separate teardown, so the vtable-slot-2 scalar deleting
     * destructor just tail-calls `IAniManipulator::~IAniManipulator` then conditionally frees the object.
     */
    ~CSlideManipulator() override = default;

    /**
     * Advances slide interpolation toward goal, writes pose-space translation,
     * and updates signaled state when the goal is reached.
     */
    bool ManipulatorUpdate() override;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): `mPoseWriteKind`
     * codes of this type.
     */
    static constexpr std::uint8_t kPoseWriteNone = 0u;
    static constexpr std::uint8_t kPoseWriteOffset = 1u;
    static constexpr std::uint8_t kPoseWriteOffsetNoInterp = 2u;

    /**
     * Added in our engine implementation (sim_PoseSteadySkip): what this tick's update would write into the pose (a
     * code above), and in `outSteady` whether it would leave this manipulator as it is. Writes nothing.
     */
    [[nodiscard]] std::uint8_t EvaluatePoseStep(bool& outSteady) const;

  private:
    /**
     * The position, speed and signal one update step leaves.
     */
    struct SSlideStep
    {
      moho::math::Vector3f mPosition;
      float mSpeed;
      bool mSignal;
    };

    /**
     * Engine refactor: the step of `ManipulatorUpdate` without its stores.
     */
    [[nodiscard]] SSlideStep NextSlideStep() const;

  public:
    /**
     * Stores clamped acceleration scalar as runtime rate (`max(0,value) * 0.1`).
     */
    CSlideManipulator* SetAccelerationRateFromScript(float value) noexcept;

    /**
     * Stores clamped deceleration scalar as runtime rate (`max(0,value) * 0.1`).
     */
    CSlideManipulator* SetDecelerationRateFromScript(float value) noexcept;

    /**
     * Sets world-units flag lane used by goal/move conversion logic.
     */
    void SetWorldUnits(bool enabled) noexcept;

    /**
     * Loads `IAniManipulator` base state, current/goal vectors, scalar
     * motion parameters, and the world-units flag.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves `IAniManipulator` base state, current/goal vectors, scalar
     * motion parameters, and the world-units flag.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    static scfa::RType* sType;

    moho::math::Vector3f mCurrentPosition{};
    moho::math::Vector3f mGoal{};
    float mSpeed = 0.0f;
    float mCurrentSpeed = 0.0f;
    float mAcceleration = 0.0f;
    float mDeceleration = 0.0f;
    std::uint8_t mWorldUnits = 0;
  };

  struct CSlideManipulatorSerializer : scfa::SerSaveLoadHelper<CSlideManipulator>
  {};

  class CSlideManipulatorTypeInfo : public scfa::RType
  {
  public:
    /**
     * Returns the literal type name "CSlideManipulator" for reflection.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Sets reflected size/callback lanes for `CSlideManipulator`, registers
     * `IAniManipulator` base metadata, then finalizes type initialization.
     */
    void Init() override;

    /**
     * Allocates one `CSlideManipulator`, runs detached default construction,
     * and returns its typed reflection reference.
     */
    static scfa::RRef NewRef();

    /**
     * Constructs one detached `CSlideManipulator` in caller-owned storage and
     * returns its typed reflection reference.
     */
    static scfa::RRef CtrRef(void* objectStorage);

    /**
     * Deletes one heap-owned `CSlideManipulator`.
     */
    static void Delete(void* objectStorage);

    /**
     * Runs non-deleting in-place destructor logic for `CSlideManipulator`.
     */
    static void Destruct(void* objectStorage);

    /**
     * Registers `IAniManipulator` as reflected base at offset `0`.
     */
    static void AddBase_IAniManipulator(scfa::RType* typeInfo);

    /**
     * Installs all reflection lifecycle callbacks on one type-info instance.
     */
    static CSlideManipulatorTypeInfo* ConfigureLifecycleCallbacks(CSlideManipulatorTypeInfo* typeInfo);

    /**
     * Installs allocation and placement-construction callback lanes.
     */
    static CSlideManipulatorTypeInfo* ConfigureCtorCallbacks(CSlideManipulatorTypeInfo* typeInfo);

    /**
     * Installs deletion and in-place destruction callback lanes.
     */
    static CSlideManipulatorTypeInfo* ConfigureDtorCallbacks(CSlideManipulatorTypeInfo* typeInfo);
  };

  using CSlideManipulatorSetWorldUnits_LuaFuncDef = ::moho::CScrLuaBinder;

  using CSlideManipulatorSetSpeed_LuaFuncDef = ::moho::CScrLuaBinder;

  using CSlideManipulatorSetAcceleration_LuaFuncDef = ::moho::CScrLuaBinder;

  using CSlideManipulatorSetDeceleration_LuaFuncDef = ::moho::CScrLuaBinder;

  using CSlideManipulatorSetGoal_LuaFuncDef = ::moho::CScrLuaBinder;

  using CSlideManipulatorBeenDestroyed_LuaFuncDef = ::moho::CScrLuaBinder;

  template <>
  class CScrLuaMetatableFactory<CSlideManipulator> final : public CScrLuaObjectFactory
  {
  public:
    static CScrLuaMetatableFactory& Instance();

  protected:
    /**
     * Builds the metatable object used for `CSlideManipulator` Lua userdata.
     */
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    CScrLuaMetatableFactory();
    static CScrLuaMetatableFactory sInstance;
  };

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CreateSliderL`.
   */
  int cfunc_CreateSlider(lua_State* luaContext);

  /**
   * Builds one `CSlideManipulator` from `(unit, bone, [goal, speed, world])`.
   */
  int cfunc_CreateSliderL(LuaPlus::LuaState* state);

  /**
   * Publishes the global `CreateSlider(unit, bone, [goal_x, goal_y, goal_z, [speed, [world_space]]])`
   * Lua binder.
   */
  CScrLuaInitForm* func_CreateSlider_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CSlideManipulatorSetWorldUnitsL`.
   */
  int cfunc_CSlideManipulatorSetWorldUnits(lua_State* luaContext);

  /**
   * Publishes the `CSlideManipulator:SetWorldUnits(bool)` Lua binder.
   */
  CScrLuaInitForm* func_CSlideManipulatorSetWorldUnits_LuaFuncDef();

  /**
   * Resolves one `CSlideManipulator*` and updates world-vs-bone-space goal mode.
   */
  int cfunc_CSlideManipulatorSetWorldUnitsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CSlideManipulatorSetSpeedL`.
   */
  int cfunc_CSlideManipulatorSetSpeed(lua_State* luaContext);

  /**
   * Publishes the `CSlideManipulator:SetSpeed(speed)` Lua binder.
   */
  CScrLuaInitForm* func_CSlideManipulatorSetSpeed_LuaFuncDef();

  /**
   * Resolves optional manipulator object and updates slide speed lanes.
   */
  int cfunc_CSlideManipulatorSetSpeedL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CSlideManipulatorSetAccelerationL`.
   */
  int cfunc_CSlideManipulatorSetAcceleration(lua_State* luaContext);

  /**
   * Publishes the `CSlideManipulator:SetAcceleration(acc)` Lua binder.
   */
  CScrLuaInitForm* func_CSlideManipulatorSetAcceleration_LuaFuncDef();

  /**
   * Applies non-negative acceleration value to the manipulator runtime lane.
   */
  int cfunc_CSlideManipulatorSetAccelerationL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CSlideManipulatorSetDecelerationL`.
   */
  int cfunc_CSlideManipulatorSetDeceleration(lua_State* luaContext);

  /**
   * Publishes the `CSlideManipulator:SetDeceleration(dec)` Lua binder.
   */
  CScrLuaInitForm* func_CSlideManipulatorSetDeceleration_LuaFuncDef();

  /**
   * Applies non-negative deceleration value to the manipulator runtime lane.
   */
  int cfunc_CSlideManipulatorSetDecelerationL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CSlideManipulatorSetGoalL`.
   */
  int cfunc_CSlideManipulatorSetGoal(lua_State* luaContext);

  /**
   * Publishes the `CSlideManipulator:SetGoal(goal_x, goal_y, goal_z)` Lua binder.
   */
  CScrLuaInitForm* func_CSlideManipulatorSetGoal_LuaFuncDef();

  /**
   * Resolves one manipulator and updates its goal vector from `(x,y,z)` args.
   */
  int cfunc_CSlideManipulatorSetGoalL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CSlideManipulatorBeenDestroyedL`.
   */
  int cfunc_CSlideManipulatorBeenDestroyed(lua_State* luaContext);

  /**
   * Publishes the `CSlideManipulator:BeenDestroyed()` Lua binder.
   */
  CScrLuaInitForm* func_CSlideManipulatorBeenDestroyed_LuaFuncDef();

  /**
   * Returns Lua boolean reporting whether the optional manipulator handle is null.
   */
  int cfunc_CSlideManipulatorBeenDestroyedL(LuaPlus::LuaState* state);
} // namespace moho

namespace scfa
{
  /**
   * Builds one typed reflection reference for `moho::CSlideManipulator*`,
   * preserving dynamic-derived ownership and base-offset adjustment.
   */
  scfa::RRef* RRef_CSlideManipulator(scfa::RRef* outRef, moho::CSlideManipulator* value);
} // namespace scfa
